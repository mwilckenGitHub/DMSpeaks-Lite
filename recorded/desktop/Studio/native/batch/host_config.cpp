#include "host_config.h"

#include <QByteArrayList>
#include <QEventLoop>
#include <QHostAddress>
#include <QLocale>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QTimer>
#include <QUrl>
#include <array>
#include <utility>
#include <charconv>
#include <QCryptographicHash>
#include <QDir>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QNetworkProxy>
#include <QProcess>
#include <QProcessEnvironment>
#include <QQueue>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QStandardPaths>
#include <QTcpSocket>
#include <algorithm>
#include <cerrno>
#include <fcntl.h>
#include <grp.h>
#include <limits>
#include <pwd.h>
#include <stdexcept>
#include <sys/stat.h>
#include <unistd.h>

namespace dm::speech {
namespace host_detail {
using O = QJsonObject;
using A = QJsonArray;
using V = QJsonValue;
using RE = QRegularExpression;
constexpr qint64 GiB = 1LL << 30;

static void guard(bool ok, const char *message)
{
    if (!ok) throw std::runtime_error(message);
}

static bool full(const QString &value, const QString &pattern)
{
    return RE(RE::anchoredPattern(pattern)).match(value).hasMatch();
}

static QString sha(const QByteArray &data)
{
    return QString::fromLatin1(QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex());
}

static O object(const QByteArray &data)
{
    const auto json = QJsonDocument::fromJson(data);
    guard(json.isObject(), "Invalid host metadata.");
    return json.object();
}

// Reproduce json.dumps(sort_keys=True) for the automatic plan. In particular,
// never convert inode numbers or nanosecond timestamps through double.
QByteArray pythonJson(const V &value)
{
    if (value.isObject()) {
        const O obj = value.toObject();
        QByteArrayList fields;
        for (auto it = obj.begin(); it != obj.end(); ++it)
            fields.append(pythonJson(it.key()) + ": " + pythonJson(it.value()));
        return "{" + fields.join(", ") + "}";
    }
    if (value.isArray()) {
        QByteArrayList items;
        for (const auto &item : value.toArray()) items.append(pythonJson(item));
        return "[" + items.join(", ") + "]";
    }
    if (value.isString()) {
        QByteArray out("\"");
        for (QChar ch : value.toString()) {
            const ushort c = ch.unicode();
            switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\t': out += "\\t"; break;
            case '\n': out += "\\n"; break;
            case '\f': out += "\\f"; break;
            case '\r': out += "\\r"; break;
            default:
                if (c < 32 || c >= 127) out += "\\u" + QByteArray::number(c, 16).rightJustified(4, '0');
                else out += char(c);
            }
        }
        return out + '"';
    }
    if (value.isDouble()) {
        const auto n = value.toInteger(-1);
        if (n >= 0) return QByteArray::number(n);
        return QByteArray::number(value.toDouble(), 'g', QLocale::FloatingPointShortest);
    }
    return value.isBool() ? (value.toBool() ? "true" : "false") : "null";
}

static QString unit(const O &cfg)
{
    const auto name = cfg.value("unit").toString();
    guard(full(name, R"([A-Za-z0-9][A-Za-z0-9_.@-]+\.service)"), "Invalid registered service name.");
    return name;
}

static int port(const O &cfg, int minimum = 1)
{
    const auto n = cfg.value("port").toInteger(-1);
    guard(n >= minimum && n <= 65535, minimum == 1 ?
          "Choose the model and port registered on this host." : "Choose an unprivileged speech port.");
    return int(n);
}

static QString expanded(const QString &path, const QString &home)
{
    guard(!path.isEmpty() && !path.contains(QChar::Null), "Invalid host path.");
    if (path == "~") return home;
    if (path.startsWith("~/")) return home + path.mid(1);
    guard(!path.startsWith('~'), "Use the host owner's home or an absolute path.");
    return QFileInfo(path).absoluteFilePath();
}

O profile(const O &p, const QByteArray &data, const QString &home)
{
    auto cfg = object(data);
    guard(cfg.value("mode") != "automatic", "Automatic startup does not use a saved launch command.");
    guard(cfg.value("model").isString() && cfg.value("engine").isString() &&
          p.value("model") == cfg.value("model") && p.value("engine") == cfg.value("engine") &&
          port(p) == port(cfg), "Choose the model and port registered on this host.");
    unit(cfg);
    guard(cfg.value("min_ram_gib").toInteger(-1) > 0 && cfg.value("min_vram_gib").toInteger(-1) >= 0,
          "The host needs a memory budget.");
    for (const auto *key : {"weights", "executable", "config", "python"})
        if (cfg.contains(key)) cfg[key] = expanded(cfg.value(key).toString(), home);
    cfg["fingerprint"] = sha(data);
    return cfg;
}

static QString runtimeDir()
{
    return "/run/user/" + QString::number(::getuid());
}

static QString command(const QString &program, const QStringList &args)
{
    QProcess process;
    auto env = QProcessEnvironment::systemEnvironment();
    env.insert("XDG_RUNTIME_DIR", runtimeDir());
    process.setProcessEnvironment(env);
    process.setStandardInputFile(QProcess::nullDevice());
    process.setStandardErrorFile(QProcess::nullDevice());
    process.start(program, args);
    if (!process.waitForFinished(12000)) {
        process.kill();
        process.waitForFinished();
        throw std::runtime_error("Host inspection failed or timed out.");
    }
    guard(process.exitStatus() == QProcess::NormalExit && process.exitCode() == 0,
          "Host inspection failed.");
    return QString::fromUtf8(process.readAllStandardOutput()).trimmed();
}

O parseState(const QString &output)
{
    O result;
    for (const auto &line : output.split('\n', Qt::SkipEmptyParts)) {
        const auto i = line.indexOf('=');
        guard(i > 0, "Invalid service state.");
        result.insert(line.left(i), line.mid(i + 1));
    }
    return result;
}

static bool exists(const QString &path)
{
    struct stat st{};
    if (!::lstat(QFile::encodeName(path).constData(), &st)) return true;
    guard(errno == ENOENT || errno == ENOTDIR, "Cannot inspect host settings.");
    return false;
}

static QByteArray readFile(const QString &path, qint64 limit = -1, bool ownerOnly = false)
{
    const int fd = ::open(QFile::encodeName(path).constData(),
                          O_RDONLY | O_CLOEXEC | O_NONBLOCK | (ownerOnly ? O_NOFOLLOW : 0));
    guard(fd >= 0, ownerOnly ? "The speech host needs an owner-only launch profile." :
                               "Cannot read installed metadata.");
    QFile file;
    if (!file.open(fd, QIODevice::ReadOnly, QFileDevice::AutoCloseHandle)) {
        ::close(fd);
        throw std::runtime_error("Cannot read installed metadata.");
    }
    struct stat s{};
    guard(!::fstat(fd, &s) && S_ISREG(s.st_mode), "Expected a regular host file.");
    if (ownerOnly)
        guard(s.st_uid == ::getuid() && !(s.st_mode & 0077),
              "The speech host needs an owner-only launch profile.");
    guard(limit < 0 || s.st_size <= limit, "Oversized host metadata.");
    const auto data = limit < 0 ? file.readAll() : file.read(limit + 1);
    guard(file.error() == QFileDevice::NoError && (limit < 0 || data.size() <= limit),
          "Cannot read installed metadata.");
    return data;
}

// Read-only helpers for the follow-on host checks. No proxy, redirect, or
// remote hostname is allowed. Bound both the time and the response size.
O readLocal(const QUrl &url)
{
    guard(url.isValid() && url.scheme() == "http" && url.host() == "127.0.0.1" &&
          url.userInfo().isEmpty(), "Expected a loopback endpoint.");
    QNetworkAccessManager network;
    network.setProxy(QNetworkProxy::NoProxy);
    QNetworkRequest request(url);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    auto *reply = network.get(request);
    constexpr qint64 limit = 1048576;
    reply->setReadBufferSize(limit + 1);
    QEventLoop loop;
    QTimer timer;
    timer.setSingleShot(true);
    QObject::connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
    QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    QObject::connect(reply, &QNetworkReply::readyRead, &loop, [&] {
        if (reply->bytesAvailable() > limit) loop.quit();
    });
    timer.start(3000);
    if (!reply->isFinished()) loop.exec();
    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    guard(reply->isFinished() && reply->error() == QNetworkReply::NoError &&
          status >= 200 && status < 300 && reply->bytesAvailable() <= limit,
          "Cannot read local service state.");
    return object(reply->readAll());
}

void verified(const QString &path, const QString &expected)
{
    guard(sha(readFile(path)) == expected,
          "The installed speech software has changed. Check the host profile.");
}

static bool privateGroup(gid_t gid)
{
    if (gid != ::getgid()) return false;
    QByteArray u(65536, '\0'), g(65536, '\0');
    struct passwd pw{}, *user = nullptr;
    struct group gr{}, *group = nullptr;
    if (::getpwuid_r(::getuid(), &pw, u.data(), u.size(), &user) || !user ||
        ::getgrgid_r(gid, &gr, g.data(), g.size(), &group) || !group) return false;
    const QByteArray name(pw.pw_name);
    if (name != gr.gr_name) return false;
    for (char **member = gr.gr_mem; member && *member; ++member)
        if (name != *member) return false;
    return true;
}

static QString trusted(const QString &path)
{
    const auto target = QFileInfo(path).canonicalFilePath();
    guard(!target.isEmpty(), "Missing installation path.");
    for (QString part = target; ; part = QFileInfo(part).absolutePath()) {
        struct stat s{};
        guard(!::stat(QFile::encodeName(part).constData(), &s) &&
              (s.st_uid == 0 || s.st_uid == ::getuid()) && !(s.st_mode & 0002),
              "The Fish installation is in an untrusted location.");
        guard(!(s.st_mode & 0020) || privateGroup(s.st_gid),
              "Check write access to the Fish installation.");
        if (part == "/") break;
    }
    return target;
}

static A stamp(const QString &path)
{
    const auto target = trusted(path);
    const auto raw = QFile::encodeName(target);
    struct stat s{};
    guard(!::stat(raw.constData(), &s) && S_ISREG(s.st_mode) && s.st_size > 0 &&
          !::access(raw.constData(), R_OK), "An installed component is missing, empty or inaccessible.");
    guard(s.st_ino <= quint64(std::numeric_limits<qint64>::max()), "Unsupported inode number.");
    return {target, qint64(s.st_dev), qint64(s.st_ino), qint64(s.st_size),
            qint64(s.st_mtim.tv_sec) * 1000000000LL + s.st_mtim.tv_nsec};
}

QStringList shards(const O &index, bool strict)
{
    QSet<QString> files;
    const auto map = index.value("weight_map").toObject();
    for (const auto &value : map) {
        const auto name = value.toString();
        guard(!name.contains('/') && !name.contains(QChar::Null) && name.endsWith(".safetensors") &&
              (!strict || full(name, R"([\p{L}\p{N}_.-]+\.safetensors)")),
              "The Drama 3 file list is invalid.");
        files.insert(name);
    }
    guard(!files.empty() && files.size() <= 512, "The Drama 3 file list is invalid.");
    auto ordered = files.values();
    std::sort(ordered.begin(), ordered.end(), [](const QString &a, const QString &b) {
        return a.toUtf8() < b.toUtf8();
    });
    return ordered;
}

struct Inventory {
    QSet<QString> models;
    QStringList runtimes;
};

static Inventory scan(const QString &home)
{
    static const RE branch(R"(voice|speech|audio|fish|chatterbox|moss.tts|kokoro|dia2|indextts|f5.tts|f5tts|voxtral|breeze|ming.*tts|vllm|omni|runtime|(?:^|[-_. ])tts|model|checkpoint|huggingface|venv|^(?:tools|apps|engines|opt|bin|scripts|snapshots|weights|hub|envs|python\d+)$)",
                           RE::CaseInsensitiveOption);
    static const QSet<QString> parents{"models","checkpoints","envs","snapshots","weights",
                                       "host-runtimes",".virtualenvs","hub"};
    const QString share = home + "/.local/share";
    QQueue<QPair<QString,int>> queue;
    for (const auto *suffix : {"", "/.local/share", "/.local/bin", "/.cache/huggingface/hub",
                               "/.venv", "/.conda/envs", "/.virtualenvs", "/miniconda3/envs",
                               "/anaconda3/envs"})
        queue.enqueue({home + suffix, 0});
    for (const auto *path : {"/opt", "/usr/local/bin", "/usr/bin", "/srv/models"})
        queue.enqueue({QString::fromLatin1(path), 0});
    QSet<QPair<quint64,quint64>> seen;
    Inventory found;
    int entries = 0, models = 0;
    QElapsedTimer timer;
    timer.start();
    while (!queue.empty() && seen.size() < 900 && models < 32 && entries < 32000 &&
           timer.elapsed() < 5000) {
        const auto [path, depth] = queue.dequeue();
        struct stat here{};
        if (::lstat(QFile::encodeName(path).constData(), &here) || !S_ISDIR(here.st_mode)) continue;
        const QPair<quint64,quint64> key{here.st_dev, here.st_ino};
        if (seen.contains(key)) continue;
        seen.insert(key);
        const QFileInfo folder(path);
        const auto base = folder.fileName();
        if (depth && folder.absolutePath() != share && base != "bin" && base != "scripts" &&
            QFileInfo(path + "/config.json").isFile()) {
            try {
                const auto cfg = object(readFile(path + "/config.json", 524288));
                const auto arches = cfg.value("architectures").toArray();
                QString signature = cfg.value("model_type").toString();
                for (qsizetype i = 0; i < arches.size() && i < 4; ++i)
                    signature += " " + arches.at(i).toString();
                if (RE("fish[_-]?omni|fish[_-]?speech|fishsemantic", RE::CaseInsensitiveOption)
                        .match(signature).hasMatch() &&
                    !RE("tokenizer|vocoder|encoderonly", RE::CaseInsensitiveOption)
                        .match(signature).hasMatch()) {
                    ++models;
                    if (cfg.value("model_type") == "fish_omni" && arches.contains("FishOmniModel") &&
                        QFileInfo(path + "/model.safetensors.index.json").isFile())
                        found.models.insert(folder.canonicalFilePath());
                }
            } catch (const std::runtime_error &) { continue; }
        }
        QDirIterator it(path, QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot);
        while (it.hasNext() && ++entries <= 32000 && timer.elapsed() < 5000) {
            QString child = it.next();
            const auto name = it.fileName();
            if ((name == "vllm-omni" || name == "vllm") && !it.fileInfo().isSymLink() &&
                it.fileInfo().isFile() && !::access(QFile::encodeName(child).constData(), X_OK))
                found.runtimes.append(child);
            if (depth >= 8 || (name.startsWith('.') && name != ".venv") || queue.size() >= 900)
                continue;
            if (path != share && !parents.contains(base.toLower()) && !branch.match(name).hasMatch())
                continue;
            if (it.fileInfo().isSymLink() && path == home) {
                child = it.fileInfo().canonicalFilePath();
                if (!child.startsWith(home + "/")) continue;
            }
            struct stat s{};
            if (!::lstat(QFile::encodeName(child).constData(), &s) && S_ISDIR(s.st_mode) &&
                s.st_dev == here.st_dev)
                queue.enqueue({child, depth + 1});
        }
    }
    return found;
}

static QString metadata(const QString &lib, const QString &prefix)
{
    QString result;
    const auto dirs = QDir(lib).entryList({prefix + "-*.dist-info"},
                                          QDir::Dirs | QDir::CaseSensitive, QDir::NoSort);
    for (const auto &dir : dirs) {
        const auto path = lib + "/" + dir + "/METADATA";
        if (!QFileInfo(path).isFile()) continue;
        if (!result.isEmpty()) return {};
        result = path;
    }
    return result;
}

bool compatibleCore(const QString &version, const QString &directory)
{
    if (!full(version, R"([0-9]+\.[0-9]+\.[0-9]+)")) return false;
    // A wheel may add a local build tag, such as +cu128, to the same release.
    return full(directory, "vllm-" + RE::escape(version) +
                R"((?:\+[a-zA-Z0-9]+(?:[._-][a-zA-Z0-9]+)*)?\.dist-info)");
}

static O runtimeInfo(const QString &exe)
{
    const auto bin = QFileInfo(exe).absolutePath();
    const auto base = QFileInfo(bin).absolutePath();
    const auto python = bin + "/python", venv = base + "/pyvenv.cfg";
    if (!bin.endsWith("/bin") || !QFileInfo(venv).isFile() ||
        ::access(QFile::encodeName(python).constData(), X_OK)) return {};
    const auto dirs = QDir(base + "/lib").entryList({"python3.*"}, QDir::Dirs | QDir::CaseSensitive,
                                                    QDir::NoSort);
    for (const auto &dir : dirs) {
        const auto lib = base + "/lib/" + dir + "/site-packages";
        const auto pkg = lib + "/vllm_omni";
        const auto config = pkg + "/deploy/fish_omni.yaml";
        const auto entry = pkg + "/entrypoints/cli/main.py";
        if (!QFileInfo(config).isFile() || !QFileInfo(entry).isFile()) continue;
        const auto omni = metadata(lib, "vllm_omni"), core = metadata(lib, "vllm");
        const auto torch = metadata(lib, "torch");
        if (omni.isEmpty() || core.isEmpty() || torch.isEmpty()) continue;
        const auto version = QFileInfo(omni).dir().dirName().mid(10).chopped(10);
        if (!compatibleCore(version, QFileInfo(core).dir().dirName())) continue;
        A rank, checks;
        for (const auto &part : version.split('.')) {
            bool ok = false;
            rank.append(part.toInt(&ok));
            guard(ok, "Invalid Fish runtime version.");
        }
        for (const auto &path : {exe, python, venv, entry, config, omni, core, torch})
            checks.append(stamp(path));
        trusted(bin);
        const auto yaml = readFile(config, 262143), main = readFile(entry, 262143);
        guard(yaml.isValidUtf8() && main.isValidUtf8() && yaml.contains("fish_omni") &&
              yaml.contains("stage_id: 1") && main.contains("__main__") &&
              !RE(R"(trust_remote_code:\s*true)", RE::CaseInsensitiveOption |
                  RE::UseUnicodePropertiesOption).match(QString::fromUtf8(yaml)).hasMatch(),
              "Unrecognized Fish runtime layout.");
        return {{"executable",exe},{"python",python},{"config",config},{"version",version},
                {"rank",rank},{"checks",checks},{"config_sha256",sha(yaml)},{"entry_sha256",sha(main)}};
    }
    return {};
}

static auto rankOf(const O &cfg)
{
    const auto a = cfg.value("rank").toArray();
    guard(a.size() == 3, "Invalid Fish runtime version.");
    return std::array<int,3>{a.at(0).toInt(), a.at(1).toInt(), a.at(2).toInt()};
}

O bestRuntime(QList<O> options)
{
    guard(!options.empty(),
          "Drama 3 files found. A compatible vLLM Omni Python environment with Fish support is required.");
    std::sort(options.begin(), options.end(), [](const O &a, const O &b) {
        if (rankOf(a) != rankOf(b)) return rankOf(a) > rankOf(b);
        return a.value("executable").toString().toUtf8() > b.value("executable").toString().toUtf8();
    });
    const auto &best = options.constFirst();
    for (const auto &item : std::as_const(options))
        guard(rankOf(item) != rankOf(best) || item.value("python") == best.value("python"),
              "Several equal-version Fish runtimes found. Select an existing server's port.");
    return best;
}

static O locateFish(const QString &home)
{
    const auto inventory = scan(home);
    guard(!inventory.models.isEmpty(),
          "No indexed Drama 3 installation found in the checked locations. Check the model files.");
    guard(inventory.models.size() == 1,
          "Multiple Drama 3 copies found. Choose a running server's port or its host settings.");
    const auto path = trusted(*inventory.models.cbegin());
    const auto meta = object(readFile(path + "/model.safetensors.index.json", 16 * 1024 * 1024));
    const auto names = shards(meta, true);
    A weights;
    qint64 size = 0;
    for (const auto &name : names) {
        const auto info = stamp(path + "/" + name);
        const auto n = info.at(3).toInteger();
        guard(n > 1024 && size <= std::numeric_limits<qint64>::max() - n,
              "The Drama 3 download looks incomplete.");
        size += n;
        weights.append(info);
    }
    const auto metadataObject = meta.value("metadata").toObject();
    const auto required = metadataObject.contains("total_size") ?
        metadataObject.value("total_size").toInteger(-1) : 0;
    guard(required >= 0 && size >= required, "The Drama 3 download looks incomplete.");
    for (const auto *name : {"config.json","model.safetensors.index.json","tokenizer.json","codec.pth"})
        weights.append(stamp(path + "/" + name));
    const auto codec = weights.last().toArray().at(3).toInteger();
    guard(codec > 1024 && size <= std::numeric_limits<qint64>::max() - codec,
          "Missing Drama 3 audio decoder.");
    QList<O> options;
    for (const auto &exe : inventory.runtimes) {
        try {
            const auto runtime = runtimeInfo(exe);
            if (!runtime.isEmpty()) options.append(runtime);
        } catch (const std::runtime_error &) { continue; }
    }
    auto cfg = bestRuntime(options);
    cfg["weights"] = path;
    cfg["weight_stamps"] = weights;
    cfg["weight_size"] = size + codec;
    return cfg;
}

O automaticPlan(O cfg, int requestedPort, const QString &cards, const QString &boot, qint64 uid)
{
    const auto line = cards.trimmed();
    const auto comma = line.lastIndexOf(',');
    guard(comma >= 0 && !line.contains('\n') && !line.contains('\r'),
          "Automatic start requires one visible GPU. Use the configured service for other setups.");
    const auto gpu = line.left(comma).trimmed(), total = line.mid(comma + 1).trimmed();
    const bool shared = gpu.contains("GB10", Qt::CaseInsensitive);
    guard(shared || full(total, "[0-9]+"), "Cannot establish available GPU memory.");
    const auto size = cfg.value("weight_size").toInteger();
    guard(size > 0 && requestedPort >= 1024 && requestedPort <= 65535, "Invalid automatic plan.");
    const qint64 weights = (size - 1) / GiB + 1;
    cfg["engine"] = "fish_omni";
    cfg["model"] = "drama-3";
    cfg["mode"] = "automatic";
    cfg["unit"] = "dmspeaks-studio-drama-3.service";
    cfg["port"] = requestedPort;
    cfg["gpu"] = gpu;
    cfg["device_memory"] = total;
    cfg["min_ram_gib"] = shared ? std::max<qint64>(weights + 24, 72) :
                                  std::max<qint64>(16, weights / 2);
    cfg["min_vram_gib"] = shared ? 0 : weights + 14;
    cfg["boot"] = boot.trimmed();
    cfg["uid"] = uid;
    cfg["fingerprint"] = sha(pythonJson(cfg));
    return cfg;
}

O recipe(const O &cfg)
{
    const auto vram = cfg.value("min_vram_gib").toInteger();
    const bool shared = vram == 0;
    const auto total = std::max(1.0, cfg.value("device_memory").toString().toDouble());
    const auto round4 = [](double number) {
        char buffer[128];
        const auto result = std::to_chars(buffer, buffer + sizeof buffer, number,
                                          std::chars_format::fixed, 4);
        guard(result.ec == std::errc{}, "Invalid memory fraction.");
        return QByteArray(buffer, result.ptr - buffer).toDouble();
    };
    const double fraction = shared ? .45 : std::min(.88, round4((vram - 5) * 1024.0 / total));
    const double dac = shared ? .03 : std::min(.10, round4(4096.0 / total));
    const O stage0{{"stage_id",0},{"max_num_seqs",1},{"gpu_memory_utilization",fraction},
                   {"enforce_eager",true},{"max_model_len",4096},{"max_num_batched_tokens",4096},
                   {"compilation_config",O{{"cudagraph_mode","NONE"}}}};
    O stage1{{"stage_id",1},{"max_num_seqs",1},{"gpu_memory_utilization",dac}};
    if (rankOf(cfg) >= std::array<int,3>{0,34,0}) stage1["model_runner"] = "v2";
    return {{"base_config",cfg.value("config")},{"stages",A{stage0,stage1}},
            {"platforms",O{{"cuda",O{{"cuda_mps",false}}}}}};
}

QStringList arguments(const O &cfg, const QString &target)
{
    const auto python = cfg.value("python").toString();
    guard(python.endsWith("/bin/python") && python.startsWith('/') &&
          cfg.value("weights").toString().startsWith('/'), "Invalid automatic paths.");
    const auto env = python.chopped(QStringLiteral("/bin/python").size());
    return {"systemd-run","--user","--collect","--unit=" + unit(cfg),"--service-type=exec",
            "--working-directory=" + env,"--property=KillMode=control-group","--property=Restart=no",
            "--setenv=HF_HUB_OFFLINE=1","--setenv=TRANSFORMERS_OFFLINE=1",
            "--setenv=HF_HUB_DISABLE_TELEMETRY=1","--setenv=VLLM_NO_USAGE_STATS=1",
            "--setenv=DO_NOT_TRACK=1","--setenv=PYTHONNOUSERSITE=1","--setenv=VIRTUAL_ENV=" + env,
            "--setenv=PATH=" + env + "/bin:/usr/local/cuda/bin:/usr/local/bin:/usr/bin:/bin",
            "--",python,"-I","-m","vllm_omni.entrypoints.cli.main","serve",cfg.value("weights").toString(),
            "--omni","--host","127.0.0.1","--port",QString::number(port(cfg, 1024)),
            "--served-model-name","drama-3","--deploy-config",target,
            "--stage-init-timeout","900","--init-timeout","1200"};
}
} // namespace host_detail

