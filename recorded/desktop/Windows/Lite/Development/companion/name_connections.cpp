#include "name_connections.h"
#include <QtWidgets>
#include "speech_cut.h"
#include "studio_connections.h"

namespace lite {
using speech::Profiles;
using Choice = NameConnections::Choice;
struct NameConnections::Data {
    Profiles profiles;
    explicit Data(const QString &path) : profiles(true,path) {}
};

NameConnections::NameConnections(QString settingsPath, QWidget *parent)
    : QObject(parent), d(std::make_unique<Data>(settingsPath)) {}
NameConnections::~NameConnections() = default;

QList<VoiceRoute> NameConnections::routes() const {
    QList<VoiceRoute> list;
    for (const auto &p:d->profiles.entries) {
        const auto method=p["transport"].toString();
        if(method!="local" && method!="ssh" && method!="cloud") continue;
        const bool installed=p["engine"]=="installed";
        if(installed && (method!="local" || p["voice"].toString().trimmed().isEmpty() ||
                         p["style"].toString().isEmpty())) continue;
        const auto identity=QCryptographicHash::hash(QJsonDocument(p).toJson(QJsonDocument::Compact),
                                                     QCryptographicHash::Sha256).toHex();
        VoiceRoute route{speech::profileLabel(p),Profiles::id(p),QString::fromLatin1(identity),method,p["engine"].toString(),
                         method!="cloud" && p["engine"]=="fish_omni" && p["model"]=="drama-3",
                         installed?p["voice"].toString():QString{}};
        // Prefer the active connection's completed take during whole-line playback.
        if(route.profile==d->profiles.activeId) list.prepend(route);
        else list.append(route);
    }
    return list;
}

QString NameConnections::activeProfile() const { return d->profiles.activeId; }

static bool manage(QWidget *parent, Profiles &profiles) {
    bool saved=false;
    speech::ConnectionsDialog editor(parent,profiles,false);
    editor.onSaved=[&]{saved=true;};
    editor.setWindowTitle("Lite · Speech connections");
    editor.setObjectName("speechEditor");
    editor.exec();
    return saved;
}
bool NameConnections::edit(QWidget *parent) { return manage(parent,d->profiles); }

namespace {
class Picker final : public QDialog {
    Profiles &profiles;
    QFormLayout *form;
    QComboBox *routes,*bank,*effects;
    QLineEdit *name,*voice;
    QPushButton *generate;
    QLabel *note, *submitted;
    const QStringList phrases;
    void reload() {
        QSignalBlocker block(routes);
        routes->clear();
        routes->addItem("Installed voices",QString());
        for (const auto &p:profiles.entries)
            routes->addItem(speech::profileLabel(p),Profiles::id(p));
        routes->setCurrentIndex(qMax(0,routes->findData(profiles.activeId)));
        changed();
    }
    QJsonObject selected() const {
        return profiles.entries.value(profiles.indexOf(routes->currentData().toString()));
    }
    void changed() {
        const auto p=selected();
        const bool direct=routes->currentIndex()==0;
        const bool savedLocal=p["engine"]=="installed";
        const bool cloud=p["transport"]=="cloud";
        const bool ssh=p["transport"]=="ssh";
        form->setRowVisible(bank,direct);
        form->setRowVisible(effects,direct);
        form->setRowVisible(voice,!direct);
        voice->setReadOnly(savedLocal);
        voice->setText(p["voice"].toString());
        voice->setPlaceholderText(p["engine"]=="fish_omni"?"Profile on speech host":"Voice ID or provider voice name");
        generate->setText(cloud || ssh?"Send and preview":"Preview name");
        generate->setAutoDefault(false);
        if (cloud) {
            note->setText(tr("Send the text above to %1 using %2. Each request may incur a charge. No audio is uploaded.")
                .arg(p["engine"].toString(),p["model"].toString().isEmpty()?p["language"].toString():p["model"].toString()));
        } else if (ssh) {
            note->setText(tr("Send the text above to the speech host %1 over SSH.").arg(p["host"].toString()));
        } else if (direct && !bank->count()) {
            note->setText("No installed voices found. Choose a saved connection or add one in Manage.");
        } else if (savedLocal) {
            note->setText(p["voice_label"].toString()+" · Runs on this computer.");
        } else {
            note->setText("Preview on this computer. The game and the recording ZIP stay unchanged.");
        }
        enable();
    }
    void enable() {
        auto texts=phrases;
        for (auto &text:texts) text.replace("Adventurer",name->text().trimmed());
        submitted->setText(texts.join("\n"));
        const bool valid=routes->currentIndex()==0 ? bank->count() && effects->count() : !voice->text().trimmed().isEmpty();
        generate->setEnabled(valid && !name->text().trimmed().isEmpty());
    }
public:
    Picker(QWidget *parent,Profiles &store,const QString &original,const QJsonObject &installed,const QStringList &templates)
        : QDialog(parent),profiles(store),phrases(templates) {
        setWindowTitle("Name audio · "+original);
        setMinimumWidth(510);
        form=new QFormLayout(this);
        form->setContentsMargins(22,22,22,22);
        form->setVerticalSpacing(12);
        form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
        name=new QLineEdit(original);
        name->setObjectName("pronunciation");
        name->setMaxLength(200);
        form->addRow("Pronunciation",name);
        routes=new QComboBox;
        routes->setObjectName("nameConnection");
        auto *manageButton=new QPushButton("Manage…");
        manageButton->setAutoDefault(false);
        auto *row=new QHBoxLayout;
        row->addWidget(routes,1);
        row->addWidget(manageButton);
        form->addRow("Connection",row);
        bank=new QComboBox;
        effects=new QComboBox;
        for (auto &pair:QList<QPair<QString,QComboBox*>>{{"voices",bank},{"styles",effects}}) {
            for (auto item:installed.value(pair.first).toArray()) {
                const auto value=item.toObject();
                pair.second->addItem(value["label"].toString(),value["id"].toString());
            }
        }
        if(bank->findData("flite/slt")>=0) bank->setCurrentIndex(bank->findData("flite/slt"));
        form->addRow("Installed voice",bank);
        form->addRow("Style",effects);
        voice=new QLineEdit;
        voice->setObjectName("nameVoice");
        form->addRow("Voice",voice);
        submitted=new QLabel;
        submitted->setTextFormat(Qt::PlainText);
        submitted->setWordWrap(true);
        submitted->setObjectName("previewPhrases");
        form->addRow(phrases.size()==1?"1 request":QString("%1 requests").arg(phrases.size()),submitted);
        note=new QLabel;
        note->setTextFormat(Qt::PlainText);
        note->setWordWrap(true);
        note->setMinimumWidth(440);
        form->addRow(note);
        auto *buttons=new QDialogButtonBox(QDialogButtonBox::Cancel);
        auto *reset=buttons->addButton("Use Adventurer",QDialogButtonBox::ResetRole);
        generate=buttons->addButton("Preview name",QDialogButtonBox::AcceptRole);
        generate->setObjectName("startPreview");
        generate->setDefault(false);
        buttons->button(QDialogButtonBox::Cancel)->setDefault(true);
        form->addRow(buttons);
        connect(manageButton,&QPushButton::clicked,this,[this]{
            manage(this,profiles);
            reload();
        });
        connect(routes,&QComboBox::currentIndexChanged,this,[this]{changed();});
        connect(voice,&QLineEdit::textChanged,this,[this]{enable();});
        connect(name,&QLineEdit::textChanged,this,[this]{enable();});
        connect(reset,&QPushButton::clicked,this,[this]{done(2);});
        connect(buttons,&QDialogButtonBox::rejected,this,&QDialog::reject);
        connect(buttons,&QDialogButtonBox::accepted,this,&QDialog::accept);
        reload();
    }
    Choice choice() const {
        if(result()==2) return {Choice::Reset};
        if(result()!=Accepted || !generate->isEnabled()) return {};
        if(routes->currentIndex()==0)
            return {Choice::Preview,name->text().trimmed(),bank->currentData().toString(),effects->currentData().toString(),{}};
        return {Choice::Preview,name->text().trimmed(),voice->text().trimmed(),{},routes->currentData().toString()};
    }
};

QJsonObject buildRequest(const Profiles &profiles,const Choice &choice) {
    const auto profile=profiles.entries.value(profiles.indexOf(choice.profile));
    const auto method=profile["transport"].toString();
    speech::require(choice.action==Choice::Preview && !profile.isEmpty() &&
        (method=="cloud" || method=="ssh" || method=="local"),"Choose a speech connection.");
    speech::require(!choice.text.trimmed().isEmpty() && !choice.voice.trimmed().isEmpty(),
                    "Enter the pronunciation and choose a voice.");
    // Copy transport settings only. Never forward arbitrary fields from INI,
    // character metadata, the game archive or Studio reference recordings.
    QJsonObject job{{"action","generate"},{"text",choice.text},{"voice",choice.voice},
                    {"tempo","1/1"},{"transport",method},{"engine",profile["engine"]},{"model",profile["model"]}};
    if(!choice.pin.isEmpty() || !choice.transcript.isEmpty()) {
        speech::require((method=="local" || method=="ssh") && profile["engine"]=="fish_omni" &&
                choice.pin.size()==64 && choice.transcript.size()==64,"Invalid recorded voice route.");
        job["pin"]=choice.pin;
        job["transcript_pin"]=choice.transcript;
        job["tempo"]="16/15";
    }
    if(choice.slot>0) {
        speech::require((method=="local" || method=="ssh") && profile["engine"]=="fish_omni" &&
                        profile["model"]=="drama-3" && !choice.pin.isEmpty() &&
                        !choice.edit.isEmpty() && !choice.contextDigest.isEmpty(),
                        "Inpainting needs a compatible Drama 3 host and the original dialogue.");
        job["tempo"]="1/1";
        job["action"]="inpaint";
        for(const auto key:{"edit_pcm","edit_split","edit_source","edit_frames","edit_letters","text"}) job[key]=choice.edit.value(key);
    }
    auto copy=[&](const char *key){if(profile.contains(key)) job[key]=profile[key];};
    if (method=="cloud") {
        copy("region"); copy("language"); copy("aws_profile");
        const auto key=profiles.credential(profile);
        speech::require(!key.isEmpty() || profile["engine"]=="polly",
                        "Open Manage and enter the API credential for this connection.");
        job["name_fetch"]=true;
        job["token"]=key;
        job["confirmed"]=true;
    } else if (profile["engine"]=="installed") {
        copy("style");
    } else {
        copy("port");
        if (method=="ssh") { copy("host"); copy("relay"); copy("ssh_port"); }
    }
    return job;
}
}
Choice NameConnections::choose(QWidget *parent,const QString &name,const QJsonObject &installed,const QStringList &phrases) {
    Picker picker(parent,d->profiles,name,installed,phrases);
    picker.exec();
    return picker.choice();
}

// Only the local cloud adapter can classify a definite refusal. A remote
// error string, a truncated response or an old helper never grants a retry.
static NameConnections::Failure failureFor(const QJsonObject &response,bool cloud) {
    NameConnections::Failure f{response["error"].toString()};
    const int code=response["rejected_status"].toInt();
    const qint64 delay=response["retry_seconds"].toInteger(-1);
    if(cloud && !f.message.isEmpty() && !response.contains("audio") &&
       (code==401 || code==402 || code==403 || code==429) &&
       delay>=0 && delay<=253402300799LL && (code==429 || delay==0)) {
        f.rejectedStatus=code;
        f.retrySeconds=delay;
    }
    return f;
}

void NameConnections::preview(const Choice &choice,Completion done) {
    QJsonObject job;
    try { job=buildRequest(d->profiles,choice); }
    catch (const std::exception &e) { done({},{QString::fromUtf8(e.what()),0,0,true}); return; }
    auto *worker=new speech::SpeechCall(this);
    worker->start(job,[worker,choice,cloud=job["transport"]=="cloud",done=std::move(done)](const QJsonObject &response) {
        worker->deleteLater();
        if (response.contains("error")) {
            auto f=failureFor(response,cloud);
            f.rejectedEdit=!cloud && choice.slot>0 && response["edit_rejected"].toBool() && !response.contains("audio");
            done({},f);
            return;
        }
        if(!choice.pin.isEmpty()) {
            const auto receipt=response.value("receipt").toObject();
            if (choice.slot>0 && (receipt["edit_mode"]!="fim-v1" || receipt["edit_check"]!="slot-v1" ||
                receipt["context_sha256"]!=choice.contextDigest ||
                receipt["text"]!=choice.edit.value("text") || receipt["paced_master"].toObject()["frames"].toInt()<=0)) {
                done({},{"The speech host did not confirm this exact name edit."});
                return;
            }
            if(receipt["reference_sha256"]!=choice.pin || receipt["transcript_sha256"]!=choice.transcript) {
                done({},{"The speech host did not verify the matching recorded voice."});
                return;
            }
        }
        const auto wav=QByteArray::fromBase64(response["audio"].toString().toLatin1(),QByteArray::AbortOnBase64DecodingErrors);
        if (!wav.startsWith("RIFF") || wav.mid(8,4)!="WAVE") {
            done({},{"The speech connection returned no usable WAV."});
            return;
        }
        if(choice.slot>0 && response["receipt"].toObject()["paced_master"].toObject()["sha256"]!=
            QString::fromLatin1(QCryptographicHash::hash(wav,QCryptographicHash::Sha256).toHex())) {
            done({},{"The edited WAV did not match the speech host receipt."});
            return;
        }
        done(wav,{});
    });
}
}

