#define DM_HOST_CONTROL_INTERNAL
#include "host_control.h"
#include "host_config.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QProcess>
#include <QProcessEnvironment>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QThread>
#include <QTimer>
#include <QUrl>
#include <algorithm>
#include <cerrno>
#include <chrono>
#include <fcntl.h>
#include <QMap>
#include <stdexcept>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

namespace dm::speech {
namespace {
using Obj = QJsonObject;
constexpr auto failure = "Could not verify the host service or its memory. Test again before retrying.";
constexpr auto busy = "The shared host is busy. Try again after its current job.";
constexpr auto registration = "The runtime owner or service registration changed.";
constexpr auto recipe = "Invalid saved launch settings.";
constexpr auto transition = "studio_fish_transition_1220";
constexpr auto changed = "The requested speech process stopped or changed during startup. Check the host.";
constexpr auto gpuError = "Could not verify the GPU memory budget.";
constexpr double gib = 1073741824.0;

struct HostFailure : std::runtime_error { using std::runtime_error::runtime_error; };
void guard(bool ok, const char *message = failure)
{
    if (!ok) throw HostFailure(message);
}

QString root() { return QDir::homePath()+"/.cache/local-ai-coordination"; }
QString profile() { return QDir::homePath()+"/.local/share/dmspeaks/speech-host.json"; }
QString runtime() { return root()+"/runtime.json"; }
QString session() { return "/run/user/"+QString::number(::getuid()); }
bool coordinated(const Obj &cfg) { return cfg["mode"] == "coordinated"; }
bool automatic(const Obj &cfg) { return cfg["mode"] == "automatic"; }

qint64 number(QJsonValue value)
{
    if (!value.isString()) return value.toInteger(-1);
    const auto text = value.toString();
    static const QRegularExpression digits(R"(\A[0-9]+\z)");
    bool ok = false;
    const auto n = text.toLongLong(&ok);
    return ok && digits.match(text).hasMatch() ? n : -1;
}

QString endpoint(const Obj &cfg)
{
    const int port = cfg["port"].toInt();
    guard(port >= 1 && port <= 65535);
    return "http://127.0.0.1:"+QString::number(port);
}

bool emptyValue(const QJsonValue &v)
{
    return v.isNull() || (v.isBool() && !v.toBool()) || (v.isDouble() && v.toDouble() == 0) ||
           (v.isString() && v.toString().isEmpty());
}
} // namespace

namespace host_control_detail {
void consent(const Obj &p)
{
    guard(p["load_confirmed"].toBool() && p["action"] == "load" && p["transport"] == "local",
          "Confirm the load on this connection first.");
}

void fingerprint(const Obj &p, const Obj &cfg)
{
    guard(!cfg["fingerprint"].toString().isEmpty() && p["profile_id"] == cfg["fingerprint"],
          "Connection changed. Test it again.");
}

void binding(const Obj &data, const Obj &cfg)
{
    const auto fish = data["fish"].toObject();
    const auto event = data[transition].toObject();
    guard(!cfg["owner"].toString().isEmpty() && !cfg["caller"].toString().isEmpty() &&
          !cfg["unit"].toString().isEmpty() && data["owner_thread"] == cfg["owner"] &&
          fish["unit"] == cfg["unit"] && fish["endpoint"] == endpoint(cfg) &&
          event["caller_thread"] == cfg["caller"],registration);
}

void idleOwner(const Obj &data, const Obj &cfg)
{
    binding(data,cfg);
    const auto fish = data["fish"].toObject();
    guard(data["status"] == "shared_fish_unloaded" && emptyValue(fish["loaded"]) &&
          emptyValue(fish["main_pid"]) && data["active_audio_job"].toObject().value("status") == "terminal",
          "Shared runtime is busy or its state is unclear. No load was sent.");
}

void idleUnit(const Obj &state, bool listening)
{
    guard(state["ActiveState"] == "inactive" && number(state["MainPID"]) == 0 && !listening,
          "Service is already active or starting. Test again without starting another copy.");
}

void sameProcess(const Obj &initial, const Obj &active)
{
    guard(number(initial["MainPID"]) > 0 && !initial["InvocationID"].toString().isEmpty() &&
          active["InvocationID"] == initial["InvocationID"] && active["MainPID"] == initial["MainPID"] &&
          (active["ActiveState"] == "active" || active["ActiveState"] == "activating"),changed);
}

qint64 startTicks(const QByteArray &stat)
{
    // comm (field 2) can include spaces and closing parentheses.
    const auto end = stat.lastIndexOf(')');
    guard(end > 0);
    const auto fields = stat.mid(end+1).simplified().split(' ');
    bool ok = false;
    const auto ticks = fields.value(19).toLongLong(&ok);
    guard(ok && ticks >= 0);
    return ticks;
}

Obj updateOwner(Obj data, const Obj &cfg, const Obj &state, qint64 ticks,
                const QString &phase, qint64 now)
{
    binding(data,cfg);
    const auto pid = number(state["MainPID"]);
    const auto invocation = state["InvocationID"].toString();
    guard(pid > 0 && !invocation.isEmpty() && ticks >= 0,changed);
    auto fish = data.value("fish").toObject();
    auto event = data.value(transition).toObject();
    const bool ready = phase == "ready";
    if (ready) {
        guard(data.value("status") == "shared_fish_loading" && fish.value("main_pid").toInteger() == pid &&
              fish.value("invocation_id") == invocation && event.value("process_start").toInteger(-1) == ticks &&
              event.value("invocation") == invocation && event.value("phase") == "loading",changed);
    } else {
        guard(phase == "loading",changed);
        idleOwner(data,cfg);
    }
    const auto when = QDateTime::fromMSecsSinceEpoch(now,Qt::UTC).toString(Qt::ISODateWithMs);
    data["updated_at"] = now/1000.0;
    data["status"] = "shared_fish_"+phase;
    fish["main_pid"] = pid;
    fish["loaded"] = ready;
    fish["invocation_id"] = invocation;
    fish["status"] = phase;
    fish["residency_instruction"] = "Studio requested the existing, approved shared Fish service. No parallel loads.";
    event["new_pid"] = pid;
    event["process_start"] = ticks;
    event["invocation"] = invocation;
    event["phase"] = phase;
    event["at"] = when;
    event["reason"] = "Explicit Studio load after SSH installation verification";
    if (ready) event["confirmed"] = when;
    data["fish"] = fish;
    data[transition] = event;
    return data;
}

Obj budget(const Obj &cfg, double ram, const QString &gpu)
{
    const auto need = cfg["min_ram_gib"].toInteger(-1);
    const auto video = cfg["min_vram_gib"].toInteger(-1);
    guard(need > 0 && video >= 0,"The host needs a memory budget.");
    bool ok = ram >= need;
    QString message = QStringLiteral("%1 GiB available \u00b7 %2 GiB required on the speech host")
        .arg(ram,0,'f',1).arg(need);
    if (video) {
        const auto free = number(gpu.trimmed());
        guard(free >= 0,gpuError);
        const auto vram = free/1024.0;
        ok = ok && vram >= video;
        message += QStringLiteral(" \u00b7 %1 GiB GPU memory available \u00b7 %2 GiB required")
            .arg(vram,0,'f',1).arg(video);
    }
    return {{"can_load",ok},{"low_memory",!ok},{"memory",message}};
}

// POSIX shlex.split semantics for the pinned owner recipe. No shell evaluation.
QStringList splitArgs(const QString &line)
{
    QStringList result;
    QString word;
    QChar quote;
    bool started = false;
    for (qsizetype i = 0; i < line.size(); ++i) {
        const auto c = line.at(i);
        guard(!c.isNull(),recipe);
        if (quote.isNull() && QStringLiteral(" \t\r\n").contains(c)) {
            if (started) result.append(word);
            started = false;
            word.clear();
            continue;
        }
        started = true;
        if (quote.isNull() && (c == u'\'' || c == u'"')) quote = c;
        else if (c == quote) quote = QChar();
        else if (c == u'\\' && quote != u'\'') {
            guard(++i < line.size(),recipe);
            const auto next = line.at(i);
            if (quote == u'"' && next != u'"' && next != u'\\') word += u'\\';
            word += next;
        } else word += c;
    }
    guard(quote.isNull(),recipe);
    if (started) result.append(word);
    return result;
}

QStringList ownerArgs(const Obj &cfg, const QByteArray &data)
{
    const auto hash = QCryptographicHash::hash(data,QCryptographicHash::Sha256).toHex();
    guard(cfg["recipe_sha256"].toString() == QString::fromLatin1(hash),"Saved startup settings changed.");
    guard(data.isValidUtf8() && !data.contains('\0'),recipe);
    QMap<QString,QString> params;
    for (auto line : QString::fromUtf8(data).split('\n')) {
        if (line.endsWith('\r')) line.chop(1);
        const auto pos = line.indexOf('=');
        if (pos > 0 && !line.startsWith('#')) params[line.left(pos)] = line.mid(pos+1);
    }
    const auto args = splitArgs(params.value("ExecStart"));
    const auto work = params.value("WorkingDirectory");
    guard(args.size() >= 3 && args[0] == cfg["executable"].toString() && args[1] == "serve" &&
          args[2] == cfg["weights"].toString() && QDir::isAbsolutePath(work) &&
          params.contains("Environment"),recipe);
    auto verify = [&](const QString &key, const QString &value) {
        const auto pos = args.indexOf(key);
        guard(!value.isEmpty() && pos >= 3 && pos+1 < args.size() && args[pos+1] == value &&
              args.count(key) == 1,recipe);
        for (const auto &arg : args) guard(!arg.startsWith(key+"="),recipe);
    };
    verify("--deploy-config",cfg["config"].toString());
    verify("--host","127.0.0.1");
    verify("--port",QString::number(cfg["port"].toInt()));
    verify("--served-model-name",cfg["model"].toString());
    QStringList command{"systemd-run","--user","--collect","--unit="+cfg["unit"].toString(),
        "--service-type=exec","--working-directory="+work,"--property=KillMode=control-group",
        "--property=TimeoutStopSec=90s","--property=Restart=no"};
    for (const auto &env : splitArgs(params.value("Environment"))) command << "--setenv="+env;
    command << "--" << args;
    return command;
}
} // namespace host_control_detail

namespace {
using namespace host_control_detail;

bool present(const QString &path)
{
    struct stat st{};
    if (::lstat(QFile::encodeName(path).constData(),&st) == 0) return true;
    guard(errno == ENOENT);
    return false;
}

QByteArray readBytes(const QString &path, bool ownerOnly = false)
{
    QFile file(path);
    if (ownerOnly) {
        const auto fd = ::open(QFile::encodeName(path).constData(),O_RDONLY|O_NOFOLLOW|O_NONBLOCK|O_CLOEXEC);
        guard(fd >= 0);
        if (!file.open(fd,QIODevice::ReadOnly,QFileDevice::AutoCloseHandle)) {
            ::close(fd);
            throw HostFailure(failure);
        }
        struct stat st{};
        guard(::fstat(fd,&st) == 0 && S_ISREG(st.st_mode) && st.st_uid == ::getuid() &&
              !(st.st_mode & 0077),"The speech host needs an owner-only launch profile.");
    } else guard(file.open(QIODevice::ReadOnly));
    const auto data = file.readAll();
    guard(file.error() == QFile::NoError);
    return data;
}

Obj readObject(const QString &path, bool ownerOnly = false)
{
    const auto doc = QJsonDocument::fromJson(readBytes(path,ownerOnly));
    guard(doc.isObject());
    return doc.object();
}

class Lease {
    int fd;
public:
    explicit Lease(const QString &path)
        : fd(::open(QFile::encodeName(path).constData(),O_RDWR|O_CREAT|O_NOFOLLOW|O_CLOEXEC|O_NONBLOCK,0600))
    {
        guard(fd >= 0,busy);
        struct stat st{};
        if (::fstat(fd,&st) || !S_ISREG(st.st_mode) || st.st_uid != ::getuid() ||
            (st.st_mode & 0022) || st.st_nlink != 1 || ::flock(fd,LOCK_EX|LOCK_NB)) {
            ::close(fd);
            throw HostFailure(busy);
        }
    }
    Lease(const Lease &) = delete;
    Lease &operator=(const Lease &) = delete;
    ~Lease() { ::close(fd); }
};

QString lockPath(const Obj &cfg)
{
    if (coordinated(cfg)) return root()+"/inference.lock";
    if (!automatic(cfg)) return QDir::homePath()+"/.local/share/dmspeaks/speech-host.lock";
    struct stat st{};
    guard(::lstat(QFile::encodeName(session()).constData(),&st) == 0 && S_ISDIR(st.st_mode) &&
          st.st_uid == ::getuid() && !(st.st_mode & 0077),
          "The speech computer needs a private Linux user session.");
    return session()+"/dmspeaks-studio-drama-3.lock";
}

QString command(QStringList args, int timeout = 12000)
{
    guard(!args.isEmpty());
    QProcess process;
    auto env = QProcessEnvironment::systemEnvironment();
    env.insert("XDG_RUNTIME_DIR",session());
    process.setProcessEnvironment(env);
    process.setStandardInputFile(QProcess::nullDevice());
    process.setStandardErrorFile(QProcess::nullDevice());
    const auto program = args.takeFirst();
    process.start(program,args,QIODevice::ReadOnly);
    if (!process.waitForStarted(timeout) || !process.waitForFinished(timeout)) {
        process.kill();
        process.waitForFinished(1000);
        throw HostFailure(failure);
    }
    guard(process.exitStatus() == QProcess::NormalExit && !process.exitCode());
    return QString::fromUtf8(process.readAllStandardOutput()).trimmed();
}

double freeRam()
{
    static const QRegularExpression available(R"((?:\A|\n)MemAvailable:\s*([0-9]+)\s+kB)");
    const auto match = available.match(QString::fromLatin1(readBytes("/proc/meminfo")));
    const auto kb = number(match.captured(1));
    guard(kb >= 0);
    double ram = kb/1048576.0;
    for (const auto &row : readBytes("/proc/self/cgroup").split('\n')) {
        if (!row.startsWith("0::/")) continue;
        const auto parts = QString::fromUtf8(row.mid(4)).split('/',Qt::SkipEmptyParts);
        QString path = "/sys/fs/cgroup";
        for (const auto &part : parts) {
            guard(part != ".." && part != ".");
            path += "/"+part;
            const auto limit = path+"/memory.max";
            if (!present(limit)) continue;
            const auto value = readBytes(limit).trimmed();
            if (value == "max") continue;
            const auto maximum = number(QString::fromLatin1(value));
            const auto current = number(QString::fromLatin1(readBytes(path+"/memory.current").trimmed()));
            guard(maximum >= 0 && current >= 0);
            ram = std::min(ram,(maximum-current)/gib);
        }
    }
    return std::max(0.0,ram);
}

// Fixed loopback origins only. Never follow redirects or use a system proxy.
Obj localGet(const QString &url, bool health = false)
{
    QNetworkAccessManager network;
    network.setProxy(QNetworkProxy(QNetworkProxy::NoProxy));
    QNetworkRequest req{QUrl(url)};
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute,QNetworkRequest::ManualRedirectPolicy);
    auto *reply = network.get(req);
    constexpr qint64 limit = 1048576;
    reply->setReadBufferSize(limit+1);
    QEventLoop loop;
    QTimer timeout;
    timeout.setSingleShot(true);
    QObject::connect(&timeout,&QTimer::timeout,&loop,&QEventLoop::quit);
    QObject::connect(reply,&QNetworkReply::finished,&loop,&QEventLoop::quit);
    QObject::connect(reply,&QIODevice::readyRead,&loop,[&] {
        if (reply->bytesAvailable() > limit) loop.quit();
    });
    timeout.start(health ? 4000 : 3000);
    if (!reply->isFinished()) loop.exec(QEventLoop::ExcludeUserInputEvents);
    if (!reply->isFinished() || reply->error() != QNetworkReply::NoError) {
        reply->abort();
        throw Retry{};
    }
    guard(reply->url() == req.url() && reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() == 200 &&
          reply->bytesAvailable() <= limit,"Speech health check failed.");
    if (health) return {};
    const auto doc = QJsonDocument::fromJson(reply->readAll());
    if (!doc.isObject()) throw Retry{};
    return doc.object();
}

void verifyStopped(const Obj &cfg)
{
    const auto state = hostState(cfg);
    idleUnit(state,hostPortOpen(cfg));
    if (coordinated(cfg)) {
        guard(state["LoadState"] == "not-found",busy);
        idleOwner(readObject(runtime()),cfg);
        const auto models = localGet("http://127.0.0.1:11434/api/ps").value("models");
        guard(models.isArray() && models.toArray().isEmpty(),"Another shared model is resident.");
        guard(command({"nvidia-smi","--query-compute-apps=pid","--format=csv,noheader,nounits"}).isEmpty(),
              "Another GPU job is running. Wait for it to finish, then test again.");
    } else if (automatic(cfg)) {
        guard(state["LoadState"] == "not-found" && !present(profile()) && !present(runtime()),
              "A service or owner already controls this model. Check the connection again.");
    } else {
        guard(state["LoadState"] == "loaded" && !present(runtime()),
              "Register a managed user service on this host first.");
    }
    const auto processes = command({"ps","-eo","comm="}).toLower().split('\n');
    for (const auto &line : processes) {
        const auto name = line.trimmed();
        guard(!name.startsWith("vllm") && !name.startsWith("llama-server") &&
              !name.startsWith("fish-resident"),
              "A model runtime is already present. Check its status before loading.");
    }
}

void verified(const QString &path, const QString &digest)
{
    QFile file(path);
    QCryptographicHash hash(QCryptographicHash::Sha256);
    guard(file.open(QIODevice::ReadOnly) && hash.addData(&file) && file.error() == QFile::NoError &&
          QString::fromLatin1(hash.result().toHex()) == digest,
          "The installed speech software has changed. Check the host profile.");
}

QStringList launchArgs(const Obj &cfg, bool write)
{
    if (automatic(cfg)) return hostArgs(cfg,write);
    if (!coordinated(cfg)) return {"systemctl","--user","start","--no-block",cfg["unit"].toString()};
    const auto args = ownerArgs(cfg,readBytes(root()+"/studio-fish-034-last.unit",true));
    verified(cfg["executable"].toString(),cfg["engine_sha256"].toString());
    verified(cfg["config"].toString(),cfg["config_sha256"].toString());
    return args;
}

void record(const Obj &cfg, const QString &phase, const Obj &state)
{
    if (!coordinated(cfg)) return;
    Lease lock(root()+"/runtime.lock");
    const auto pid = number(state["MainPID"]);
    guard(pid > 0,changed);
    const auto ticks = startTicks(readBytes("/proc/"+QString::number(pid)+"/stat"));
    const auto data = updateOwner(readObject(runtime()),cfg,state,ticks,phase,QDateTime::currentMSecsSinceEpoch());
    const auto bytes = QJsonDocument(data).toJson(QJsonDocument::Indented);
    QSaveFile file(runtime());
    guard(file.open(QIODevice::WriteOnly) && file.setPermissions(QFileDevice::ReadOwner|QFileDevice::WriteOwner) &&
          file.write(bytes) == bytes.size() && file.flush() && ::fsync(file.handle()) == 0 && file.commit());
}

Obj stoppedDetails(const Obj &cfg)
{
    checkInstallation(cfg);
    const auto map = readObject(cfg["weights"].toString()+"/model.safetensors.index.json")
                         .value("weight_map").toObject();
    QSet<QString> files;
    for (auto it = map.begin(); it != map.end(); ++it) files.insert(it.value().toString());
    guard(!files.isEmpty() && files.size() <= 512 && !files.contains(QString()),"Model files are missing or incomplete.");
    verifyStopped(cfg);
    guard(!launchArgs(cfg,false).isEmpty(),recipe);
    const auto ram = freeRam();
    QString gpu;
    if (cfg["min_vram_gib"].toInteger() > 0)
        gpu = command({"nvidia-smi","--query-gpu=memory.free","--format=csv,noheader,nounits"});
    auto info = budget(cfg,ram,gpu);
    QString detail;
    if (automatic(cfg)) {
        const auto env = QFileInfo(cfg["python"].toString()).absoluteDir().absoluteFilePath("..");
        detail = "Detected vLLM Omni "+cfg["version"].toString()+" on "+cfg["gpu"].toString()+".\n"+
                 "Model folder: "+cfg["weights"].toString().replace(QDir::homePath(),"~")+"\n"+
                 "Python environment: "+QDir::cleanPath(env).replace(QDir::homePath(),"~")+"\n";
    }
    info["installed"] = true;
    info["automatic"] = automatic(cfg);
    info["profile_id"] = cfg["fingerprint"];
    info["detail"] = detail+QString("Model files present: %1 of %1.\n").arg(files.size())+
                     info.value("memory").toString();
    info["error"] = info.value("can_load").toBool() ? cfg["model"].toString()+" is installed but stopped."
                                                   : QStringLiteral("Not enough free memory on the speech computer.");
    return info;
}

Obj requestLoad(const Obj &p,const StartupIO &io)
{
    consent(p);
    const auto cfg = io.config(p);
    fingerprint(p,cfg);
    const auto lease = io.acquire(cfg);
    guard(bool(lease),busy);
    auto recheck = [&] {
        guard(io.config(p).value("fingerprint") == cfg["fingerprint"],
              "Host profile changed. Please test again.");
    };
    recheck();
    const auto info = io.inspect(cfg);
    if (info["low_memory"].toBool()) return info;
    recheck();
    io.verifyStopped(cfg);
    const auto origin = endpoint(cfg);
    const auto model = cfg["model"].toString();
    guard(!model.isEmpty());
    io.start(cfg);
    const auto initial = io.state(cfg);
    guard(!initial["InvocationID"].toString().isEmpty() && number(initial["MainPID"]) > 0,
          "Start requested. Test this host again before retrying.");
    io.record(cfg,"loading",initial);
    const auto started = io.nowMs();
    while (io.nowMs()-started < 1200000) {
        const auto active = io.state(cfg);
        sameProcess(initial,active);
        if (active["ActiveState"] == "active" && io.portOpen(cfg)) {
            try {
                const auto models = io.get(origin+"/v1/models",false).value("data").toArray();
                bool found = false;
                for (const auto &entry : models)
                    if (entry.toObject().value("id") == model) found = true;
                guard(found,"The host loaded a different model. No synthesis requested.");
                if (cfg["engine"] == "fish_omni") io.get(origin+"/health",true);
                const auto finalState = io.state(cfg);
                guard(finalState == active,"The speech process changed. Test again.");
                io.record(cfg,"ready",finalState);
                return {{"loaded",true},{"message",model+" loaded successfully and ready for speech."},
                        {"server",QStringLiteral("HTTP 200 OK \u00b7 Models: ")+model},
                        {"detail","The service is running and the requested model is available."}};
            } catch (const Retry &) {
                // A listener can accept connections before its model list is available.
            }
        }
        io.sleepMs(2000);
    }
    throw HostFailure("Startup is taking longer than expected. Test again before retrying.");
}
} // namespace

