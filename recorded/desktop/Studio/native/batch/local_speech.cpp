#define DM_LOCAL_SPEECH_INTERNAL
#include "local_speech.h"
#include "name_quality.h"
#include "../../suite/studio_reference_path.h"
#include "connection_limits.h"
#include "studio_verify.h"

#include <QCryptographicHash>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonDocument>
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QProcess>
#include <QProcessEnvironment>
#include <QRegularExpression>
#include <QTimer>
#include <QUrl>
#ifdef Q_OS_LINUX
#include "host_control.h"
#include <cerrno>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace dm::speech::local_detail {
namespace {
constexpr qint64 limit = 36 * 1024 * 1024;
constexpr auto timeoutMessage = "Connection timed out. Check the service before retrying.";
constexpr auto connectionError = "Check the host, service port, SSH login and installation.";
constexpr auto unexpected = "Unexpected response. Verify the model and provider settings.";

void check(bool ok, const char *message)
{
    if (!ok) throw std::runtime_error(message);
}

QString digest(const QByteArray &data)
{
    return QString::fromLatin1(QCryptographicHash::hash(data,QCryptographicHash::Sha256).toHex());
}

QJsonObject object(const QByteArray &data)
{
    const auto doc = QJsonDocument::fromJson(data);
    check(doc.isObject(), unexpected);
    return doc.object();
}

QByteArray readFile(const QString &path, qint64 maximum)
{
    QFile file(path);
    check(QFileInfo(path).isFile() && file.open(QIODevice::ReadOnly), connectionError);
    const auto bytes = file.read(maximum + 1);
    check(file.error() == QFileDevice::NoError && bytes.size() <= maximum, "Missing or oversized reference.");
    return bytes;
}

Reply sendRequest(const QString &url, const QByteArray &body, int seconds)
{
    QNetworkAccessManager manager;
    manager.setProxy(QNetworkProxy(QNetworkProxy::NoProxy));
    QNetworkRequest request{QUrl(url)};
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    request.setAttribute(QNetworkRequest::AuthenticationReuseAttribute, QNetworkRequest::Manual);
    request.setRawHeader("Accept-Encoding","identity");
    if (!body.isEmpty()) {
        request.setRawHeader("Content-Type","application/json");
        request.setRawHeader("Accept","audio/wav");
    }
    QEventLoop loop;
    QTimer deadline;
    deadline.setSingleShot(true);
    auto *reply = body.isEmpty() ? manager.get(request) : manager.post(request,body);
    reply->setReadBufferSize(65536);
    Reply out;
    bool expired = false, oversized = false;
    auto consume = [&] {
        if (expired || oversized || !reply->bytesAvailable()) return;
        out.body += reply->read(limit + 1 - out.body.size());
        if (out.body.size() > limit) {
            oversized = true;
            reply->abort();
        }
    };
    QObject::connect(reply,&QIODevice::readyRead,&loop,consume);
    QObject::connect(reply,&QNetworkReply::finished,&loop,&QEventLoop::quit);
    QObject::connect(&deadline,&QTimer::timeout,&loop,[&] {
        expired = true;
        reply->abort();
        loop.quit();
    });
    deadline.start(seconds * 1000);
    if (!reply->isFinished()) loop.exec(QEventLoop::ExcludeUserInputEvents);
    check(reply->isFinished(),connectionError);
    deadline.stop();
    consume();
    check(!expired && reply->error()!=QNetworkReply::TimeoutError, timeoutMessage);
    check(!oversized, "The provider response was too large.");
    if (reply->error()==QNetworkReply::ConnectionRefusedError && url.endsWith("/v1/models"))
        throw CatalogRefused{};
    out.status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    check(out.status && (out.status >= 300 || reply->error()==QNetworkReply::NoError),connectionError);
    out.editMode = reply->rawHeader("X-DMSpeaks-Infill");
    out.truncated = reply->rawHeader("X-Audio-Truncated").trimmed().toLower()=="true";
    if (reply->hasRawHeader("X-Word-Timestamps"))
        out.marks = reply->rawHeader("X-Word-Timestamps");
    return out;
}

#ifdef Q_OS_LINUX
QString serviceBinding(const QString &root, const QString &url)
{
    const auto record = object(readFile(root+"/runtime.json",limit));
    const auto fish = record.value("fish").toObject();
    const auto pid = fish.value("main_pid").toInteger();
    const auto invocation = fish.value("invocation_id").toString();
    const QString unit = "dmspeaks-fish-shared.service";
    QProcess show;
    auto env = QProcessEnvironment::systemEnvironment();
    env.insert("XDG_RUNTIME_DIR","/run/user/"+QString::number(getuid()));
    show.setProcessEnvironment(env);
    show.start("systemctl",{"--user","show",unit,"-p","MainPID","-p","ActiveState","-p","InvocationID"});
    check(show.waitForStarted(5000),connectionError);
    if (!show.waitForFinished(5000)) {
        show.kill();
        show.waitForFinished(1000);
        throw std::runtime_error(timeoutMessage);
    }
    check(show.exitStatus()==QProcess::NormalExit && show.exitCode()==0,connectionError);
    QHash<QByteArray,QByteArray> state;
    for (const auto &line : show.readAllStandardOutput().split('\n')) {
        const auto eq = line.indexOf('=');
        if (eq>0) state.insert(line.left(eq),line.mid(eq+1));
    }
    check(!record.value("owner_thread").toString().trimmed().isEmpty()
          && fish.value("unit").toString()==unit && fish.value("loaded").toBool()
          && fish.value("endpoint").toString()==url && state.value("ActiveState")=="active"
          && pid>0 && state.value("MainPID").toLongLong()==pid && !invocation.isEmpty()
          && invocation.toUtf8()==state.value("InvocationID"),
          "Shared speech service has changed. Check the runtime owner.");
    const auto recent = record.value("studio_fish_transition_1220").toObject();
    if (recent.value("invocation").toString()==invocation) {
        const auto stat = readFile("/proc/"+QString::number(pid)+"/stat",65536);
        // Field 3 follows the parenthesized command, which may itself contain spaces.
        const auto close = stat.lastIndexOf(')');
        bool ok = false;
        const auto start = stat.mid(close+1).simplified().split(' ').value(19).toLongLong(&ok);
        check(close>0 && ok && start==recent.value("process_start").toInteger(-1),
              "The speech service restarted.");
    }
    qint64 available = 0;
    for (const auto &line : readFile("/proc/meminfo",65536).split('\n'))
        if (line.startsWith("MemAvailable:"))
            available = line.simplified().split(' ').value(1).toLongLong();
    check(available>8*1024*1024,"Insufficient shared memory for a new take.");
    const auto job = record.value("active_audio_job");
    const auto status = job.toObject().value("status");
    check((job.isUndefined() || job.isObject()) && (status.isUndefined() || status.toString()=="terminal"),
          "Another audio job is active.");
    return invocation;
}
#endif

QString localLease(const QString &url, const std::function<void()> &record)
{
#ifdef Q_OS_LINUX
    const auto root = QDir::homePath()+"/.cache/local-ai-coordination";
    struct stat info{};
    if (::lstat(QFile::encodeName(root).constData(),&info)==0) {
        QFile lock(root+"/inference.lock");
        check(lock.open(QIODevice::ReadWrite | QIODevice::ExistingOnly),connectionError);
        check(::flock(lock.handle(),LOCK_EX|LOCK_NB)==0,
              "Speech service is busy. Try again when the current job finishes.");
        const auto id = serviceBinding(root,url);
        record();
        check(serviceBinding(root,url)==id,"The speech service changed while recording.");
        return id; // QFile closes the descriptor and releases flock on every exit.
    }
    check(errno==ENOENT,connectionError);
#else
    Q_UNUSED(url);
#endif
    record();
    return "self-hosted";
}

struct Sample {
    QByteArray bytes;
    QString transcript, hash, textHash;
};

Sample pinnedSample(const QJsonObject &p, const Dependencies &io)
{
    const auto voice = p.value("voice").toString();
    const auto pin = p.value("pin").toString();
    static const QRegularExpression safe(QRegularExpression::anchoredPattern("[A-Za-z0-9_-]{1,96}"));
    check(safe.match(voice).hasMatch(),"Select a saved voice profile on the speech host.");
    const auto home = QDir::homePath();
    const QString index = "/Audio/WoW Forever/Reference Library/voices.json";
    QJsonObject profile;
    QString wav, root;
    if (!pin.isEmpty()) {
        for (const auto &candidate : dm::references::roots()) {
            const auto catalog = candidate + index;
            if (!io.exists(catalog)) continue;
            profile = object(io.read(catalog,limit)).value(voice).toObject();
            root = candidate;
            break;
        }
    }
    if (!pin.isEmpty() && profile.value("reference_sha256").toString()==pin) {
        wav = dm::references::wave(root,profile.value("reference_file").toString());
        check(!wav.isEmpty() && profile.value("profile").toString()==voice,"Invalid pinned voice reference.");
    } else {
        auto path = home+"/.local/share/dmspeaks/profiles/"+voice+".json";
        if (!io.exists(path)) path = home+"/spoken-voice-lab/profiles/"+voice+".json";
        check(io.exists(path),"Voice profile not found on the speech computer.");
        profile = object(io.read(path,limit));
        wav = profile.value("reference_file").toString();
    }
    const auto slot = profile.value("voice_slot");
    const auto provisional = profile.value("provisional");
    check((provisional.isUndefined() || (provisional.isBool() && !provisional.toBool()))
          && (slot.isUndefined() || slot.toString()==voice),"Select an approved voice profile.");
    check(!wav.isEmpty() && io.exists(wav),"Missing or oversized reference.");
    const auto bytes = io.read(wav,16*1024*1024);
    const auto hash = digest(bytes);
    const auto transcript = profile.value("reference_text").toString();
    const auto saved = profile.value("reference_sha256");
    check(bytes.startsWith("RIFF") && bytes.mid(8,4)=="WAVE"
          && hash==(saved.isUndefined() ? pin : saved.toString()) && !transcript.trimmed().isEmpty(),
          "Reference audio or transcript needs verification.");
    const auto textHash = digest(transcript.toUtf8());
    check((!p.contains("pin") || pin==hash)
          && (!p.contains("transcript_pin") || p.value("transcript_pin").toString()==textHash),
          "The selected reference or transcript has changed.");
    return {bytes, transcript, hash, textHash};
}

void reference(QJsonObject &p, QJsonObject &payload, const Dependencies &io)
{
    const auto [bytes, transcript, hash, textHash] = pinnedSample(p,io);
    p["actual_reference"] = hash;
    p["actual_transcript"] = textHash;
    payload["word_timestamps"] = true;
    payload["seed"] = 631209;
    payload["ref_audio"] = "data:audio/wav;base64,"+QString::fromLatin1(bytes.toBase64());
    payload["ref_text"] = transcript;
}

Reply checked(Reply reply)
{
    if (reply.status<200 || reply.status>=300) {
        const bool auth = reply.status==401 || reply.status==403;
        throw QJsonObject{{"server","HTTP "+QString::number(reply.status)},{"detail",""},
            {"error",auth ? "Check the API credential and account permissions, then test again."
                          : "The service rejected the request."}};
    }
    check(reply.body.size()<=limit,"The provider response was too large.");
    check(!reply.truncated,"The service returned an incomplete take.");
    return reply;
}

QString localTest(const Dependencies &io, const QString &url, const QString &engine,
                  const QString &model, bool test)
{
    const auto reply = checked(io.send(url+"/v1/models",{},5));
    const auto data = object(reply.body).value("data");
    check(data.isArray(),unexpected);
    const auto rows = data.toArray();
    check(!rows.isEmpty(),"No speech models reported.");
    bool exact = false, alias = false;
    for (const auto &item : rows) {
        check(item.isObject(),unexpected);
        const auto id = item.toObject().value("id").toString();
        exact |= id==model;
        alias |= id=="fishaudio/drama-3";
    }
    // Do not reflect arbitrary service fields, tokens, paths or unrelated IDs.
    const QString summary = "HTTP 200 OK · Models reported: "+QString::number(rows.size());
    const QStringList online{"elevenlabs","fish","polly","openai","azure","google"};
    if (online.contains(engine)) {
        QString selected = engine;
        if (engine=="elevenlabs") selected="ElevenLabs";
        if (engine=="fish") selected="Fish Audio Online";
        throw QJsonObject{{"error","Engine mismatch. Choose self-hosted Fish for Drama 3 or Online service for "+selected+"."},
                          {"server",summary},{"detail",""}};
    }
    const bool fish = engine=="fish_omni";
    if (!exact && !(fish && model=="drama-3" && alias))
        throw QJsonObject{{"error","The selected model was not reported."},{"server",summary},{"detail",""}};
    check(model!="drama-3" || fish,"Wrong engine. Select self-hosted Fish Audio for Drama 3.");
    check(engine=="compatible" || (fish && model=="drama-3"),"Unsupported self-hosted engine.");
    if (fish && test) checked(io.send(url+"/health",{},4));
    return exact ? model : QStringLiteral("fishaudio/drama-3");
}
} // namespace

