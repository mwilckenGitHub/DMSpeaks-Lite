#include "cloud_protocol.h"

#include <QCryptographicHash>
#include <QJsonDocument>
#include <QMap>
#include <QRegularExpression>
#include <QStringDecoder>

#include <cmath>
#include <limits>

namespace dm::speech::cloud_detail {
namespace {

QByteArray json(const QJsonObject &object)
{
    return QJsonDocument(object).toJson(QJsonDocument::Compact);
}

QString xmlText(QString text)
{
    return text.replace('&', "&amp;").replace('<', "&lt;").replace('>', "&gt;");
}

QString xmlAttribute(QString text)
{
    // Python quoteattr escapes the attribute's whitespace before choosing quotes.
    text = xmlText(text).replace('\n', "&#10;").replace('\r', "&#13;").replace('\t', "&#9;");
    if (!text.contains('"'))
        return '"' + text + '"';
    if (!text.contains('\''))
        return '\'' + text + '\'';
    return '"' + text.replace('"', "&quot;") + '"';
}

void byte(QByteArray &out, quint32 value)
{
    out.append(static_cast<char>(value & 0xff));
}

void packSize(QByteArray &out, quint32 n, quint32 small, quint32 medium, quint32 large)
{
    if (n <= 0xff) {
        byte(out, small);
    } else if (n <= 0xffff) {
        byte(out, medium);
        byte(out, n >> 8);
    } else {
        byte(out, large);
        byte(out, n >> 24);
        byte(out, n >> 16);
        byte(out, n >> 8);
    }
    byte(out, n);
}

void packString(QByteArray &out, const QByteArray &text)
{
    const auto n = static_cast<quint32>(text.size());
    if (n <= 31)
        byte(out, 0xa0 | n);
    else
        packSize(out, n, 0xd9, 0xda, 0xdb);
    out += text;
}

QByteArray packFish(const QString &text, const QList<FishSample> &samples)
{
    require(samples.size() <= 15, "Too many Fish voice references.");
    QByteArray out;
    byte(out, 0x86); // six fixed fields
    packString(out, "text");
    packString(out, text.toUtf8());
    packString(out, "format");
    packString(out, "wav");
    packString(out, "sample_rate");
    out.append("\xcd\xac\x44", 3); // uint16 44100
    packString(out, "normalize");
    byte(out, 0xc3);
    packString(out, "references");
    byte(out, 0x90 | static_cast<quint32>(samples.size()));
    for (const auto &sample : samples) {
        byte(out, 0x82);
        packString(out, "audio");
        packSize(out, static_cast<quint32>(sample.wav.size()), 0xc4, 0xc5, 0xc6);
        out += sample.wav;
        packString(out, "text");
        packString(out, sample.transcript.toUtf8());
    }
    packString(out, "latency");
    packString(out, "normal");
    return out;
}

QByteArray unpackAudio(const QJsonValue &value)
{
    require(value.isString() && !value.toString().isEmpty(), "Missing provider audio.");
    const QByteArray encoded = value.toString().toUtf8();
    require(encoded.size() % 4 == 0, "Invalid provider base64.");
    auto decoded = QByteArray::fromBase64Encoding(encoded, QByteArray::AbortOnBase64DecodingErrors);
    require(bool(decoded) && !decoded.decoded.isEmpty(), "Invalid provider base64.");
    return std::move(decoded.decoded);
}

double timeValue(const QJsonValue &value)
{
    const double n = value.toDouble(-1);
    require(value.isDouble() && std::isfinite(n) && n >= 0, "Invalid provider timing.");
    return n;
}

qint64 milliseconds(double seconds)
{
    const double scaled = seconds * 1000;
    require(std::isfinite(scaled) && scaled < static_cast<double>(std::numeric_limits<qint64>::max()),
            "Invalid provider timing.");
    const double lower = std::floor(scaled);
    const qint64 n = static_cast<qint64>(lower);
    const double fraction = scaled - lower;
    return n + (fraction > 0.5 || (fraction == 0.5 && (n & 1)) ? 1 : 0);
}

void appendMark(QJsonArray &marks, const QString &word, double start, double end)
{
    marks.append(QJsonObject{{"word", word}, {"start_ms", milliseconds(start)}, {"end_ms", milliseconds(end)}});
}

bool emptyAlignment(const QJsonValue &value)
{
    return value.isUndefined() || value.isNull() || (value.isObject() && value.toObject().isEmpty())
        || (value.isArray() && value.toArray().isEmpty()) || (value.isString() && value.toString().isEmpty())
        || (value.isBool() && !value.toBool()) || (value.isDouble() && value.toDouble() == 0);
}

QJsonArray elevenMarks(const QJsonObject &payload)
{
    auto value = payload.value("alignment");
    if (emptyAlignment(value))
        value = payload.value("normalized_alignment");
    if (emptyAlignment(value))
        return {};
    require(value.isObject(), "Invalid provider alignment.");
    const auto alignment = value.toObject();
    const auto arr = [&](const char *key) {
        const QJsonValue v = alignment.value(key);
        require(v.isArray() || v.isUndefined(), "Invalid provider alignment fields.");
        return v.toArray();
    };
    const auto characters = arr("characters");
    const auto starts = arr("character_start_times_seconds");
    const auto ends = arr("character_end_times_seconds");
    require(characters.size() == starts.size() && characters.size() == ends.size(),
            "Invalid provider alignment lengths.");
    QList<qsizetype> positions;
    QList<double> beginTimes, endTimes;
    QString combined;
    for (qsizetype i = 0; i < characters.size(); ++i) {
        const auto ch = characters.at(i);
        require(ch.isString(), "Invalid provider alignment text.");
        const double start = timeValue(starts.at(i)), end = timeValue(ends.at(i));
        require(end >= start && (i == 0 || (start >= beginTimes.last() && end >= endTimes.last())),
                "Non-monotonic provider alignment.");
        const auto part = ch.toString();
        combined += part;
        for (qsizetype j = 0; j < part.size(); ++j)
            positions.append(i);
        beginTimes.append(start);
        endTimes.append(end);
    }
    static const QRegularExpression wordPattern(
        QStringLiteral(R"([\p{L}\p{N}]+(?:['\x{2019}][\p{L}\p{N}]+)*)"));
    QJsonArray marks;
    auto words = wordPattern.globalMatch(combined);
    while (words.hasNext()) {
        const auto word = words.next();
        appendMark(marks, word.captured(), beginTimes.at(positions.at(word.capturedStart())),
                   endTimes.at(positions.at(word.capturedEnd() - 1)));
    }
    return marks;
}

struct Timing {
    QString text;
    double start;
    double end;
};

ProviderAudio fishStream(const QByteArray &body)
{
    QStringDecoder decode(QStringDecoder::Utf8);
    const QString text = QString(decode(body)).replace("\r\n", "\n");
    require(!decode.hasError(), "Invalid Fish stream encoding.");
    ProviderAudio result;
    QMap<qint64, QList<Timing>> snapshots;
    qint64 lastSequence = -1;
    double lastOffset = -1;
    for (const auto &frame : text.split("\n\n")) {
        QString type = "message";
        QStringList data;
        for (const auto &line : frame.split('\n')) {
            if (line.startsWith("event:"))
                type = line.sliced(6).trimmed();
            else if (line.startsWith("data:"))
                data.append(line.sliced(5).trimmed());
        }
        if (type == "finish" || data.isEmpty())
            continue;
        const auto payload = data.join('\n');
        if (payload == "[DONE]")
            continue;
        const auto obj = parseObject(payload.toUtf8());
        require(type != "error" && !obj.contains("error"), "Fish stream returned an error.");
        const auto seq = obj.value("chunk_seq");
        const auto offset = obj.value("chunk_audio_offset_sec");
        const bool hasSeq = !seq.isUndefined() && !seq.isNull();
        const bool hasOffset = !offset.isUndefined() && !offset.isNull();
        const qint64 sequence = seq.toInteger(-1);
        if (hasSeq) {
            require(sequence >= 0 && sequence >= lastSequence, "Invalid Fish stream sequence.");
            lastSequence = sequence;
        }
        double origin = 0;
        if (hasOffset) {
            origin = timeValue(offset);
            require(origin >= lastOffset, "Invalid Fish stream offset.");
            lastOffset = origin;
        }
        const auto audio = obj.value("audio_base64");
        if (!audio.isUndefined() && !audio.isNull() && audio != QString()) {
            result.bytes += unpackAudio(audio);
            require(result.bytes.size() <= MaxResponse, "The provider response was too large.");
        }
        const auto alignment = obj.value("alignment");
        if (alignment.isUndefined() || alignment.isNull())
            continue;
        require(alignment.isObject() && hasSeq && hasOffset, "Invalid Fish stream alignment origin.");
        const auto segments = alignment.toObject().value("segments");
        require(segments.isArray() || segments.isUndefined(), "Invalid Fish stream segments.");
        QList<Timing> marks;
        for (const auto &value : segments.toArray()) {
            const auto segment = value.toObject();
            const auto word = segment.value("text");
            const double start = timeValue(segment.value("start")), end = timeValue(segment.value("end"));
            require(value.isObject() && word.isString() && end >= start
                    && std::isfinite(origin + start) && std::isfinite(origin + end),
                    "Invalid Fish stream timing.");
            marks.append({word.toString(), origin + start, origin + end});
        }
        snapshots.insert(sequence, marks);
    }
    require(!result.bytes.isEmpty(), "Provider returned empty audio.");
    double lastStart = -1, lastEnd = -1;
    for (const auto &snapshot : snapshots) {
        for (const auto &mark : snapshot) {
            require(mark.start >= lastStart && mark.end >= lastEnd, "Non-monotonic Fish stream words.");
            appendMark(result.marks, mark.text, mark.start, mark.end);
            lastStart = mark.start;
            lastEnd = mark.end;
        }
    }
    return result;
}

QJsonValue scrub(QJsonValue value, int depth)
{
    if (depth >= 64)
        return QStringLiteral("[hidden]");
    static const QRegularExpression privateKey(
        QStringLiteral("secret|token|authorization|key|password|(?:^|_)path$|^root$|access_id|cookie|email|audio_base64|^base64"),
        QRegularExpression::CaseInsensitiveOption);
    if (value.isObject()) {
        QJsonObject result;
        const auto source = value.toObject();
        for (auto i = source.begin(); i != source.end(); ++i)
            result.insert(i.key(), privateKey.match(i.key()).hasMatch() ? QJsonValue("[hidden]") : scrub(i.value(), depth + 1));
        return result;
    }
    if (value.isArray()) {
        QJsonArray result;
        for (const auto &entry : value.toArray())
            result.append(scrub(entry, depth + 1));
        return result;
    }
    return value;
}

} // namespace

void require(bool condition, const char *message)
{
    if (!condition)
        throw Problem(message);
}

QString digest(const QByteArray &data)
{
    return QString::fromLatin1(QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex());
}

QJsonObject parseObject(const QByteArray &data)
{
    QStringDecoder decoder(QStringDecoder::Utf8);
    const QString checked = decoder(data);
    Q_UNUSED(checked);
    const auto doc = QJsonDocument::fromJson(data);
    require(!decoder.hasError() && doc.isObject(), "Invalid recording response.");
    return doc.object();
}

CloudHttpRequest buildSynthesis(const QJsonObject &input, const QString &base,
                                const QList<FishSample> &fishSamples, bool timestamps)
{
    const auto engine = input.value("engine").toString();
    const auto token = input.value("token").toString().toUtf8();
    const auto model = input.value("model").toString();
    const auto voice = input.value("voice").toString();
    const auto lang = input.value("language").toString("en-US");
    const auto raw = input.value("text").toString();
    const auto text = engine == "fish" || engine == "polly" ? raw : raw.trimmed();
    CloudHttpRequest out{QUrl(base), "POST", {}, {}, 150000};
    const auto setPath = [&](const QByteArray &path) {
        out.url = QUrl::fromEncoded(base.toUtf8() + path, QUrl::StrictMode);
    };
    QByteArray type = "application/json", accept = "application/json";
    if (engine == "fish") {
        require(model == "s1" || model == "s2-pro" || model == "s2.1-pro"
                || model == "s2.1-pro-free" || model == "drama-3",
                "Choose an exact supported Fish model ID; an unknown model could select a paid default.");
        require(!voice.isEmpty() || !fishSamples.isEmpty(), "Voice is required for Fish TTS");
        setPath(timestamps ? "/v1/tts/stream/with-timestamp" : "/v1/tts");
        accept = timestamps ? "text/event-stream" : "audio/wav";
        out.headers = {{"Authorization", "Bearer " + token}, {"model", model.toUtf8()}};
        if (fishSamples.isEmpty()) {
            out.body = json({{"text", text}, {"reference_id", voice}, {"format", "wav"},
                             {"sample_rate", 44100}, {"normalize", true}});
        } else {
            type = "application/msgpack";
            out.body = packFish(text, fishSamples);
        }
    } else if (engine == "elevenlabs") {
        setPath("/v1/text-to-speech/" + QUrl::toPercentEncoding(voice) + "/with-timestamps");
        QJsonObject settings{{"stability", 0.5}, {"similarity_boost", 0.75}, {"style", 0}};
        if (model != "eleven_v3")
            settings["use_speaker_boost"] = true;
        out.body = json({{"text", text}, {"model_id", model}, {"voice_settings", settings}});
        out.headers = {{"xi-api-key", token}};
    } else if (engine == "openai") {
        setPath("/v1/audio/speech");
        out.body = json({{"model", model}, {"input", text}, {"voice", voice}, {"response_format", "wav"}});
        out.headers = {{"Authorization", "Bearer " + token}};
        accept = "audio/wav";
    } else if (engine == "azure") {
        setPath("/cognitiveservices/v1");
        out.body = ("<speak version='1.0' xmlns='http://www.w3.org/2001/10/synthesis' xml:lang="
                    + xmlAttribute(lang) + "><voice name=" + xmlAttribute(voice) + ">" + xmlText(text)
                    + "</voice></speak>").toUtf8();
        out.headers = {{"Ocp-Apim-Subscription-Key", token},
                       {"X-Microsoft-OutputFormat", "riff-24khz-16bit-mono-pcm"}};
        type = "application/ssml+xml";
        accept = "audio/wav";
    } else if (engine == "google") {
        setPath("/v1/text:synthesize?key=" + QUrl::toPercentEncoding(QString::fromUtf8(token)));
        QJsonObject config{{"audioEncoding", "LINEAR16"}, {"sampleRateHertz", 24000}};
        if (!voice.contains("-Chirp3-HD-"))
            config["speakingRate"] = 1;
        out.body = json({{"input", QJsonObject{{"text", text}}},
                         {"voice", QJsonObject{{"name", voice}, {"languageCode", lang}}}, {"audioConfig", config}});
        out.headers = {{"Authorization", "Bearer " + token}};
    } else if (engine == "polly") {
        setPath("/v1/speech");
        out.body = json({{"Engine", model}, {"Text", text}, {"VoiceId", voice}, {"OutputFormat", "mp3"}});
        accept = "audio/mpeg";
        out.timeoutMs = 20000;
    } else {
        throw Problem("Unknown provider.");
    }
    out.headers.append(CloudHeaders::value_type{"Content-Type", type});
    out.headers.append(CloudHeaders::value_type{"Accept", accept});
    return out;
}

ProviderAudio parseAudio(const QString &engine, const QByteArray &body, bool timestamps)
{
    if (engine == "fish" && timestamps)
        return fishStream(body);
    if (engine == "google" || engine == "elevenlabs") {
        const auto payload = parseObject(body);
        return {unpackAudio(payload.value(engine == "google" ? "audioContent" : "audio_base64")),
                engine == "elevenlabs" ? elevenMarks(payload) : QJsonArray{}};
    }
    require(!body.isEmpty(), "Provider returned empty audio.");
    return {body, {}};
}

QString preview(const QByteArray &data, const QString &token)
{
    const auto parsed = QJsonDocument::fromJson(data);
    QString raw;
    if (parsed.isObject() || parsed.isArray()) {
        const QJsonValue clean = scrub(parsed.isObject() ? QJsonValue(parsed.object()) : QJsonValue(parsed.array()), 0);
        const auto doc = clean.isObject() ? QJsonDocument(clean.toObject()) : QJsonDocument(clean.toArray());
        const QByteArray compact = doc.toJson(QJsonDocument::Compact);
        raw = QString::fromUtf8(compact.size() > 200 ? doc.toJson(QJsonDocument::Indented) : compact);
    } else {
        raw = QString::fromUtf8(data.left(16385));
    }
    if (!token.isEmpty()) {
        raw.replace(token, "[hidden]");
        raw.replace(QString::fromLatin1(QUrl::toPercentEncoding(token)), "[hidden]");
    }
    static const QRegularExpression secret(
        QStringLiteral(R"((bearer +|(?:api[-_]?key|password|token|authorization|secret)\s*[=:]\s*)(?!bearer\b)[a-zA-Z0-9._~+/=-]{5,})"),
        QRegularExpression::CaseInsensitiveOption);
    raw.replace(secret, QStringLiteral("\\1[hidden]"));
    return raw.size() > 16384 ? raw.left(16384) + "\n[Response truncated]" : raw;
}

} // namespace dm::speech::cloud_detail