QJsonObject host_control_detail::control(const QJsonObject &p,const StartupIO &io)
{
    try {
        guard(p.contains("action"));
        return p["action"] == "load" ? requestLoad(p,io) : io.inspect(io.config(p));
    } catch (const std::runtime_error &e) {
        return {{"error",QString::fromUtf8(e.what())}};
    } catch (const std::invalid_argument &e) {
        return {{"error",QString::fromUtf8(e.what())}};
    } catch (...) {
        return {{"error",failure}};
    }
}

QJsonObject controlHost(const QJsonObject &p)
{
    static const host_control_detail::StartupIO system{
        .config=hostConfig,
        .acquire=[](const Obj &cfg){ return std::make_shared<Lease>(lockPath(cfg)); },
        .inspect=stoppedDetails,
        .verifyStopped=verifyStopped,
        .start=[](const Obj &cfg){ command(launchArgs(cfg,true),20000); },
        .state=hostState,
        .portOpen=hostPortOpen,
        .get=localGet,
        .record=record,
        .nowMs=[] {
            using namespace std::chrono;
            return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
        },
        .sleepMs=[](unsigned long ms){ QThread::msleep(ms); }
    };
    return host_control_detail::control(p,system);
}

QJsonObject lookupHost(const QJsonObject &p)
{
    try {
        const auto path = profile();
        if (!present(path) && p["engine"] == "fish_omni" && p["model"] == "drama-3")
            return {{"port",8091},{"automatic",true}};
        if (!QFileInfo(path).isFile())
            return {{"error","No managed speech service is registered. Enter the port of an existing speech server or ask the host owner to register a startup service."},
                    {"server","Host reached. Automatic loading is unavailable."}};
        const auto cfg = readObject(path,true);
        guard(cfg["model"].isString() && cfg["engine"].isString() && cfg["port"].toInt() > 0);
        if (cfg["model"] != p["model"] || cfg["engine"] != p["engine"])
            return {{"error",QStringLiteral("The selected model and engine do not match the host\u2019s registered service. Enter a running server\u2019s port or select its registered model.")},
                    {"server","Host reached. No load requested."}};
        auto selected = p;
        selected["port"] = cfg["port"];
        const auto approved = hostConfig(selected);
        guard(!automatic(approved) && approved["port"] == cfg["port"]);
        return {{"port",approved["port"]}};
    } catch (...) {
        return {{"error",QStringLiteral("The host\u2019s private service settings could not be verified.")}};
    }
}
} // namespace dm::speech