using namespace host_detail;

QJsonObject registeredSpeech()
{
    const auto home = QDir::homePath();
    const auto path = home + "/.local/share/dmspeaks/speech-host.json";
    if (!exists(path)) return {};
    try {
        // Use the same owner, permissions and profile checks as a connection test.
        // Never take a weights path or network destination from the SSH request.
        const auto data = readFile(path, -1, true);
        const auto cfg = profile(object(data), data, home);
        const auto engine = cfg.value("engine").toString();
        if (engine != "fish_omni" && engine != "compatible") return {};
        return {{"model",cfg.value("model")},{"engine",engine},
                {"weights",cfg.value("weights")},{"port",cfg.value("port")}};
    } catch (...) {
        return {{"invalid",true}};
    }
}

QJsonObject hostConfig(const QJsonObject &p)
{
    const auto home = QDir::homePath();
    const auto path = home + "/.local/share/dmspeaks/speech-host.json";
    if (exists(path)) {
        guard(QFileInfo(path).isFile(), "No managed service is registered on this host.");
        return profile(p, readFile(path, -1, true), home);
    }
    guard(p.value("engine") == "fish_omni" && p.value("model") == "drama-3",
          "Choose an existing speech server or a registered model.");
    guard(!exists(home + "/.cache/local-ai-coordination/runtime.json"),
          "This computer has a runtime owner. Check its existing startup settings.");
    guard(QFileInfo("/proc/meminfo").isFile(),
          "Automatic start needs a Linux speech computer. You can connect to a running server.");
    const auto requested = port(p, 1024);
    const auto cfg = locateFish(home);
    for (const auto *tool : {"systemd-run", "systemctl", "nvidia-smi"})
        guard(!QStandardPaths::findExecutable(tool).isEmpty(),
              "Automatic start requires Linux user services and an available NVIDIA driver.");
    const auto gpu = command("nvidia-smi", {"--query-gpu=name,memory.total",
                                            "--format=csv,noheader,nounits"});
    return automaticPlan(cfg, requested, gpu,
                         QString::fromUtf8(readFile("/proc/sys/kernel/random/boot_id")), ::getuid());
}

