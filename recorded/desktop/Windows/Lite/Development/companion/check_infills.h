#include <QCryptographicHash>
#include <QtMath>
#pragma once
#include "fetch_ui.h"
#include <QApplication>
#include <QComboBox>
#include <QSettings>
#include <QJsonArray>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include "personal.h"
#include "race_pack.h"
#include "name_recovery.h"
#include "name_edit.h"
#include <QJsonDocument>
#include <QDataStream>
#include <QTemporaryDir>
#include <QUuid>
#include <QProcess>
#include <QStandardPaths>

namespace lite {
// Used by the offline --test command only. No caller-selected output paths.
struct InfillTest {
    static void require(bool pass,const char *what) {
        if(!pass) throw std::runtime_error(what);
    }
    static void write(const QString &path,const QByteArray &bytes) {
        QFile file(path);
        require(file.open(QFile::WriteOnly|QFile::NewOnly) && file.write(bytes)==bytes.size(),"fixture write failed");
    }
    static QByteArray wave(int period=96) {
        QByteArray wav;
        QDataStream f(&wav,QIODevice::WriteOnly);
        f.setByteOrder(QDataStream::LittleEndian);
        f.writeRawData("RIFF",4); f<<quint32(36+9600);
        f.writeRawData("WAVEfmt ",8);
        f<<quint32(16)<<quint16(1)<<quint16(1)<<quint32(48000)<<quint32(96000)<<quint16(2)<<quint16(16);
        f.writeRawData("data",4);f<<quint32(9600);
        for(int n=0;n<4800;++n) f<<qint16(10000*qSin(2*3.14159265*n/period));
        return wav;
    }
    static void checkRecovered(Library &library,const Character &player,const QString &folder,
                               const personal::Identity &who,const QByteArray &original,auto wait) {
        const auto lua=qEnvironmentVariable("LITE_TEST_LUA");
        const auto media=folder+"/Recordings/";
        const auto actor=QUuid::createUuid().toString(QUuid::Id128);
        VoiceRoute route{"Offline test",actor,actor,"local","fish_omni"};
        QFile map(":/names.json");
        require(map.open(QFile::ReadOnly),"cannot inspect cut map");
        const auto rows=QJsonDocument::fromJson(map.readAll()).object()["lines"].toObject();
        const bool controls=library.members.contains("DMSpeaksLiteQuest/Index.lua");
        if(controls) {
            write(folder+"/Index.lua",library.read("Index.lua"));
            write(folder+"/Controls.lua",library.read("Controls.lua"));
        }
        int names=0,records=0,doubles=0,other=0,tested=0;
        const auto wavPath=qEnvironmentVariable("LITE_TEST_NAME_WAV");
        const auto receiptPath=qEnvironmentVariable("LITE_TEST_NAME_JSON");
        QByteArray sample;
        QJsonObject receipt;
        if(!wavPath.isEmpty() || !receiptPath.isEmpty()) {
            QFile audio(wavPath), data(receiptPath);
            require(audio.open(QFile::ReadOnly) && data.open(QFile::ReadOnly),"private fixture");
            sample=audio.readAll();
            receipt=QJsonDocument::fromJson(data.readAll()).object();
            require(receipt["paced_master"].toObject()["sha256"].toString().toLatin1()==
                    QCryptographicHash::hash(sample,QCryptographicHash::Sha256).toHex(),"private fixture mismatch");
        }
        bool real=false;
        for(const auto &row:library.lines) {
            if(!row.recovered) continue;
            const auto &cut=*row.recovered;
            const int n=cut.clip;
            ++records;names+=cut.parts.size();
            auto whoPlays=player;
            if(!row.fixedGender.isEmpty()) whoPlays.traits["g"]=row.fixedGender;
            auto test=FetchPlan::make(library.lines,row,whoPlays,route,{},player.name,false);
            auto expected=cut.requests(player.name);
            const auto steps=test.placements.value(row.id);
            require(test.placements.size()==1 && steps.size()==expected.size() &&
                    row.rendered(whoPlays.traits,player.name).count(player.name)==expected.size(),"recovered coverage");
            for(int i=0;i<steps.size();++i) {
                const auto &request=test.requests.at(steps.value(i+1,-1));
                require(request.voice==cut.voice && request.text==expected.at(i) && request.pin.size()==64 &&
                        request.transcript.size()==64,"recovered phrase or voice");
            }
            if(cut.parts.size()>1) ++doubles;
            if(n>1) ++other;
            const bool repeated=cut.parts.size()>1 && doubles==1;
            const bool narration=n>1 && other==1;
            const bool saved=!sample.isEmpty() && rows[row.id].toObject().contains("take") && receipt["voice"]==cut.voice &&
                cut.parts.size()==1 && !cut.parts.first().begin &&
                cut.parts.first().phrase=="Adventurer" && row.order.size()==1 &&
                test.requests.first().pin==receipt["reference_sha256"] &&
                test.requests.first().transcript==receipt["transcript_sha256"];
            if(!repeated && !narration && !saved) continue;
            if(saved) {
                require(!real,"ambiguous private fixture");
                real=true;
                test=FetchPlan::make(library.lines,row,whoPlays,route,{},receipt["text"].toString(),false);
                require(test.requests.size()==1 && test.requests.first().text==receipt["text"],"trial text");
            }
            QTemporaryDir dir;
            int sends=0;
            FetchQueue queued(dir.path(),[&](NameConnections::Choice choice,NameConnections::Completion reply){
                require(choice.text==test.requests.at(sends++).text,"phrase order");
                reply(saved?sample:wave(),{});
            });
            queued.check(test);
            queued.start();
            wait([&]{return !queued.active();});
            require(queued.state==FetchQueue::Complete && sends==test.requests.size(),"incomplete recovered fetch");
            const auto phrases=queued.phrases(row.id);
            const auto stock=library.ogg(row,n);
            auto missing=phrases;missing.remove(1);
            bool failed=false;
            try {cut.render(stock,missing);} catch(...) {failed=true;}
            require(failed,"partial fixed clip accepted");
            const auto edited=cut.render(stock,phrases);
            auto frames=qint64(cut.frames);
            for(int i=0;i<cut.parts.size();++i)
                frames+=personal::frames(phrases.value(i+1))-(cut.parts.at(i).end-cut.parts.at(i).begin);
            require(personal::frames(edited)==frames,"wrong edited duration");
            const auto src=media+row.file(n);
            write(src,stock+"x");
            bool stale=false;
            try { personal::update(folder,who,row,{{n,edited}}); } catch(...) {stale=true;}
            require(stale && QFile::remove(src),"changed source was accepted");
            write(src,stock);
            personal::update(folder,who,row,{{n,edited}});
            personal::update(folder,who,row,{{n,edited}});
            if(!lua.isEmpty() && controls) {
                QProcess proc;
                proc.setWorkingDirectory(folder);
                proc.start(lua,{"-",row.id,player.name,player.realm,QString::number(n),QString::number(frames),
                    QString::fromLatin1(QCryptographicHash::hash(edited,QCryptographicHash::Sha256).toHex())});
                require(proc.waitForStarted(),"test Lua unavailable");
                proc.write(R"LUA(
local addon,api="DMSpeaksLiteQuest",{}
local id,first,last,number,frames,digest=arg[1],arg[2],arg[3],tonumber(arg[4]),tonumber(arg[5]),arg[6]
local region="US"
function UnitFullName() return first,last end
function UnitSex() return 2 end
function GetCVar() return region end
local event
function CreateFrame()
    return {RegisterEvent=function() end,SetScript=function(self,k,fn) event=fn end}
end
DMSpeaksLiteQuestPrefs={useName=true}
api.updateNames=function() end
for _,f in ipairs({"Catalog","Index","Recorded","Controls"}) do assert(loadfile(f..".lua"))(addon,api) end
local row=assert(api.recordIndex[id])
event(nil,"PLAYER_LOGIN")
local function check(enabled)
    local seq=assert(api.lookup(id))
    local automatic=assert(api.chooseRecording(row,DMSpeaksLiteQuestPrefs))
    local matches=0
    for i,step in ipairs(row.order) do
        local clip=assert(row.clips[step])
        if enabled and step==number then
            matches=matches+1
            assert(seq[i].file=="Name-"..digest..".ogg" and seq[i].seconds==frames/48000)
            assert(io.open("Recordings/"..seq[i].file,"rb")):close()
        else assert(seq[i].file==clip.file and seq[i].seconds==clip.seconds) end
        assert(automatic[i].file==seq[i].file)
    end
    assert(matches==(enabled and 1 or 0) and #seq==#row.order)
    assert(api.lookup(id,number)[1].file==row.clips[number].file)
    local callback,index,done=nil,0,false
    function PlaySoundFile(file,channel)
        index=index+1
        assert(channel=="Dialog" and file:sub(-#seq[index].file)==seq[index].file)
        return true,index
    end
    function StopSound() end
    C_Timer={After=function(t,fn) assert(t==seq[index].seconds and not callback);callback=fn end}
    assert(api.playRecording(seq,function(ok) done=ok end))
    while callback do local fn=callback;callback=nil;fn() end
    assert(done and index==#seq)
end
check(false)
DMSpeaksLiteQuest_Enable(addon.."Names")
check(true)
local ready,total=api.coverage()
assert(ready==1 and total==1132)
local heard=false
for _,part in ipairs(api.sample(true)) do if part.file=="Name-"..digest..".ogg" then heard=true end end
assert(heard)
DMSpeaksLiteQuestPrefs.useName=false;check(false)
DMSpeaksLiteQuestPrefs.useName=true
region="EU";check(false);region="US"
first=first.."x";check(false);first=first:sub(1,-2)
last=last.."x";check(false)
)LUA");
                proc.closeWriteChannel();
                if(!proc.waitForFinished() || proc.exitStatus()!=QProcess::NormalExit || proc.exitCode()!=0)
                    throw std::runtime_error(proc.readAllStandardError().constData());
            }
            personal::update(folder,who,row,{});
            QFile base(folder+"/Recorded.lua"),readBack(src);
            require(base.open(QFile::ReadOnly) && base.readAll()==original && readBack.open(QFile::ReadOnly)
                    && readBack.readAll()==stock && readBack.remove() && QDir(media).entryList(QDir::Files).isEmpty(),
                    "recovered restore changed stock");
            ++tested;
            qInfo()<<"PASS personal Ogg and restore"<<row.id<<"frames"<<frames<<"parts"<<row.order.size()
                   <<"prior name sample"<<saved<<"Lua controls"<<(!lua.isEmpty() && controls);
        }
        require(records==301 && names==319 && doubles==18 && other>0 && tested>=2 &&
                (sample.isEmpty() || real),"missing recovery cases");
        qInfo()<<"PASS"<<records<<"fixed lines,"<<names<<"placements,"<<doubles<<"double mentions";
    }
    // Use an isolated client, generated character, cached local fixture and muted device.
    // The test never presses Fetch or supplies credentials, host or endpoint.
    static void exerciseListen(QWidget *parent,std::shared_ptr<Library> library,
                               const Line &line,Character player,auto wait,auto accept) {
        QTemporaryDir root;
        require(root.isValid(),"dialog scratch");
        const auto config=root.filePath("profiles.ini");
        const auto id=QUuid::createUuid().toString(QUuid::Id128);
        {
            QSettings settings(config,QSettings::IniFormat);
            QJsonObject mock{{"connection_id",id},{"name","Offline fixture"},
                             {"engine","fish_omni"},{"transport","local"}};
            settings.setValue("speech/profiles",QJsonDocument(QJsonArray{mock}).toJson(QJsonDocument::Compact));
            settings.sync();
            require(settings.status()==QSettings::NoError,"fixture settings");
        }
        NameConnections connections(config,parent);
        const auto routes=connections.routes();
        require(routes.size()==1 && routes.first().nativeFish(),"offline route");
        player.fromGame=player.verified=true;
        player.region="us";
        const auto cache=root.filePath("names");
        const auto folder=root.filePath("Interface/AddOns/DMSpeaksLiteQuest");
        require(QDir().mkpath(folder+"/Recordings"),"dialog game folder");
        const auto base=library->read("Recorded.lua");
        write(folder+"/Recorded.lua",base);
        write(folder+"/Catalog.lua",library->read("Catalog.lua"));
        const auto n=line.recovered->clip;
        write(folder+"/Recordings/"+line.file(n),library->ogg(line,n));
        FetchQueue queue(cache,[](auto,auto done){done(wave(),{});});
        queue.check(FetchPlan::make(library->lines,line,player,routes.first(),{},player.name,false));
        queue.start();
        wait([&]{return !queue.active();});
        require(queue.completeLine(line.id),"dialog prefill");
        Selection selection{player,line,root.path(),cache,library};
        QTimer driver;
        QElapsedTimer elapsed;
        elapsed.start();
        bool current=true,fail=false;
        int phase=0,heard=0;
        const auto installed=[&]{
            QFile f(folder+"/Recorded.lua");
            return f.open(QIODevice::ReadOnly) && f.readAll()!=base;
        };
        QObject::connect(&driver,&QTimer::timeout,&driver,[&]{
            auto *dialog=qobject_cast<QDialog*>(QApplication::activeModalWidget());
            if(!dialog) return;
            if(elapsed.elapsed()>20000 || fail) {fail=true;dialog->reject();return;}
            if(qobject_cast<QMessageBox*>(dialog)) return;
            auto *listen=dialog->findChild<QPushButton*>("listenName");
            auto *name=dialog->findChild<QLineEdit*>("pronunciation");
            auto *apply=dialog->findChild<QPushButton*>("applyName");
            auto *restore=dialog->findChild<QPushButton*>("restoreName");
            if(!listen || !name || !apply || !restore) {fail=true;return;}
            if(phase<3 && (heard || apply->isEnabled())) {fail=true;return;}
            if(phase==0 && listen->isEnabled()) {
                ++phase;
                listen->click();
                name->setText(id);
                name->setText(player.name);
            } else if(phase==1 && listen->isEnabled()) {
                ++phase;
                listen->click();
                current=false;
            } else if(phase==2 && name->isEnabled() &&
                      !dialog->findChild<QObject*>("assemblingName")) {
                current=true;
                name->setText(id);
                name->setText(player.name);
                ++phase;
            } else if(phase==3 && listen->isEnabled() && !heard) {
                ++phase;
                listen->click();
            } else if(phase==4 && heard && apply->isEnabled()) {
                apply->click();
                if(!installed()) {fail=true;return;}
                ++phase;
            } else if(phase==5 && restore->isEnabled()) {
                restore->click();
                if(installed() || heard!=1) {fail=true;return;}
                ++phase;
                dialog->reject();
            }
        });
        // The driver is still inside button->click() while QMessageBox runs
        // its nested event loop. A separate timer owns the sandbox consent.
        QTimer consent;
        QObject::connect(&consent,&QTimer::timeout,&consent,[&]{
            auto *question=qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
            if(!question) return;
            if((phase!=4 && phase!=5) || !question->text().contains(QDir::toNativeSeparators(root.path())) ||
               elapsed.elapsed()>20000 || !question->button(QMessageBox::Yes)) {
                fail=true;question->reject();return;
            }
            question->button(QMessageBox::Yes)->click();
        });
        consent.start(40);
        driver.start(30);
        fetchNames(parent,connections,selection,[&]{return current;},[&](auto takes){
            if(takes.isEmpty()) return;
            if(phase!=4 || !current || !takes.contains(line.file(n))) {fail=true;return;}
            ++heard;
            accept(std::move(takes));
        });
        driver.stop();consent.stop();
        if(fail || phase!=6) qWarning("Listen check stopped at step %d after %d previews",phase,heard);
        require(!fail && phase==6 && heard==1 && !installed(),"desktop preview guard, apply or restore failed");
        qInfo("PASS cached Listen, pronunciation change, character change, consent, apply and restore in isolated client");
    }
    // Only the mock sender below sees these requests. No service or credentials.
    static void checkRejections(const QList<Line> &rows,const Line &line,Character player,auto wait) {
        const auto id=QUuid::createUuid().toString(QUuid::Id128);
        VoiceRoute route{"Offline",id,id,"cloud","fish"};
        const auto selected=FetchPlan::make(rows,line,player,route,id,player.name,false);
        const auto group=FetchPlan::make(rows,line,player,route,id,player.name,true);
        require(selected.requests.size()>1 && group.placements.contains(line.id),"multi-phrase rejection case");
        QTemporaryDir store;
        require(store.isValid(),"queue scratch");
        const auto cache=store.path();
        NameConnections::Completion reply;
        int sends=0;
        auto send=[&](auto,auto callback){++sends;reply=callback;};
        auto reject=[&](int code,int delay=0) {
            auto callback=reply;
            callback({},{"no service used",code,delay});
        };
        FetchQueue first(cache,send),stale(cache,send);
        first.check(selected);stale.check(selected);
        first.start();
        auto late=reply;
        reject(401);
        stale.start();
        require(sends==1 && first.state==FetchQueue::Held && !first.uncertain &&
                stale.rejectedStatus(0)==401 && !stale.active(),"stale consent after refusal");
        FetchQueue another(cache,send);
        another.scan(group);
        wait([&]{return !another.scanning();});
        require(another.hasRejections() && !another.uncertain && sends==1,"overlapping scan retried");
        first.start();
        require(sends==2 && first.active(),"explicit retry missing");
        late(wave(),{});
        require(!first.saved(0) && first.active(),"late response adopted");
        FetchQueue crash(cache,send);
        crash.check(selected);
        require(crash.uncertain==1,"resubmission did not reserve first");
        reject(403);
        first.start();reject(402);
        require(first.rejectedStatus(0)==402 && sends==3,"balance refusal");
        first.start();reject(429,2);
        require(first.waitSeconds()>0 && first.rejectedStatus(0)==429,"rate limit");
        another.start();
        wait([&]{return !another.scanning();});
        require(another.state==FetchQueue::Held && sends==4,"old window bypassed throttle");
        auto other=player;other.id=id;other.name=id.left(9);
        const auto second=FetchPlan::make(rows,line,other,route,id,other.name,false);
        FetchQueue reopened(cache,send);
        reopened.check(second);reopened.start();
        require(!reopened.active() && reopened.waitSeconds()>0 && sends==4,"restart or character bypassed throttle");
        auto independent=route;independent.profile+=id;
        reopened.check(FetchPlan::make(rows,line,other,independent,id,other.name,false));
        require(!reopened.waitSeconds() && !reopened.uncertain,"unrelated profile blocked");
        reopened.check(selected);
        wait([&]{return !reopened.waitSeconds();});
        require(!reopened.active() && sends==4,"countdown sent without consent");
        reopened.start();
        require(sends==5 && reopened.active(),"approved retry unavailable");
        reopened.pause();reply(wave(),{});
        wait([&]{return !reopened.active();});
        require(reopened.saved(0) && reopened.state==FetchQueue::Paused,"retry result lost");
        reopened.start();reject(429);
        require(sends==6 && reopened.saved(0) && reopened.waitSeconds()>=28 &&
                reopened.waitSeconds()<=30,"missing fallback or replayed saved phrase");
        const auto take=cache+"/"+selected.requests.at(1).key+".take";
        QFile f(take);
        require(f.open(QIODevice::ReadOnly),"missing rejection");
        const auto data=f.readAll();
        require(!data.contains(player.name.toUtf8()) && !data.contains("no service used"),"private data in refusal");
        f.close();
        require(f.open(QIODevice::Append) && f.write("x")==1,"damage fixture");
        f.close();
        stale.check(selected);stale.start();
        require(stale.uncertain==1 && sends==6,"corrupt refusal released");
        // Invalid preparation did not reach a provider. A server timeout with
        // similar wording is ambiguous and must stay reserved across restarts.
        const auto otherCache=store.filePath("different");
        FetchQueue prep(otherCache,send);
        prep.check(selected);prep.start();
        reply({},{"credential missing",0,0,true});
        prep.check(selected);
        require(!prep.uncertain && !prep.hasRejections() && sends==7,"local validation stuck");
        prep.start();reply({},{"HTTP 429"});
        FetchQueue blocked(otherCache,send);
        blocked.check(selected);blocked.start();
        require(blocked.uncertain==1 && sends==8 && !blocked.active(),"string released timeout");
        qInfo("PASS explicit rejection, cooldown, restart, overlapping scopes, reapproval, saved phrase and ambiguous hold");
    }
    // Preload an offline refusal and cancel the real Retry dialog. No provider
    // credential, successful consent, helper dispatch or live account is used.
    static void checkServiceSelection(QWidget *parent,const std::shared_ptr<Library> &library,
                                      const Line &line,const Character &player) {
        QTemporaryDir root;
        require(root.isValid(),"service selection scratch");
        const auto config=root.filePath("services.ini");
        const QJsonObject cloud{{"connection_id","online"},{"name","Studio"},{"engine","fish"},
                                {"transport","cloud"},{"model","drama-3"}};
        const QJsonObject local{{"connection_id","desktop"},{"name","Narration"},{"engine","installed"},
                                {"transport","local"},{"voice","flite/slt"},{"model","flite"},{"style","natural"}};
        const QJsonObject remote{{"connection_id","remote"},{"name","Studio"},{"engine","fish_omni"},
                                 {"model","drama-3"},{"transport","ssh"},{"host","example.invalid"},
                                 {"port",8091},{"ssh_port",22}};
        {
            QSettings prefs(config,QSettings::IniFormat);
            prefs.setValue("speech/profiles",QJsonDocument(QJsonArray{cloud,local,remote}).toJson(QJsonDocument::Compact));
            prefs.setValue("speech/activeId","remote");
            prefs.sync();
            require(prefs.status()==QSettings::NoError,"save service fixture");
        }
        NameConnections connections(config,parent);
        const auto services=connections.routes();
        require(services.size()==3 && services.first().profile=="remote" && services.first().inpaint,
                "active saved service lost to earlier provider");
        const auto installed=std::find_if(services.cbegin(),services.cend(),[](auto &r){return r.installed();});
        require(installed!=services.cend() && !installed->inpaint && !installed->usesBindings(),
                "missing installed name service");
        const auto batch=FetchPlan::build({line},line,player,*installed,{},player.name,FetchPlan::All,{});
        require(!batch.requests.isEmpty(),"installed voice missing from area batch");
        for(const auto &item:batch.requests)
            require(item.voice=="flite/slt" && item.pin.isEmpty() && !item.slot,"local voice used a recorded reference");
        Selection selection{player,line,{},root.filePath("names"),library};
        bool passed=false,unexpected=false;
        QTimer driver;
        driver.setSingleShot(true);
        QObject::connect(&driver,&QTimer::timeout,&driver,[&]{
            auto *dialog=qobject_cast<QDialog*>(QApplication::activeModalWidget());
            if(!dialog) return;
            auto *service=dialog->findChild<QComboBox*>("nameService");
            auto *edit=dialog->findChild<QPushButton*>("nameServiceEditor");
            auto *voice=dialog->findChild<QLineEdit*>("nameVoice");
            auto *start=dialog->findChild<QPushButton*>("startPreview");
            auto check=[&] {
                if(!service || !edit || !voice || !start || service->currentData()!="remote" ||
                   !voice->isReadOnly() || voice->text()!=FetchPlan::recordedVoice(line)) return false;
                service->setCurrentIndex(service->findData("desktop"));
                if(voice->text()!="flite/slt" || !voice->isReadOnly()) return false;
                service->setCurrentIndex(service->findData("online"));
                if(voice->isReadOnly() || !voice->text().isEmpty()) return false;
                voice->setText("manual-test");
                // Each action drives only the temporary editor. Never click Fetch.
                auto manage=[&](const char *action) {
                    bool ran=false;
                    QTimer closer;
                    closer.setSingleShot(true);
                    QObject::connect(&closer,&QTimer::timeout,&closer,[&]{
                        auto *editor=qobject_cast<QDialog*>(QApplication::activeModalWidget());
                        if(!editor || editor==dialog) return;
                        auto *control=action?editor->findChild<QPushButton*>(action):nullptr;
                        ran=editor->objectName()=="speechEditor" && (!action || control);
                        if(control) {
                            QTimer answer;
                            answer.setSingleShot(true);
                            QObject::connect(&answer,&QTimer::timeout,&answer,[]{
                                if(auto *box=qobject_cast<QMessageBox*>(QApplication::activeModalWidget()))
                                    if(auto *yes=box->button(QMessageBox::Yes)) yes->click();
                            });
                            answer.start(0);
                            control->click();
                        }
                        editor->reject();
                    });
                    closer.start(0);
                    edit->click();
                    return ran;
                };
                if(!manage(nullptr) || service->currentData()!="online" || voice->text()!="manual-test") return false;
                if(!manage("saveSpeechConnection") || service->currentData()!="remote" ||
                   voice->text()!=FetchPlan::recordedVoice(line)) return false;
                if(!manage("removeSpeechConnection")) return false;
                return service->count()==2 && service->currentIndex()==-1 && !start->isEnabled() &&
                       connections.activeProfile().isEmpty();
            };
            passed=check();
            dialog->reject();
        });
        driver.start(0);
        fetchNames(parent,connections,selection,[]{return true;},[&](auto){unexpected=true;});
        require(passed && !unexpected,"Fetch Names service changed after save, cancel or removal");
        qInfo("PASS active SSH, same-name cloud, installed voice, editor cancel, explicit save and removal");
    }
    static void checkRetryDialog(QWidget *parent,const std::shared_ptr<Library> &library,
                                 const Line &line,const Character &player) {
        QTemporaryDir root;
        require(root.isValid(),"retry UI scratch");
        const auto config=root.filePath("profiles.ini");
        const auto voice=QUuid::createUuid().toString(QUuid::Id128);
        const QJsonObject profile{{"connection_id",voice},{"name","Offline"},
                                  {"engine","fish"},{"transport","cloud"}};
        QSettings settings(config,QSettings::IniFormat);
        settings.setValue("speech/profiles",QJsonDocument(QJsonArray{profile}).toJson(QJsonDocument::Compact));
        settings.sync();
        NameConnections connections(config,parent);
        const auto routes=connections.routes();
        require(routes.size()==1 && routes.first().method=="cloud","missing dialog profile");
        const auto &route=routes.first();
        const auto cache=root.filePath("names");
        require(QDir().mkpath(cache),"retry cache folder");
        QSettings mapping(cache+"/speakers.ini",QSettings::IniFormat);
        mapping.setValue(route.identity+"/"+FetchPlan::binding(line),voice);
        mapping.sync();
        FetchQueue q(cache,[](auto,auto done){done({},{"offline",429,2});});
        const auto plan=FetchPlan::make(library->lines,line,player,route,voice,player.name,false);
        q.check(plan);q.start();
        require(q.waitSeconds()>0,"dialog wait missing");
        const auto file=cache+"/"+plan.requests.first().key+".take";
        QFile before(file);
        require(before.open(QIODevice::ReadOnly),"no rejection record");
        const auto expected=before.readAll();
        before.close();
        bool disabled=false,denied=false,failed=false,pressed=false;
        QTimer driver,cancel;
        QElapsedTimer clock;
        clock.start();
        QObject::connect(&cancel,&QTimer::timeout,&cancel,[&]{
            if(auto *msg=qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
                denied=pressed && msg->defaultButton()==msg->button(QMessageBox::No)
                       && msg->informativeText().contains("declined");
                msg->reject();
            }
        });
        QObject::connect(&driver,&QTimer::timeout,&driver,[&]{
            auto *dialog=qobject_cast<QDialog*>(QApplication::activeModalWidget());
            if(!dialog || dialog->objectName()!="fetchNames") return;
            auto *button=dialog->findChild<QPushButton*>("startPreview");
            if(!button || clock.elapsed()>12000) {failed=true;dialog->reject();return;}
            if(button->text()!="Retry…") return;
            if(!button->isEnabled()) {disabled=true;return;}
            pressed=true;
            button->click();
            dialog->reject();
        });
        driver.start(25);
        cancel.start(25);
        Selection selection{player,line,{},cache,library};
        fetchNames(parent,connections,selection,[]{return true;},[&](auto){failed=true;});
        driver.stop();cancel.stop();
        require(!failed && disabled && denied && before.open(QIODevice::ReadOnly) && before.readAll()==expected,
                "retry UI countdown or declined confirmation");
        qInfo("PASS retry disabled until deadline, confirmation defaults to No, cancellation retains refusal");
    }
    static void checkStartingRecovery(const FetchPlan &plan,auto wait) {
        QTemporaryDir root;
        require(root.isValid() && plan.requests.size()>1,"starting area needs two edits");
        int sends=0;
        NameConnections::Completion reply;
        auto send=[&](NameConnections::Choice choice,NameConnections::Completion done) {
            const auto &item=plan.requests.at(sends?1:0);
            require(choice.line==item.line && choice.slot==item.slot && choice.occurrence==item.occurrence,
                    "resuming changed the requested placement");
            ++sends;
            reply=std::move(done);
        };
        FetchQueue batch(root.path(),send);
        batch.check(plan);
        batch.start();
        batch.pause();
        reply(wave(),{});
        wait([&]{return !batch.active();});
        require(batch.saved(0) && sends==1 && batch.state==FetchQueue::Paused,"starting area pause");
        batch.start();
        reply({},{"Speech host offline",0,0,true});
        require(batch.state==FetchQueue::Held && !batch.uncertain && sends==2 && batch.saved(0),
                "known unsent request lost earlier work");
        FetchQueue retry(root.path(),send);
        retry.check(plan);
        retry.start();
        require(plan.requests.at(1).slot>0 && sends==3,"starting area did not resume inpaint");
        reply({},{"Rejected noisy edit",0,0,false,true});
        require(retry.state==FetchQueue::Held && !retry.uncertain && sends==3 &&
                retry.detail.contains("Fetch") && retry.saved(0),"rejected edit retry advice");
        retry.start();
        reply({},{"Connection lost after submission"});
        FetchQueue reopened(root.path(),send);
        reopened.check(plan);
        reopened.start();
        require(reopened.saved(0) && !reopened.saved(1) && reopened.uncertain==1 && sends==4 &&
                reopened.state==FetchQueue::Held,"ambiguous edit was automatically retried");
        qInfo("PASS starting area inpaint pause, unsent recovery, rejection and uncertain restart");
        // Start with the already encoded first row. Fail the next return
        // after submission, both before and during the atomic save.
        for(const bool storageFailure:{false,true}){
            QTemporaryDir fault;
            require(fault.isValid(),"temporary recovery store");
            const auto first="/"+plan.requests.at(0).key+".take";
            const auto second=fault.path()+"/"+plan.requests.at(1).key+".take";
            require(QFile::copy(root.path()+first,fault.path()+first),"seed completed row");
            int submitted=0;
            NameConnections::Completion result;
            auto capture=[&](NameConnections::Choice choice,NameConnections::Completion cb){
                ++submitted;
                require(choice.line==plan.requests.at(1).line&&choice.slot==plan.requests.at(1).slot,
                        "resubmitted saved row");
                result=std::move(cb);
            };
            FetchQueue pending(fault.path(),capture);
            pending.check(plan);
            pending.start();
            require(submitted==1&&bool(result)&&pending.saved(0),"missing test submission");
            const auto reserved=second+".reservation";
            if(storageFailure){
                // Keep the exact pending bytes. A directory in place of
                // the file fails QSaveFile even under elevated test accounts.
                require(QFile::rename(second,reserved)&&QDir().mkdir(second),"block atomic save");
            }
            result(storageFailure?wave():QByteArray("invalid audio"),{});
            result({},{"late rejection",0,0,false,true});
            wait([&]{return !pending.active();});
            if(storageFailure)
                require(QDir().rmdir(second)&&QFile::rename(reserved,second),"release blocked path");
            auto held=[&](const FetchQueue &queue){
                QFile marker(second);
                return submitted==1&&queue.state==FetchQueue::Held&&queue.uncertain==1&&
                    queue.saved(0)&&!queue.saved(1)&&marker.open(QIODevice::ReadOnly)&&marker.readAll()=="pending";
            };
            require(held(pending),"Failed take handling lost the reservation");
            result(wave(),{});
            require(held(pending),"late success displaced a failed take");
            FetchQueue restart(fault.path(),capture);
            restart.check(plan);
            restart.start();
            require(held(restart),"restart repeated a possibly accepted request");
        }
        qInfo("PASS starting area encoding and save failures preserve prior audio and block duplicate sends");
    }
    static void checkPair(const QList<Line> &rows,const Character &owner,const VoiceRoute &route,auto wait) {
        const auto it=std::find_if(rows.cbegin(),rows.cend(),[](const Line &r){return r.id=="813";});
        require(it!=rows.cend(),"missing double greeting");
        const QList<Line> lines{*it};
        auto plan=[&](const QString &spelling){
            return FetchPlan::build(lines,*it,owner,route,{},spelling,FetchPlan::Selected,{});
        };
        auto other=owner;
        other.id+="-test";
        const auto original=plan("Kelvara"), replacement=plan("Toravel");
        require(original.requests.size()==2 && replacement.requests.size()==2,"missing separate name edits");
        QTemporaryDir work;
        require(work.isValid(),"pair test folder");
        auto read=[&](const Character &p){
            return FetchQueue::playback(work.path(),lines,p,{route}).value(it->id);
        };
        // Seed the pre-upgrade, per-phrase playback index with a complete pair.
        personal::Clips prior;
        {
            QSettings prefs(work.filePath("playback.ini"),QSettings::IniFormat);
            for(const auto &request:original.requests) {
                const auto bytes=personal::encode(wave(87+prior.size()*7));
                const auto header=QCryptographicHash::hash(request.key.toLatin1()+bytes,QCryptographicHash::Sha256).toHex();
                write(work.filePath(request.key+".take"),header+bytes);
                prefs.setValue(request.lookup,request.key);
                prior.insert(request.slot,bytes);
            }
        }
        require(read(owner)==prior && read(other).isEmpty(),"legacy name pair not isolated");
        NameConnections::Completion reply;
        int sends=0;
        auto send=[&](NameConnections::Choice request,NameConnections::Completion done){
            require(request.text.contains("Toravel"),"wrong pronunciation");
            ++sends;reply=std::move(done);
        };
        {
            FetchQueue q(work.path(),send);
            q.check(replacement);q.start();
            require(sends==1 && q.active(),"replacement not started");
            q.pause();
            reply(wave(67),{});
            wait([&]{return !q.active();});
            require(q.state==FetchQueue::Paused && q.pending()==1 && q.phrases(it->id).isEmpty(),
                    "partial pair marked ready");
            require(!q.selectPlayback(it->id),"partial pronunciation selected");
            require(read(owner)==prior && read(other).isEmpty(),"partial replacement displaced the prior name pair");
        }
        FetchQueue resumed(work.path(),send);
        resumed.check(replacement);
        require(resumed.pending()==1,"restart lost the saved first edit");
        resumed.start();
        require(sends==2,"repeated the first edit");
        const auto pending=reply;
        pending(wave(103),{});
        wait([&]{return !resumed.active();});
        const auto pair=resumed.phrases(it->id);
        require(pair.size()==2 && read(owner)==pair && pair!=prior && read(other).isEmpty(),
                "complete name pair was not restored on reopen");
        pending(wave(120),{});
        require(read(owner)==pair && sends==2,"late duplicate changed a saved pair");
        qInfo("PASS line 813 prior pair, pause, character isolation, restart, complete replacement and late reply");
        FetchQueue cached(work.path(),send);
        cached.check(original);
        require(!cached.pending() && read(owner)==pair,"browsing cached names changed playback");
        cached.stillCurrent=[] {return false;};
        require(!cached.selectPlayback(it->id) && read(owner)==pair,"stale selection changed playback");
        cached.stillCurrent=[] {return true;};
        require(cached.selectPlayback(it->id) && read(owner)==prior && read(other).isEmpty(),
                "cached pronunciation did not survive restart");
        cached.check(replacement);
        require(read(owner)==prior && cached.selectPlayback(it->id) && read(owner)==pair && sends==2,
                "switching back to an earlier pronunciation sent another request or lost a name");
        qInfo("PASS selecting both saved pronunciations, no resend, stale profile ignored");
    }
    // Exercise two authenticated packs against the same sandbox game folder.
    static void checkPackSwitch(Library &game,const Character &player) {
        const auto other=qEnvironmentVariable("LITE_TEST_OTHER_PACK");
        if(other.isEmpty()) return;
        Library preview(other);
        recovery::attach(preview);
        QTemporaryDir tmp;
        const auto folder=tmp.path()+"/Interface/AddOns/DMSpeaksLiteQuest";
        require(tmp.isValid() && QDir().mkpath(folder+"/Recordings"),"mock game");
        write(folder+"/Catalog.lua",game.read("Catalog.lua"));
        write(folder+"/Recorded.lua",game.read("Recorded.lua"));
        personal::Identity who{player.region,player.name,player.realm,player.traits};
        const auto sample=personal::encode(wave());
        auto find=[](const Library &pack,const QString &id) -> const Line & {
            for(const auto &r:pack.lines) if(r.id==id) return r;
            throw std::runtime_error("Missing name/class fixture");
        };
        const auto activePin=game.lines.first().catalogPin;
        const auto previewPin=preview.lines.first().catalogPin;
        const bool pairedChange=(activePin==racepack::pairedCatalog)!=(previewPin==racepack::pairedCatalog);
        const bool classChange=(activePin==racepack::joinCatalog)!=(previewPin==racepack::joinCatalog);
        if(pairedChange) {
            for(const auto id:{"4025","5213","5333"}) {
                const auto &active=find(game,id);
                const auto &alt=find(preview,id);
                require(active.recovered && alt.recovered,"lost fixed name");
                const auto &p=*active.recovered;
                const auto &q=*alt.recovered;
                require(p.parts.size()==1 && q.parts.size()==1 && p.clip==q.clip &&
                        p.parts[0].begin==q.parts[0].begin && p.parts[0].end==q.parts[0].end,
                        "name span changed");
                const auto pcm=p.decode(game,active);
                require(pcm.size()==p.frames*2 && q.decode(preview,alt).size()==q.frames*2,"short fixed recording");
                const personal::Clips clips{{p.clip,game.ogg(active,p.clip)}};
                write(folder+"/Recordings/"+active.file(p.clip),clips.value(p.clip));
                personal::update(folder,who,active,clips);
                require(personal::installed(folder,who,{active}).value(id)==clips &&
                        personal::installed(folder,who,{alt}).isEmpty(),"incompatible name used across gender packs");
                for(const auto &attempt:{clips,personal::Clips{}}) {
                    bool refused=false;
                    try { personal::update(folder,who,alt,attempt); } catch(const std::exception &) { refused=true; }
                    require(refused && personal::installed(folder,who,{active}).value(id)==clips,
                            "wrong gender pack changed a name");
                }
                personal::update(folder,who,active,{});
                require(personal::installed(folder,who,{active}).isEmpty(),"fixed name restore failed");
            }
            qInfo("PASS gender edits kept all three name spans and blocked mismatched overlays and restores");
        }
        int differences=0;
        for(auto id:{"132","213","3134"}) {
            const auto &active=find(game,id);
            const auto &alternate=find(preview,id);
            personal::Clips clips;
            for(const auto &s:active.order) if(s.key=="n") clips.insert(s.fallback,sample);
            require(!clips.isEmpty(),"no name placement in class fixture");
            personal::update(folder,who,active,clips);
            for(auto role:{"druid","hunter","mage","paladin","priest","rogue","shaman","warlock","warrior"}) {
                who.traits["c"]=role;
                const bool same=active.sequence(who.traits)==alternate.sequence(who.traits);
                const auto read=personal::installed(folder,who,{alternate});
                require(same ? read.value(id)==clips : read.isEmpty(),"saved name crossed a different class sequence");
                if(!same) ++differences;
            }
            if(classChange && QString(id)=="3134") {
                who.traits["c"]="warrior";
                bool refused=false;
                try {personal::update(folder,who,alternate,clips);} catch(const std::exception &){refused=true;}
                require(refused && personal::installed(folder,who,{active}).value(id)==clips,
                        "different class context allowed a write or lost the original");
                bool restoreRefused=false;
                try {personal::update(folder,who,alternate,{});} catch(const std::exception &){restoreRefused=true;}
                require(restoreRefused && personal::installed(folder,who,{active}).value(id)==clips,
                        "different class context allowed a restore or lost the original");
                who.traits["c"]="mage";
                personal::update(folder,who,alternate,clips);
                require(personal::installed(folder,who,{active}).value(id)==clips,"unchanged Mage context lost");
            }
        }
        // Both name positions share audio with another line. A matching restore
        // must clear both positions without removing a file still in use.
        const auto &pair=find(game,"813");
        const auto &otherPair=find(preview,"813");
        personal::Clips both;
        for(const auto &s:pair.order) if(s.key=="n") both.insert(s.fallback,sample);
        require(both.size()==2,"two-name restore fixture");
        personal::update(folder,who,pair,both);
        require(personal::installed(folder,who,{otherPair}).value(pair.id)==both,"paired name preview lost a slot");
        personal::update(folder,who,otherPair,{});
        const auto remaining=personal::installed(folder,who,{pair,find(game,"3134")});
        require(!remaining.contains(pair.id) && !remaining.value("3134").isEmpty(),"restore removed another line");
        QFile script(folder+"/Recorded.lua");
        require(script.open(QIODevice::ReadOnly),"cannot verify restored slots");
        const auto restored=script.readAll();
        for(int slot:both.keys())
            require(!restored.contains(" "+pair.file(slot).toLatin1()+" "),"restore left part of the name pair");
        qInfo("PASS refused mismatched restore, restored matching name pair and kept shared audio");
        require(differences==(classChange?10:0),"unexpected changed class selections");
        qInfo("PASS saved names across two packs, %d changed and %d unchanged selections, safe apply",differences,27-differences);
    }
    static void run(const std::shared_ptr<Library> &pack,auto wait) {
        auto &library=*pack;
        const auto id=QUuid::createUuid().toString(QUuid::Id128);
        Character player;
        player.id=id;player.region="us";player.name=id.left(12);player.realm=id.last(9);
        player.traits={{"g","male"},{"c","warrior"},{"r","orc"}};
        checkPackSwitch(library,player);
        VoiceRoute route{"Test","inert","isolated","local"};
        auto make=[&](const auto &line,const auto &player,bool npc=false){
            return FetchPlan::make(library.lines,line,player,route,"test-only",player.name,npc);
        };
        auto it=std::find_if(library.lines.cbegin(),library.lines.cend(),[&](const auto &line){
            return line.hasSlot("n") && make(line,player).requests.size()>1;
        });
        require(it!=library.lines.cend(),"no editable multi-name line");
        const auto &line=*it;
        const auto p=make(line,player);
        checkRejections(library.lines,line,player,wait);
        {
            auto fish=route;fish.engine="fish_omni";
            auto area=[&](const Character &who,FetchPlan::Scope scope,bool unlocated=false) {
                return FetchPlan::build(library.lines,line,who,fish,"ignored",player.name,scope,{},unlocated);
            };
            auto anonymous=player;anonymous.traits.remove("r");
            auto allAreas=area(anonymous,FetchPlan::All);
            auto contextual=fish;
            contextual.inpaint=true;
            checkPair(library.lines,anonymous,contextual,wait);
            const auto edits=FetchPlan::build(library.lines,line,anonymous,contextual,"",anonymous.name,FetchPlan::All,{});
            checkStartingRecovery(FetchPlan::build(library.lines,line,player,contextual,"",player.name,
                                                    FetchPlan::Starting,{}),wait);
            // Only greetings without adjacent speech may share a request.
            const auto hello=edits.placements.value("9287"), other=edits.placements.value("9288");
            const auto repeated=edits.placements.value("813");
            require(hello.size()==1 && other.size()==1 && repeated.size()==2 &&
                    hello.first()==other.first() && !edits.requests.at(hello.first()).slot &&
                    repeated.first()!=repeated.last() && !repeated.values().contains(hello.first()) &&
                    edits.requests.at(repeated.first()).slot==repeated.firstKey() &&
                    edits.requests.at(repeated.last()).slot==repeated.lastKey(),
                    "ordinary greetings or independent contextual edits grouped incorrectly");
            qInfo("PASS two ordinary greetings and two contextual edits use three requests");
            // Validate the actual stock Ogg and transcript for each edit without sending speech.
            const Selection selection{anonymous,line,{},{},pack};
            QSet<QString> keys;
            for(const auto &row:library.lines) {
                if(!allAreas.placements.contains(row.id) || (!row.recovered && row.order.size()==1)) continue;
                const auto slotsForLine=edits.placements.value(row.id);
                require(!slotsForLine.isEmpty(),"name edit lost a line");
                for(auto it=slotsForLine.cbegin();it!=slotsForLine.cend();++it) {
                    const auto &req=edits.requests.at(it.value());
                    const auto &legacy=allAreas.requests.at(allAreas.placements.value(row.id).value(it.key()));
                    require(req.line==row.id && req.slot==it.key() && req.occurrence>0 &&
                            req.key!=legacy.key && req.lookup!=legacy.lookup && !keys.contains(req.key),
                            "contextual name edit reused another placement");
                    const auto gap=NameGap::read(selection,{NameConnections::Choice::Preview,
                        req.text,req.voice,{},edits.profile,req.pin,req.transcript,req.line,
                        req.pronunciation,req.slot,req.occurrence});
                    require(gap.revised.count(req.pronunciation)==1 &&
                            QString(gap.revised).replace(req.pronunciation,"Adventurer")==gap.original,
                            "edit modified another name or neighboring words");
                    keys.insert(req.key);
                }
            }
            require(!keys.isEmpty(),"no contextual name placements");
            qInfo("PASS %d contextual transcript and stock clip checks without generation",int(keys.size()));
            require(!area(anonymous,FetchPlan::Starting).issue.isEmpty(),"unknown starting area");
            QSet<QString> actors;
            int placementsCount=0;
            for(const auto &row:library.lines) {
                if(!row.canName() || row.sequence(anonymous.traits).isEmpty()) continue;
                require(allAreas.placements.contains(row.id),"missing editable line");
                for(const auto index:allAreas.placements.value(row.id)) {
                    const auto &req=allAreas.requests.at(index);
                    require(req.voice==FetchPlan::recordedVoice(row) && !req.voice.isEmpty() && req.pin.size()==64 &&
                            req.transcript.size()==64 && req.npc==row.npc,"Fish voice or pins");
                    ++placementsCount;actors.insert(req.voice);
                }
            }
            require(actors.size()>1 && placementsCount>=allAreas.placements.size(),"coverage collapsed");
            for(const auto &race:QStringList{"Human","Orc","Dwarf","Night Elf","Undead","Tauren","Gnome","Troll"}) {
                auto who=player;who.traits["r"]=race;
                auto start=area(who,FetchPlan::Starting), near=area(who,FetchPlan::Nearby);
                auto plus=area(who,FetchPlan::Nearby,true);
                require(start.issue.isEmpty() && !start.placements.isEmpty() &&
                        plus.placements.size()==near.placements.size()+near.unlocated,"starter or unlocated coverage");
                for(auto it=start.placements.cbegin();it!=start.placements.cend();++it)
                    require(near.placements.contains(it.key()),"starting zone omitted");
            }
            auto hosted=route;hosted.method="cloud";hosted.engine="openai";
            auto batches=[&](QHash<QString,QString> ids) {return FetchPlan::build(library.lines,line,anonymous,
                hosted,"never broadcast",player.name,FetchPlan::All,ids);};
            require(batches({}).requests.isEmpty(),"manual ID broadcast");
            const auto one=batches({{FetchPlan::binding(line),id}});
            require(!one.requests.isEmpty(),"missing scoped speaker mapping");
            for(const auto &r:one.requests) require(r.voice==id && r.npc==line.npc && r.pin.isEmpty() &&
                r.transcript.isEmpty(),"scoped cloud routing");
            QTemporaryDir root;require(root.isValid(),"coverage scan scratch");
            int sent=0;
            FetchQueue queue(root.path(),[&](auto,auto){++sent;});
            queue.scan(allAreas);
            queue.scan(one);
            wait([&]{return !queue.scanning();});
            require(queue.plan.requests.size()==one.requests.size() && !queue.uncertain,"stale scan replaced selection");
            queue.stillCurrent=[] {return false;};
            queue.start();
            wait([&]{return !queue.active();});
            require(!sent && queue.state==FetchQueue::Paused,"stale batch sent");
            qInfo("PASS coverage %d lines, %d placements, %d voices, 8 areas, scoped routes, stale selection",
                  int(allAreas.placements.size()),placementsCount,int(actors.size()));
        }
        auto other=player; other.id+="-other";
        require(make(line,other).requests.first().key!=p.requests.first().key,"cross-character key");
        const auto all=make(line,player,true);
        require(all.placements.contains(line.id),"NPC expansion");
        for(const auto &candidate:library.lines) if(all.placements.contains(candidate.id))
            require(candidate.npc==line.npc,"mixed NPC voices");
        QTemporaryDir scratch;
        require(scratch.isValid(),"infill scratch");
        const auto folder=scratch.path()+"/Interface/AddOns/DMSpeaksLiteQuest";
        const auto cache=scratch.path()+"/names";
        int sends=0;
        NameConnections::Completion callback;
        auto send=[&](NameConnections::Choice request,NameConnections::Completion done){
            require(request.text.contains(player.name) && request.profile==route.profile && request.voice==p.voice,"wrong request");
            ++sends;
            callback=done;
        };
        FetchQueue queue(cache,send);
        queue.check(p);queue.start(); queue.start();
        require(sends==1 && queue.active() && queue.phrases(line.id).isEmpty(),"first reservation");
        FetchQueue rival(cache,send);
        rival.check(p);rival.start();
        require(sends==1 && rival.state==FetchQueue::Held,"duplicate claim");
        queue.pause();
        const auto first=callback;
        first(wave(),{});first({},{"duplicate"});
        wait([&]{return !queue.active();});
        require(queue.state==FetchQueue::Paused && queue.pending()==p.requests.size()-1 &&
                queue.phrases(line.id).isEmpty(),"pause or partial substitution");
        queue.start(); first({},{"late"});
        while(queue.active()) {
            int n=sends;
            auto done=callback;done(wave(),{});
            wait([&]{return !queue.active() || n!=sends;});
        }
        require(queue.state==FetchQueue::Complete && sends==p.requests.size() && queue.covered()==1,"infill completion");
        rival.check(p);rival.start();
        auto clips=rival.phrases(line.id);
        require(!clips.isEmpty() && clips.size()==p.placements.value(line.id).size() &&
                sends==p.requests.size(),"cache reuse");
        for(const auto &bytes:clips) require(personal::frames(bytes)==4800,"encoded duration");
        queue.check(make(line,other));queue.start();queue.stop();callback({},{"synthetic timeout"});
        const int last=sends;
        rival.check(queue.plan);rival.start();
        require(rival.state==FetchQueue::Held && sends==last && rival.uncertain==1,"uncertain replay");
        require(QDir().mkpath(folder+"/Recordings"),"mock WoW path");
        const auto catalog=library.read("Catalog.lua");
        // Beta 3 is playback-only. Every newer pack must exercise the writer.
        if(QCryptographicHash::hash(catalog,QCryptographicHash::Sha256).toHex()==
              "0242ccee3947194fa2d2041c15807468abf43797745e408ebce9a878f949a1a8") return;
        const auto original=library.read("Recorded.lua");
        write(folder+"/Recorded.lua",original);
        const personal::Identity who{player.region,player.name,player.realm};
        write(folder+"/Catalog.lua",catalog+" ");
        bool wrongPack=false;
        try {personal::update(folder,who,line,clips);} catch(...) {wrongPack=true;}
        require(wrongPack && QDir(folder+"/Recordings").entryList(QDir::Files).isEmpty(),"accepted an edited catalog");
        require(QFile::remove(folder+"/Catalog.lua"),"cannot reset fixture");
        write(folder+"/Catalog.lua",catalog);
        auto partial=clips;partial.erase(partial.begin());
        bool refused=false;
        try {personal::update(folder,who,line,partial);} catch(...) {refused=true;}
        require(refused,"accepted a partial name");
        personal::update(folder,who,line,clips);
        require(FetchQueue::playback(cache,library.lines,player,{route}).value(line.id)==clips &&
                FetchQueue::playback(cache,library.lines,other,{route}).isEmpty(),
                "generated name cache crossed characters or lost an occurrence");
        auto twin=player;
        twin.realm+="-other"; // Explicitly reuse the roster ID as well as the name.
        require(FetchQueue::playback(cache,library.lines,twin,{route}).isEmpty(),
                "Generated names crossed realms with identical profile IDs");
        auto stranger=who;stranger.realm+="-other";
        require(personal::installed(folder,who,library.lines).value(line.id)==clips &&
                personal::installed(folder,stranger,library.lines).isEmpty(),"applied name preview identity");
        qInfo("PASS offline generated and applied names, multiple slots, character and realm isolation");
        const auto oldTemplate=qEnvironmentVariable("LITE_TEST_PREVIOUS_TEMPLATE");
        QByteArray expected;
        if(!oldTemplate.isEmpty()) {
            QFile legacy(oldTemplate),active(folder+"/Recorded.lua");
            require(legacy.open(QIODevice::ReadOnly) && active.open(QIODevice::ReadOnly),"migration inputs");
            const auto body=legacy.readAll();
            expected=active.readAll();
            active.close();
            const auto boundary=expected.indexOf("]=]\n",original.size());
            require(boundary>original.size() && QCryptographicHash::hash(body,QCryptographicHash::Sha256).toHex()==
                "8b6ad03fa7427af54e35da530b559f2f94b0cf69b1c73dc9baf2fbcac035ee58","previous template mismatch");
            auto previous=expected.left(boundary+4)+body;
            require(active.remove(),"reset overlay");
            write(active.fileName(),previous+" ");
            bool rejected=false;
            try {personal::update(folder,who,line,clips);} catch(...) {rejected=true;}
            require(rejected && active.open(QIODevice::ReadOnly) && active.readAll()==previous+" ","accepted modified overlay");
            active.close();
            require(active.remove(),"reset prior fixture");
            write(active.fileName(),previous);
        }
        personal::update(folder,who,line,clips);
        if(!expected.isEmpty()) {
            QFile active(folder+"/Recorded.lua");
            require(active.open(QIODevice::ReadOnly) && active.readAll()==expected,"prior overlay migration");
            qInfo("PASS saved name migration and modified overlay refusal");
        }
        auto lua=qEnvironmentVariable("LITE_TEST_LUA");
        if(!lua.isEmpty()) {
            QProcess proc;proc.setWorkingDirectory(folder);
            proc.start(lua,{"-",line.id,player.name,player.realm});
            require(proc.waitForStarted(),"test Lua unavailable");
            proc.write(R"LUA(
local api={}
local id,first,last=arg[1],arg[2],arg[3]
function UnitFullName() return first,last end
function UnitSex() return 2 end
function UnitRace() return "Orc" end
function UnitClass() return "Warrior" end
function GetCVar() return "US" end
assert(loadfile("Catalog.lua"))("DMSpeaksLiteQuest",api)
local row=assert(api.lines[id])
assert(loadfile("Recorded.lua"))("DMSpeaksLiteQuest",api)
local base=assert(api.chooseRecording(row,{useName=false}))
DMSpeaksLiteQuestPrefs={useName=true}
local chosen=assert(api.chooseRecording(row,DMSpeaksLiteQuestPrefs))
local direct=assert(api.lookup(id))
assert(#chosen==#base and #direct==#base)
for i,step in ipairs(row.order) do
    assert(chosen[i].file==direct[i].file)
    if type(step)=="table" and step.kind=="n" then
        assert(chosen[i].file:match("^Name%-%x+%.ogg$"))
        assert(io.open("Recordings/"..chosen[i].file,"rb")):close()
    else assert(chosen[i].file==base[i].file) end
end
last=last.."other"
local fallback=assert(api.chooseRecording(row,DMSpeaksLiteQuestPrefs))
for i,clip in ipairs(base) do assert(fallback[i].file==clip.file) end
)LUA");
            proc.closeWriteChannel();
            if(!proc.waitForFinished() || proc.exitCode()!=0) throw std::runtime_error(proc.readAllStandardError().constData());
            qInfo("PASS dynamic Lua name placement, other character fallback and stock order");
        }
        personal::update(folder,who,line,{});
        QFile restored(folder+"/Recorded.lua");
        require(restored.open(QFile::ReadOnly) && restored.readAll()==original &&
                QDir(folder+"/Recordings").entryList(QDir::Files).isEmpty(),"restore Adventurer");
        // Release the inspection handle before the next atomic replacement on Windows.
        restored.close();
        if(library.retakeCatalog) checkRecovered(library,player,folder,who,original,wait);
        qInfo("PASS dynamic character, offline queue, duplicate, pause, resume, late reply, timeout, cache and private Ogg restore");
    }
};
}