namespace lite {
void checkConnections(const QString &folder, const QString &screenshot) {
    // No personal preferences or live credentials. No network transport.
    const auto path=folder+"/test-connections.ini";
    Profiles store(true,path);
    speech::require(store.entries.isEmpty(),"Expected isolated Lite preferences.");
    speech::ConnectionsDialog editor(nullptr,store,false);
    editor.setObjectName("speechEditor");
    editor.show();
    QApplication::processEvents();
    auto *save=editor.findChild<QPushButton*>("saveSpeechConnection");
    auto *add=editor.findChild<QPushButton*>("newSpeechConnection");
    auto *key=editor.findChild<QLineEdit*>("speechSessionKey");
    auto *remove=editor.findChild<QPushButton*>("removeSpeechConnection");
    auto *title=editor.findChild<QLabel*>("speechFormTitle");
    speech::require(save && add && key && title && remove,"Connection editor controls");
    const auto chooseRoute = [&](const QString &route) {
        // Qt defers deletion of old item widgets after rebuilding the list on save.
        QPushButton *button=nullptr;
        for (int row=0; row<editor.saved->count(); ++row) {
            auto *item=editor.saved->item(row);
            if (item->data(Qt::UserRole+1)!=route) continue;
            button=qobject_cast<QPushButton*>(editor.saved->itemWidget(item));
            break;
        }
        speech::require(button && button->isVisible() && button->isEnabled(),"Missing connection type button: "+route);
        button->click();
        QApplication::processEvents();
        speech::require(editor.method->currentData()==route && button->isChecked() &&
            !editor.saved->currentItem() && !remove->isEnabled() && title->text().startsWith("New "),
            "Connection type must open its own draft");
    };
    chooseRoute("ssh");
    auto *advanced=editor.findChild<QPushButton*>("speechAdvanced");
    speech::require(advanced && advanced->isVisible() && !advanced->isChecked(),"Missing advanced options");
    const auto formSize=editor.size();
    auto testPosition=[&] {return editor.test->mapTo(&editor,QPoint());};
    const auto anchor=testPosition();
    speech::require(editor.host->isVisible() && !editor.relay->isVisible() && editor.profile()["ssh_port"]==22 &&
        !key->isVisible() && editor.findModels->isVisible(),"SSH options");
    advanced->click();
    QApplication::processEvents();
    speech::require(editor.family->isVisible() && editor.relay->isVisible() && editor.size()==formSize &&
                    testPosition()==anchor,"Advanced moved connection controls");
    editor.host->setText("example.invalid");
    editor.name->setText("Unsaved");
    chooseRoute("ssh");
    speech::require(editor.host->text()=="example.invalid","Keep draft on repeat click");
    add->click();
    speech::require(editor.name->text().isEmpty() && editor.host->text().isEmpty() && editor.profile()["transport"]=="ssh" &&
        editor.host->isVisible() && editor.engine->currentIndex()==-1,"New must reset the selected type");
    speech::require(!advanced->isChecked() && !editor.relay->isVisible(),"New must collapse advanced fields");
    const QJsonObject single{{"candidates",QJsonArray{
        QJsonObject{{"family","Fish Audio"},{"name","drama-3"},{"availability","loaded"}}}}};
    editor.showInventory(single);
    QApplication::processEvents();
    speech::require(editor.size()==formSize && testPosition()==anchor && editor.found->isVisible() &&
        !editor.engine->isVisible() && !editor.model->isVisible() && !editor.voice->isVisible() &&
        editor.found->currentIndex()==1 && editor.profile()["model"]=="drama-3" &&
        editor.test->isEnabled() && editor.approved.isEmpty(),"Single result expanded the form or changed authorization");
    advanced->click();
    speech::require(editor.voice->isVisible(),"Missing optional profile override");
    editor.voice->setText("Override");
    editor.showInventory(single);
    advanced->click();
    speech::require(editor.profile()["voice"]=="Override","Lost profile during model refresh");
    editor.found->activated(0);
    speech::require(editor.engine->isVisible() && !editor.found->isVisible(),"Manual selector unavailable");
    qInfo("PASS compact SSH form, single model, advanced overrides and static controls");
    chooseRoute("cloud");
    speech::require(key->isVisible() && !editor.findModels->isVisible() && !editor.host->isVisible(),"Cloud options");
    key->setText("dummy");
    chooseRoute("local");
    speech::require(key->text().isEmpty() && !key->isVisible() && !editor.host->isVisible() &&
        editor.findModels->isVisible() && store.entries.isEmpty(), "Local options and credential isolation");
    const auto has=[&](const QString &engine){return editor.engine->findData(engine)>=0;};
    speech::require(has("installed") && has("fish_omni") && has("compatible"),"Local catalog");
    editor.method->setCurrentIndex(editor.method->findData("ssh"));
    speech::require(has("fish_omni") && has("compatible") && !has("installed"),"SSH catalog");
    const QJsonObject inventory{{"candidates", QJsonArray{
        QJsonObject{{"family","Fish Audio"},{"name","drama-3"},{"availability","loaded"}},
        QJsonObject{{"family","Kokoro"},{"name","sample"},{"availability","stopped"}},
        QJsonObject{{"family","Bark"},{"name","sample2"},{"availability","installed"}},
        QJsonObject{{"family","Bark"},{"name","legacy"}}}}};
    editor.showInventory(inventory);
    speech::require(editor.found->count()==5 && editor.found->itemText(1).contains("Loaded") &&
        editor.found->itemText(2).contains("service stopped") &&
        editor.found->itemText(3).contains("Installed") && editor.found->itemText(4).contains("Files found"),
        "Inventory states and legacy hosts");
    editor.useCandidate(2);
    speech::require(editor.profile()["engine"]=="compatible" && editor.profile()["model"]=="sample" &&
        editor.approved.isEmpty() && editor.offer->isHidden(),"Discovery cannot authorize a load");
    editor.useCandidate(1);
    speech::require(editor.profile()["model"]=="drama-3" && editor.profile()["engine"]=="fish_omni" &&
        editor.profile()["port"]==0 && editor.test->isEnabled(), "Detected model uses automatic port");
    editor.host->setText("another.invalid");
    speech::require(editor.found->count()==0 && editor.engine->currentIndex()==-1,"Clear inventory on host change");
    editor.showInventory(inventory);
    editor.useCandidate(1);
    editor.method->setCurrentIndex(editor.method->findData("local"));
    speech::require(editor.found->count()==0 && editor.engine->currentIndex()==-1,"Clear discovery on route change");
    editor.method->setCurrentIndex(editor.method->findData("cloud"));
    for (const auto engine:{"fish","openai","elevenlabs","azure","google","polly"})
        speech::require(has(engine),"Cloud catalog");
    editor.engine->setCurrentIndex(editor.engine->findData("openai"));
    editor.name->setText("Sample studio");
    editor.voice->setText("alloy");
    key->setText("fictional-session-secret");
    save->click();
    speech::require(editor.isVisible() && store.entries.size()==1,"Save and use must keep editor open");
    const auto cloudId=store.activeId;
    editor.name->setText("Cloud example");
    save->click();
    speech::require(store.entries.size()==1 && store.activeId==cloudId &&
                    store.current().value("name")=="Cloud example","Edit in place");
    const auto test=Choice{Choice::Preview,"Aveline","alloy",{},cloudId};
    auto cloud=buildRequest(store,test);
    const QJsonObject refusalPacket{{"error","declined"},{"rejected_status",429},{"retry_seconds",23}};
    speech::require(cloud["name_fetch"]==true && failureFor(refusalPacket,true).rejectedStatus==429 &&
        failureFor(refusalPacket,true).retrySeconds==23 && !failureFor(refusalPacket,false).rejectedStatus &&
        !failureFor({{"error","HTTP 429"}},true).rejectedStatus,"Typed cloud refusal only");
    for(const auto &extra:QList<QJsonObject>{{{"audio",""}},{{"retry_seconds",-1}},{{"rejected_status",503}},
            {{"rejected_status","429"}},{{"retry_seconds",1.5}},{{"error",""}}}) {
        auto bad=refusalPacket;
        for(auto it=extra.begin();it!=extra.end();++it) bad.insert(it.key(),it.value());
        speech::require(!failureFor(bad,true).rejectedStatus,"Ambiguous reply treated as retryable");
    }
    speech::require(cloud.value("token")=="fictional-session-secret" && cloud.value("text")=="Aveline" &&
        cloud.value("confirmed")==true && !cloud.contains("connection_id") && !cloud.contains("name"),"Cloud request");
    add->click();
    editor.method->setCurrentIndex(editor.method->findData("local"));
    editor.engine->setCurrentIndex(editor.engine->findData("compatible"));
    editor.model->setEditText("sample");
    editor.name->setText("Desktop");
    editor.voice->setText("reader");
    for(auto *spin:editor.findChildren<QSpinBox*>()) if(spin->minimum()==0) spin->setValue(8091);
    save->click();
    speech::require(store.entries.size()==2 && store.current()["port"]==8091,"Local save");
    const auto localId=store.activeId;
    editor.method->setCurrentIndex(editor.method->findData("ssh"));
    editor.host->setText("example.invalid");
    editor.name->setText("SSH example");
    save->click();
    speech::require(store.entries.size()==3 && store.current()["transport"]=="ssh","SSH save");
    const auto sshId=store.activeId;
    QApplication::processEvents();
    add->click();
    speech::require(editor.method->currentData()=="ssh" && editor.host->text().isEmpty() &&
        editor.name->text().isEmpty() && !remove->isEnabled() && !editor.saved->currentItem() &&
        store.entries.size()==3 && store.activeId==sshId,"New cannot edit the selected saved profile");
    editor.selectProfile(store.entries.at(store.indexOf(cloudId)));
    speech::require(key->text()=="fictional-session-secret" && remove->isEnabled(),"Saved profile restored");
    chooseRoute("ssh");
    speech::require(key->text().isEmpty() && editor.name->text().isEmpty() && editor.host->text().isEmpty() &&
        editor.response->toPlainText().isEmpty() && editor.found->count()==0 && store.activeId==sshId,
        "Type selection cannot copy credentials or change the active profile");
    editor.selectProfile(store.entries.at(store.indexOf(sshId)));
    speech::require(editor.host->text()=="example.invalid" && remove->isEnabled(),"SSH saved profile restored");
    qInfo("PASS clickable Local, SSH and Cloud with empty and populated lists, New, isolation and profile restore");
    if(!screenshot.isEmpty()) speech::require(editor.grab().save(screenshot),"Editor screenshot");
    editor.reject();
    // Negative end-to-end IPC checks hit the bundled helper's input guards.
    // No valid endpoint or credential is supplied.
    auto refusal=[](const QJsonObject &invalid,const QString &expected) {
        QProcess helper;
        studio_helper::send(helper,"dmspeaks_speech",invalid);
        speech::require(helper.waitForFinished(10000) && helper.exitCode()==0,"Native speech helper missing");
        auto out=QJsonDocument::fromJson(helper.readAllStandardOutput()).object();
        speech::require(out["error"].toString().contains(expected,Qt::CaseInsensitive) &&
                        !out.contains("audio"),"Invalid request was not refused: "+out["error"].toString());
    };
    refusal({{"action","generate"},{"transport","cloud"},{"engine","openai"},{"text","Example"},
             {"tempo","1/1"},{"voice","alloy"}},"confirmation");
    refusal({{"action","generate"},{"transport","local"},{"engine","compatible"},{"text",""},
             {"model","test"},{"tempo","1/1"},{"voice","reader"}},"delimiter");
    refusal({{"action","generate"},{"transport","ssh"},{"engine","compatible"},{"text","Example"},
             {"voice","reader"},{"model","test"},{"tempo","1/1"},{"port",8091},{"ssh_port",22},
             {"host","!"}},"SSH alias");
    qInfo("PASS bundled speech helper refused invalid local, SSH and unconfirmed online requests");
    Profiles reloaded(true,path);
    speech::require(reloaded.entries.size()==3 && reloaded.activeId==sshId &&
        reloaded.credential(reloaded.entries.first()).isEmpty(),"Reopen without session keys");
    QFile ini(path);
    speech::require(ini.open(QIODevice::ReadOnly) && !ini.readAll().contains("fictional-session-secret"),"Secret leaked");
    for(const auto &id:{localId,sshId}) {
        auto request=buildRequest(reloaded,{Choice::Preview,"Bromrik","reader",{},id});
        speech::require(request["text"]=="Bromrik" && request["port"]==8091 &&
            !request.contains("token") && !request.contains("confirmed") &&
            (id==sshId ? request.value("host")=="example.invalid" : !request.contains("host")),"Transport separation");
    }
    bool refused=false;
    try { buildRequest(reloaded,test); } catch(const std::exception &) {refused=true;}
    speech::require(refused,"Missing cloud credential must not dispatch");
    Picker picker(nullptr,store,"Aveline",{},{"Adventurer","Please, Adventurer"});
    picker.show();
    auto *routes=picker.findChild<QComboBox*>("nameConnection");
    auto *start=picker.findChild<QPushButton*>("startPreview");
    auto *name=picker.findChild<QLineEdit*>("pronunciation");
    speech::require(routes && name && start && routes->currentData()==sshId && start->isEnabled(),"Picker active profile");
    routes->setCurrentIndex(routes->findData(cloudId));
    name->clear();
    speech::require(!start->isEnabled(),"Empty pronunciation");
    auto *text=picker.findChild<QLabel*>("previewPhrases");
    name->setText("  Ave  ");
    speech::require(text && text->text()=="Ave\nPlease, Ave","Incorrect speech disclosure");
    name->setText("Aveline");
    speech::require(start->text()=="Send and preview" && start->isEnabled(),"Remote disclosure");
    routes->setCurrentIndex(routes->findData(localId));
    start->click(); // Picker returns a value only. There is no dispatch in this test.
    const auto chosen=picker.choice();
    speech::require(chosen.profile==localId && chosen.voice=="reader" && chosen.text=="Aveline","Wrong route after switch");
    qInfo("PASS isolated connections, local, SSH, six cloud choices, save, edit, secret isolation and switch");
}
}
