#include "profiles.h"
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QDir>
#include <QDateTime>
#include <QCryptographicHash>
#include <algorithm>
#include <stdexcept>

namespace lite {
namespace {
void validate(bool ok) {
    if (!ok) throw std::runtime_error("Choose a Lite roster JSON or a saved DMSpeaksLite.lua containing a character.");
}
QString title(QString s) {
    auto parts=s.toLower().split(' ',Qt::SkipEmptyParts);
    for (auto &p:parts) p[0]=p.at(0).toUpper();
    return parts.join(" ");
}

// Read the flat schema-2 snapshot as inert data. Ignore all non-character fields.
QJsonObject snapshot(const QByteArray &raw) {
    validate(raw.size()<=8192);
    auto lines=QString::fromUtf8(raw).split('\n');
    for(auto &line:lines) line=line.trimmed();
    lines.removeIf([](const auto &line){return line.isEmpty() || line.startsWith("--");});
    validate(lines.size()>=5 && lines.takeFirst().contains(QRegularExpression(R"(^(?:DMSpeaksLiteSettings|DMSpeaksLiteQuestPrefs)\s*=\s*\{$)"))
             && lines.takeLast()=="}");
    QRegularExpression field(R"re(^\["([A-Za-z]+)"\]\s*=\s*("[^"\\]*"|true|false|[0-9]+)\s*,?$)re");
    QJsonObject data;
    for(const auto &line:lines) {
        auto m=field.match(line);
        if (!m.hasMatch() && !line.startsWith("[\"player") && !line.startsWith("[\"schema")) continue;
        validate(m.hasMatch() && !data.contains(m.captured(1)));
        data.insert(m.captured(1),QJsonDocument::fromJson(("["+m.captured(2)+"]").toUtf8()).array().at(0));
    }
    validate(data["schema"].toInt()==2 && !data["playerRealm"].toString().isEmpty());
    QJsonObject player{{"linked",true},{"client","Forever"}};
    for (const QString key:{"Name","Realm","Class","Race","Level","Faction","Region","Sex"})
        player.insert(key=="Sex"?"gender":key.toLower(),data.value("player"+key));
    player["guid"]=data.value("playerGUID");
    return player;
}
}

QString Character::description() const {
    QStringList parts;
    if (!level.isEmpty()) parts<<"Level "+level;
    parts<<traits.value("r")<<traits.value("c");
    parts.removeAll("");
    return parts.join(" ");
}

static QList<Character> decode(const QJsonArray &rows,const QString &path);

QList<Character> profiles(const QString &path) {
    QFile f(path);
    validate(f.open(QIODevice::ReadOnly) && f.size()<=4*1024*1024);
    const auto raw=f.readAll();
    QJsonArray rows;
    if (path.endsWith(".lua",Qt::CaseInsensitive)) rows.append(snapshot(raw));
    else {
        auto doc=QJsonDocument::fromJson(raw);
        if (doc.isArray()) rows=doc.array();
        else {
            auto obj=doc.object();
            rows=obj.value(obj.contains("players")?"players":"characters").toArray();
        }
    }
    validate(!rows.isEmpty() && rows.size()<=500);
    return decode(rows,path);
}

static QList<Character> decode(const QJsonArray &rows,const QString &path) {
    const QStringList races={"","Human","Orc","Dwarf","Night Elf","Undead","Tauren","Gnome","Troll"};
    QList<Character> result;
    QSet<QString> seen;
    for (const auto &row:rows) {
        const auto entry=row.toObject();
        const auto data=entry.contains("values") ? entry["values"].toObject() : entry;
        auto get=[&](const QString &k){return data.value(k).toString().simplified();};
        QString name=get("name"), realm=get("realm"), race=title(get("race")), sex=get("gender").toLower();
        if (race=="Nightelf") race="Night Elf";
        if (race=="Scourge") race="Undead";
        validate(!name.isEmpty() && name.size()<=200);
        QString region=get("region");
        if (region.isEmpty()) region=get("armory_region");
        region=region.toLower();
        QString id=entry["id"].toString();
        if (id.isEmpty()) id=QString::fromUtf8(QJsonDocument(QJsonArray{name,realm,region}).toJson(QJsonDocument::Compact));
        validate(!seen.contains(id));
        seen.insert(id);
        int index=races.indexOf(race);
        QString faction=title(get("faction"));
        if (faction.isEmpty() && index>0) faction=QList<int>{1,3,4,7}.contains(index)?"Alliance":"Horde";
        QString portrait=":/art/blizzard-avatars/0-0.jpg";
        if(index>0 && (sex=="male" || sex=="female"))
            portrait=QString(":/art/blizzard-avatars/%1-%2.jpg").arg(index).arg(sex=="female"?1:0);
        // An exported profile may have its own local Armory portrait beside the roster.
        QString relative=get("portrait");
        static const QRegularExpression jpeg(R"(^/character-portraits/(us|eu|kr|tw)/([a-f0-9]{20})\.jpg$)");
        auto match=jpeg.match(relative);
        Character player{id,name,realm,data.value("level").toVariant().toString(),faction,portrait,
            {{"c",title(get("class"))},{"r",race},{"g",sex}},data.value("linked").toBool(),{},{}};
        // November exports have the region on the profile or in the local photo path.
        const bool matches=match.hasMatch() && match.captured(2)==id &&
            (region.isEmpty() || match.captured(1)==region);
        if (region.isEmpty() && matches) region=match.captured(1);
        const bool isForever=get("client").isEmpty() || get("client")=="Forever";
        if (isForever && player.level.toInt()>=10 && !path.startsWith(":"))
            player.armory=armoryId(region,name,realm);
        if (matches && isForever && (player.level.isEmpty() || player.level.toInt()>=10)) {
            const auto base=QFileInfo(path).canonicalPath();
            QFileInfo image(base+relative);
            if (!base.isEmpty() && image.isFile() && image.size()<=262144 &&
                image.canonicalFilePath().startsWith(base+"/")) {
                QFile file(image.canonicalFilePath());
                if (file.open(QIODevice::ReadOnly)) player.photo=portraitImage(file.read(262145));
            }
        }
        player.region=region;
        result.append(std::move(player));
    }
    return result;
}
}

