#define DM_SSH_SPEECH_INTERNAL
#include "ssh_speech.h"
#include "connection_limits.h"

#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QProcess>
#include <QRegularExpression>
#include <algorithm>
#include <stdexcept>

namespace dm::speech::ssh_detail {
namespace {
constexpr qsizetype MiB=1024*1024;
constexpr auto invalid="Unexpected response from the speech host.";
constexpr auto unreadable="SSH connected, but the host returned an unreadable result.";
constexpr auto tooLarge="The speech host response was too large.";
constexpr auto login="SSH failed. Check the destination, trusted host key and login.";
constexpr auto interrupted="The SSH connection ended. Check the speech host before retrying.";

void require(bool ok,const char *why)
{
    if (!ok) throw std::invalid_argument(why);
}

QStringList arguments(const QJsonObject &p)
{
    // Exactly the ASCII user/alias grammar used by studio_speech.py.
    static const QRegularExpression destination(
        R"(\A(?:[A-Za-z0-9_][A-Za-z0-9_.-]*@)?[A-Za-z0-9_][A-Za-z0-9_.-]*\z)");
    const auto host=p.value("host").toString();
    require(destination.match(host).hasMatch(),"Enter an SSH alias or user@host.");
    const auto port=servicePort(p.value("ssh_port"));
    const auto raw=p.value("relay");
    const auto relay=raw.toString().trimmed();
    require((raw.isUndefined() || raw.isString()) && (relay.isEmpty() || destination.match(relay).hasMatch()),
            "Invalid SSH relay.");
    const QStringList options{
        "-T","-o","BatchMode=yes","-o","ConnectTimeout=6","-o","ConnectionAttempts=1",
        "-o","StrictHostKeyChecking=yes","-o","ForwardAgent=no","-o","ClearAllForwardings=yes",
        "-o","ForwardX11=no","-o","PasswordAuthentication=no","-o","KbdInteractiveAuthentication=no",
        "-o","NumberOfPasswordPrompts=0","-o","ControlMaster=no","-o","ControlPath=none",
        "-o","PermitLocalCommand=no"
    };
    auto target=options;
    target << "-p" << port << host << "dmspeaks_speech";
    if (relay.isEmpty()) return target;

    // As in the Python adapter, the inner alias belongs to the relay.
    // Every inner token is fixed, decimal or a validated ASCII destination.
    // No request text, arbitrary flags or executable names enter this command.
    auto outer=options;
    outer << relay << ("ssh "+target.join(' '));
    return outer;
}

QString familyOf(const QJsonObject &p)
{
    static const QStringList families{"","Fish Audio","Qwen TTS","MOSS-TTS","Chatterbox","CosyVoice",
        "Dia2","IndexTTS","Kokoro","F5-TTS","Voxtral TTS","Breeze TTS","Ming TTS"};
    const auto value=p.value("family");
    require((value.isUndefined() || value.isString()) && families.contains(value.toString()),
            "Choose an available model family.");
    return value.toString();
}

QJsonObject taskFor(const QJsonObject &p)
{
    require(p.value("transport")=="ssh","Unknown connection method.");
    require(p.value("engine")!="installed","Installed voices run on this computer only.");
    const auto action=p.value("action").toString();
    QJsonObject task{{"action",action},{"transport","local"}};
    if (action=="discover") {
        task["family"]=familyOf(p);
        return task;
    }
    require(action=="test" || action=="generate" || action=="inpaint" || action=="load","Unknown operation.");
    const auto port=p.value("port");
    if (!(action=="test" && port.isDouble() && port.toInteger(-1)==0))
        servicePort(port);
    task["port"]=port;
    // No dictionaries or lists in the wire request, even in an allowed field.
    auto copyString=[&](const char *field) {
        const auto value=p.value(field);
        if (value.isUndefined()) return;
        require(value.isString(),"Invalid speech request.");
        task[field]=value;
    };
    auto copyBool=[&](const char *field) {
        const auto value=p.value(field);
        if (value.isUndefined()) return;
        require(value.isBool(),"Invalid speech request.");
        task[field]=value;
    };
    copyString("engine");
    copyString("model");
    copyString("voice");
    if (action=="load") {
        require(p.value("load_confirmed").toBool(),"Confirm the load on this connection first.");
        copyString("profile_id");
        copyBool("load_confirmed");
    }
    if (action=="generate" || action=="inpaint") {
        if(action=="inpaint") {
            require(p.value("engine")=="fish_omni" && p.value("model")=="drama-3" &&
                    p.value("edit_split").toInt(-1)>=0 && p.value("edit_pcm").isString() &&
                    p.value("edit_source").isString(),"Invalid name edit.");
            copyString("edit_source");
            copyString("edit_pcm");
            task["edit_split"]=p.value("edit_split");
            task["edit_frames"]=p.value("edit_frames").toInt(-1);
            task["edit_letters"]=p.value("edit_letters").toInt(-1);
        }
        require(!p.value("voice").toString().trimmed().isEmpty(),"Select a voice.");
        speedFraction(p.value("tempo").toString());
        const auto text=p.value("text").toString();
        require(!text.trimmed().isEmpty() && text.trimmed().toUcs4().size()<=4500
                && !text.contains('$') && !text.contains(QChar::Null)
                && !text.contains("{{") && !text.contains("}}"),
                "Resolve all delimiters before generating speech.");
        for (const char *key : {"text","tempo","pin","transcript_pin"}) copyString(key);
        copyBool("keep_native");
    }
    return task;
}

Call makeCall(const QJsonObject &p)
{
    const auto task=taskFor(p);
    const auto action=task.value("action").toString();
    const auto input=QJsonDocument(task).toJson(QJsonDocument::Compact)+'\n';
    require(input.size()<=(action=="inpaint"?16:1)*MiB,"The speech request was too large.");
    // A generated reply may include both the 36 MiB native and paced WAVs
    // encoded in base64, plus the receipt and word marks.
    return {arguments(p),input,action=="load" ? 1250000 : (action=="generate" || action=="inpaint") ? 210000 : 18000,
            (action=="generate" || action=="inpaint") ? 96*MiB : 2*MiB,64*1024};
}

Result execute(const Call &call)
{
    Result result;
    QProcess child;
    child.setProcessChannelMode(QProcess::SeparateChannels);
    QElapsedTimer elapsed;
    elapsed.start();
    auto remaining=[&] { return int(std::max<qint64>(0,call.timeoutMs-elapsed.elapsed())); };
    auto drain=[&] {
        // Drain both pipes during blocking waits. Never retain or display stderr.
        const auto errors=child.readAllStandardError();
        const auto bytes=child.readAllStandardOutput();
        if (result.state!=Result::Finished) return;
        if (errors.size()>call.errorLimit-result.errorBytes ||
            bytes.size()>call.outputLimit-result.output.size()) {
            result.state=Result::Overflow;
            if (child.state()!=QProcess::NotRunning) child.kill();
            return;
        }
        result.errorBytes+=errors.size();
        result.output.append(bytes);
    };
    QObject::connect(&child,&QProcess::readyReadStandardOutput,&child,drain,Qt::DirectConnection);
    QObject::connect(&child,&QProcess::readyReadStandardError,&child,drain,Qt::DirectConnection);
    auto stop=[&](Result::State state) {
        result.state=state;
        if (child.state()!=QProcess::NotRunning) {
            child.kill();
            child.waitForFinished(2000);
        }
        result.output.clear();
        return result;
    };
    child.start("ssh",call.arguments);
    if (!child.waitForStarted(std::min(6000,remaining())))
        return stop(child.error()==QProcess::Timedout ? Result::TimedOut : Result::StartFailed);

    // One write and one invocation. A disconnect cannot establish whether
    // generation or a load has already started on the other machine.
    if (child.write(call.input)!=call.input.size()) return stop(Result::Interrupted);
    child.closeWriteChannel();
    const bool ended=child.waitForFinished(remaining());
    drain();
    if (result.state==Result::Overflow) return stop(Result::Overflow);
    if (!ended || !remaining())
        return stop(!remaining() || child.error()==QProcess::Timedout ? Result::TimedOut : Result::Interrupted);
    result.exitCode=child.exitCode();
    if (child.exitStatus()!=QProcess::NormalExit ||
        (!result.exitCode && (child.bytesToWrite()!=0 || child.error()==QProcess::WriteError)))
        return stop(Result::Interrupted);
    return result;
}

QJsonObject searchReply(QJsonObject result,const QString &family)
{
    // Some desktops do not build the local scanner. Accept both its public
    // response and raw inventory without scanning the desktop itself.
    static const QRegularExpression label(R"(\A[A-Za-z0-9. _+-]{1,72}\z)");
    if (result.value("models").isArray()) {
        const auto models=result.value("models").toArray();
        QStringList lines;
        QJsonArray found;
        for (qsizetype i=0;i<models.size() && i<32;++i) {
            const auto row=models.at(i).toObject();
            const auto kind=row.value("family").toString();
            const auto name=row.value("name").toString();
            require(family.isEmpty() || family==kind,"Unexpected model family in the search response.");
            if (!label.match(kind).hasMatch() || !label.match(name).hasMatch()) continue;
            const int total=row.value("total").toInt();
            const bool good=total>0 && total<=512 && row.value("files").toInt(-1)==total;
            const QString evidence=good ? QString("%1 of %1 files").arg(total)
                                        : QStringLiteral("missing or incomplete files");
            lines << kind+"  ·  "+name+"  ·  "+evidence;
            if (good) found.append(QJsonObject{{"family",kind},{"name",name}});
        }
        if (family.isEmpty()) {
            const auto runtimes=result.value("runtimes").toArray();
            QStringList names;
            for (qsizetype i=0;i<runtimes.size() && i<24;++i) {
                const auto name=runtimes.at(i).toString();
                if (label.match(name).hasMatch()) names << name;
            }
            if (!names.isEmpty()) lines << "Engines found  ·  "+names.join(", ");
        }
        if (models.isEmpty())
            lines.prepend(QString("No %1 files found in the locations checked.")
                          .arg(family.isEmpty() ? QStringLiteral("recognized speech model") : family));
        if (result.value("partial").toBool()) lines << "Some locations could not be checked.";
        if (!found.isEmpty()) lines.sort();
        result["candidates"]=found;
        result["detail"]=lines.join('\n');
        result["message"]=found.isEmpty()
            ? "No load requested. For a custom location, enter the running server’s settings manually."
            : "Choose a model and test the connection. Nothing was started.";
    }
    require(result.value("candidates").isArray() && result.value("detail").isString()
            && result.value("message").isString(),invalid);
    const auto candidates=result.value("candidates").toArray();
    require(candidates.size()<=32,invalid);
    QJsonArray safe;
    for (const auto &row : candidates) {
        const auto item=row.toObject();
        const auto kind=item.value("family").toString();
        const auto name=item.value("name").toString();
        require(family.isEmpty() || family==kind,"Unexpected model family in the search response.");
        require(label.match(kind).hasMatch() && label.match(name).hasMatch(),invalid);
        QJsonObject safeRow{{"family",kind},{"name",name}};
        // Older hosts only send the label. Inventory never grants permission
        // to load a service or bypass Test connection.
        const auto state=item.value("availability").toString();
        if (state=="loaded" || state=="stopped" || state=="installed")
            safeRow["availability"]=state;
        safe.append(safeRow);
    }
    QString server="SSH connected  ·  Read-only search";
    if (!family.isEmpty()) server+="  ·  "+family;
    return {{"server",server},{"candidates",safe},{"detail",result.value("detail")},
            {"message",result.value("message")}};
}
} // namespace

QJsonObject run(const QJsonObject &p,const Transport &transport) try
{
    const auto call=makeCall(p);
    Result response;
    try { response=transport(call); }
    catch (...) { return {{"error",interrupted}}; }
    require(response.state!=Result::Overflow && response.output.size()<=call.outputLimit
            && response.errorBytes<=call.errorLimit,tooLarge);
    require(response.state!=Result::TimedOut,"Connection timed out. Check the service before retrying.");
    require(response.state!=Result::StartFailed,"Could not start SSH. Check the SSH installation.");
    require(response.state==Result::Finished,interrupted);
    require(response.exitCode!=255,login);
    require(response.exitCode==0,
            "SSH connected, but the host could not run dmspeaks_speech. Check installation and login permissions.");
    QJsonParseError parse;
    const auto doc=QJsonDocument::fromJson(response.output,&parse);
    require(parse.error==QJsonParseError::NoError,unreadable);
    require(doc.isObject(),invalid);
    const auto result=doc.object();
    if (p.value("action")=="discover" && !result.contains("error"))
        return searchReply(result,familyOf(p));
    return result;
}
catch (const std::invalid_argument &e) { return {{"error",QString::fromUtf8(e.what())}}; }
catch (...) { return {{"error",invalid}}; }
} // namespace dm::speech::ssh_detail

namespace dm::speech {
QJsonObject sshSpeech(const QJsonObject &p)
{
    return ssh_detail::run(p,ssh_detail::execute);
}
} // namespace dm::speech
