#define DM_POLLY_VALIDATION_INTERNAL
#include "polly_adapter.h"
#include "cloud_protocol.h"

#include <QJsonDocument>
#include <QRegularExpression>

#if defined(DM_HAS_AWS_POLLY) && DM_HAS_AWS_POLLY
#include <aws/core/Aws.h>
#include <aws/core/auth/AWSCredentials.h>
#include <aws/core/auth/AWSCredentialsProvider.h>
#include <aws/core/client/ClientConfiguration.h>
#include <aws/core/client/CoreErrors.h>
#include <aws/core/client/DefaultRetryStrategy.h>
#include <aws/polly/PollyClient.h>
#include <aws/polly/model/DescribeVoicesRequest.h>
#include <aws/polly/model/SynthesizeSpeechRequest.h>
#include <aws/polly/model/Engine.h>
#include <aws/polly/model/OutputFormat.h>
#include <aws/polly/model/VoiceId.h>
#include <atomic>
#include <iostream>
#include <memory>
#include <streambuf>
#endif

namespace dm::speech::polly_detail {

std::optional<Parameters> validate(const CloudHttpRequest &wire,const QString &profile)
{
    static const QRegularExpression name(R"(\A[A-Za-z0-9_][A-Za-z0-9_.@+=,-]{0,127}\z)");
    static const QRegularExpression host(R"(\Apolly\.([a-z][a-z0-9-]{1,32})\.amazonaws\.com\z)");
    static const QRegularExpression voiceId(R"(\A[A-Za-z][A-Za-z0-9_-]{0,63}\z)");
    if (!name.match(profile).hasMatch() || wire.timeoutMs!=20000 || !wire.url.isValid())
        return std::nullopt;
    const auto hostname=wire.url.host();
    const auto match=host.match(hostname);
    if (!match.hasMatch()) return std::nullopt;
    Parameters p;
    p.profile=profile.toLatin1();
    p.region=match.captured(1).toLatin1();
    if (p.region.endsWith('-')) return std::nullopt;
    // Compare the complete encoded URL. No userinfo, explicit ports, alternate
    // suffixes, extra query values, fragments or alternate paths are accepted.
    const QByteArray base="https://polly."+p.region+".amazonaws.com";
    const auto url=wire.url.toEncoded(QUrl::FullyEncoded);
    if (wire.method=="GET") {
        if (!wire.headers.isEmpty() || !wire.body.isEmpty()) return std::nullopt;
        p.catalog=true;
        if (url==base+"/v1/voices?Engine=standard") p.engine="standard";
        else if (url==base+"/v1/voices?Engine=neural") p.engine="neural";
        else return std::nullopt;
        return p;
    }
    if (wire.method!="POST" || url!=base+"/v1/speech" || wire.body.size()>1024*1024)
        return std::nullopt;
    const CloudHeaders expected{{"Content-Type","application/json"},{"Accept","audio/mpeg"}};
    if (wire.headers!=expected) return std::nullopt;
    const auto doc=QJsonDocument::fromJson(wire.body);
    // cloud_protocol.cpp emits compact Qt JSON. Round-tripping also rejects
    // duplicate names that QJsonObject would otherwise silently collapse.
    if (!doc.isObject() || doc.toJson(QJsonDocument::Compact)!=wire.body) return std::nullopt;
    const auto fields=doc.object();
    const auto engine=fields.value("Engine").toString();
    const auto voice=fields.value("VoiceId").toString();
    const auto text=fields.value("Text").toString();
    if (fields.size()!=4 || fields.value("OutputFormat")!="mp3" ||
        (engine!="neural" && engine!="standard") || !voiceId.match(voice).hasMatch() ||
        !text.isValidUtf16() || text.trimmed().isEmpty() || text.trimmed().toUcs4().size()>4500 ||
        text.contains(QChar::Null) || text.contains('$') || text.contains("{{") || text.contains("}}"))
        return std::nullopt;
    p.engine=engine.toLatin1();
    p.voice=voice.toLatin1();
    p.text=text.toUtf8();
    return p;
}

#if defined(DM_HAS_AWS_POLLY) && DM_HAS_AWS_POLLY
namespace {
constexpr auto tag="DMSpeaksPolly";
Aws::String awsString(const QByteArray &bytes)
{
    return Aws::String(bytes.constData(),size_t(bytes.size()));
}

// Limit bytes while the SDK receives the response, before catalog parsing.
// Both success and error bodies use the request's response stream factory.
class Body final : public std::streambuf {
public:
    QByteArray bytes;
    std::atomic_bool exceeded{false};

protected:
    std::streamsize xsputn(const char *data,std::streamsize n) override
    {
        if (n<=0) return 0;
        if (exceeded || n>cloud_detail::MaxResponse-bytes.size()) {
            exceeded=true;
            return 0;
        }
        const auto cursor=gptr() ? gptr()-eback() : 0;
        bytes.append(data,qsizetype(n));
        auto *start=bytes.data();
        setg(start,start+cursor,start+bytes.size());
        return n;
    }

    int_type overflow(int_type c) override
    {
        if (traits_type::eq_int_type(c,traits_type::eof())) return traits_type::not_eof(c);
        const char ch=traits_type::to_char_type(c);
        return xsputn(&ch,1)==1 ? c : traits_type::eof();
    }