namespace lite {
namespace {
// Only read regular client files. Never evaluate SavedVariables as Lua.
bool ordinary(const QFileInfo &entry) {
    return !entry.isSymLink() && !entry.isJunction();
}
QByteArray saved(const QString &path,qint64 limit) {
    QFileInfo fi(path);
    if(!ordinary(fi) || !fi.isFile() || fi.size()>limit) return {};
    QFile file(path);
    if(!file.open(QIODevice::ReadOnly)) return {};
    auto raw=file.read(limit+1);
    if(file.error() || raw.size()>limit) return {};
    return raw;
}
QString keyFor(QString name) {
    return name.replace('-',' ').simplified().toCaseFolded();
}
QJsonObject characterData(const QString &path) {
    auto raw=saved(path,8192);
    if(raw.isEmpty()) return {};
    try {return snapshot(raw);} catch(const std::runtime_error &){return {};}
}
struct IndexEntry { QString guid, profession; };
// Optional bootstrap for characters played before Lite was installed.
// Restrict lookups to QuestieConfig.char[full name].guid and class.
QHash<QString,IndexEntry> knownPlayers(const QString &file) {
    QHash<QString,IndexEntry> result;
    const auto raw=saved(file,32*1024*1024);
    static const QRegularExpression nameField(R"re(^\["([^"\\]+)"\]\s*=\s*\{$)re");
    static const QRegularExpression field(R"re(^\["(guid|townsfolkClass)"\]\s*=\s*"([a-zA-Z0-9_-]+)",?$)re");
    int depth=0;
    bool config=false,characters=false;
    QString key;
    QByteArrayView remaining(raw);
    while(!remaining.isEmpty()) {
        auto n=remaining.indexOf('\n');
        auto line=(n<0?remaining:remaining.first(n)).trimmed();
        remaining=n<0?QByteArrayView{}:remaining.sliced(n+1);
        if(line.startsWith('}')) {
            if(depth==3) key.clear();
            if(depth==2) characters=false;
            if(depth==1) config=false;
            if(--depth<0) return {};
        } else if(line.endsWith('{')) {
            ++depth;
            if(depth==1) config=line=="QuestieConfig = {";
            if(depth==2) characters=config && line=="[\"char\"] = {";
            if(characters && depth==3)
                key=keyFor(nameField.match(QString::fromUtf8(line)).captured(1));
        } else if(depth==3 && !key.isEmpty() && (line.startsWith("[\"guid\"]") || line.startsWith("[\"townsfolkClass\"]"))) {
            const auto m=field.match(QString::fromUtf8(line));
            if(!m.hasMatch()) continue;
            if(m.captured(1)=="guid") result[key].guid=m.captured(2);
            else result[key].profession=m.captured(2);
        }
    }
    if(depth!=0) return {};
    return result;
}
struct Candidate { Character player; int order; qint64 modified; };
}
GameRoster fetchCharacters(const QString &client) {
    GameRoster result;
    QList<Candidate> found;
    auto watch=[&](const QString &path) {
        const QFileInfo info(path);
        if(!ordinary(info) || !info.isDir()) return false;
        result.watch.append(path);
        return true;
    };
    auto track=[&](const QString &path) {
        const QFileInfo info(path);
        if(ordinary(info) && info.isFile()) result.watch.append(path);
    };
    auto children=[](const QString &path) {
        return QDir(path).entryInfoList(QDir::Dirs|QDir::NoDotAndDotDot|QDir::NoSymLinks,QDir::Name|QDir::IgnoreCase);
    };
    const auto root=QDir(client).absolutePath();
    if(!watch(root) || !watch(root+"/WTF") || !watch(root+"/WTF/Account")) return result;
    const QString config=root+"/WTF/Config.wtf";
    if(QFileInfo::exists(config)) track(config);
    static const QRegularExpression portal(R"re((?im)^SET\s+portal\s+"(us|eu|kr|tw)"\s*$)re");
    const auto region=portal.match(QString::fromUtf8(saved(config,1024*1024))).captured(1).toLower();
    for(const auto &account:children(root+"/WTF/Account")) {
        const auto home=account.filePath();
        if(!watch(home)) continue;
        QHash<QString,int> positions;
        const auto orderFile=home+"/character-list-order.txt";
        track(orderFile);
        const auto order=saved(orderFile,1024*1024);
        static const QRegularExpression idLine(R"(^\d+\s+(\d+-[a-fA-F0-9]+)\s+\d+$)");
        for(const auto &line:order.split('\n')) {
            const auto m=idLine.match(QString::fromLatin1(line.trimmed()));
            if(m.hasMatch()) positions.insert("player-"+m.captured(1).toLower(),positions.size());
        }
        const auto written=QFileInfo(orderFile).lastModified().toSecsSinceEpoch();
        const auto common=home+"/SavedVariables";
        const bool available=watch(common);
        if(available) {
            track(common+"/DMSpeaksLite.lua");
            track(common+"/Questie.lua");
        }
        const auto old=available?characterData(common+"/DMSpeaksLite.lua"):QJsonObject{};
        const auto known=available?knownPlayers(common+"/Questie.lua"):QHash<QString,IndexEntry>{};
        for(const auto &realm:children(home)) {
            if(realm.fileName()=="SavedVariables" || !watch(realm.filePath())) continue;
            for(const auto &folder:children(realm.filePath())) {
                if(!ordinary(folder)) continue;
                const auto path=folder.filePath();
                const QFileInfo addons(path+"/AddOns.txt");
                const bool hasList=ordinary(addons) && addons.isFile();
                const auto sv=path+"/SavedVariables";
                const bool vars=watch(sv);
                if(!hasList && !vars) continue;
                watch(path);
                if(hasList) track(addons.filePath());
                if(vars) {
                    track(sv+"/DMSpeaksLiteQuest.lua");
                    track(sv+"/DMSpeaksLite.lua");
                }
                // Some clients write Realm/Name, others use a numbered directory
                // and Name-Realm. A bare name under a number cannot establish
                // which realm an account-wide save was written for.
                const auto full=folder.fileName();
                const auto split=full.indexOf('-');
                const auto first=split>0?full.left(split):full;
                static const QRegularExpression numbered("^[0-9]+$");
                const auto world=split>0?full.mid(split+1):
                    numbered.match(realm.fileName()).hasMatch()?QString{}:realm.fileName();
                const auto matches=[&](const QJsonObject &record){
                    return keyFor(record["name"].toString())==keyFor(first) &&
                           (world.isEmpty() || keyFor(record["realm"].toString())==keyFor(world));
                };
                auto row=vars?characterData(sv+"/DMSpeaksLiteQuest.lua"):QJsonObject{};
                if(!matches(row) && vars) row=characterData(sv+"/DMSpeaksLite.lua");
                if(!matches(row)) row=!world.isEmpty() && matches(old)?old:QJsonObject{};
                const auto savedRealm=row.value("realm").toString(world);
                const auto other=savedRealm.isEmpty()?IndexEntry{}:known.value(keyFor(first+" "+savedRealm));
                const auto guid=row.value("guid").toString(other.guid).toLower();
                const auto position=positions.value(guid,-1);
                const bool confirmed=position>=0;
                const qint64 time=hasList?addons.lastModified().toSecsSinceEpoch():folder.lastModified().toSecsSinceEpoch();
                // A newly created folder can predate its first login. Never
                // assign a GUID by position or treat timestamps as proof.
                const bool recent=!positions.isEmpty() && guid.isEmpty() && time>=written;
                if(row.value("name").toString().isEmpty()) {
                    row["name"]=first;
                    row["realm"]=world;
                }
                if(confirmed && guid==other.guid.toLower() && row["class"].toString().isEmpty())
                    row["class"]=other.profession;
                row["id"]=QString::fromLatin1(QCryptographicHash::hash(path.toCaseFolded().toUtf8(),QCryptographicHash::Sha256).toHex());
                if(row["name"].toString().trimmed().isEmpty() || row["name"].toString().size()>200) continue;
                if(row["region"].toString().isEmpty()) row["region"]=region;
                auto player=decode({row},path).first();
                player.fromGame=true;
                player.verified=confirmed;
                player.recent=recent;
                player.current=false;
                found.append({std::move(player),position,time});
            }
        }
    }
    std::stable_sort(found.begin(),found.end(),[](const Candidate &a,const Candidate &b){
        if(a.player.recent!=b.player.recent) return a.player.recent;
        if(a.player.verified!=b.player.verified) return a.player.verified;
        if(a.order!=b.order) return a.order<b.order;
        return a.modified>b.modified;
    });
    for(auto &candidate:found) result.players.append(std::move(candidate.player));
    return result;
}
}