QByteArray checkedProjectReference(const QJsonObject &ref, const Dependencies &io)
{
    // The project selects a registered profile by name and content. It cannot
    // substitute an upload path or a different transcript for the same bytes.
    const auto pin = ref.value("reference_sha256").toString();
    check(!pin.isEmpty(),"Missing project reference digest.");
    const auto sample = pinnedSample({{"voice",ref.value("profile")},{"pin",pin}},io);
    check(sample.transcript==ref.value("reference_text").toString(),
          "Project reference audio or transcript changed.");
    return sample.bytes;
}

QJsonObject handle(QJsonObject p, const Dependencies &io) try
{
    const auto action = p.value("action").toString();
    const bool test = action=="test";
    const bool edit = action=="inpaint";
    check(test || action=="generate" || edit,"Unknown operation.");
    if (edit) check(p["engine"]=="fish_omni" && p["model"]=="drama-3" && p["tempo"]=="1/1"
        && p["pin"].toString().size()==64 && p["transcript_pin"].toString().size()==64,
        "Name inpainting requires a pinned self-hosted Drama 3 voice.");
    check(!p.contains("transport") || p.value("transport").toString()=="local","Unknown connection method.");
    const auto engine = p.value("engine").toString();
    const auto model = p.value("model").toString();
    const auto voice = p.value("voice").toString();
    const auto text = p.value("text").toString();
    if (!test) {
        check(!voice.trimmed().isEmpty(),"Select a voice.");
        speedFraction(p.value("tempo").toString());
        check(!text.trimmed().isEmpty() && text.trimmed().toUcs4().size()<=4500
              && !text.contains('$') && !text.contains(QChar::Null)
              && !text.contains("{{") && !text.contains("}}"),
              "Resolve all delimiters before generating speech.");
    }
    const auto url = "http://127.0.0.1:"+servicePort(p.value("port"));
    check(!model.isEmpty() && !engine.isEmpty(),unexpected);
    QString served;
    try {
        served = localTest(io,url,engine,model,test);
    } catch (const CatalogRefused &) {
        // Inventory describes a stopped installation. Only an explicit test of
        // a refused catalog port may use it. A load has its own confirmation.
        QJsonObject result{{"error","The speech port is closed. Installation status unknown."},
                           {"detail","The host helper responded. The speech service did not."}};
        if (test && io.inventory &&
            (engine=="fish_omni" || io.exists(QDir::homePath()+"/.local/share/dmspeaks/speech-host.json")))
            result=io.inventory(p);
        result["server"]="No HTTP response · Connection refused";
        return result;
    }
    if (test) {
        const QJsonObject detail{{"data",QJsonArray{QJsonObject{{"id",served}}}}};
        return {{"ready",true},{"message","Connected  ·  "+model},{"server","HTTP 200 OK · Models: "+model},
                {"detail",QString::fromUtf8(QJsonDocument(detail).toJson(QJsonDocument::Compact))}};
    }
    QJsonObject payload{{"input",text},{"model",served},{"response_format","wav"}};
    p.remove("actual_reference");
    p.remove("actual_transcript");
    QString contextDigest;
    QByteArray editContext;
    const auto stock=p["edit_frames"].toInt(-1);
    const auto letters=p["edit_letters"].toInt(-1);
    if (edit) {
        // Check the original voice pins, then condition only on the actual
        // surrounding speech. It is already paced by the game exporter.
        const auto sample = pinnedSample(p,io);
        p["actual_reference"] = digest(sample.bytes);
        p["actual_transcript"] = digest(sample.transcript.toUtf8());
        const auto raw = p["edit_pcm"].toString();
        check(raw.size()<=15360000,"The edit context exceeds two minutes.");
        const auto pcm=QByteArray::fromBase64(raw.toLatin1(),QByteArray::AbortOnBase64DecodingErrors);
        const auto frames=pcm.size()/2;
        const int split=p["edit_split"].toInt(-1);
        const auto original=p["edit_source"].toString();
        check(!original.trimmed().isEmpty() && original.size()<=9000 && !original.contains(QChar::Null)
              && !(pcm.size()%2) && frames>=24000 && frames<=5760000 && split>=0 && split<=frames
              && (!split || split>=4800) && (frames==split || frames-split>=4800),
              "The selected recording has insufficient context for a name edit.");
        check(stock>=4800 && stock<=480000 && letters>0 && letters<=80,"Missing original name timing. Update Lite.");
        editContext=pcm;
        contextDigest=digest(QByteArray::number(split)+":"+pcm);
        payload["ref_audio"]="data:audio/wav;base64,"+QString::fromLatin1(studio_verify::monoWav(pcm,48000).toBase64());
        payload["ref_text"]=original;
        payload["max_new_tokens"]=192;
        payload["extra_params"]=QJsonObject{{"dmspeaks_infill",QJsonObject{
            {"prefix_samples",split},{"sample_rate",48000}}}};
    } else if (engine=="fish_omni") reference(p,payload,io);
    else payload["voice"] = voice;
    // Retry only a fully received, verified local edit that failed the acoustic
    // check. Never retry a connection error, an unverified reply or cloud speech.
    QJsonArray rejected;
    for(int attempt=1;;++attempt) {
        if(edit)payload["seed"]=631208+attempt;
        Reply audio;
        const auto source = io.lease(url,[&] {
            QString current;
            try { current = localTest(io,url,engine,model,false); }
            catch (const CatalogRefused &) { throw std::runtime_error("Model changed."); }
            catch (const QJsonObject &) { throw std::runtime_error("Model changed."); }
            check(current==served,"Model changed.");
            audio = checked(io.send(url+"/v1/audio/speech",QJsonDocument(payload).toJson(QJsonDocument::Compact),150));
        });
        check(audio.body.startsWith("RIFF") && audio.body.mid(8,4)=="WAVE",
              "Expected a WAV from the speech service.");
        if(edit) check(audio.editMode=="fim-v1","The host did not confirm inpainting. Update the speech host.");
        const auto marks = QJsonDocument::fromJson(audio.marks);
        check(marks.isArray(),unexpected);
        auto line = io.normalize(audio.body,marks.array(),p,source);
        if(edit) {
            const auto reason=name_quality::assess(studio_verify::pcm16(line.pacedWav),editContext,
                                                   p["edit_split"].toInt(),stock,letters);
            if(!reason.isEmpty()) {
                rejected.append(reason);
                if(attempt<3)continue;
                return QJsonObject{{"error","No take saved after three name edits. Last issue: "+reason+"."},
                                   {"edit_rejected",true}};
            }
            line.receipt["edit_check"]="slot-v1";
            line.receipt["edit_attempts"]=attempt;
            line.receipt["edit_rejections"]=rejected;
            line.receipt["edit_mode"]="fim-v1";
            line.receipt["context_sha256"]=contextDigest;
        }
        QJsonObject result{{"audio",QString::fromLatin1(line.pacedWav.toBase64())},{"receipt",line.receipt}};
        if (p.value("keep_native").toBool()) result["native"]=QString::fromLatin1(line.nativeWav.toBase64());
        return result;
    }
}
catch (const QJsonObject &error) { return error; }
catch (const std::invalid_argument &e) { return {{"error",QString::fromUtf8(e.what())}}; }
catch (const std::runtime_error &e) { return {{"error",QString::fromUtf8(e.what())}}; }
catch (...) { return {{"error",unexpected}}; }
} // namespace dm::speech::local_detail

namespace dm::speech {
static local_detail::Dependencies hostDependencies()
{
    using namespace local_detail;
    Dependencies io{sendRequest,readFile,[](const QString &path){return QFileInfo(path).isFile();},
                    localLease,normalizeLine,{}};
#ifdef Q_OS_LINUX
    io.inventory=controlHost;
#endif
    return io;
}

QByteArray checkedProjectReference(const QJsonObject &ref)
{
    return local_detail::checkedProjectReference(ref,hostDependencies());
}

QJsonObject localSpeech(const QJsonObject &request)
{
    return local_detail::handle(request,hostDependencies());
}
} // namespace dm::speech

#ifdef Q_OS_LINUX
namespace dm::speech {
QString checkLocalBinding(const QString &url) {
    return local_detail::serviceBinding(QDir::homePath()+"/.cache/local-ai-coordination",url);
}
}
#endif
