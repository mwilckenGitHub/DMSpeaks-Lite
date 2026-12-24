#include "library.h"
#include "race_pack.h"
#include <QCryptographicHash>
#include <QRegularExpression>
#include <QtEndian>
#include <zlib.h>
#include <stdexcept>

namespace lite {
namespace {
void require(bool ok) {
    if (!ok) throw std::runtime_error("Open a complete recorded Lite ZIP. A required file is missing or damaged.");
}
QByteArray sha(const QByteArray &bytes) {
    return QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex();
}
quint32 u32(const QByteArray &b, int i) { return qFromLittleEndian<quint32>(b.constData()+i); }
quint16 u16(const QByteArray &b, int i) { return qFromLittleEndian<quint16>(b.constData()+i); }

Line parse(const QString &raw, bool legacy) {
    static const QRegularExpression row(R"re(^Lite\.lines\["(w?\d+)"\]=\{id="\1",npc="(\d*)",quest="(\d*)",stage="(\w+)",text="([^"]*)",clips=\{(.*)\},order=\{(.*)\}(?:,fixedGender="(male|female|unknown)")?\}$)re");
    static const QRegularExpression escape(R"(\\(\d{3}))");
    static const QRegularExpression clip(R"re(\{file="([^"]+)",seconds=([\d.]+)\},)re");
    static const QRegularExpression part(R"re((\d+),|\{kind="([ncrg])",fallback=(\d+),values=\{([^}]*)\}\},)re");
    static const QRegularExpression value(R"re(\["([^"]+)"\]=(\d+),)re");
    auto m=row.match(raw);
    require(m.hasMatch());
    Line line{m.captured(1),m.captured(2),m.captured(3),m.captured(4),m.captured(5)};
    QString out;
    int start=0;
    for (auto it=escape.globalMatch(line.text);it.hasNext();) {
        auto e=it.next();
        out+=line.text.mid(start,e.capturedStart()-start)+QChar(e.captured(1).toInt());
        start=e.capturedEnd();
    }
    line.text=(out+line.text.mid(start)).replace("$b","\n",Qt::CaseInsensitive).trimmed();
    for (auto it=clip.globalMatch(m.captured(6));it.hasNext();) {
        auto c=it.next();
        require(c.captured(1)==line.file(line.durations.size()+1));
        line.durations.append(c.captured(2).toDouble());
    }
    int cursor=0;
    const auto sequence=m.captured(7);
    for (auto it=part.globalMatch(sequence);it.hasNext();) {
        auto item=it.next();
        require(item.capturedStart()==cursor);
        cursor=item.capturedEnd();
        Step step{item.captured(2),item.captured(item.captured(2).isEmpty()?1:3).toInt(),{}};
        require(step.fallback>0 && step.fallback<=line.durations.size());
        for (auto vs=value.globalMatch(item.captured(4));vs.hasNext();) {
            auto v=vs.next();
            int index=v.captured(2).toInt();
            require(index>0 && index<=line.durations.size());
            step.choices.insert(v.captured(1),index);
        }
        line.order.append(step);
    }
    require(cursor==sequence.size() && !line.order.empty());
    line.fixedGender=m.captured(8);
    // The beta 3 catalog
    // omitted the metadata on eight verified male-only whole readings.
    if (legacy && !line.hasSlot("g") && line.text.contains("$g",Qt::CaseInsensitive))
        line.fixedGender="male";
    return line;
}
}

QString Line::file(int n) const { return id+"-"+QString::number(n)+".ogg"; }

QList<int> Line::sequence(const Traits &who) const {
    const auto gender=who.value("g").toLower();
    if (!fixedGender.isEmpty() && (fixedGender=="unknown" || fixedGender!=gender)) return {};
    QList<int> result;
    for (const auto &s:order) {
        if (s.key=="g" && !s.choices.contains(gender)) return {};
        result << (s.key=="n" ? s.fallback : s.choices.value(who.value(s.key).toLower(),s.fallback));
    }
    return result;
}

// The caller has authenticated the installed and preview catalogs. Only the
// append-only class revision shares the previous edition's audio numbering.
bool Line::matchesInstalledSequence(const QByteArray &catalog,const QByteArray &pin,const Traits &who) const {
    if(catalogPin.isEmpty()) return false;
    if(catalogPin==pin) return true;
    auto related=[](const QByteArray &p) {
        return p==racepack::joinCatalog || p==racepack::classCatalog || p==racepack::pairedCatalog;
    };
    if(!related(catalogPin) || !related(pin)) return false;
    // A full named recording and its shorter replacement can share a file
    // number. Never apply a full-line overlay over a gender-specific ending.
    if(!hasSlot("c") && !hasSlot("g") && fixedGender.isEmpty()) return true;
    const auto start=catalog.indexOf("\nLite.lines[\""+id.toLatin1()+"\"]=");
    if(start<0) return false;
    const auto end=catalog.indexOf('\n',start+1);
    const auto entry=catalog.mid(start+1,end<0 ? -1 : end-start-1);
    const auto installed=parse(QString::fromUtf8(entry).trimmed(),false);
    const auto selected=sequence(who);
    return !selected.isEmpty() && installed.sequence(who)==selected;
}

bool Line::hasSlot(const QString &key) const {
    for (const auto &s:order) if (s.key==key) return true;
    return false;
}

// Clip numbers enumerate every alternative, while playback uses one per step.
int Line::stepForClip(int clip) const {
    if(clip>0) for(int i=0;i<order.size();++i) {
        const auto &step=order.at(i);
        if(step.fallback==clip || !step.choices.key(clip).isEmpty()) return i;
    }
    return -1;
}

QString Line::rendered(const Traits &who,const QString &name,int originalClip) const {
    static const QRegularExpression markers(R"(\$([gG])([^:;]*):([^;]*);|\$([cCnNrR]))");
    QString result;
    int start=0;
    qsizetype next=0;
    const int selected=stepForClip(originalClip);
    const bool speech=originalClip==0 && sequence(who).isEmpty();
    for (auto it=markers.globalMatch(text);it.hasNext();) {
        auto m=it.next();
        result+=text.mid(start,m.capturedStart()-start);
        start=m.capturedEnd();
        auto token=m.captured(4);
        auto key=token.isEmpty()?QString("g"):token.toLower();
        while (next<order.size() && order.at(next).key.isEmpty()) ++next;
        const Step *slot=next<order.size() && order.at(next).key==key ? &order.at(next++) : nullptr;
        // An isolated source clip can differ from the current character. Change
        // only the matching occurrence, including on repeated race/class slots.
        const auto choice=slot && selected>=0 && slot==&order.at(selected)
                ? slot->choices.key(originalClip) : QString{};
        if (key=="g") {
            auto sex=choice.isEmpty()?who.value("g").toLower():choice;
            if(originalClip && !fixedGender.isEmpty()) sex=fixedGender;
            result+=sex=="male" ? m.captured(2).trimmed() :
                    sex=="female" ? m.captured(3).trimmed() : QStringLiteral("[choose gender]");
        } else if (key=="n") {
            result+=(slot || recovered) && !speech && !originalClip ? name : "Adventurer";
        } else {
            QString trait=who.value(key);
            if (!choice.isEmpty()) {
                auto words=choice.split(' ',Qt::SkipEmptyParts);
                for(auto &word:words) word[0]=word.at(0).toUpper();
                trait=words.join(' ');
            } else if (!speech && (!slot || !slot->choices.contains(trait.toLower())))
                trait=key=="c" ? "Traveler" : "Adventurer";
            result+=token==key ? trait.toLower() : trait;
        }
    }
    return (result+text.mid(start)).trimmed();
}

// Only the shipped, pinned directory is parsed. Never run Lua or extract files.
Library::Library(const QString &path):file(path) {
    require(file.open(QIODevice::ReadOnly));
    const bool legacy=file.size()==864733958;
    const bool paired=file.size()==racepack::pairedBytes;
    const bool classes=paired || file.size()==racepack::classBytes;
    const bool joins=classes || file.size()==racepack::joinBytes;
    const bool infill=joins || file.size()==racepack::infillBytes;
    const bool race=file.size()==racepack::bytes;
    const bool traits=infill || race || file.size()==879195208;
    const bool controls=file.size()==864877258;
    const bool retakes=traits || controls || file.size()==864837463;
    require((legacy || retakes || file.size()==864734309) &&
            file.seek(paired ? racepack::pairedOffset : classes ? racepack::classOffset : joins ? racepack::joinOffset : infill ? racepack::infillOffset : race ? racepack::offset : traits ? 878426503 : controls ? 863855685 : retakes ? 863817318 : legacy ? 863713461 : 863713812));
    const auto dir=file.readAll();
    require(sha(dir)==(paired ? racepack::pairedDirectory : classes ? racepack::classDirectory : joins ? racepack::joinDirectory : infill ? racepack::infillDirectory : race ? racepack::directory : traits ? "663b4abfc6c34c0782c66a545b65a81ff39728ad8419a2a01701c8f79f7fb881" : controls ? "de7e0ead628bf3f49c63e3857b23881d6648f23f7c7fd61214412324244e9357" : retakes ? "77017cd0406fe0e1abad586b3b832401f7790e05d23aefa0f7d17e9498decde8" : legacy ? "4995db622c6dc29a32a0a10d0bb57a90846c6cf6268674a946da2dcbd677c098"
                : "e3ac665f89313f3077868943a50ef1dd8998b8312c6d7508696e6f7f70a6e2cb"));
    for (int i=0; i+46<=dir.size() && u32(dir,i)==0x02014b50; ) {
        int len=u16(dir,i+28);
        if (u16(dir,i+10)==8) members.insert(dir.mid(i+46,len),
            Entry{u32(dir,i+42),u32(dir,i+16),u32(dir,i+20),u32(dir,i+24)});
        i+=46+len+u16(dir,i+30)+u16(dir,i+32);
    }
    const auto catalog=read("Catalog.lua");
    const auto catalogPin=sha(catalog);
    require(catalogPin==(paired ? racepack::pairedCatalog : classes ? racepack::classCatalog : joins ? racepack::joinCatalog : infill ? racepack::infillCatalog : race ? racepack::catalog : traits ? racepack::original : retakes ? "847014d68ce724932b097fabd78b099873928ac65aa8498f2b5aed26da65c502" : legacy ? "0242ccee3947194fa2d2041c15807468abf43797745e408ebce9a878f949a1a8"
                : "554026416c35f3e105f8a73c42b15cbe97701d22b98d64e77770564faee6dd0a"));
    retakeCatalog=retakes;
    const auto revision=QString::fromLatin1(sha(dir));
    auto rows=QString::fromUtf8(catalog).trimmed().split('\n');
    int count=0;
    for(int i=2;i<rows.size();++i) {
        auto line=parse(rows.at(i),legacy);
        line.packRevision=revision;
        line.catalogPin=catalogPin;
        for (int j=1;j<=line.durations.size();++j)
            require(members.contains("DMSpeaksLiteQuest/Recordings/"+line.file(j).toUtf8()));
        count+=line.durations.size();
        lines.append(std::move(line));
    }
    require(lines.size()==4021 && count==(paired ? racepack::pairedClips : classes ? racepack::classClips : infill ? racepack::infillClips : traits ? 8998 : 8702));
    recordingCount=count;
}

QByteArray Library::read(const QByteArray &name) {
    return member("DMSpeaksLiteQuest/"+name);
}
QByteArray Library::member(const QByteArray &path) {
    require(members.contains(path));
    auto e=members.value(path);
    require(file.seek(e.offset));
    auto header=file.read(30);
    require(header.size()==30 && u32(header,0)==0x04034b50 && u16(header,8)==8 &&
            u16(header,26)==path.size() && file.read(path.size())==path && file.skip(u16(header,28))==u16(header,28));
    auto bytes=file.read(e.packed);
    require(bytes.size()==e.packed);
    QByteArray out(e.size,Qt::Uninitialized);
    z_stream z{};
    z.next_in=reinterpret_cast<Bytef*>(bytes.data()); z.avail_in=e.packed;
    z.next_out=reinterpret_cast<Bytef*>(out.data()); z.avail_out=e.size;
    require(inflateInit2(&z,-MAX_WBITS)==Z_OK);
    int result=inflate(&z,Z_FINISH);
    inflateEnd(&z);
    require(result==Z_STREAM_END && z.total_out==e.size && z.total_in==e.packed &&
            crc32(0,reinterpret_cast<const Bytef*>(out.constData()),e.size)==e.crc);
    return out;
}
QByteArray Library::ogg(const Line &line,int n) {
    auto bytes=read("Recordings/"+line.file(n).toUtf8());
    require(bytes.startsWith("OggS"));
    return bytes;
}
}
