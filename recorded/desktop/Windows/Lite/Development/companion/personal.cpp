#include "personal.h"
#include "race_pack.h"
#include "name_recovery.h"
#include <QJsonDocument>
#include <QJsonArray>
#include <QCoreApplication>
#include <QFile>
#include <QUuid>
#include <QCryptographicHash>
#include <QDir>
#include <QFileInfo>
#include <QLockFile>
#include <QMap>
#include <QProcess>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QtEndian>
#include <stdexcept>
#ifdef Q_OS_WIN
#include <windows.h>
#endif

namespace lite::personal {
namespace {
void require(bool ok, const char *why) {
    if (!ok) throw std::runtime_error(why);
}
QByteArray sha(const QByteArray &bytes) {
    return QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex();
}
bool linked(const QString &path) {
#ifdef Q_OS_WIN
    const DWORD attr=GetFileAttributesW(reinterpret_cast<LPCWSTR>(QDir::toNativeSeparators(path).utf16()));
    if(attr!=INVALID_FILE_ATTRIBUTES) return (attr&FILE_ATTRIBUTE_REPARSE_POINT)!=0;
    const DWORD error=GetLastError();
    return error!=ERROR_FILE_NOT_FOUND && error!=ERROR_PATH_NOT_FOUND;
#else
    return QFileInfo(path).isSymLink();
#endif
}
QByteArray read(const QString &path) {
    QFile f(path);
    require(!linked(path) && QFileInfo(path).isFile() && f.open(QIODevice::ReadOnly),
        "Cannot read a required file. Select the complete DMSpeaksLiteQuest folder.");
    const QByteArray bytes=f.readAll();
    require(!f.error() && bytes.size()==f.size(),"Could not read the complete file.");
    return bytes;
}
QByteArray resource(const QString &path) {
    QFile f(path);
    require(f.open(QIODevice::ReadOnly),"Reinstall the desktop app to restore its name templates.");
    return f.readAll();
}
QByteArray keyFor(const Identity &player) {
    const QString region=player.region.trimmed().toLower();
    const QString name=player.name.trimmed(), realm=player.realm.trimmed();
    require(QStringList{"us","eu","kr","tw"}.contains(region) && !name.isEmpty() && !realm.isEmpty()
        && !name.contains(QChar::Null) && !realm.contains(QChar::Null),
        "Enter the character name, realm and region exactly as they appear in the game.");
    return (region.toUtf8()+'\0'+name.toUtf8()+'\0'+realm.toUtf8()).toHex();
}

// Obtain the final PCM sample count from the end of this single Vorbis stream.
// A timer based on the WAV size includes headers and can drift at each join.
qint64 frameCount(const QByteArray &data) {
    constexpr auto bad="Expected a complete mono, 48 kHz Ogg Vorbis stream.";
    qsizetype pos=0;
    quint32 serial=0, page=0;
    while (pos<data.size()) {
        const auto *h=data.constData()+pos;
        require(data.size()-pos>=27 && QByteArrayView(h,5)==QByteArrayView("OggS\0",5),bad);
        int n=quint8(h[26]);
        require(data.size()-pos>=27+n,bad);
        int payload=0;
        for(int i=0;i<n;++i) payload+=quint8(h[27+i]);
        pos+=27+n+payload;
        require(pos<=data.size(),bad);
        if(!page) {
            serial=qFromLittleEndian<quint32>(h+14);
            const auto *first=h+27+n;
            require((h[5]&2) && payload>=30 && QByteArrayView(first,7)=="\x01vorbis" &&
                first[11]==1 && qFromLittleEndian<quint32>(first+12)==48000,bad);
        }
        require(qFromLittleEndian<quint32>(h+14)==serial && qFromLittleEndian<quint32>(h+18)==page++,bad);
        if(h[5]&4) {
            const auto frames=qFromLittleEndian<qint64>(h+6);
            require(pos==data.size() && frames>0,bad);
            return frames;
        }
    }
    throw std::runtime_error(bad);
}
QByteArray vorbis(const QByteArray &wav) {
    require(wav.startsWith("RIFF") && wav.mid(8,4)=="WAVE","Preview a complete name first.");
    QProcess encoder;
#ifdef Q_OS_WIN
    const auto program=QCoreApplication::applicationDirPath()+"/ffmpeg.exe";
#else
    const QString program="/usr/bin/ffmpeg";
#endif
    encoder.setStandardErrorFile(QProcess::nullDevice());
    encoder.start(program,{"-v","error","-protocol_whitelist","pipe","-f","wav","-i","pipe:0",
        "-map_metadata","-1","-vn","-ac","1","-ar","48000","-c:a","libvorbis","-q:a","5","-f","ogg","pipe:1"});
    require(encoder.waitForStarted() && encoder.write(wav)==wav.size(),"Cannot start the FFmpeg encoder.");
    encoder.closeWriteChannel();
    if(!encoder.waitForFinished(30000)) {
        encoder.kill(); encoder.waitForFinished();
        throw std::runtime_error("The name encoder timed out.");
    }
    require(encoder.exitStatus()==QProcess::NormalExit && !encoder.exitCode(),"Cannot encode the name as Ogg Vorbis.");
    return encoder.readAllStandardOutput();
}

struct Take { QByteArray digest; qint64 frames; };
using Entries=QMap<QByteArray,Take>; // hex identity, space, original catalog filename
const QByteArray header="\n-- DMSpeaks Lite private names v1\nlocal saved=[=[\n";
constexpr auto currentCatalog="847014d68ce724932b097fabd78b099873928ac65aa8498f2b5aed26da65c502";
// Write only numeric catalog references, never a player's name or pronunciation.
QByteArray verifiedBase(const QByteArray &document,const QByteArray &catalog) {
    const bool traits=racepack::hasTraits(catalog);
    const auto base=document.left(traits?6336:6224);
    require(sha(base)==(traits?"c07c45d33e480e617b9c388e0abf4996e44d1247565a54d72e80bc9a15dff230":"373082e66147e7093003732118edf8762b0c23e8216e705af8ad72f90f7b63fd"),
            "The add-on playback code has changed. No files were replaced.");
    return base;
}
QByteArray playerScript(bool retakes) {
    auto script=resource(":/Personal.lua");
    if(!retakes) return script;
    const auto bytes=resource(":/names.json");
    require(sha(bytes)==recovery::mapHash,"Unexpected name map.");
    const auto rows=QJsonDocument::fromJson(bytes).object()["lines"].toObject();
    QByteArray pairs;
    for(auto it=rows.begin();it!=rows.end();++it) {
        const int n=it.value().toObject()["clips"].toArray().first().toObject()["number"].toInt();
        pairs+="[\""+it.key().toLatin1()+"\"]="+QByteArray::number(n)+",";
    }
    return script.replace("--[[fixed-clips]]",pairs);
}
QByteArray render(const QByteArray &base,const Entries &entries,const QByteArray &script) {
    if(entries.isEmpty()) return base;
    QByteArray document=base+header;
    for(auto it=entries.cbegin();it!=entries.cend();++it)
        document+=it.key()+' '+it->digest+' '+QByteArray::number(it->frames)+'\n';
    return document+"]=]\n"+script;
}
Entries parse(const QByteArray &base,const QByteArray &document,const QByteArray &script) {
    if(document==base) return {};
    constexpr auto conflict="Recorded.lua has other changes. Choose an unchanged Lite installation or restore your backup.";
    require(document.startsWith(base+header),conflict);
    const auto start=base.size()+header.size();
    const auto end=document.indexOf("]=]\n",start);
    require(end>start,conflict);
    static const QRegularExpression row(R"(^((?:[a-f0-9]{2})+ [0-9]+-[1-9][0-9]*\.ogg) ([a-f0-9]{64}) ([1-9][0-9]*)$)");
    Entries result;
    for(auto data:document.mid(start,end-start-1).split('\n')) {
        auto m=row.match(QString::fromLatin1(data));
        const auto key=m.captured(1).toLatin1();
        const auto frames=m.captured(3).toLongLong();
        require(m.hasMatch() && !result.contains(key) && frames>0,conflict);
        result.insert(key,{m.captured(2).toLatin1(),frames});
    }
    // Accept the prior ship's exact template to migrate previously saved names.
    const auto previous=document.mid(end+4);
    const bool legacy=sha(previous)=="8b6ad03fa7427af54e35da530b559f2f94b0cf69b1c73dc9baf2fbcac035ee58";
    require(render(base,result,legacy?previous:script)==document,conflict);
    return result;
}
}

QByteArray encode(const QByteArray &wav) {
    auto audio=vorbis(wav);
    frameCount(audio);
    return audio;
}
qint64 frames(const QByteArray &ogg) { return frameCount(ogg); }

QHash<QString,Clips> installed(const QString &folder,const Identity &player,const QList<Line> &lines) {
    QHash<QString,Clips> out;
    if(folder.isEmpty() || !QFileInfo::exists(folder+"/Recorded.lua")) return out;
    try {
        const auto key=keyFor(player)+' ';
        const auto media=folder+"/Recordings";
        if(linked(folder) || linked(media) || QFileInfo(folder+"/Recorded.lua").size()>4*1024*1024) return {};
        const auto script=read(folder+"/Recorded.lua");
        if(!script.contains(header)) return {};
        const auto catalog=read(folder+"/Catalog.lua");
        const auto pin=sha(catalog);
        const bool modern=pin==currentCatalog || racepack::hasTraits(pin);
        if(!modern && pin!="554026416c35f3e105f8a73c42b15cbe97701d22b98d64e77770564faee6dd0a") return {};
        const auto entries=parse(verifiedBase(script,pin),script,playerScript(modern));
        for(const auto &row:lines) {
            if(!row.canName() || (row.recovered && !modern)) continue;
            QList<int> slotsNeeded;
            if(row.recovered) slotsNeeded<<row.recovered->clip;
            for(const auto &step:row.order) if(step.key=="n") slotsNeeded<<step.fallback;
            Clips clips;
            for(int i:slotsNeeded) {
                auto it=entries.constFind(key+row.file(i).toLatin1());
                if(it==entries.cend()) break;
                try {
                    const auto file=media+"/Name-"+QString::fromLatin1(it->digest)+".ogg";
                    if(QFileInfo(file).size()>16*1024*1024) break;
                    auto bytes=read(file);
                    if(sha(bytes)!=it->digest || frames(bytes)!=it->frames) break;
                    clips.insert(i,bytes);
                } catch(...) {break;}
            }
            if(!clips.isEmpty() && clips.size()==slotsNeeded.size() &&
               row.matchesInstalledSequence(catalog,pin,player.traits)) out.insert(row.id,clips);
        }
    } catch(...) {return {};}
    return out;
}

Result update(const QString &folder,const Identity &player,const Line &line,const Clips &clips) {
    const auto key=keyFor(player)+' ';
    const QString media=folder+"/Recordings", script=folder+"/Recorded.lua";
    const auto client=QDir::cleanPath(folder+"/../../..");
    for(const auto &dir:{client,client+"/Interface",client+"/Interface/AddOns",folder,media})
        require(QFileInfo(dir).isDir() && !linked(dir),"Choose the original WoW client folder.");
    require(QDir(folder).dirName()=="DMSpeaksLiteQuest","Choose the installed Lite add-on.");
    QLockFile lock(folder+"/.personal.lock");
    lock.setStaleLockTime(0);
    require(lock.tryLock(),"Another copy of Lite is updating this game.");
    const auto catalog=read(folder+"/Catalog.lua");
    const auto catalogHash=sha(catalog);
    require(catalogHash=="554026416c35f3e105f8a73c42b15cbe97701d22b98d64e77770564faee6dd0a" ||
            (catalogHash==currentCatalog || racepack::hasTraits(catalogHash)),
            "This name needs the matching recorded edition.");
    // Restoring a name removes its placements, so the same sequence check
    // must run before either kind of change to the installed game.
    require(line.matchesInstalledSequence(catalog,catalogHash,player.traits),
            "The installed dialogue differs from this preview. Open the matching recording pack before changing names.");
    const auto document=read(script);
    const auto base=verifiedBase(document,catalogHash);
    const auto overlay=playerScript((catalogHash==currentCatalog || racepack::hasTraits(catalogHash)));
    auto entries=parse(base,document,overlay);
    const auto before=entries;
    QSet<int> slotsNeeded;
    for(const auto &step:line.order) if(step.key=="n") slotsNeeded.insert(step.fallback);
    if (line.recovered) {
        const auto &p=*line.recovered;
        require(slotsNeeded.isEmpty() && p.line==line.id && (catalogHash==currentCatalog || racepack::hasTraits(catalogHash)),
                "This fixed recording needs the current edition.");
        if (!clips.isEmpty()) {
            const auto source=media+"/"+line.file(p.clip);
            require(sha(read(source))==p.digest,"The installed recording differs from the reviewed line.");
            qint64 minimum=p.frames;
            for(const auto &span:p.parts) minimum-=span.end-span.begin;
            require(frameCount(clips.value(p.clip))>minimum,"The personal recording is incomplete.");
        }
        slotsNeeded.insert(p.clip);
    }
    require(!slotsNeeded.isEmpty() && (clips.isEmpty() || clips.size()==slotsNeeded.size()),
            "Only complete name recordings can be applied.");
    QMap<QByteArray,QByteArray> additions;
    for(int n:slotsNeeded) {
        const auto source=line.file(n).toLatin1();
        require(n>0 && n<=line.durations.size() &&
            QRegularExpression("^[0-9]+-[1-9][0-9]*\\.ogg$").match(QString::fromLatin1(source)).hasMatch()
            && catalog.contains("\""+source+"\""),"Missing name placement.");
        if(clips.isEmpty()) entries.remove(key+source);
        else {
            const auto bytes=clips.value(n);
            const auto digest=sha(bytes);
            entries.insert(key+source,{digest,frameCount(bytes)});
            additions.insert(digest,bytes);
        }
    }
    QStringList created;
    auto path=[&](const QByteArray &digest){return media+"/Name-"+QString::fromLatin1(digest)+".ogg";};
    try {
        for(auto it=additions.cbegin();it!=additions.cend();++it) {
            const auto file=path(it.key());
            require(!linked(file),"Unsafe name audio destination.");
            if(QFileInfo::exists(file)) {
                require(sha(read(file))==it.key(),"An existing name recording has changed.");
                continue;
            }
            QFile out(file);
            require(out.open(QFile::WriteOnly|QFile::NewOnly),"Cannot create the name recording.");
            created.append(file);
            require(out.write(it.value())==it.value().size() && out.flush(),"Not enough space for name audio.");
            out.close();
            require(sha(read(file))==it.key(),"Name audio verification failed.");
        }
        const auto next=render(base,entries,overlay);
        if(next!=document) {
            QSaveFile save(script);
            save.setDirectWriteFallback(false);
            require(read(script)==document && save.open(QIODevice::WriteOnly) &&
                save.write(next)==next.size() && save.commit(),"Could not update playback. The original was kept.");
        }
    } catch(...) {
        for(const auto &file:created) QFile::remove(file);
        throw;
    }
    Result result;
    result.placements=clips.size();
    QSet<QByteArray> keep;
    for(const auto &entry:entries) keep.insert(entry.digest);
    for(const auto &entry:before) {
        if(keep.contains(entry.digest)) continue;
        const auto old=path(entry.digest);
        if(!QFileInfo::exists(old)) continue;
        try {
            if(sha(read(old))!=entry.digest || !QFile::remove(old)) result.retained.append(old);
        } catch(...) {result.retained.append(old);}
    }
    return result;
}
} // namespace lite::personal