    pos_type seekoff(off_type offset,std::ios_base::seekdir way,
                     std::ios_base::openmode mode) override
    {
        if (!(mode & std::ios_base::in)) return pos_type(-1);
        const off_type from=way==std::ios_base::end ? bytes.size()
            : way==std::ios_base::cur && gptr() ? gptr()-eback() : 0;
        if (offset < -from || offset>bytes.size()-from) return pos_type(-1);
        auto *start=bytes.data();
        setg(start,start+from+offset,start+bytes.size());
        return pos_type(from+offset);
    }

    pos_type seekpos(pos_type pos,std::ios_base::openmode mode) override
    {
        return seekoff(off_type(pos),std::ios_base::beg,mode);
    }
};

template<class Request,class Invoke>
CloudHttpResponse invokeOnce(Request &request,bool catalog,Invoke invoke)
{
    auto body=std::make_shared<Body>();
    request.SetResponseStreamFactory([body]() -> Aws::IOStream * {
        return Aws::New<Aws::IOStream>(tag,body.get());
    });
    request.SetContinueRequestHandler([body](const Aws::Http::HttpRequest *) {
        return !body->exceeded.load();
    });
    const auto outcome=invoke(request);
    CloudHttpResponse response;
    if (body->exceeded) {
        response.exceededLimit=true;
        return response;
    }
    if (!outcome.IsSuccess()) {
        const auto &error=outcome.GetError();
        const int code=static_cast<int>(error.GetResponseCode());
        if (code>=300 && code<=599) response.status=code;
        response.timedOut=code==408 || code==504 ||
            static_cast<int>(error.GetErrorType())==static_cast<int>(Aws::Client::CoreErrors::REQUEST_TIMEOUT);
        response.reason="Amazon Polly request failed.";
        return response; // Never pass through SDK diagnostics, headers or error bodies.
    }
    response.status=200;
    response.reason="OK";
    if (!catalog) response.body=body->bytes;
    return response;
}

CloudHttpResponse perform(const Parameters &p)
{
    using namespace Aws::Polly::Model;
    // SDK client configuration may otherwise probe instance metadata during
    // region resolution, before the explicit region override is assigned.
    if (qgetenv("AWS_EC2_METADATA_DISABLED").toLower()!="true") {
        CloudHttpResponse error;
        error.reason="Disable AWS instance metadata before initializing the speech host.";
        return error;
    }
    // This provider reads only the selected shared-file profile. Do not
    // substitute the default chain, environment keys or instance credentials.
    Aws::Auth::ProfileConfigFileAWSCredentialsProvider provider(p.profile.constData());
    const auto credentials=provider.GetAWSCredentials();
    if (credentials.GetAWSAccessKeyId().empty() || credentials.GetAWSSecretKey().empty()) {
        CloudHttpResponse error;
        error.reason="Selected Amazon Polly profile unavailable.";
        return error;
    }
    Aws::Client::ClientConfiguration config;
    config.region=awsString(p.region);
    config.scheme=Aws::Http::Scheme::HTTPS;
    config.endpointOverride=awsString("https://polly."+p.region+".amazonaws.com");
    config.verifySSL=true;
    config.followRedirects=Aws::Client::FollowRedirectsPolicy::NEVER;
    config.connectTimeoutMs=5000;
    config.requestTimeoutMs=20000;
    config.httpRequestTimeoutMs=20000;
    config.enableClockSkewAdjustment=false;
    config.retryStrategy=Aws::MakeShared<Aws::Client::DefaultRetryStrategy>(tag,0L,0L);
    Aws::Polly::PollyClient client(credentials,config);
    const auto engine=p.engine=="standard" ? Engine::standard : Engine::neural;
    if (p.catalog) {
        DescribeVoicesRequest request;
        request.SetEngine(engine);
        return invokeOnce(request,true,[&](const auto &r){return client.DescribeVoices(r);});
    }
    const auto voice=awsString(p.voice);
    const auto id=VoiceIdMapper::GetVoiceIdForName(voice);
    if (id==VoiceId::NOT_SET || VoiceIdMapper::GetNameForVoiceId(id)!=voice) {
        CloudHttpResponse error;
        error.reason="Unsupported Amazon Polly voice.";
        return error;
    }
    SynthesizeSpeechRequest request;
    request.SetEngine(engine);
    request.SetText(awsString(p.text));
    request.SetVoiceId(id);
    request.SetOutputFormat(OutputFormat::mp3);
    return invokeOnce(request,false,[&](const auto &r){return client.SynthesizeSpeech(r);});
}
} // namespace
#endif
} // namespace dm::speech::polly_detail

namespace dm::speech {
CloudHttpResponse signedPolly(const CloudHttpRequest &request,const QString &profile)
{
    CloudHttpResponse error;
    const auto parameters=polly_detail::validate(request,profile);
    if (!parameters) {
        error.reason="Invalid Amazon Polly request or profile.";
        return error;
    }
#if defined(DM_HAS_AWS_POLLY) && DM_HAS_AWS_POLLY
    try { return polly_detail::perform(*parameters); }
    catch (...) { error.reason="Amazon Polly request failed."; }
#else
    error.reason="Amazon Polly support is unavailable in this build.";
#endif
    return error;
}
} // namespace dm::speech
