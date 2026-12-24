#include "studio_verify.h"
#include "speech_join.h"

#include <QCryptographicHash>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QHash>
#include <QLocale>
#include <QJsonDocument>
#include <QProcess>
#include <QRegularExpression>
#include <QtEndian>
#include <limits>

namespace dm::studio_verify {
namespace {
void require(bool ok, const char *reason) {
    if (!ok) throw Failure(reason);
}

template<class T> T little(const QByteArray &b, qsizetype offset) {
    require(offset >= 0 && offset <= b.size() - qsizetype(sizeof(T)), "truncated audio");
    return qFromLittleEndian<T>(b.constData() + offset);
}

QString digest(const QByteArray &b) {
    return QString::fromLatin1(QCryptographicHash::hash(b, QCryptographicHash::Sha256).toHex());
}

QFileInfo child(const QDir &dir, const QString &name) {
    require(!name.isEmpty() && name != "." && name != ".." && !name.contains('/') &&
            !name.contains('\\') && !name.contains(':') && !name.contains(QChar::Null), "invalid filename");
    const QFileInfo fi(dir, name);
    require(!fi.isSymLink(), "linked source");
    return fi;
}

QByteArray read(const QDir &dir, const QString &name) {
    const auto path = child(dir, name);
    QFile f(path.filePath());
    require(path.isFile() && f.open(QIODevice::ReadOnly), "missing file");
    QByteArray bytes = f.readAll();
    require(f.error() == QFileDevice::NoError && bytes.size() == f.size(), "read failure");
    return bytes;
}

QJsonObject metadata(const QDir &d, const QString &file) {
    const auto json = QJsonDocument::fromJson(read(d, file));
    require(json.isObject(), "invalid metadata");
    return json.object();
}

qsizetype frames(QJsonValue v) {
    const qint64 n = v.toInteger(-1);
    require(n >= 0 && n <= std::numeric_limits<qsizetype>::max()/2, "invalid frame offset");
    return qsizetype(n);
}

double speed(const QString &tempo) {
    static const QRegularExpression rx("\\A[0-9]+(?:[/.][0-9]+)?\\z");
    require(tempo.size() <= 16 && rx.match(tempo).hasMatch(), "invalid speed");
    const auto terms = tempo.split('/');
    const double n = terms.at(0).toDouble();
    const double d = terms.size() == 1 ? 1 : terms.at(1).toDouble();
    require(d > 0 && n/d >= 0.5 && n/d <= 2, "speed out of range");
    return n/d;
}

QString firstWord(QJsonValue text) {
    return text.toString().simplified().section(' ', 0, 0);
}

// No shell. Input stays in memory, including native files with non-PCM source audio.
QByteArray ffmpeg(const QByteArray &input, QStringList args, bool wav = true) {
    QStringList command{"-loglevel","error","-nostdin"};
    if (wav) command << "-f" << "wav";
    command << "-i" << "pipe:0" << args << "pipe:1";
    QProcess process;
    process.start("ffmpeg", command);
    require(process.waitForStarted(), "ffmpeg launch");
    require(process.write(input) == input.size(), "ffmpeg input");
    process.closeWriteChannel();
    if (!process.waitForFinished(45000)) {
        process.kill();
        process.waitForFinished();
        throw Failure("ffmpeg timeout");
    }
    require(process.exitStatus() == QProcess::NormalExit && process.exitCode() == 0, "ffmpeg failed");
    return process.readAllStandardOutput();
}

QString extension(const QString &format) {
    if (format == "Ogg Vorbis") return ".ogg";
    if (format == "FLAC") return ".flac";
    if (format == "MP3") return ".mp3";
    if (format == "WAV") return ".wav";
    throw Failure("unsupported delivery");
}

void verifyDelivery(const QByteArray &wav, const QByteArray &data, const QByteArray &delivery,
                    const Settings &settings) {
    if (settings.format == "Ogg Vorbis") {
        const auto actual = vorbis(delivery);
        const auto copy = ffmpeg(wav, {"-threads","1","-c:a","libvorbis","-q:a",
                                      QString::number(settings.quality),"-f","ogg"});
        require(actual.granule == quint64(data.size()/2) && actual == vorbis(copy), "packet mismatch");
    } else if (settings.format == "MP3") {
        const auto copy = ffmpeg(wav, {"-threads","1","-c:a","libmp3lame","-b:a",
                                      QString::number(settings.bitrateKbps)+"k","-write_xing","0","-f","mp3"});
        require(copy == delivery, "MP3 re-encode mismatch");
    } else if (settings.format == "FLAC") {
        require(ffmpeg(delivery, {"-f","s16le"}, false) == data, "FLAC mismatch");
    } else {
        require(delivery == wav, "WAV mismatch");
    }
}

QJsonObject deliveryOnly(const QDir &dir, const QJsonObject &doc,
                         const QJsonArray &clips, const QString &ext) {
    QDirIterator it(dir.absolutePath(), {"*.wav"}, QDir::Files | QDir::Hidden,
                    QDirIterator::Subdirectories);
    require(ext != ".wav" && doc.contains("master") && doc["master"].toString().isEmpty() &&
            !it.hasNext(), "retention");
    for (const auto &entry : clips) {
        const auto c = entry.toObject();
        const QString file = c["file"].toString();
        require(c.contains("master") && c["master"].toString().isEmpty() && file.endsWith(ext) &&
                digest(read(dir, file)) == c["delivery_sha256"].toString(), "delivery changed");
    }
    const auto counts = doc["verified_before_cleanup"].toObject();
    require(counts["pairs"].toInteger(0) == clips.size() &&
            (!clips.isEmpty() || doc["clip_edit"].toObject()["count"].toInt() > 0), "unverified clips");
    for (auto value : counts) require(value.toInteger(-1) >= 0, "bad verification count");
    return counts;
}

void increment(QJsonObject &counts, const QString &key) {
    counts.insert(key, counts.value(key).toInt()+1);
}

struct Take {
    QJsonObject receipt;
    QByteArray pcm;
};

QHash<QString, Take> readTakes(const QDir &dir, const QString &tempo, double ratio) {
    const QDir takes(child(dir, "takes").filePath());
    require(takes.exists() && takes.isReadable(), "missing takes");
    QHash<QString, Take> originals;
    for (const auto &info : takes.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot)) {
        require(!info.isSymLink(), "linked take");
        const QDir d(info.filePath());
        const auto rc = metadata(d, "receipt.json");
        const auto raw = read(d, "native.wav");
        const auto wav = read(d, "audio.wav");
        require(firstWord(rc["tempo"]) == tempo && rc["native_sha256"] == digest(raw) &&
                rc["paced_master"].toObject()["sha256"] == digest(wav), "receipt");
        QStringList args{"-vn"};
        if (ratio != 1) args << "-af" << "atempo="+QString::number(ratio,'g',QLocale::FloatingPointShortest);
        args << "-ar" << "48000" << "-ac" << "1" << "-t" << "181" << "-f" << "s16le";
        const auto pcm = pcm16(wav);
        require(ffmpeg(raw, args) == pcm, "pace");
        originals.insert(info.fileName(), Take{rc,pcm});
    }
    require(originals.contains("base"), "missing base take");
    return originals;
}

void verifyOrder(const QJsonObject &doc, const QHash<QString, Take> &takes,
                 const QHash<QString,QByteArray> &fixed) {
    QHash<QString,QJsonObject> narration;
    for (const auto &entry : doc["narration"].toArray()) {
        const QJsonObject n = entry.toObject();
        const QString k = n["id"].toString();
        require(!k.isEmpty() && !narration.contains(k), "duplicate narrator");
        narration.insert(k,n);
    }
    require(doc["order"].isArray(), "missing order");
    QStringList order, spoken;
    qsizetype offset = 0;
    for (const auto &entry : doc["order"].toArray()) {
        const QString k = entry.toString();
        require(fixed.contains(k), "missing clip");
        order << k;
        if (narration.contains(k)) {
            require(frames(narration.value(k)["frame"]) == offset, "misplaced narration");
        } else {
            offset += fixed.value(k).size()/2;
            spoken << k;
        }
    }
    for (auto it = narration.cbegin(); it != narration.cend(); ++it) {
        const auto &k=it.key();
        const auto &n=it.value();
        const auto original=takes.value(k);
        const auto &rc=original.receipt;
        require(rc["voice"] == "enter-world-human" && n["voice"] == rc["voice"] &&
                rc["reference_sha256"].isString() && n["reference_sha256"] == rc["reference_sha256"] &&
                rc["text"].isString() && n["text"] == rc["text"] && fixed.contains(k) &&
                fixed.value(k) == original.pcm && order.count(k) == int(!n["pending"].toBool()),
                "narrator mismatch");
    }
    const QByteArray base = takes.value("base").pcm;
    qsizetype pos = 0;
    const auto edit = doc["clip_edit"].toObject();
    if (!edit.isEmpty()) {
        QStringList keys;
        for (const auto &entry : edit["spans"].toArray()) {
            const auto span = entry.toObject();
            const auto end = frames(span["stop"]);
            require(pos == frames(span["start"]) && end > pos && end <= base.size()/2,
                    "edited gap or overlap");
            if (span.contains("key")) {
                const QString k = span["key"].toString();
                keys << k;
                if (!span["replacement"].toBool())
                    require(fixed.value(k) == base.mid(pos*2,(end-pos)*2), "edited base changed");
            }
            pos = end;
        }
        require(keys == spoken, "edited order");
    } else {
        for (const auto &k : spoken) {
            const auto part = fixed.value(k);
            require(base.mid(pos*2,part.size()) == part, "gap or overlap");
            pos += part.size()/2;
        }
    }
    require(pos == base.size()/2, "incomplete base");
}
} // namespace

