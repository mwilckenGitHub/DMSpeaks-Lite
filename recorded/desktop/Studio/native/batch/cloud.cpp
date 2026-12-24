#include "cloud_protocol.h"
#include "polly_adapter.h"

#include "connection_limits.h"
#include "normalize.h"

#include <QCoreApplication>
#include <QEventLoop>
#include <QDateTime>
#include <QJsonDocument>
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QRegularExpression>
#include <QTimer>

#include <algorithm>

namespace dm::speech::cloud_detail {
namespace {

CloudHttpResponse sendQt(const CloudHttpRequest &wire)
{
    require(QCoreApplication::instance(), "The cloud worker needs a Qt application.");
    require(wire.url.isValid() && wire.url.scheme() == "https" && wire.url.userInfo().isEmpty()
            && !wire.url.hasFragment(), "Invalid provider origin.");
    require(wire.method == "GET" || wire.method == "POST", "Invalid provider request method.");

    QNetworkAccessManager manager;
    manager.setProxy(QNetworkProxy::NoProxy);
    QNetworkRequest request(wire.url);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    request.setAttribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
    request.setAttribute(QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual);
    request.setAttribute(QNetworkRequest::AuthenticationReuseAttribute, QNetworkRequest::Manual);
    for (const auto &[name, value] : wire.headers)
    {
        require(!value.contains('\r') && !value.contains('\n') && !value.contains('\0'),
                "Invalid provider header.");
        request.setRawHeader(name, value);
    }
    auto *reply = wire.method == "GET" ? manager.get(request) : manager.post(request, wire.body);
    reply->setReadBufferSize(128 * 1024);

    CloudHttpResponse result;
    QEventLoop loop;
    QTimer timer;
    timer.setSingleShot(true);
    const auto drain = [&] {
        while (reply->bytesAvailable() > 0 && !result.exceededLimit) {
            const auto count = std::min<qint64>(reply->bytesAvailable(), MaxResponse + 1 - result.body.size());
            const QByteArray chunk = reply->read(count);
            if (chunk.isEmpty())
                break;
            result.body += chunk;
            if (result.body.size() > MaxResponse) {
                result.exceededLimit = true;
                reply->abort();
            }
        }
    };
    QObject::connect(reply, &QNetworkReply::readyRead, &loop, drain);
    QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    QObject::connect(&timer, &QTimer::timeout, &loop, [&] {
        if (!reply->isFinished()) {
            result.timedOut = true;
            reply->abort();
        }
    });
    timer.start(wire.timeoutMs);
    if (!reply->isFinished())
        loop.exec(QEventLoop::ExcludeUserInputEvents);
    timer.stop();
    drain();
    result.status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    result.reason = reply->attribute(QNetworkRequest::HttpReasonPhraseAttribute).toString();
    result.headers = reply->rawHeaderPairs();
    result.timedOut |= reply->error() == QNetworkReply::TimeoutError;
    if (result.status >= 200 && result.status < 300 && reply->error() != QNetworkReply::NoError)
        result.status = 0;
    return result;
}

// Return only a bounded duration over the private helper pipe. Never pass a
// provider header, error body or untrusted status string through as a retry hint.
static qint64 retryDelay(const CloudHeaders &headers)
{
    qint64 wait = 0;
    for (const auto &[name, value] : headers) {
        if (name.compare("Retry-After", Qt::CaseInsensitive) != 0)
            continue;
        const auto text = value.trimmed();
        static const QRegularExpression seconds(QStringLiteral(R"(\A[0-9]+\z)"));
        const auto hint = QString::fromLatin1(text);
        qint64 delay;
        if (seconds.match(hint).hasMatch()) {
            bool ok = false;
            delay = hint.toLongLong(&ok);
            // An unrepresentable deadline cannot safely be shortened.
            if (!ok || delay > 253402300799LL)
                return -1;
        } else {
            // HTTP dates use GMT where Qt's RFC parser expects a numeric zone.
            const auto utc = hint.endsWith(" GMT", Qt::CaseInsensitive)
                ? hint.chopped(3) + "+0000" : hint;
            const auto date = QDateTime::fromString(utc, Qt::RFC2822Date);
            if (!date.isValid())
                continue;
            delay = date.toSecsSinceEpoch() - QDateTime::currentSecsSinceEpoch();
        }
        wait = qMax(wait, qMax<qint64>(1, delay));
    }
    return wait;
}

bool flag(const QJsonObject &input, const char *key)
{
    const auto value = input.value(key);
    return value.isBool() && value.toBool();
}

QString baseFor(const QString &engine, const QString &region)
{
    if (engine == "fish")
        return "https://api.fish.audio";
    if (engine == "elevenlabs")
        return "https://api.elevenlabs.io";
    if (engine == "openai")
        return "https://api.openai.com";
    if (engine == "google")
        return "https://texttospeech.googleapis.com";
    require(engine == "azure" || engine == "polly", "Unknown provider.");
    static const QRegularExpression regionPattern(QStringLiteral(R"(\A[a-z][a-z0-9-]{1,32}\z)"));
    require(regionPattern.match(region).hasMatch(), "Set the service region.");
    return engine == "azure" ? "https://" + region + ".tts.speech.microsoft.com"
                             : "https://polly." + region + ".amazonaws.com";
}

CloudHttpRequest catalogRequest(const QString &engine, const QString &base, const QString &model,
                                const QString &token, const QString &awsProfile)
{
    CloudHttpRequest wire{QUrl(base), "GET", {}, {}, 9000};
    if (engine == "fish" && token.isEmpty()) {
        wire.method = "POST";
        wire.url = QUrl(base + "/v1/tts");
        wire.headers = {{"Content-Type", "application/json"}, {"model", model.toUtf8()}};
        wire.body = "{}";
        return wire;
    }
    if (engine == "polly") {
        wire.url = QUrl(base + "/v1/voices");
        if (!awsProfile.isEmpty()) {
            wire.url = QUrl(base + "/v1/voices?Engine=" + model);
            wire.timeoutMs = 20000;
        }
        return wire;
    }
    if (engine == "fish")
        wire.url = QUrl(base + "/model");
    else if (engine == "openai")
        wire.url = QUrl(base + "/v1/models");
    else if (engine == "azure")
        wire.url = QUrl(base + "/cognitiveservices/voices/list");
    else
        wire.url = QUrl(base + "/v1/voices");
    if (!token.isEmpty()) {
        if (engine == "azure")
            wire.headers = {{"Ocp-Apim-Subscription-Key", token.toUtf8()}};
        else if (engine == "elevenlabs")
            wire.headers = {{"xi-api-key", token.toUtf8()}};
        else
            wire.headers = {{"Authorization", "Bearer " + token.toUtf8()}};
    }
    return wire;
}

QJsonObject testCatalog(const QString &engine, const QString &base, const QString &model,
                        const QString &token, const QString &profile, const CloudAdapters &adapters)
{
    const auto wire = catalogRequest(engine, base, model, token, profile);
    const auto response = exchange(wire, adapters, engine == "polly" ? profile : QString{});
    if (engine == "fish" && token.isEmpty())
        return {{"message", "Endpoint reached. Account access not checked."}};
    if (engine == "polly") {
        return {{"message", profile.isEmpty() ? "Public endpoint reached. No account verified."
                                               : "Amazon Polly returned a voice list."}};
    }
    const auto catalog = QJsonDocument::fromJson(response.body);
    if (catalog.isNull()) {
        const auto scalar = QJsonDocument::fromJson("[" + response.body + "]");
        require(scalar.isArray() && scalar.array().size() == 1,
                "Unexpected response. Verify the model and provider settings.");
        throw Problem("The service did not return a catalog.");
    }
    auto server = QStringLiteral("HTTP 200 OK \u00b7 ")
        + (engine == "fish" || engine == "openai" ? "Model catalog" : "Voice list");
    const auto limits = reportedConcurrency(engine, response.headers);
    if (limits.isEmpty()) {
        server += QStringLiteral("\nConcurrency unverified \u00b7 no limit in this catalog response");
    } else {
        server += QStringLiteral("\nConcurrent requests \u00b7 server limit ") + QString::number(limits.value("maximum").toInt());
        if (limits.contains("current"))
            server += QStringLiteral(" \u00b7 ") + QString::number(limits.value("current").toInt()) + " in use at response time";
    }
    return {{"message", "Catalog available. Synthesis access was not tested."},
            {"concurrency", limits}, {"server", server}, {"detail", preview(response.body, token)}};
}

} // namespace

void validateGenerate(const QJsonObject &input)
{
    require(!input.value("voice").toString().trimmed().isEmpty(), "Select a voice.");
    speedRatio(input.value("tempo").toString());
    const auto text = input.value("text").toString();
    auto trimmed = QStringView(text);
    const auto isSpace = [](QChar ch) {
        return ch.isSpace() || (ch.unicode() >= 0x1c && ch.unicode() <= 0x1f);
    };
    while (!trimmed.isEmpty() && isSpace(trimmed.front()))
        trimmed = trimmed.sliced(1);
    while (!trimmed.isEmpty() && isSpace(trimmed.back()))
        trimmed.chop(1);
    require(!trimmed.isEmpty() && trimmed.toString().toUcs4().size() <= 4500 && !text.contains('$')
            && !text.contains(QChar::Null) && !text.contains("{{") && !text.contains("}}"),
            "Resolve all delimiters before generating speech.");
    require(flag(input, "confirmed"), "Online generation needs confirmation.");
}

void validateToken(const QString &token)
{
    require(std::none_of(token.begin(), token.end(), [](QChar ch) {
        return ch.unicode() < 0x20 || ch.unicode() == 0x7f;
    }), "Invalid session credential.");
}

CloudHttpResponse exchange(const CloudHttpRequest &request, const CloudAdapters &adapters,
                           const QString &signedProfile)
{
    require(request.url.isValid() && request.url.scheme() == "https"
            && request.url.userInfo().isEmpty() && !request.url.hasFragment(), "Invalid provider origin.");
    CloudHttpResponse response;
    if (!signedProfile.isEmpty()) {
        require(bool(adapters.signedPolly), "Amazon Polly needs the host account adapter.");
        response = adapters.signedPolly(request, signedProfile);
    } else {
        response = adapters.exchange ? adapters.exchange(request) : sendQt(request);
    }
    require(!response.timedOut, "Connection timed out. Check the service before retrying.");
    require(!response.exceededLimit && response.body.size() <= MaxResponse, "The provider response was too large.");
    require(response.status > 0, "Check the host, service port, SSH login and installation.");
    if (response.status < 200 || response.status >= 300)
        throw HttpFailure{std::move(response)};
    for (const auto &[name, value] : response.headers)
        require(name.compare("X-Audio-Truncated", Qt::CaseInsensitive) != 0
                || value.compare("true", Qt::CaseInsensitive) != 0, "The service returned an incomplete take.");
    return response;
}

LineAudio normalize(const ProviderAudio &audio, const QJsonObject &input,
                    const QString &source, const CloudAdapters &adapters)
{
    require(audio.bytes.size() >= 44 && audio.bytes.size() <= MaxResponse, "No usable provider audio.");
    return adapters.normalize ? adapters.normalize(audio.bytes, audio.marks, input, source)
                              : normalizeLine(audio.bytes, audio.marks, input, source);
}

} // namespace dm::speech::cloud_detail