QStringList hostArgs(const QJsonObject &cfg, bool write)
{
    if (cfg.value("mode") != "automatic") {
        guard(cfg.value("mode") != "coordinated", "Coordinated mode needs the owner's pinned recipe.");
        return {"systemctl","--user","start","--no-block",unit(cfg)};
    }
    const auto folder = runtimeDir();
    struct stat st{};
    guard(!::lstat(QFile::encodeName(folder).constData(), &st) && S_ISDIR(st.st_mode) &&
          st.st_uid == ::getuid() && !(st.st_mode & 0077),
          "The speech computer needs a private Linux user session.");
    auto plan = cfg;
    const auto fingerprint = plan.take("fingerprint").toString();
    guard(plan.value("uid").toInteger(-1) == ::getuid() && fingerprint == sha(pythonJson(plan)),
          "Host profile changed. Please test again.");
    const auto target = folder + "/dmspeaks-fish-" + fingerprint + ".yaml";
    const auto args = arguments(cfg, target);
    if (write) {
        const auto data = pythonJson(recipe(cfg));
        const auto encoded = QFile::encodeName(target);
        struct stat existing{};
        if (::lstat(encoded.constData(), &existing) == 0)
            guard(S_ISREG(existing.st_mode) && existing.st_uid == ::getuid(),
                  "Unsafe overlay target.");
        else guard(errno == ENOENT, "Cannot check overlay target.");
        QSaveFile out(target);
        out.setDirectWriteFallback(false);
        guard(out.open(QIODevice::WriteOnly) &&
              out.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner) &&
              out.write(data) == data.size() && out.commit(), "Cannot write launch overlay.");
    }
    return args;
}