MonoAudio readMonoWav(const QByteArray &wav) {
    require(wav.size()>=12 && wav.startsWith("RIFF") && wav.mid(8,4)=="WAVE", "RIFF header");
    const auto limit = qsizetype(little<quint32>(wav,4))+8;
    require(limit <= wav.size(), "truncated WAV");
    quint32 rate = 0;
    for (qsizetype pos=12; pos+8<=limit; ) {
        const auto id = wav.mid(pos,4);
        const auto n = qsizetype(little<quint32>(wav,pos+4));
        pos += 8;
        require(n <= limit-pos, "truncated chunk");
        if (id == "fmt ") {
            require(n >= 16 && little<quint16>(wav,pos)==1 && little<quint16>(wav,pos+2)==1 &&
                    little<quint16>(wav,pos+12)==2 &&
                    little<quint16>(wav,pos+14)==16, "format");
            rate = little<quint32>(wav,pos+4);
            require(rate && rate <= std::numeric_limits<quint32>::max()/2 &&
                    little<quint32>(wav,pos+8) == 2*rate, "invalid sample rate");
        } else if (id == "data") {
            require(rate && n > 0 && n%2==0, "invalid PCM length");
            return {rate, wav.mid(pos,n)};
        }
        pos += n + (n & 1);
    }
    throw Failure("missing PCM");
}