namespace dm::speech {

QJsonObject cloud(const QJsonObject &input)
{
    CloudAdapters host;
#ifdef DM_HAS_AWS_POLLY
    host.signedPolly=signedPolly;
#endif
    return cloud(input,host);
}

QJsonObject cloud(const QJsonObject &input, const CloudAdapters &adapters)
{
    using namespace cloud_detail;
    const auto action = input.value("action").toString();
    const auto engine = input.value("engine").toString();
    const auto token = input.value("token").toString();
    try {
        require(action == "test" || action == "generate" || action == "load", "Unknown operation.");
        require(!input.contains("transport") || input.value("transport") == "cloud", "Unknown connection method.");
        require(action != "load", "Cloud providers manage their own models.");
        if (action == "generate")
            validateGenerate(input);
        const auto base = baseFor(engine, input.value("region").toString());
        const auto model = input.value("model").toString();
        const auto profile = input.value("aws_profile").toString();
        validateToken(token);
        if (engine == "polly")
            require(model == "standard" || model == "neural", "Choose an engine.");
        if (action == "test")
            return testCatalog(engine, base, model, token, profile, adapters);
        if (engine != "polly") {
            require(!token.isEmpty(), "Approve this request and provide the provider credential.");
            if (engine == "azure" || engine == "google") {
                static const QRegularExpression language(
                    QStringLiteral(R"(\A[A-Za-z]{2,3}(?:-[A-Za-z0-9]{2,8})+\z)"));
                require(language.match(input.value("language").toString()).hasMatch(),
                        "Enter a language code such as en-US.");
            }
            const auto text = input.value("text").toString();
            require(!text.contains('<') && !text.contains('>'), "Use plain text for this provider.");
            require(engine == "fish" || (!text.contains('[') && !text.contains(']')),
                    "Resolve speech directions for this engine.");
            require(engine == "azure" || engine == "google" || !model.isEmpty(), "Select a model.");
        }
        const auto wire = buildSynthesis(input, base);
        const auto response = exchange(wire, adapters, engine == "polly"
                                       ? (profile.isEmpty() ? QStringLiteral("default") : profile) : QString{});
        ProviderAudio audio;
        try {
            audio = parseAudio(engine, response.body);
        } catch (const Problem &) {
            return {{"error", "Unexpected response. Verify the model and provider settings."}};
        }
        auto metadata = input;
        metadata.remove("token");
        const auto normalized = normalize(audio, metadata, "cloud", adapters);
        QJsonObject out{{"audio", QString::fromLatin1(normalized.pacedWav.toBase64())}, {"receipt", normalized.receipt}};
        if (flag(input, "keep_native"))
            out["native"] = QString::fromLatin1(audio.bytes.toBase64());
        const auto limits = reportedConcurrency(engine, response.headers);
        if (!limits.isEmpty())
            out["concurrency"] = limits;
        return out;
    } catch (const HttpFailure &failure) {
        const auto &response = failure.response;
        const int code = response.status;
        if (action == "generate" && flag(input, "name_fetch")
            && (code == 401 || code == 402 || code == 403 || code == 429)) {
            const auto delay = code == 429 ? retryDelay(response.headers) : 0;
            if (delay < 0)
                return {{"error", "The provider wait time could not be verified. Check the service."}};
            return {{"error", "The provider declined the name request."},
                    {"rejected_status", code}, {"retry_seconds", delay}};
        }
        return {{"server", QString("HTTP %1 %2").arg(code).arg(preview(response.reason.toUtf8(), token).left(256)).trimmed()},
                {"detail", action == "test" ? preview(response.body.left(524288), token) : QString{}},
                {"error", code == 401 || code == 403
                    ? "Check the API credential and account permissions, then test again." : "The service rejected the request."}};
    } catch (const Problem &problem) {
        return {{"error", QString::fromUtf8(problem.what())}};
    } catch (const std::exception &problem) {
        // The canonical tempo helper throws fixed validation strings. Never
        // pass through arbitrary transport, signer or decoder diagnostics.
        const auto message = QString::fromUtf8(problem.what());
        if (message == "Enter a speed ratio such as 16/15." || message == "Choose a valid audio speed."
            || message == "Choose an audio speed from 0.5 to 2."
            || message == "Connection timed out. Check the service before retrying."
            || message == "Unsupported take length.")
            return {{"error", message}};
    } catch (...) {
        // Adapter exceptions are opaque to the dialog.
    }
    return {{"error", "Unexpected response. Verify the model and provider settings."}};
}

} // namespace dm::speech
