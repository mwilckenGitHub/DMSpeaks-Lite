#include "discovery.h"

#include <QDir>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QCoreApplication>
#include <QEventLoop>
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QTimer>
#include <QUrl>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSet>
#include <QStringList>

#include <deque>
#include <utility>

namespace dm::speech {
namespace {

QJsonObject failure(const QString &message)
{
    return {{QStringLiteral("error"), message}};
}

bool exactMatch(const QString &value, const QString &pattern)
{
    return QRegularExpression(QRegularExpression::anchoredPattern(pattern)).match(value).hasMatch();
}

QJsonValue member(const QJsonObject &object, const char *name)
{
    return object.value(QString::fromLatin1(name));
}

QString field(const QJsonObject &object, const char *name)
{
    return member(object, name).toString();
}

void sortText(QStringList &items)
{
    items.sort(Qt::CaseSensitive);
}

QJsonObject readMetadata(const QString &path, qint64 limit)
{
    QFile file(path);
    if (!QFileInfo(path).isFile() || !file.open(QIODevice::ReadOnly) || file.size() > limit)
        return {};
    const QByteArray bytes = file.read(limit + 1);
    if (bytes.size() > limit)
        return {};
    return QJsonDocument::fromJson(bytes).object();
}

QString familyFor(const QString &signature, const QDir &dir, const QString &name)
{
    using Pair = std::pair<const char *, const char *>;
    static const Pair families[] = {
        {"fish[_-]?omni|fish[_-]?speech|fishsemantic", "Fish Audio"},
        {"moss[_-]?tts", "MOSS-TTS"}, {"dia2", "Dia2"}, {"qwen.*tts", "Qwen TTS"},
        {"kokoro", "Kokoro"}, {"chatterbox", "Chatterbox"}, {"barkmodel|^bark$", "Bark"},
        {"speecht5fortexttospeech|speecht5_tts", "SpeechT5"},
        {"(?:^|_)vits|xtts|vitsmodel", "VITS / XTTS"},
        {"(?:^|_)(?:tts|text_to_speech)", "Speech model"}
    };
    auto contains = [&](const char *pattern) {
        return QRegularExpression(QString::fromLatin1(pattern),
                                  QRegularExpression::CaseInsensitiveOption).match(signature).hasMatch();
    };
    if (contains("tokenizer|vocoder|encoderonly"))
        return {};
    if (contains("\\bbreeze\\b|BreezeForConditionalGeneration") &&
        QFileInfo(dir.filePath(QStringLiteral("audio_tokenizer"))).isDir())
        return QStringLiteral("Breeze TTS");
    if (signature.contains(QStringLiteral("BailingMMNativeForConditionalGeneration")) &&
        QFileInfo(dir.filePath(QStringLiteral("campplus.onnx"))).isFile() &&
        name.contains(QStringLiteral("tts"), Qt::CaseInsensitive))
        return QStringLiteral("Ming TTS");
    for (const auto &[pattern, family] : families)
        if (contains(pattern))
            return QString::fromLatin1(family);
    return {};
}

QString inspectComponents(const QDir &dir, QStringList &weights)
{
    auto has = [&](const QString &name) { return QFileInfo(dir.filePath(name)).isFile(); };
    auto first = [&](const QStringList &names) {
        for (const QString &name : names)
            if (has(name))
                return name;
        return names.front();
    };
    const QStringList chatterbox = {QStringLiteral("t3_mtl23ls_v3.safetensors"),
        QStringLiteral("t3_mtl23ls_v2.safetensors"), QStringLiteral("t3_23lang.safetensors"),
        QStringLiteral("t3_cfg.safetensors"), QStringLiteral("t3_cfg.pt")};
    const QString turbo = QStringLiteral("t3_turbo_v1.safetensors");
    const QString t3 = first(chatterbox);
    if (has(turbo)) {
        weights = {turbo, QStringLiteral("ve.safetensors"),
                   first({QStringLiteral("s3gen_meanflow.safetensors"), QStringLiteral("s3gen.safetensors")})};
        return QStringLiteral("Chatterbox");
    }
    if (has(t3)) {
        weights = {t3, first({QStringLiteral("ve.safetensors"), QStringLiteral("ve.pt")}),
                   first({QStringLiteral("s3gen_v3.safetensors"), QStringLiteral("s3gen.safetensors"),
                          QStringLiteral("s3gen_v3.pt"), QStringLiteral("s3gen.pt")})};
        return QStringLiteral("Chatterbox");
    }
    if (has(QStringLiteral("cosyvoice3.yaml")) || has(QStringLiteral("cosyvoice2.yaml"))) {
        weights = {QStringLiteral("flow.pt"), QStringLiteral("hift.pt"),
                   first({QStringLiteral("llm.pt"), QStringLiteral("llm.rl.pt")})};
        return QStringLiteral("CosyVoice");
    }
    if (has(QStringLiteral("config.yaml")) && (has(QStringLiteral("s2mel.pth")) ||
        (has(QStringLiteral("gpt.pth")) && has(QStringLiteral("feat1.pt"))))) {
        weights = {QStringLiteral("s2mel.pth"), QStringLiteral("gpt.pth"),
                   QStringLiteral("feat1.pt"), QStringLiteral("feat2.pt")};
        return QStringLiteral("IndexTTS");
    }
    if (has(QStringLiteral("dia2_assets.json"))) {
        weights = {QStringLiteral("model.safetensors"), QStringLiteral("config.json"), QStringLiteral("tokenizer.json")};
        return QStringLiteral("Dia2");
    }
    if (has(QStringLiteral("kokoro-v1_0.pth"))) {
        weights = {QStringLiteral("config.json"), QStringLiteral("kokoro-v1_0.pth")};
        return QStringLiteral("Kokoro");
    }
    if (has(QStringLiteral("params.json")) && has(QStringLiteral("tekken.json")) &&
        (QFileInfo(dir.filePath(QStringLiteral("voice_embedding"))).isDir() ||
         (dir.path().contains(QStringLiteral("voxtral"), Qt::CaseInsensitive) &&
          dir.path().contains(QStringLiteral("tts"), Qt::CaseInsensitive)))) {
        weights = {QStringLiteral("consolidated.safetensors"), QStringLiteral("tekken.json"), QStringLiteral("params.json")};
        return QStringLiteral("Voxtral TTS");
    }
    QString compact = dir.path().toLower();
    compact.remove(QRegularExpression(QStringLiteral("[^a-z0-9]")));
    if (compact.contains(QStringLiteral("f5tts"))) {
        const QString checkpoint = first({QStringLiteral("model_1250000.safetensors"),
            QStringLiteral("model_1200000.safetensors"), QStringLiteral("model_1200000.pt"),
            QStringLiteral("model_1250000.pt")});
        if (has(checkpoint)) {
            weights = {checkpoint, QStringLiteral("vocab.txt")};
            return QStringLiteral("F5-TTS");
        }
    }
    return {};
}

QJsonObject inspectDirectory(const QDir &dir)
{
    QString name = dir.dirName();
    QDir parent(dir);
    if (parent.cdUp() && parent.dirName() == QStringLiteral("snapshots") && parent.cdUp())
        name = parent.dirName().split(QStringLiteral("--")).last();
    name.remove(QRegularExpression(QStringLiteral("[^a-zA-Z0-9. _+-]")));
    name = name.trimmed().left(72);
    if (name.isEmpty())
        return {};

    QStringList weights;
    QString family = inspectComponents(dir, weights);
    if (family.isEmpty()) {
        const QJsonObject config = readMetadata(dir.filePath(QStringLiteral("config.json")), 524288);
        QStringList signature = {field(config, "model_type")};
        const QJsonArray architectures = member(config, "architectures").toArray();
        for (qsizetype i = 0; i < architectures.size() && i < 4; ++i)
            signature.append(architectures.at(i).toString());
        family = familyFor(signature.join(QLatin1Char(' ')).trimmed(), dir, name);
        if (family.isEmpty())
            return {};

        const QString index = dir.filePath(QStringLiteral("model.safetensors.index.json"));
        if (QFileInfo(index).isFile()) {
            const QJsonObject map = member(readMetadata(index, 16 * 1024 * 1024), "weight_map").toObject();
            QSet<QString> unique;
            for (const QJsonValue &value : map) {
                if (!exactMatch(value.toString(), QStringLiteral("[A-Za-z0-9_.-]+\\.safetensors"))) {
                    unique.clear();
                    break;
                }
                unique.insert(value.toString());
                if (unique.size() > 512) {
                    unique.clear();
                    break;
                }
            }
            weights = unique.values();
        } else {
            for (const QString &weight : {QStringLiteral("model.safetensors"), QStringLiteral("pytorch_model.bin"),
                                          QStringLiteral("model.pth"), QStringLiteral("model.pt")})
                if (QFileInfo(dir.filePath(weight)).isFile())
                    weights.append(weight);
        }
    }
    // A semantic checkpoint without its codec cannot produce Drama 3 audio.
    if (family == "Fish Audio" && name.compare("drama-3", Qt::CaseInsensitive)==0 &&
        !weights.isEmpty() && !weights.contains("codec.pth"))
        weights.append("codec.pth");
    int files = 0;
    for (const QString &weight : weights) {
        const QFileInfo info(dir.filePath(weight));
        if (info.isFile() && info.isReadable() && info.size() > 0)
            ++files;
    }
    return {{QStringLiteral("family"), family}, {QStringLiteral("name"), name},
            {QStringLiteral("files"), files}, {QStringLiteral("total"), static_cast<int>(weights.size())}};
}

QJsonObject observeLocalService(const QJsonObject &request, int timeout = 5000);
QJsonObject localTest(const QJsonObject &request, const QJsonObject &observation);

// An installation is evidence on disk. Only the registered service can say
// whether it is currently serving this exact model. Do not scan nearby ports.
QJsonObject registeredRow(const QJsonObject &cfg, const QString &filter)
{
    const QString model = field(cfg,"model");
    const bool drama = field(cfg,"engine")=="fish_omni" && model=="drama-3";
    if (!drama && field(cfg,"engine")!="compatible") return {};
    if (!exactMatch(model,QStringLiteral("[a-zA-Z0-9. _+-]{1,72}"))) return {};
    const QString path = field(cfg,"weights");
    QJsonObject row;
    if (QDir::isAbsolutePath(path) && QFileInfo(path).isDir())
        row = inspectDirectory(QDir(path));
    const QString family = drama ? QStringLiteral("Fish Audio") : field(row,"family");
    if (family.isEmpty() || (!filter.isEmpty() && filter!=family)) return {};
    if (field(row,"family")!=family) row = {};
    row["family"]=family;
    row["name"]=model;
    row["registered"]=true;
    const auto service = observeLocalService(cfg, 1800);
    if (member(service,"connection_refused").toBool())
        row["service"]="stopped";
    else if (localTest(cfg,service).value("ready").toBool())
        row["service"]="loaded";
    else
        row["service"]="unknown";
    return row;
}

QJsonObject inventory(const QString &family, const QJsonObject &registration)
{
    const QString home = QDir::homePath();
    const QString share = home + QStringLiteral("/.local/share");
    QStringList roots = {home, share, home + QStringLiteral("/.local/bin"),
        home + QStringLiteral("/.cache/huggingface/hub"), home + QStringLiteral("/.venv"),
        home + QStringLiteral("/.conda/envs"), home + QStringLiteral("/.virtualenvs"),
        home + QStringLiteral("/miniconda3/envs"), home + QStringLiteral("/anaconda3/envs"),
        QStringLiteral("/opt"), QStringLiteral("/usr/local/bin"), QStringLiteral("/usr/bin"),
        QStringLiteral("/srv/models")};
#ifdef Q_OS_WIN
    roots += {home + QStringLiteral("/AppData/Local/Programs/Python"),
              home + QStringLiteral("/AppData/Local/Programs")};
#endif
    // Honor explicit model cache locations, including relocated hub snapshots.
    // Resolve only these roots. Never follow arbitrary directory links in a scan.
    auto addRoot = [&](const QString &path) {
        if (!QDir::isAbsolutePath(path)) return;
        const auto resolved = QFileInfo(path).canonicalFilePath();
        if (!resolved.isEmpty() && !QDir(resolved).isRoot() && !roots.contains(resolved))
            roots.prepend(resolved);
    };
    addRoot(qEnvironmentVariable("HF_HUB_CACHE"));
    addRoot(qEnvironmentVariable("HUGGINGFACE_HUB_CACHE"));
    const auto hf = qEnvironmentVariable("HF_HOME");
    if (!hf.isEmpty()) addRoot(hf + "/hub");
    addRoot(home + "/.cache/huggingface/hub");
    addRoot(home + "/models");
    addRoot(home + "/Models");
    addRoot(home + "/checkpoints");
    const QRegularExpression branch(QStringLiteral(
        "voice|speech|audio|fish|chatterbox|moss.tts|kokoro|dia2|indextts|f5.tts|f5tts|voxtral|"
        "breeze|ming.*tts|vllm|omni|runtime|(?:^|[-_. ])tts|model|checkpoint|huggingface|venv|"
        "^(?:tools|apps|engines|opt|bin|scripts|snapshots|weights|hub|envs|python\\d+)$"),
        QRegularExpression::CaseInsensitiveOption);
    const QSet<QString> containers = {QStringLiteral("models"), QStringLiteral("checkpoints"),
        QStringLiteral("envs"), QStringLiteral("snapshots"), QStringLiteral("weights"),
        QStringLiteral("host-runtimes"), QStringLiteral(".virtualenvs"), QStringLiteral("hub")};
    const QJsonObject runnerNames = {{QStringLiteral("vllm-omni"), QStringLiteral("vLLM Omni")},
        {QStringLiteral("fish-speech"), QStringLiteral("Fish Speech")},
        {QStringLiteral("tts-server"), QStringLiteral("TTS Server")},
        {QStringLiteral("piper"), QStringLiteral("Piper")}, {QStringLiteral("kokoro"), QStringLiteral("Kokoro")}};
    std::deque<std::pair<QString, int>> pending;
    for (const QString &root : roots)
        pending.emplace_back(root, 0);
    QSet<QString> seen;
    QSet<QString> runners;
    QJsonArray models;
    const auto preferred = registeredRow(registration,family);
    if (!preferred.isEmpty()) models.append(preferred);
    bool partial = member(registration,"invalid").toBool();
    int entries = 0;
    QElapsedTimer timer;
    timer.start();
    while (!pending.empty()) {
        if (seen.size() >= 900 || models.size() >= 32 || entries >= 32000 || timer.elapsed() >= 5000) {
            partial = true;
            break;
        }
        const auto [path, depth] = pending.front();
        pending.pop_front();
        const QFileInfo info(path);
        if (!info.isDir() || info.isSymLink())
            continue;
        const QString canonical = info.canonicalFilePath();
        if (canonical.isEmpty() || seen.contains(canonical))
            continue;
        const QDir dir(canonical);
        seen.insert(canonical);
        if (!info.isReadable()) {
            partial = true;
            continue;
        }
        if (depth && info.absolutePath() != share && dir.dirName() != QStringLiteral("bin") &&
            dir.dirName() != QStringLiteral("scripts")) {
            const QJsonObject row = inspectDirectory(dir);
            if (!row.isEmpty() && (family.isEmpty() || family == field(row, "family")))
                models.append(row);
        }
        QDirIterator children(canonical, QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot);
        while (children.hasNext()) {
            if (++entries > 32000 || timer.elapsed() >= 5000) {
                partial = true;
                break;
            }
            children.next();
            const QFileInfo child = children.fileInfo();
            const QString name = child.fileName();
            QString executable = name.toLower();
            if (executable.endsWith(QStringLiteral(".exe")))
                executable.chop(4);
            if (family.isEmpty() && child.isFile() && !child.isSymLink() && child.isExecutable() &&
                runnerNames.contains(executable))
                runners.insert(runnerNames.value(executable).toString());
            if (depth >= 8 || (name.startsWith(QLatin1Char('.')) && name != QStringLiteral(".venv")) ||
                !child.isDir() || child.isSymLink() ||
                !(canonical == share || branch.match(name).hasMatch() || containers.contains(dir.dirName().toLower())))
                continue;
            if (pending.size() < 900)
                pending.emplace_back(child.absoluteFilePath(), depth + 1);
            else
                partial = true;
        }
    }
    QStringList runtimeNames = runners.values();
    sortText(runtimeNames);
    return {{QStringLiteral("models"), models},
            {QStringLiteral("runtimes"), QJsonArray::fromStringList(runtimeNames.mid(0, 24))},
            {QStringLiteral("partial"), partial}};
}

QJsonObject presentInventory(const QJsonObject &result, const QString &target)
{
    QString server = QStringLiteral("This computer  ·  Read-only search");
    if (!target.isEmpty())
        server += QStringLiteral("  ·  ") + target;
    // The same weights can be visible via a registration, a cache and a
    // common folder. Prefer the registration, then a complete installation.
    const auto completeFiles = [](const QJsonObject &row) {
        const int total = row.value("total").toInt();
        return total>0 && total<=512 && row.value("files").toInt(-1)==total;
    };
    const auto priority = [&](const QJsonObject &r) {
        return 2*int(r["registered"].toBool()) + int(completeFiles(r));
    };
    QJsonArray models;
    QHash<QString,int> index;
    const auto found = member(result, "models").toArray();
    for (qsizetype i=0; i<found.size() && i<32; ++i) {
        const auto row=found.at(i).toObject();
        const auto key=field(row,"family") + '\n' + field(row,"name");
        if (!index.contains(key)) {
            index.insert(key,int(models.size()));
            models.append(row);
        } else if (priority(row)>priority(models.at(index[key]).toObject())) {
            models.replace(index[key],row);
        }
    }
    QStringList lines;
    QJsonArray candidates;
    for (qsizetype i = 0; i < models.size() && i < 32; ++i) {
        const QJsonObject row = models.at(i).toObject();
        const QString family = field(row, "family");
        const QString name = field(row, "name");
        const QString label = QStringLiteral("[a-zA-Z0-9. _+\\-]{1,72}");
        if (!target.isEmpty() && family != target)
            return failure(QStringLiteral("Unexpected model family in the search response."));
        if (!exactMatch(family, label) || !exactMatch(name, label))
            continue;
        const bool complete = completeFiles(row);
        const auto service = row["registered"].toBool() ? field(row,"service") : QString{};
        const bool loaded = service=="loaded";
        const auto state = loaded ? QStringLiteral("loaded") :
            !complete ? QStringLiteral("incomplete") :
            service=="stopped" ? QStringLiteral("stopped") : QStringLiteral("installed");
        QString evidence;
        if (loaded) evidence="Loaded";
        else if (state=="stopped") evidence="Installed, service stopped";
        else if (complete) evidence="Installed, running state unverified";
        else evidence="missing or incomplete files";
        if (complete) {
            const int total=row["total"].toInt();
            evidence+=QString("  ·  %1 of %1 files").arg(total);
        }
        if (service=="unknown") evidence+="  ·  Service check failed";
        lines.append(family+"  ·  "+name+"  ·  "+evidence);
        if (complete || loaded)
            candidates.append(QJsonObject{{"family",family},{"name",name},{"availability",state}});
    }
    const QJsonArray runtimes = member(result, "runtimes").toArray();
    if (target.isEmpty() && !runtimes.isEmpty()) {
        QStringList names;
        for (qsizetype i = 0; i < runtimes.size() && i < 24; ++i)
            names.append(runtimes.at(i).toString());
        lines.append(QStringLiteral("Engines found  ·  ") + names.join(QStringLiteral(", ")));
    }
    if (models.isEmpty())
        lines.prepend(QStringLiteral("No %1 files found in the locations checked.")
            .arg(target.isEmpty() ? QStringLiteral("recognized speech model") : target));
    if (member(result, "partial").toBool())
        lines.append(QStringLiteral("Some locations could not be checked."));
    if (!candidates.isEmpty())
        sortText(lines);
    return {{QStringLiteral("server"), server}, {QStringLiteral("detail"), lines.join(QLatin1Char('\n'))},
            {QStringLiteral("candidates"), candidates},
            {QStringLiteral("message"), candidates.isEmpty()
                ? QStringLiteral("No load requested. For a custom location, enter the running server’s settings manually.")
                : QStringLiteral("Choose a model and test the connection. Nothing was started.")}};
}

QJsonObject registered(const QJsonObject &request, const QJsonObject &observation)
{
    const bool automatic = member(observation, "automatic").toBool();
    const bool exists = member(observation, "registered").toBool();
    const QString engine = field(request, "engine");
    const QString model = field(request, "model");
    if (!exists) {
        if (automatic && engine == QStringLiteral("fish_omni") && model == QStringLiteral("drama-3"))
            return {{QStringLiteral("port"), 8091}, {QStringLiteral("automatic"), true}};
        QJsonObject result = failure(QStringLiteral("No managed speech service is registered. Enter the port of an existing speech server or ask the host owner to register a startup service."));
        result.insert(QStringLiteral("server"), QStringLiteral("Host reached. Automatic loading is unavailable."));
        return result;
    }
    const QString unavailable = QStringLiteral("The host’s private service settings could not be verified.");
    if (!member(observation, "verified").toBool())
        return failure(unavailable);
    if (engine != field(observation, "engine") || model != field(observation, "model")) {
        QJsonObject result = failure(QStringLiteral("The selected model and engine do not match the host’s registered service. Enter a running server’s port or select its registered model."));
        result.insert(QStringLiteral("server"), QStringLiteral("Host reached. No load requested."));
        return result;
    }
    const int port = member(observation, "port").toInt();
    if (port < 1 || port > 65535)
        return failure(unavailable);
    return {{QStringLiteral("port"), port}};
}

QJsonObject localTest(const QJsonObject &request, const QJsonObject &observation)
{
    if (member(observation, "connection_refused").toBool()) {
        const QString model = field(request, "model");
        const bool installed = member(observation, "installed").toBool();
        return {{QStringLiteral("server"), QStringLiteral("No running service")},
                {QStringLiteral("installed"), installed}, {QStringLiteral("ready"), false},
                {QStringLiteral("error"), installed ? model + QStringLiteral(" is installed but stopped.")
                                                     : QStringLiteral("No speech service accepted the local connection.")}};
    }
    if (!field(observation, "error").isEmpty())
        return failure(field(observation, "error"));
    const QJsonArray ids = member(observation, "ids").toArray();
    if (ids.isEmpty())
        return failure(QStringLiteral("No speech models reported."));
    QStringList publicIds;
    for (qsizetype i = 0; i < ids.size() && i < 3; ++i) {
        QString id = ids.at(i).toString();
        id.remove(QRegularExpression(QStringLiteral("[^a-zA-Z0-9_./ -]")));
        publicIds.append(id.left(45));
    }
    const QString server = QStringLiteral("HTTP 200 OK · Models: ") + publicIds.join(QStringLiteral(", "));
    const QString engine = field(request, "engine");
    QString served = field(request, "model");
    const QJsonObject hosted = {{QStringLiteral("elevenlabs"), QStringLiteral("ElevenLabs")},
        {QStringLiteral("fish"), QStringLiteral("Fish Audio Online")}, {QStringLiteral("polly"), QStringLiteral("polly")},
        {QStringLiteral("openai"), QStringLiteral("openai")}, {QStringLiteral("azure"), QStringLiteral("azure")},
        {QStringLiteral("google"), QStringLiteral("google")}};
    QString error;
    if (hosted.contains(engine))
        error = QStringLiteral("Engine mismatch. Choose self-hosted Fish for Drama 3 or Online service for %1.")
            .arg(hosted.value(engine).toString());
    if (served == QStringLiteral("drama-3") && engine == QStringLiteral("fish_omni") &&
        !ids.contains(served) && ids.contains(QStringLiteral("fishaudio/drama-3")))
        served = QStringLiteral("fishaudio/drama-3");
    if (error.isEmpty() && !ids.contains(served))
        error = QStringLiteral("The selected model was not reported.");
    if (!error.isEmpty())
        return {{QStringLiteral("error"), error}, {QStringLiteral("server"), server}};
    const bool drama = field(request, "model") == QStringLiteral("drama-3");
    if (drama && engine != QStringLiteral("fish_omni"))
        return failure(QStringLiteral("Wrong engine. Select self-hosted Fish Audio for Drama 3."));
    if (engine != QStringLiteral("compatible") && !(drama && engine == QStringLiteral("fish_omni")))
        return failure(QStringLiteral("Unsupported self-hosted engine."));
    if (engine == QStringLiteral("fish_omni") && !member(observation, "healthy").toBool())
        return failure(QStringLiteral("The local speech service did not pass its health check."));
    return {{QStringLiteral("ready"), true}, {QStringLiteral("server"), server},
            {QStringLiteral("served_id"), served}};
}


struct LocalResponse {
    QByteArray data;
    QNetworkReply::NetworkError error = QNetworkReply::NoError;
    int status = 0;
    bool oversize = false;
    bool timeout = false;
};

LocalResponse getLoopback(int port, const QString &path, int milliseconds)
{
    constexpr qint64 limit = 36 * 1024 * 1024;
    QUrl url;
    url.setScheme(QStringLiteral("http"));
    url.setHost(QStringLiteral("127.0.0.1"));
    url.setPort(port);
    url.setPath(path);
    QNetworkRequest request(url);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    QNetworkAccessManager network;
    network.setProxy(QNetworkProxy(QNetworkProxy::NoProxy));
    QNetworkReply *reply = network.get(request);
    reply->setReadBufferSize(65536);

    LocalResponse result;
    QEventLoop loop;
    QTimer timer;
    timer.setSingleShot(true);
    auto read = [&] {
        if (result.oversize)
            return;
        result.data.append(reply->read(limit + 1 - result.data.size()));
        if (result.data.size() > limit) {
            result.oversize = true;
            reply->abort();
        }
    };
    QObject::connect(reply, &QIODevice::readyRead, &loop, read);
    QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    QObject::connect(&timer, &QTimer::timeout, &loop, [&] {
        result.timeout = true;
        reply->abort();
        loop.quit();
    });
    if (!reply->isFinished()) {
        timer.start(milliseconds);
        loop.exec(QEventLoop::ExcludeUserInputEvents);
    }
    timer.stop();
    if (!result.timeout)
        read();
    result.error = reply->error();
    result.status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    return result;
}

QJsonObject observeLocalService(const QJsonObject &request, int timeout)
{
    const int port = member(request, "port").toInt();
    if (port < 1 || port > 65535)
        return failure(QStringLiteral("Choose a speech server port from 1 to 65535."));
    if (!QCoreApplication::instance())
        return failure(QStringLiteral("Use the Studio event loop to check the local speech service."));
    const LocalResponse models = getLoopback(port, QStringLiteral("/v1/models"), timeout);
    if (models.error == QNetworkReply::ConnectionRefusedError)
        return {{QStringLiteral("connection_refused"), true}};
    if (models.oversize)
        return failure(QStringLiteral("The provider response was too large."));
    if (models.timeout || models.error != QNetworkReply::NoError || models.status != 200)
        return failure(QStringLiteral("The local speech service did not respond to its model inventory request."));
    QJsonParseError parse;
    const QJsonDocument document = QJsonDocument::fromJson(models.data, &parse);
    const QJsonValue values = member(document.object(), "data");
    if (parse.error != QJsonParseError::NoError || !values.isArray())
        return failure(QStringLiteral("Invalid speech model inventory."));
    QJsonArray ids;
    for (const QJsonValue &row : values.toArray()) {
        if (!row.isObject())
            return failure(QStringLiteral("Invalid speech model inventory."));
        ids.append(field(row.toObject(), "id"));
    }
    QJsonObject observation{{QStringLiteral("ids"), ids}};
    if (field(request, "engine") == QStringLiteral("fish_omni")) {
        const QString model = field(request, "model");
        const bool supported = model == QStringLiteral("drama-3") &&
            (ids.contains(model) || ids.contains(QStringLiteral("fishaudio/drama-3")));
        if (supported) {
            const LocalResponse health = getLoopback(port, QStringLiteral("/health"), qMin(timeout,4000));
            observation.insert(QStringLiteral("healthy"), health.error == QNetworkReply::NoError &&
                health.status >= 200 && health.status < 300 && !health.oversize && !health.timeout);
        }
    }
    return observation;
}

} // namespace

QJsonObject discover(const QJsonObject &request, const QJsonObject &registration)
{
    const QString action = field(request, "action");
    const QJsonValue observation = member(request, "observation");
    if (action == QStringLiteral("registered")) {
        if (!observation.isObject())
            return failure(QStringLiteral("Supply a verified local service registration."));
        return registered(request, observation.toObject());
    }
    if (action == QStringLiteral("test")) {
        const QString transport = field(request, "transport");
        if (!transport.isEmpty() && transport != QStringLiteral("local"))
            return failure(QStringLiteral("The service check requires local transport."));
        return localTest(request, observation.isObject() ? observation.toObject() : observeLocalService(request));
    }
    if (!action.isEmpty() && action != QStringLiteral("discover"))
        return failure(QStringLiteral("Unsupported discovery action."));
    static const QSet<QString> families = {QStringLiteral("Fish Audio"), QStringLiteral("Qwen TTS"),
        QStringLiteral("MOSS-TTS"), QStringLiteral("Chatterbox"), QStringLiteral("CosyVoice"),
        QStringLiteral("Dia2"), QStringLiteral("IndexTTS"), QStringLiteral("Kokoro"),
        QStringLiteral("F5-TTS"), QStringLiteral("Voxtral TTS"), QStringLiteral("Breeze TTS"),
        QStringLiteral("Ming TTS")};
    const QString family = field(request, "family");
    if (!family.isEmpty() && !families.contains(family))
        return failure(QStringLiteral("Choose an available model family."));
    const QString transport = field(request, "transport");
    if (!transport.isEmpty() && transport != QStringLiteral("local"))
        return failure(QStringLiteral("Search is available for computers only."));
    return presentInventory(observation.isObject() ? observation.toObject() : inventory(family,registration), family);
}

} // namespace dm::speech