QByteArray pcm16(const QByteArray &wav) {
    const auto audio = readMonoWav(wav);
    require(audio.rate == 48000, "format");
    return audio.pcm;
}

QByteArray monoWav(const QByteArray &pcm, quint32 rate) {
    constexpr auto max = std::numeric_limits<quint32>::max();
    require(rate && rate <= max / 2 && !pcm.isEmpty() && pcm.size()%2 == 0 &&
            pcm.size() <= max - 36, "invalid PCM parameters");
    QByteArray result("RIFF");
    result.reserve(44 + pcm.size());
    auto append = [&result](auto value) {
        const auto littleEndian = qToLittleEndian(value);
        result.append(reinterpret_cast<const char *>(&littleEndian), sizeof(littleEndian));
    };
    append(quint32(36 + pcm.size()));
    result.append("WAVEfmt ");
    append(quint32(16));
    append(quint16(1));
    append(quint16(1));
    append(rate);
    append(quint32(2 * rate));
    append(quint16(2));
    append(quint16(16));
    result.append("data");
    append(quint32(pcm.size()));
    result.append(pcm);
    return result;
}

VorbisPackets vorbis(const QByteArray &stream) {
    // Compare logical packets. Page boundaries, stream IDs and page CRCs can vary.
    VorbisPackets result;
    QByteArray pending;
    for (qsizetype pos=0; pos<stream.size(); ) {
        require(stream.size()-pos >= 27 && stream.mid(pos,4)=="OggS" && stream[pos+4]==0,
                "invalid Ogg page");
        result.granule=little<quint64>(stream,pos+6);
        const int count=quint8(stream[pos+26]);
        const auto table=pos+27;
        pos=table+count;
        require(pos<=stream.size(), "truncated Ogg lacing table");
        for (int i=0; i<count; ++i) {
            const int size=quint8(stream[table+i]);
            require(size<=stream.size()-pos, "truncated Ogg packet");
            pending.append(stream.constData()+pos,size);
            pos+=size;
            // A multiple of 255 is terminated by a zero, possibly on the next page.
            if (size<255) {
                result.packets.append(pending);
                pending.clear();
            }
        }
    }
    require(pending.isEmpty() && result.packets.size()>3, "incomplete Vorbis packets");
    const auto &header=result.packets.first();
    require(header.size()>=16 && header.startsWith("\x01vorbis") &&
            header[11]==1 && little<quint32>(header,12)==48000, "Vorbis format");
    return result;
}

