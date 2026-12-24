#include "fetch.h"
#include "personal.h"
#include "race_pack.h"
#include "name_recovery.h"
#include <QCryptographicHash>
#include <QDir>
#include <QRegularExpression>
#include <QDateTime>
#include <QUuid>
#include <QFutureWatcher>
#include <QJsonArray>
#include <QJsonDocument>
#include <QPointer>
#include <QSaveFile>
#include <QSettings>
#include <algorithm>
#include <QtConcurrent>
#include <stdexcept>
namespace lite {
namespace {
QByteArray hash(const QByteArray &b) {return QCryptographicHash::hash(b,QCryptographicHash::Sha256).toHex();}
bool store(const QString &file,const QByteArray &value) {
    QSaveFile out(file);
    out.setDirectWriteFallback(false);
    return out.open(QFile::WriteOnly) && out.write(value)==value.size() && out.commit();
}
}
namespace {
struct Source {
    QString voice, npc, quest, stage, pin, transcript;
    QList<int> areas;
    quint64 races=0;
};
const QHash<QString,Source> &sources() {
    static const auto table=[]{
        QHash<QString,Source> result;
        QFile f(":/coverage.json");
        if(!f.open(QFile::ReadOnly)) return result;
        const auto data=QJsonDocument::fromJson(f.readAll()).object();
        const auto profiles=data["voices"].toObject(),lines=data["lines"].toObject();
        for(auto i=lines.begin();i!=lines.end();++i) {
            const auto row=i.value().toArray();
            if(row.size()!=6) continue;
            const auto pins=profiles[row[0].toString()].toArray();
            if(pins.size()!=2 || pins[0].toString().size()!=64 || pins[1].toString().size()!=64) continue;
            Source source{row[0].toString(),row[1].toString(),row[2].toString(),row[3].toString(),
                          pins[0].toString(),pins[1].toString()};
            for(auto area:row[4].toArray()) source.areas<<area.toInt();
            source.races=row[5].toString().toULongLong(nullptr,16);
            result.insert(i.key(),source);
        }
        return result;
    }();
    return table;
}
const Source *sourceOf(const Line &line) {
    const auto &rows=sources();
    const auto i=rows.constFind(line.id);
    if(i==rows.cend() || i->npc!=line.npc || i->quest!=line.quest || i->stage!=line.stage) return nullptr;
    return &i.value();
}
struct Journey {quint64 race; QList<int> areas;};
Journey journey(const Character &player) {
    // November STARTING_ROUTES in quest area IDs. The first entry is the starter.
    // Red Cloud Mesa is used for the Camp Narache quests in this Forever export.
    static const QHash<QString,Journey> routes{
        {"human",{1,{9,12,1519,40,44,10}}},{"orc",{2,{363,14,1637,17}}},
        {"dwarf",{4,{132,1,38}}},{"night elf",{8,{188,141,148}}},
        {"undead",{16,{154,85,130}}},{"tauren",{32,{220,215,17}}},
        {"gnome",{64,{132,1,38}}},{"troll",{128,{363,14,1637,17}}}
    };
    return routes.value(player.traits.value("r").simplified().toLower());
}
}
QString FetchPlan::recordedVoice(const Line &line) {
    auto *source=sourceOf(line);
    return source?source->voice:QString{};
}
QString FetchPlan::binding(const Line &line) {
    if(!sourceOf(line)) return {};
    return line.npc.isEmpty() || line.npc=="0" ? "line-"+line.id : "npc-"+line.npc;
}
FetchPlan FetchPlan::make(const QList<Line> &library,const Line &selected,const Character &player,
                          const VoiceRoute &route,QString voice,QString pronunciation,bool includeNpc) {
    return build(library,selected,player,route,voice,pronunciation,includeNpc?SpeakerLines:Selected,{});
}
FetchPlan FetchPlan::build(const QList<Line> &library,const Line &selected,const Character &player,
                          const VoiceRoute &route,QString voice,QString pronunciation,Scope scope,
                          const QHash<QString,QString> &bindings,bool unlocated) {
    FetchPlan p;
    p.owner=player.id;
    p.npc=selected.npc;
    p.profile=route.profile;
    p.voice=voice.trimmed();
    p.identity=route.identity;
    // Share a throttle across characters and scopes on this connection.
    if(route.method=="cloud" && !route.engine.isEmpty() && !route.profile.isEmpty())
        p.providerKey=QString::fromLatin1(hash(QJsonDocument(QJsonArray{route.engine,route.profile})
            .toJson(QJsonDocument::Compact)));
    pronunciation=pronunciation.trimmed();
    const auto trip=journey(player);
    const bool bulk=scope>=Starting, localArea=scope==Starting || scope==Nearby;
    if(localArea && trip.areas.isEmpty()) {
        p.issue="Sync your race in WoW to choose a starting area or nearby zones.";
        return p;
    }
    if(pronunciation.isEmpty() || pronunciation.size()>80 || pronunciation.contains(QChar::Null) ||
       pronunciation.contains('$') || pronunciation.contains("{{") || pronunciation.contains("}}")) {
        p.issue="Enter a pronunciation without placeholders.";return p;
    }
    if(p.owner.isEmpty() || route.identity.isEmpty() || p.profile.isEmpty()) return p;
    const auto selectedBinding=binding(selected);
    struct Row {const Line *line; const Source *source; int rank;};
    QList<Row> candidates;
    for(const auto &line:library) {
        if(!line.canName() || line.sequence(player.traits).isEmpty()) continue;
        if(scope==Selected && line.id!=selected.id) continue;
        if(scope==SpeakerLines && (selectedBinding.isEmpty() || binding(line)!=selectedBinding)) continue;
        const auto *source=sourceOf(line);
        if(!source || (line.recovered && line.recovered->voice!=source->voice)) {++p.unmatched;continue;}
        if(scope!=Playback && bulk && trip.race && source->races && !(source->races&trip.race)) continue;
        int rank=trip.areas.size();
        for(int area:source->areas) {
            int n=trip.areas.indexOf(area);
            if(n>=0) rank=qMin(rank,n);
        }
        if(source->areas.isEmpty()) {
            ++p.unlocated;
            if(localArea && !unlocated) continue;
            ++rank;
        } else if(localArea && rank>=(scope==Starting?1:trip.areas.size())) continue;
        candidates.append({&line,source,rank});
    }
    std::stable_sort(candidates.begin(),candidates.end(),[](const Row &a,const Row &b){return a.rank<b.rank;});
    QHash<QString,int> indexes;
    for(const auto &candidate:candidates) {
        const auto &line=*candidate.line;
        const auto &source=*candidate.source;
        const auto actor=binding(line);
        const auto selectedVoice=route.nativeFish()?source.voice:route.installed()?route.installedVoice:
                                 (bulk?bindings.value(actor).trimmed():p.voice);
        if((selectedVoice.isEmpty() && scope!=Playback) || selectedVoice.size()>160) {++p.unmatched;continue;}
        QMap<int,QString> phrases;
        if(line.recovered) {
            int occurrence=0;
            for(const auto &span:line.recovered->parts) phrases.insert(++occurrence,span.phrase);
        } else for(const auto &part:line.order) if(part.key=="n") {
            auto text=namePhrase(line,part.fallback);
            if(text.count("Adventurer")!=1) {phrases.clear();break;}
            phrases.insert(part.fallback,text);
        }
        if(phrases.isEmpty()) {++p.unmatched;continue;}
        // Isolate each edit by its actual playback order and stock recording.
        // A name-only greeting with no surrounding speech needs ordinary synthesis.
        const bool edit=route.nativeFish() && route.inpaint && (line.recovered || line.order.size()>1);
        QJsonArray context;
        if(edit) {
            // The class pack only appends files. Preserve existing personal audio
            // for identical playback sequences. New class clip IDs below separate
            // a newly available reading from its old Traveler context.
            const bool appendOnly=line.packRevision==racepack::classDirectory ||
                (line.packRevision==racepack::pairedDirectory && !line.hasSlot("g"));
            const auto audioRevision=appendOnly
                ? QString::fromLatin1(racepack::joinDirectory) : line.packRevision;
            context << "fim-v1" << "slot-v1" << audioRevision << line.id;
            for(const int clip:line.sequence(player.traits)) context<<clip;
            if(line.recovered) context<<QString::fromLatin1(line.recovered->digest);
        }
        for(auto it=phrases.cbegin();it!=phrases.cend();++it) {
            const auto phrase=it.value();
            const auto text=QString(phrase).replace("Adventurer",pronunciation);
            const auto nameSpace=line.npc.isEmpty() || line.npc=="0"?actor:line.npc;
            // Preserve existing manual cache keys and pending reservations across scopes.
            QJsonArray material{"recorded-4-v1",p.owner,player.region,player.name,player.realm,nameSpace,
                                route.identity,p.profile,selectedVoice,phrase,text};
            if(route.nativeFish()) material<<source.pin<<source.transcript<<(edit?"1/1":"16/15");
            if(edit) material<<context<<it.key();
            const auto key=QString::fromLatin1(hash(QJsonDocument(material).toJson(QJsonDocument::Compact)));
            if(!indexes.contains(key)) {
                indexes.insert(key,p.requests.size());
                Item item{phrase,text,key,line.id,line.npc,selectedVoice};
                if(route.nativeFish()) {
                    item.pin=source.pin;
                    item.transcript=source.transcript;
                }
                // A pronunciation override or manual voice can differ from the default.
                // Remember the verified take by character, actor, connection and spoken context.
                if(edit) {
                    item.pronunciation=pronunciation;
                    item.slot=it.key();
                    if(line.recovered) item.occurrence=it.key();
                    else for(const auto &step:line.order) if(step.key=="n") {
                        ++item.occurrence;
                        if(step.fallback==it.key()) break;
                    }
                }
                QJsonArray slot{p.owner,player.region,player.name,player.realm,nameSpace,
                                      route.identity,p.profile,source.voice,source.pin,source.transcript,phrase};
                if(edit) slot<<context<<it.key();
                item.lookup=QString::fromLatin1(hash(QJsonDocument(slot).toJson(QJsonDocument::Compact)));
                p.requests.append(item);
            }
            p.placements[line.id][it.key()]=indexes.value(key);
        }
    }
    return p;
}

FetchQueue::FetchQueue(QString folder,Send sender,QObject *parent)
    :QObject(parent),root(std::move(folder)),send(std::move(sender)) {
    next.setSingleShot(true);
    connect(&next,&QTimer::timeout,this,[this]{pump();});
}
QString FetchQueue::path(int i) const {return root+"/"+plan.requests.at(i).key;}
int FetchQueue::elapsed() const {return timer.isValid()?int(timer.elapsed()/1000):0;}
int FetchQueue::covered() const {
    int n=0;
    for(const auto &row:plan.placements) {
        if(std::all_of(row.cbegin(),row.cend(),[&](int i){return ready.contains(i);})) ++n;
    }
    return n;
}
QHash<int,QByteArray> FetchQueue::phrases(const QString &line) const {
    QHash<int,QByteArray> result;
    const auto row=plan.placements.value(line);
    for(auto it=row.cbegin();it!=row.cend();++it) {
        if(!ready.contains(it.value())) return {};
        result[it.key()]=ready.value(it.value());
    }
    return result;
}
bool FetchQueue::completeLine(const QString &line) const {
    const auto row=plan.placements.constFind(line);
    if(row==plan.placements.cend()) return false;
    return std::all_of(row->cbegin(),row->cend(),[&](int n){return ready.contains(n);});
}
int FetchQueue::estimateSeconds() const {
    const int left=pending();
    if(!left) return 0;
    if(!averageMs) return -1;
    return int((qint64(left)*averageMs+999)/1000)+left-1;
}
QString FetchQueue::speakerNow() const {
    if(current<0 || current>=plan.requests.size()) return {};
    const auto &item=plan.requests.at(current);
    return item.npc.isEmpty()?"Line "+item.line:"NPC "+item.npc;
}
namespace {
bool definite(int code) {return code==401 || code==402 || code==403 || code==429;}
QString advice(int code) {
    if(code==401 || code==403) return "Check the API key and access under Connections, then confirm another attempt.";
    if(code==402) return "Check your provider balance before confirming another attempt.";
    if(code==429) return "The provider limited requests. Confirm another attempt when the wait ends.";
    return {};
}
QString gate(const QString &dir,const FetchPlan &plan) {
    return dir+"/wait-"+plan.providerKey+".dat";
}
// Rejection and wait records contain no speech, player details, credentials or server text.
// Include the cache key so a misplaced or damaged record cannot release another hold.
QByteArray sealed(const QString &key,const QByteArray &fields) {
    return fields+' '+hash(key.toLatin1()+' '+fields);
}
bool matches(const QString &key,const QByteArray &data) {
    return data.size()>65 && sealed(key,data.chopped(65))==data;
}
bool sameFile(const QString &path,const QByteArray &expected) {
    QFile f(path);
    return f.open(QIODevice::ReadOnly) && f.size()==expected.size() && f.readAll()==expected;
}
}
int FetchQueue::rejectedStatus(int index) const {
    return rejected.value(index).split(' ').value(1).toInt();
}
qint64 FetchQueue::waitSeconds() const {
    if(!pending()) return 0;
    return qMax<qint64>(0,retryAt-QDateTime::currentMSecsSinceEpoch()+999)/1000;
}
FetchQueue::Snapshot FetchQueue::snapshot(const QString &dir,const FetchPlan &batch) {
    Snapshot s;
    if(!batch.providerKey.isEmpty()) {
        QFile wait(gate(dir,batch));
        if(wait.exists()) {
            const auto bytes=wait.open(QIODevice::ReadOnly)?wait.read(256):QByteArray{};
            const auto fields=bytes.split(' ');
            bool ok=false;
            const int backoff=fields.value(2).toInt(&ok);
            const auto until=fields.value(1).toLongLong();
            if(!wait.atEnd() || !matches(batch.providerKey,bytes) || fields.size()!=4 ||
               fields[0]!="wait" || until<=0 || until>300000000000000LL ||
               !ok || backoff<0 || backoff>300) ++s.uncertain;
            else {s.backoff=backoff;s.retryAt=until;}
        }
    }
    for(int i=0;i<batch.requests.size();++i) {
        const auto &item=batch.requests.at(i);
        const auto path=dir+"/"+item.key+".take";
        QFile f(path);
        if(!f.exists()) continue;
        if(!f.open(QFile::ReadOnly) || f.size()>16*1024*1024) {++s.uncertain;continue;}
        const auto bytes=f.readAll();
        if(!batch.providerKey.isEmpty() && bytes.startsWith("declined ") && bytes.size()<256 &&
           matches(item.key,bytes)) {
            const auto parts=bytes.split(' ');
            const int code=parts.value(1).toInt();
            bool ok=false;
            const auto until=parts.value(2).toLongLong(&ok);
            if(parts.size()==5 && definite(code) && parts[3].size()==32 && ok &&
               (code==429 ? (until>0 && until<=300000000000000LL) : until==0)) {
                s.rejected.insert(i,bytes);
                s.retryAt=qMax(s.retryAt,until);
                continue;
            }
        }
        auto audio=bytes.mid(64);
        if(bytes.size()>64 && hash(item.key.toLatin1()+audio)==bytes.left(64)) {
            try {personal::frames(audio);s.ready.insert(i,audio);continue;} catch(...) {}
        }
        ++s.uncertain;
    }
    return s;
}
namespace {
// A fetch can share a single request across many rows. Keep each multi-name
// line's selected keys together so changing a shared phrase elsewhere cannot
// replace part of the line. Lookup keys include the character and service.
using Placements=QMap<int,int>;
QString playbackKey(const FetchPlan &plan,const QString &line,const Placements &row) {
    if(row.size()==1) return "single/"+plan.requests.at(row.first()).lookup;
    QJsonArray identity{line};
    for(auto i=row.cbegin();i!=row.cend();++i)
        identity<<i.key()<<plan.requests.at(i.value()).lookup;
    return "line/"+QString::fromLatin1(hash(QJsonDocument(identity).toJson(QJsonDocument::Compact)));
}
bool saveLine(QSettings &prefs,const FetchQueue &queue,const QString &line,const Placements &row) {
    if(row.isEmpty() || !queue.completeLine(line)) return false;
    QStringList keys;
    for(int i:row) {
        const auto &item=queue.plan.requests.at(i);
        if(item.lookup.isEmpty()) return false;
        keys.append(item.key);
    }
    prefs.setValue(playbackKey(queue.plan,line,row),keys);
    return true;
}
void saveCompletedLines(const QString &root,const FetchQueue &queue,int index) {
    const auto &plan=queue.plan;
    QSettings prefs(root+"/playback.ini",QSettings::IniFormat);
    for(auto row=plan.placements.cbegin();row!=plan.placements.cend();++row) {
        if(std::find(row->cbegin(),row->cend(),index)!=row->cend()) saveLine(prefs,queue,row.key(),*row);
    }
}
FetchPlan playbackPlan(const FetchPlan &plan,const QSettings &prefs) {
    static const QRegularExpression key("^[a-f0-9]{64}$");
    FetchPlan read;
    read.providerKey=plan.providerKey;
    QHash<QString,int> indices;
    for(auto row=plan.placements.cbegin();row!=plan.placements.cend();++row) {
        QStringList keys;
        const auto set=prefs.value(playbackKey(plan,row.key(),*row));
        if(set.isValid()) {
            keys=set.toStringList();
            if(keys.size()!=row->size() ||
               !std::all_of(keys.cbegin(),keys.cend(),[&](const auto &k){return key.match(k).hasMatch();}))
                continue;
        } else {
            // Earlier versions wrote one preference per phrase. A partial
            // legacy index must never be filled with individual defaults.
            for(int i:*row) {
                auto remembered=prefs.value(plan.requests.at(i).lookup).toString();
                if(key.match(remembered).hasMatch()) keys.append(remembered);
            }
            if(keys.size()!=row->size()) {
                keys.clear();
                for(int i:*row) keys.append(plan.requests.at(i).key);
            }
        }
        int pos=0;
        for(auto part=row->cbegin();part!=row->cend();++part) {
            const auto &k=keys.at(pos++);
            if(!indices.contains(k)) {
                indices.insert(k,read.requests.size());
                auto item=plan.requests.at(part.value());
                item.key=k;
                read.requests.append(item);
            }
            read.placements[row.key()][part.key()]=indices.value(k);
        }
    }
    return read;
}
}
// A cached pronunciation does not pass through receive(). Only a successful
// audition makes it the selection. Browsing or checking a batch must not do so.
bool FetchQueue::selectPlayback(const QString &line) const {
    if(active() || scanning() || (stillCurrent && !stillCurrent())) return false;
    QSettings prefs(root+"/playback.ini",QSettings::IniFormat);
    if(!saveLine(prefs,*this,line,plan.placements.value(line))) return false;
    prefs.sync();
    return prefs.status()==QSettings::NoError;
}
// Offline scan. Do not use scan()/start(), contact a provider, or change a reservation.
FetchQueue::Saved FetchQueue::playback(const QString &root,const QList<Line> &lines,
                                      const Character &player,const QList<VoiceRoute> &routes) {
    Saved out;
    if(lines.isEmpty() || routes.isEmpty() || QDir(root).entryList({"*.take"},QDir::Files).isEmpty()) return out;
    QSettings speakers(root+"/speakers.ini",QSettings::IniFormat);
    QSettings preferred(root+"/playback.ini",QSettings::IniFormat);
    // Whole-line inpainted takes win. A saved manual phrase can still be
    // played on reopening Lite, but never satisfies a new inpainting request.
    auto sources=routes;
    for(auto route:routes) if(route.inpaint) {
        route.inpaint=false;
        sources.append(route);
    }
    for(const auto &route:sources) {
        QHash<QString,QString> bindings;
        speakers.beginGroup(route.identity);
        for(const auto &actor:speakers.childKeys()) bindings.insert(actor,speakers.value(actor).toString());
        speakers.endGroup();
        const auto plan=playbackPlan(FetchPlan::build(lines,lines.first(),player,route,{},
                                                     player.name,FetchPlan::Playback,bindings),preferred);
        const auto saved=snapshot(root,plan);
        for(auto it=plan.placements.cbegin();it!=plan.placements.cend();++it) {
            if(out.contains(it.key())) continue;
            QHash<int,QByteArray> parts;
            for(auto p=it->cbegin();p!=it->cend();++p) {
                if(!saved.ready.contains(p.value())) break;
                parts.insert(p.key(),saved.ready.value(p.value()));
            }
            if(!parts.isEmpty() && parts.size()==it->size()) out.insert(it.key(),parts);
        }
    }
    return out;
}

void FetchQueue::remember(Snapshot cache) {
    ready=std::move(cache.ready);
    rejected=std::move(cache.rejected);
    uncertain=cache.uncertain;retryAt=cache.retryAt;backoff=cache.backoff;
}
void FetchQueue::acceptCache(Snapshot cache) {
    remember(std::move(cache));
    timer.invalidate();
    averageMs=plan.identity.isEmpty()?0:qBound(0,QSettings(root+"/timing.ini",QSettings::IniFormat).value(plan.identity).toInt(),600000);
    if(uncertain) return finish(Held,"Unconfirmed request or damaged file. No automatic retry. Check the service.");
    if(hasRejections()) return finish(Held,advice(rejectedStatus(rejected.firstKey())));
    finish(waitSeconds()?Held:Idle,plan.issue);
}
void FetchQueue::load(FetchPlan p,bool sending) {
    const auto ticket=++generation;
    reading=false;
    if(!sending) {
        plan=std::move(p);remember({});state=Idle;
        detail.clear();timer.invalidate();averageMs=0;
    }
    if(!background || plan.requests.isEmpty()) {
        if(sending) launch(snapshot(root,plan));
        else acceptCache(snapshot(root,plan));
        return;
    }
    reading=true;detail="Checking saved recordings…";
    auto *job=new QFutureWatcher<Snapshot>(this);
    connect(job,&QFutureWatcherBase::finished,this,[this,job,ticket,sending]{
        job->deleteLater();
        if(generation!=ticket) return;
        reading=false;
        if(sending) launch(job->result());
        else acceptCache(job->result());
    });
    job->setFuture(QtConcurrent::run([dir=root,batch=plan]{return snapshot(dir,batch);}));
    if(changed) changed();
}
void FetchQueue::check(const FetchPlan &p) {
    if(active()) return;
    background=false;load(p,false);
}
void FetchQueue::scan(FetchPlan p) {
    if(active()) return;
    background=true;load(std::move(p),false);
}
void FetchQueue::finish(State s,const QString &why) {
    next.stop();current=-1;state=s;detail=why;lease.reset();
    if(changed) changed();
}
void FetchQueue::start() {
    if(active() || reading || plan.requests.isEmpty()) return;
    if(!QDir().mkpath(root)) return finish(Held,"Cannot create the private name folder.");
    lease=std::make_unique<QLockFile>(root+"/fetch.lock");
    lease->setStaleLockTime(0);
    if(!lease->tryLock()) return finish(Held,"Another copy of Lite is already fetching names.");
    state=Running;
    load({},true);
}
void FetchQueue::launch(Snapshot cache) {
    // Never add a missing phrase to the set the user confirmed.
    bool lost=false;
    for(auto i=ready.cbegin();i!=ready.cend();++i)
        if(!cache.ready.contains(i.key())) {lost=true;break;}
    // Each refusal has a fresh nonce. Another window may have received a new
    // rejection while our confirmation prompt was open.
    const bool changedRefusals=cache.rejected!=rejected;
    remember(std::move(cache));
    if(uncertain) return finish(Held,"Unconfirmed request. No automatic resubmission.");
    if(waitSeconds()) return finish(Held,advice(429));
    if(changedRefusals) return finish(Held,"Request status changed. Review the updated list before fetching.");
    if(lost) return finish(Held,"Saved recordings changed. Check the new request list before continuing.");
    timer.start();pump();
}
void FetchQueue::pause() {
    if(state!=Running) return;
    state=Pausing;
    if(current<0 && !reading) pump(); else if(changed) changed();
}
void FetchQueue::stop() {
    if(!active() && state!=Paused) return;
    state=Stopping;
    if(current<0 && !reading) pump(); else if(changed) changed();
}
void FetchQueue::pump() {
    if(state==Pausing) return finish(Paused,"Paused. Completed names are saved.");
    if(state==Stopping) return finish(Stopped,"Stopped. Completed names are saved.");
    if(state!=Running || current>=0) return;
    int i=0;
    while(i<plan.requests.size() && ready.contains(i)) ++i;
    if(i==plan.requests.size()) return finish(Complete,"Ready for listening review.");
    if(stillCurrent && !stillCurrent()) return finish(Paused,"Character changed. Reopen Name infills.");
    if(!reserve(i)) {
        ++uncertain;
        return finish(Held,"Cannot reserve the request. Check storage and scan again.");
    }
    current=i;
    const auto ticket=++generation;
    const auto &item=plan.requests.at(i);
    detail=QString("Request %1 of %2").arg(ready.size()+1).arg(plan.requests.size());
    if(changed) changed();
    service.start();
    send({NameConnections::Choice::Preview,item.text,item.voice,{},plan.profile,item.pin,item.transcript,
          item.line,item.pronunciation,item.slot,item.occurrence},
         [self=QPointer<FetchQueue>(this),ticket,i](QByteArray bytes,NameConnections::Failure failure) {
             if(self) self->receive(ticket,i,std::move(bytes),std::move(failure));
         });
}
bool FetchQueue::reserve(int i) {
    const auto file=path(i)+".take";
    if(rejected.contains(i)) {
        // Under the same writer lock as launch(). Replace atomically, without
        // an absent-file window. A crash after this point is ambiguous again.
        if(!sameFile(file,rejected.value(i)) || !store(file,"pending")) return false;
        rejected.remove(i);
        return true;
    }
    QFile mark(file);
    return mark.open(QFile::NewOnly|QFile::WriteOnly) && mark.write("pending")==7 && mark.flush();
}
void FetchQueue::decline(int index,const NameConnections::Failure &failure) {
    const int code=failure.rejectedStatus;
    const auto file=path(index)+".take";
    auto hold=[&]{
        ++uncertain;
        finish(Held,"Could not save the rejection. Check storage and the service before retrying.");
    };
    if(!sameFile(file,"pending")) return hold();
    qint64 until=0;
    if(code==429) {
        backoff=failure.retrySeconds?0:qBound(30,backoff*2,300);
        const auto delay=failure.retrySeconds?failure.retrySeconds:backoff;
        until=QDateTime::currentMSecsSinceEpoch()+1000*delay;
        const auto fields="wait "+QByteArray::number(until)+' '+QByteArray::number(backoff);
        if(!store(gate(root,plan),sealed(plan.providerKey,fields))) return hold();
        retryAt=until;
    }
    const auto data=sealed(plan.requests.at(index).key,"declined "+QByteArray::number(code)+' '+
        QByteArray::number(until)+' '+QUuid::createUuid().toByteArray(QUuid::Id128));
    if(!store(file,data)) return hold();
    rejected.insert(index,data);
    finish(Held,advice(code));
}
void FetchQueue::receive(quint64 ticket,int index,QByteArray wav,NameConnections::Failure failure) {
    if(ticket!=generation || index!=current || !active()) return;
    ++generation; // Only the first terminal reply can own this reservation.
    const auto &error=failure.message;
    if(wav.isEmpty() && !error.isEmpty()) {
        if(failure.rejectedEdit && plan.requests.at(index).slot) {
            const auto file=path(index)+".take";
            if(sameFile(file,"pending") && QFile::remove(file))
                return finish(Held,error.left(180)+" Check the pronunciation and choose Fetch to try again.");
        } else if(failure.unsent) {
            // Request construction failed before dispatch. No service was contacted.
            const auto file=path(index)+".take";
            if(sameFile(file,"pending") && QFile::remove(file))
                return finish(Held,error.left(180)+" Nothing was sent.");
        } else if(!plan.providerKey.isEmpty() && definite(failure.rejectedStatus) &&
                  failure.retrySeconds>=0 && failure.retrySeconds<=253402300799LL &&
                  (!failure.retrySeconds || failure.rejectedStatus==429)) {
            return decline(index,failure);
        }
    }
    if(!error.isEmpty() || wav.isEmpty()) {
        ++uncertain;
        return finish(Held,(error.isEmpty()?QString("No audio received."):error.left(180))+" No automatic retry.");
    }
    detail="Checking and encoding audio…";
    if(changed) changed();
    auto *job=new QFutureWatcher<QByteArray>(this);
    connect(job,&QFutureWatcherBase::finished,this,[this,job,index]{
        job->deleteLater();
        const auto bytes=job->result();
        if(bytes.isEmpty() || !store(path(index)+".take",hash(plan.requests.at(index).key.toLatin1()+bytes)+bytes)) {
            ++uncertain;
            return finish(Held,"Could not verify or save the returned audio. No automatic retry.");
        }
        ready[index]=bytes;current=-1;
        const auto &item=plan.requests.at(index);
        if(!item.lookup.isEmpty()) saveCompletedLines(root,*this,index);
        if(backoff && !plan.providerKey.isEmpty() && QFile::remove(gate(root,plan))) backoff=0;
        if(service.isValid()) {
            const int sample=qBound(1,int(service.elapsed()),600000);
            averageMs=averageMs?(averageMs*3+sample)/4:sample;
            QSettings(root+"/timing.ini",QSettings::IniFormat).setValue(plan.identity,averageMs);
        }
        if(state!=Running || !pending()) {pump();return;}
        detail="Saved. Preparing the next phrase…";
        if(changed) changed();
        next.start(1000);
    });
    job->setFuture(QtConcurrent::run([wav=std::move(wav)]{
        try {return personal::encode(wav);} catch(...) {return QByteArray{};}
    }));
}
}