QJsonObject hostState(const QJsonObject &cfg)
{
    return parseState(command("systemctl", {"--user","show",unit(cfg),"-p","MainPID",
                              "-p","ActiveState","-p","InvocationID","-p","LoadState"}));
}

bool hostPortOpen(const QJsonObject &cfg)
{
    QTcpSocket socket;
    socket.setProxy(QNetworkProxy::NoProxy);
    socket.connectToHost(QHostAddress(QHostAddress::LocalHost), quint16(port(cfg)));
    return socket.waitForConnected(1000);
}

void checkInstallation(const QJsonObject &cfg)
{
    const auto home = QDir::homePath();
    const auto weights = expanded(cfg.value("weights").toString(), home);
    const auto exe = expanded(cfg.value("executable").toString(), home);
    guard(QFileInfo(exe).isFile() && !::access(QFile::encodeName(exe).constData(), X_OK) &&
          QFileInfo(weights + "/config.json").isFile(),
          "The speech executable or model configuration is missing.");
    const auto index = object(readFile(weights + "/model.safetensors.index.json"));
    for (const auto &file : shards(index, false)) {
        const QFileInfo info(weights + "/" + file);
        guard(info.isFile() && info.size() > 0, "Model files are missing or incomplete.");
    }
}
} // namespace dm::speech