QJsonObject validate(const QDir &dir, const Settings &settings) {
    const auto ratio = speed(settings.tempo);
    const auto ext = extension(settings.format);
    const auto doc = metadata(dir,"manifest.json");
    if (ext==".ogg")
        require(digest(read(dir,"Sequence.lua"))==doc["sequence_sha256"].toString(), "lua");
    require(firstWord(doc["tempo"])==settings.tempo &&
            (!doc.contains("delivery") || doc["delivery"]==settings.format), "settings");
    if (ext==".mp3")
        require(doc["bitrate_kbps"].toInt()==settings.bitrateKbps, "bitrate");
    require(doc["clips"].isArray(), "missing clips");
    const auto clips=doc["clips"].toArray();
    if (doc["keep_wav"].isBool() && !doc["keep_wav"].toBool())
        return deliveryOnly(dir,doc,clips,ext);

    const auto originals=readTakes(dir,settings.tempo,ratio);
    QJsonObject counts{{"paced_takes",qint64(originals.size())}};
    QHash<QString,QByteArray> fixed;
    QHash<QString,QJsonObject> defaults;
    for (const auto &entry : clips) {
        const auto c=entry.toObject();
        const auto id=c["id"].toString();
        const auto file=c["file"].toString();
        require(!id.isEmpty() && !fixed.contains(id) && file.endsWith(ext), "clip identity");
        const auto wav=read(dir,c["master"].toString());
        const auto delivery=read(dir,file);
        require(digest(wav)==c["wav_sha256"].toString() &&
                digest(delivery)==c["delivery_sha256"].toString(), "hash");
        const auto data=pcm16(wav);
        const auto source=originals.value(c["source"].toString()).pcm;
        const auto start=frames(c["start"]), stop=frames(c["stop"]);
        require(stop>start && stop<=source.size()/2 && stop-start==frames(c["samples"]), "cut");
        auto expected=source.mid(2*start,2*(stop-start));
        if (c["source"]=="base" && c.contains("marker")) defaults.insert(id,c);
        if (c.contains("blend_ms") || c.contains("blend_base")) {
            const auto key=c["blend_base"].toString();
            const auto base=defaults.value(key);
            const auto ms=c["blend_ms"].toInt();
            require(!base.isEmpty() && c["source"]!="base" && c["marker"]==base["marker"] &&
                    doc["choices"][key].toArray().contains(id) && ms==doc["snapping"]["blend_ms"].toInt(),
                    "blend source");
            expected=join::blendPcm(expected,originals.value("base").pcm,
                                    frames(base["start"]),frames(base["stop"]),ms);
        }
        require(expected==data,"cut");
        verifyDelivery(wav,data,delivery,settings);
        increment(counts,"pairs");
        increment(counts,c["role"]=="narration" ? "narration" : c.contains("marker") ? "infill" : "base");
        fixed.insert(id,data);
    }
    verifyOrder(doc,originals,fixed);
    increment(counts,"records");
    return counts;
}
} // namespace dm::studio_verify
