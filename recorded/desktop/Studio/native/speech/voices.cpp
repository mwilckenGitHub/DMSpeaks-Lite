#include "voices.h"
#include "normalize.h"
#include "connection_limits.h"
#include <QSet>
#include <algorithm>
#include <utility>

#include <QFile>
#include <QProcess>
#include <QRegularExpression>
#include <QTemporaryDir>

namespace dm::installed {
namespace {
QByteArray ffmpeg(const QStringList &args, const QByteArray &input = {},
                  const QString &dir = {}, bool inventory = false)
{
    QProcess p;
    if (!dir.isEmpty()) p.setWorkingDirectory(dir);
    p.start("ffmpeg", args);
    if (!p.waitForStarted(5000)) throw std::runtime_error("FFmpeg unavailable.");
    if (!input.isEmpty()) p.write(input);
    p.closeWriteChannel();
    if (!p.waitForFinished(inventory ? 6000 : 90000)) {
        p.kill();
        p.waitForFinished();
        throw std::runtime_error("FFmpeg timed out.");
    }
    // Flite stops the graph immediately after reporting the voice list on stderr.
    if (inventory) return p.readAllStandardError();
    if (p.exitStatus()!=QProcess::NormalExit || p.exitCode())
        throw std::runtime_error("Could not render this voice. Check its installation and refresh the list.");
    return p.readAllStandardOutput();
}

QByteArray flite(const QString &id, const QString &line)
{
    QTemporaryDir folder;
    if (!folder.isValid()) throw std::runtime_error("Could not create a temporary voice folder.");
    QFile text(folder.filePath("reading.txt"));
    const auto utf8 = line.toUtf8();
    if (!text.open(QIODevice::WriteOnly) || text.write(utf8)!=utf8.size() || !text.flush())
        throw std::runtime_error("Could not prepare this line.");
    text.close();
    return ffmpeg({"-nostdin","-v","error","-f","lavfi","-i",
                   "flite=textfile=reading.txt:voice=" + id,"-f","wav","pipe:1"}, {}, folder.path());
}

Voices fliteVoices()
{
    const auto log = QString::fromUtf8(ffmpeg({"-nostdin","-hide_banner","-f","lavfi","-i",
                             "flite=list_voices=1","-f","null","-"}, {}, {}, true));
    static const QRegularExpression row(R"(^\[Parsed_flite_[^\]]+\]\s+([A-Za-z0-9_]+)\s*$)",
                                        QRegularExpression::MultilineOption);
    Voices result;
    auto matches = row.globalMatch(log);
    while (matches.hasNext()) {
        const auto id = matches.next().captured(1);
        result.append(Voice{"flite/"+id, "Flite · "+id+" (English)",
                            [id](const QString &text){return flite(id,text);}});
    }
    return result;
}

struct Style { QString id, label, filter; };
const QList<Style> styles{
    {"natural", "Original voice", {}},
    {"terminal", "1970s · Talking terminal", "highpass=f=310,lowpass=f=2800,aresample=8000,acrusher=bits=8:mix=0.65"},
    {"micro", "1980s · Home computer", "asetrate=24000,aresample=11025,lowpass=f=4100,acrusher=bits=6:mix=0.72"}
};

QJsonObject error(const QString &message) { return {{"error",message}}; }
}

QJsonObject handle(const QJsonObject &req, QByteArray *liteSource)
{
    const QString action = req.value("action").toString();
    if (req.value("engine")!="installed" || req.value("transport")!="local" ||
        (action!="voices" && action!="test" && action!="generate"))
        return error("Installed voices run on this computer only.");
    const auto id = req.value("voice").toString();
    const auto text = req.value("text").toString();
    if (action=="generate") {
        if (id.trimmed().isEmpty()) return error("Select a voice.");
        speech::speedRatio(req.value("tempo").toString());
        const auto clean = text.trimmed();
        if (clean.isEmpty() || !text.isValidUtf16() || clean.toUcs4().size()>4500 ||
            text.contains(u'$') || text.contains(QChar::Null) || text.contains("{{") || text.contains("}}"))
            return error("Resolve all delimiters before generating speech.");
    }
    std::unique_ptr<System> system;
    Voices bank;
    QJsonArray unavailable;
    try {
        system = openSystem();
        bank = system->voices();
    } catch (const std::runtime_error &) { unavailable.append("system voices"); }
    try { bank.append(fliteVoices()); }
    catch (const std::runtime_error &) { unavailable.append("Flite"); }
    if (bank.isEmpty())
        return error("No local voices found. Check Windows speech voices, macOS voices, eSpeak NG or FFmpeg with Flite.");
    if (action=="voices") {
        QJsonArray voices, effects;
        QSet<QString> seen;
        for (const auto &v : std::as_const(bank)) {
            if (!seen.contains(v.id)) voices.append(QJsonObject{{"id",v.id},{"label",v.label}});
            seen.insert(v.id);
        }
        for (const auto &s : styles) effects.append(QJsonObject{{"id",s.id},{"label",s.label}});
        return {{"voices",voices},{"styles",effects},{"unavailable",unavailable}};
    }
    const auto voice = std::find_if(bank.cbegin(), bank.cend(), [&](const Voice &v){return id==v.id;});
    if (voice==bank.cend()) return error("This voice is unavailable. Refresh the list and select an installed voice.");
    const auto styleId = req.contains("style") ? req.value("style").toString() : QString("natural");
    const auto style = std::find_if(styles.cbegin(),styles.cend(),[&](const Style &s){return s.id==styleId;});
    if (style==styles.cend()) return error("Choose a listed voice style.");
    if (action=="test") return {{"ready",true},{"server",voice->label},{"message","Voice available on this computer."}};

    auto wav = voice->render(text);
    if (!style->filter.isEmpty())
        wav = ffmpeg({"-nostdin","-v","error","-protocol_whitelist","pipe","-f","wav","-i","pipe:0",
                      "-af","aresample=22050,"+style->filter,"-f","wav","pipe:1"}, wav);
    if (liteSource) {
        if (req.value("tempo") != "1/1") return error("Lite needs original speed.");
        if (!wav.startsWith("RIFF")) return error("No usable provider audio.");
        *liteSource = std::move(wav);
        return {};
    }
    const QJsonObject input{{"engine","installed"},{"model",id.section('/',0,0)},{"voice",id},
                            {"text",text},{"tempo",req.value("tempo")}};
    auto take = speech::normalizeLine(wav, {}, input, "Installed · "+voice->label);
    take.receipt["style"] = styleId;
    take.receipt["voice_label"] = voice->label;
    QJsonObject result{{"audio",QString::fromLatin1(take.pacedWav.toBase64())},{"receipt",take.receipt}};
    if (req.value("keep_native").toBool()) result["native"] = QString::fromLatin1(wav.toBase64());
    return result;
}
} // namespace dm::installed
