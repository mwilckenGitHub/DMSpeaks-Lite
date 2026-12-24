#include "name_recovery.h"
#include "race_pack.h"
#include "personal.h"
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDataStream>
#include <QJsonArray>
#include <QJsonDocument>
#include <QProcess>
#include <QRegularExpression>
#include <stdexcept>

namespace lite::recovery {
namespace {
void require(bool ok,const char *msg) {
    if (!ok) throw std::runtime_error(msg);
}
QByteArray hash(const QByteArray &bytes) {
    return QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex();
}
constexpr int maxFrames=48000*180;
QByteArray decodeOgg(const QByteArray &encoded,qint64 frames);
void validate(const Plan &p) {
    require(p.frames>0 && p.frames<=maxFrames && !p.parts.isEmpty(),"Invalid recording size or empty placement.");
    int last=0;
    for (const auto &s:p.parts) {
        require(s.begin>=last && s.begin<s.end && s.end<=p.frames,"Name cuts overlap or exceed the recording.");
        require(s.phrase.count("Adventurer")==1,"Missing or ambiguous name in phrase.");
        last=s.end;
    }
}
}
QStringList Plan::requests(const QString &pronunciation) const {
    validate(*this);
    const auto name=pronunciation.trimmed();
    require(!name.isEmpty() && name.size()<=80 && !name.contains(QChar::Null) &&
            !name.contains('$') && !name.contains("{{") && !name.contains("}}"),"Invalid pronunciation.");
    QStringList result;
    for (auto s:parts) result.append(s.phrase.replace("Adventurer",name));
    return result;
}
QByteArray Plan::decode(Library &lib,const Line &row) const {
    validate(*this);
    require(row.id==line && npc==row.npc && quest==row.quest && stage==row.stage && !row.hasSlot("n"),
            "The selected dialogue has changed.");
    const auto encoded=lib.ogg(row,clip);
    require(hash(encoded)==digest,"The placement belongs to a different recording.");
    return decodeOgg(encoded,frames);
}
namespace {
QByteArray decodeOgg(const QByteArray &encoded,qint64 frames) {
    require(frames>0 && frames<=maxFrames,"Invalid Ogg duration.");
    // libvorbis begins with a short block. Decode both padding regions, then
    // discard the initial half-block and use the Ogg granule as the exact end.
    // Automatic trimming on non-seekable input can lose the end of short names.
    require(personal::frames(encoded)==frames,"The recording length has changed.");
    const qsizetype first=27+quint8(encoded.at(26));
    const int power=quint8(encoded.at(first+28)) & 15;
    require(power>=6 && power<=13,"Invalid Vorbis block size.");
    const qsizetype leadBytes=1<<power; // half a block, two bytes per sample
    QProcess ff;
#ifdef Q_OS_WIN
    const QString program=QCoreApplication::applicationDirPath()+"/ffmpeg.exe";
#else
    const QString program="/usr/bin/ffmpeg";
#endif
    ff.start(program,{"-nostdin","-v","error","-protocol_whitelist","pipe","-flags2","+skip_manual","-f","ogg","-i","pipe:0",
                       "-t","181","-vn","-ar","48000","-ac","1","-f","s16le","pipe:1"});
    require(ff.waitForStarted() && ff.write(encoded)==encoded.size(),"Could not start Vorbis decoder.");
    ff.closeWriteChannel();
    if (!ff.waitForFinished(30000)) {
        ff.kill();ff.waitForFinished();
        throw std::runtime_error("Vorbis decoder timed out.");
    }
    auto pcm=ff.readAllStandardOutput();
    require(ff.exitStatus()==QProcess::NormalExit && !ff.exitCode() &&
            ff.readAllStandardError().isEmpty() && pcm.size()>=leadBytes+2*frames &&
            pcm.size()<=leadBytes+2*frames+16384,"Wrong number of decoded samples.");
    return pcm.mid(leadBytes,2*frames);
}
}

QByteArray decodeStock(const QByteArray &encoded) {
    return decodeOgg(encoded,personal::frames(encoded));
}
QByteArray Plan::render(const QByteArray &stock,const QHash<int,QByteArray> &phrases) const {
    validate(*this);
    require(hash(stock)==digest,"The placement belongs to a different recording.");
    require(phrases.size()==parts.size(),"Missing name phrases.");
    QList<QByteArray> chunks;
    for(int i=1;i<=parts.size();++i) {
        const auto bytes=phrases.value(i);
        chunks.append(decodeOgg(bytes,personal::frames(bytes)));
    }
    const auto pcm=assemble(decodeOgg(stock,frames),chunks);
    const auto result=personal::encode(wav(pcm));
    require(personal::frames(result)==pcm.size()/2,"Edited recording length changed.");
    return result;
}

QByteArray Plan::assemble(const QByteArray &original,const QList<QByteArray> &phrases) const {
    validate(*this);
    require(original.size()==2*frames && phrases.size()==parts.size(),"Incomplete name edit.");
    QByteArray out;
    qsizetype last=0;
    for (qsizetype i=0;i<parts.size();++i) {
        const auto &phrase=phrases.at(i);
        const auto &s=parts.at(i);
        require(!phrase.isEmpty() && phrase.size()%2==0 && phrase.size()<=2*maxFrames,"Invalid phrase audio.");
        out.append(original.constData()+last,2*s.begin-last);
        out.append(phrase);
        last=2*s.end;
    }
    out.append(original.constData()+last,original.size()-last);
    require(out.size()<=2*maxFrames,"Edited clip exceeds three minutes.");
    return out;
}
QByteArray wav(const QByteArray &pcm) {
    require(!pcm.isEmpty() && pcm.size()<=2*maxFrames && pcm.size()%2==0,"Invalid PCM.");
    QByteArray header;
    QDataStream stream(&header,QIODevice::WriteOnly);
    stream.setByteOrder(QDataStream::LittleEndian);
    stream.writeRawData("RIFF",4);stream<<quint32(36+pcm.size());
    stream.writeRawData("WAVEfmt ",8);
    stream<<quint32(16)<<quint16(1)<<quint16(1)<<quint32(48000)<<quint32(96000)<<quint16(2)<<quint16(16);
    stream.writeRawData("data",4);stream<<quint32(pcm.size());
    return header+pcm;
}
QHash<QString,Plan> load(const QByteArray &data,const Library &lib) {
    require(hash(data)==mapHash,
            "Unverified placement map.");
    const auto map=QJsonDocument::fromJson(data).object();
    require(map["format"]=="dmspeaks.name-recovery.1","Unknown placement format.");
    const auto candidates=map["lines"].toObject(),held=map["held"].toObject();
    static const QRegularExpression markers("\\$[nN]");
    QHash<QString,Plan> plans;
    int skipped=0;
    for(const auto &row:lib.lines) {
        const auto id=row.id;
        const auto n=row.text.count(markers);
        if(!n || row.hasSlot("n")) continue;
        if(held.contains(id)) {++skipped;continue;}
        const auto record=candidates[id].toObject();
        const auto clips=record["clips"].toArray();
        require(clips.size()==1 && n==record["mentions"].toInt() && !plans.contains(id),"Unexpected placement count.");
        const auto c=clips[0].toObject();
        Plan p{id,row.npc,row.quest,row.stage,record["voice"].toString(),c["number"].toInt(),c["frames"].toInt(),
               c["sha256"].toString().toLatin1(),{}};
        // With independent gender endings the name stays at the same
        // sample span on the shorter shared opening. Keep legacy plans intact.
        if(row.catalogPin==racepack::pairedCatalog) {
            if(id=="5213") {
                require(p.clip==1 && p.digest=="95807a90b09a6e48e045fab410cad8c76cac289d13bbb351ffc0d1d1d7c7b0ef", "Unexpected source for 5213.");
                p.frames=1879678;
                p.digest="260b9df4ac1b7e751161dfc18c0fa6073f74bf3438827a3f31acfa72549da6a2";
            }
            if(id=="5333") {
                require(p.clip==1 && p.digest=="ef4a9bc9e419ee0e66ae778a0721148143cd7f516c5747ee6f6b2a29d5dc3cf4", "Unexpected source for 5333.");
                p.frames=1737641;
                p.digest="955cba23d45293c9fcf443d897ab8ea325e729f5f2e1ed0760b6413a2ae6c3a3";
            }
        }
        require(p.npc==record["npc"] && p.quest==record["quest"] && p.stage==record["stage"] &&
                !p.voice.isEmpty() && p.clip>0 && p.clip<=row.durations.size(),"Unexpected dialogue identity.");
        int used=0;
        for(const auto &step:row.order) if(step.key.isEmpty() && step.fallback==p.clip) ++used;
        require(used==1,"Clip is missing or reused in this sequence.");
        for(auto item:c["spans"].toArray()) {
            const auto s=item.toObject();
            p.parts.append(Span{s["start"].toInt(-1),s["end"].toInt(-1),s["phrase"].toString()});
        }
        require(p.parts.size()==n,"Missing repeat of this name.");
        validate(p);
        plans.insert(id,p);
    }
    require(plans.size()==candidates.size() && skipped==held.size(),"Catalog coverage changed.");
    return plans;
}

void attach(Library &lib) {
    if (!lib.retakeCatalog) return;
    QFile input(":/names.json");
    require(input.open(QFile::ReadOnly),"Reinstall Lite to recover the name map.");
    const auto plans=load(input.readAll(),lib);
    for(auto &line:lib.lines) {
        auto it=plans.constFind(line.id);
        if(it!=plans.cend()) line.recovered=std::make_shared<const Plan>(it.value());
    }
}
}
