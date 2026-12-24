#pragma once
/// @file studio_connections.h
/// @brief Named speech connections, independent of any open project.
/// Saved settings never contain secrets. Fish keys may use the login keyring.
#include <memory>
#include "studio_fish_keyring.h"
#include "studio_balance.h"
#include "studio_helper.h"
#include <QCheckBox>
#include "studio_settings.h"
#include <QUuid>
#include <QSet>
#include <QPlainTextEdit>
#include <QClipboard>
#include <QResizeEvent>
#include <QStyle>
#include <QListWidget>
#include <QFormLayout>
#include <QScrollArea>
#include <QCloseEvent>
#include <QProcess>
#include <QTimer>
#include <QProgressBar>
#include <QJsonObject>
#include <QJsonDocument>
#include <QDialogButtonBox>
#include <QSpinBox>
#include <QPushButton>
#include <QComboBox>
#include <QLabel>
#include <QLineEdit>
namespace speech {
inline int requestLimit(const QString &engine){
  static const auto policy=[]{
    QFile limits(QCoreApplication::applicationDirPath()+"/studio_request_limits.json");
    return limits.open(QIODevice::ReadOnly)?QJsonDocument::fromJson(limits.readAll()).object():QJsonObject{};
  }();
  return qMax(1,policy[engine].toInt(1));
}
inline QString requestLetter(int slot){
  return slot<=26?QString(QChar('A'+slot-1)):QString::number(slot);
}
inline QString routeLabel(const QString &route) {
  if (route == "cloud") return QObject::tr("Cloud");
  if (route == "ssh") return QObject::tr("SSH");
  return QObject::tr("Local");
}
inline QString profileLabel(const QString &route, const QString &name) {
  return routeLabel(route) + " - " + name;
}
inline QString profileLabel(const QJsonObject &p) {
  return profileLabel(p["transport"].toString(),p["name"].toString());
}
struct Profiles {
  QList<QJsonObject> entries;
  // Session overrides are scoped by ID and never serialized.
  QHash<QString, QString> secrets;
  QString activeId;
  QHash<QString,quint64> revisions; // In memory only, including key-only edits.
  static QString newId() { return QUuid::createUuid().toString(QUuid::WithoutBraces); }
  static QString id(const QJsonObject &p) { return p["connection_id"].toString(); }
  int indexOf(const QString &key) const {
    if (!key.isEmpty())
      for (int i=0; i<entries.size(); ++i)
        if (id(entries[i])==key) return i;
    return -1;
  }
  // Lite supplies its own INI path. Default Studio instances retain native
  // preferences, including the isolated backend used in Studio UI tests.
  QString settingsFile;
  std::unique_ptr<QSettings> preferences() const {
    if (settingsFile.isEmpty()) return std::make_unique<StudioSettings>();
    return std::make_unique<QSettings>(settingsFile,QSettings::IniFormat);
  }
  explicit Profiles(bool load = true, const QString &file = {}) : settingsFile(file) {
    if (!load) return;
    const auto prefs = preferences();
    activeId = prefs->value("speech/activeId").toString();
    const auto oldName = prefs->value("speech/active").toString();
    QSet<QString> seen;
    for (auto row : QJsonDocument::fromJson(prefs->value("speech/profiles").toByteArray()).array()) {
      if (!row.isObject()) continue;
      auto p=row.toObject();
      if (id(p).isEmpty() || seen.contains(id(p))) p["connection_id"]=newId();
      seen.insert(id(p));
      entries << p;
    }
    // Previous versions stored one globally unique active name. Migrate on
    // the next explicit save. Never guess if multiple routes have that name.
    if (activeId.isEmpty() && !oldName.isEmpty()) {
      for (const auto &p : entries) {
        if (p["name"]!=oldName) continue;
        if (!activeId.isEmpty()) { activeId.clear(); break; }
        activeId=id(p);
      }
    }
  }
  QJsonObject current() const { return entries.value(indexOf(activeId)); }
  static QString source(const QJsonObject &p){return p["credential_id"].toString();}
  bool ownsLinks(const QString &owner)const{
    if(!owner.isEmpty())for(const auto &p:entries)if(source(p)==owner)return true;
    return false;
  }
  QJsonObject keyOwner(const QJsonObject &p)const{
    const auto owner=source(p);
    if(owner.isEmpty())return p;
    const auto target=entries.value(indexOf(owner));
    if(!fish_keyring::applies(p)||!fish_keyring::applies(target)||owner==id(p)||!source(target).isEmpty())return {};
    return target;
  }
  QString credential(const QJsonObject &config) const {
    const auto p=keyOwner(config);
    const auto uuid=id(p);
    if(uuid.isEmpty()||p["transport"]!="cloud")return {};
    if(secrets.contains(uuid))return secrets.value(uuid);
    return fish_keyring::applies(p)?fish_keyring::read(uuid):QString();
  }
  // Change the key only for this profile. If preferences cannot be saved,
  // restore the previous key so changing a connection cannot strand it.
  void saveChanges(const QJsonObject &old,const QJsonObject &replacement,bool remember=false) const {
    // Keep an existing independent key intact when linking. Unlinking is explicit.
    if(!source(replacement).isEmpty()){persist();return;}
    const bool wasFish=fish_keyring::applies(old);
    const bool isFish=fish_keyring::applies(replacement);
    const auto uuid=wasFish?id(old):id(replacement);
    if(!fish_keyring::supported || (!wasFish && !isFish)){persist();return;}
    const auto desired=isFish && remember?secrets.value(uuid):QString();
    if(!wasFish && desired.isEmpty()){persist();return;}
    bool ok=false;
    const auto prior=fish_keyring::read(uuid,&ok);
    require(ok,"Unlock the login keyring and try again. No connection changes saved.");
    if(prior==desired){persist();return;}
    require(fish_keyring::write(uuid,desired),"Could not verify the change in your login keyring. Check the keyring and try again.");
    try{persist();}
    catch(...){
      require(fish_keyring::write(uuid,prior),"Could not restore the previous key. Check the connection before use.");
      throw;
    }
  }
  QString fishKey(const QString &name, const QString &voice) const {
    // Pinned batch files carry the hosted voice ID and cloud profile name.
    for (const auto &p : entries)
      if (p["transport"]=="cloud" && p["engine"]=="fish" && p["model"]=="drama-3" &&
          p["name"]==name && p["voice"]==voice)
        return credential(p);
    return {};
  }
  void persist() const {
    const auto prefs = preferences();
    QJsonArray list;
    for (const auto &row : entries) list.append(row);
    prefs->setValue("speech/profiles", QJsonDocument(list).toJson(QJsonDocument::Compact));
    prefs->setValue("speech/activeId", activeId);
    prefs->setValue("speech/active", current()["name"].toString());
    prefs->sync();
    require(prefs->status() == QSettings::NoError, "Could not save connection settings.");
  }
};
/// Send a single JSON request through a private pipe, never on the command line.
class SpeechCall final : public QObject {
  QProcess process;
  QTimer limit;
  std::function<void(QJsonObject)> done;
  void finish(QJsonObject result) {
    if (!done)
      return;
    limit.stop();
    auto callback = std::move(done);
    done = {};
    callback(result);
  }

public:
  explicit SpeechCall(QObject *parent) : QObject(parent) {
    limit.setSingleShot(true);
    connect(&limit, &QTimer::timeout, this, [this] {
      process.kill();
      finish({{"error", "Timed out. Check the service before retrying."}});
    });
    connect(&process, &QProcess::errorOccurred, this, [this](QProcess::ProcessError e) {
      if (e == QProcess::FailedToStart)
        finish({{"error", studio_helper::startError(process)}});
    });
    connect(&process, &QProcess::finished, this, [this](int rc, QProcess::ExitStatus status) {
      auto value = QJsonDocument::fromJson(process.readAllStandardOutput()).object();
      if (status != QProcess::NormalExit || rc != 0 || value.empty())
        value = {{"error", "Speech helper unavailable. Check the installation."}};
      finish(value);
    });
  }
  bool busy() const { return bool(done); }
  void start(QJsonObject req, std::function<void(QJsonObject)> callback) {
    if (busy())
      return;
    const bool fishCloud = req["transport"] == "cloud" && req["engine"] == "fish";
    if (req["action"] == "balance") {
      done = std::move(callback);
      if (!fishCloud) {
        finish({{"error", "Select a Fish Audio cloud connection for the balance."}});
        return;
      }
      requestBalance(this, req["token"].toString(), [this](QJsonObject value) { finish(value); });
      return;
    }
    if (fishCloud && req["action"] == "test" && req.take("include_balance").toBool()) {
      done = [this, token = req["token"].toString(), callback = std::move(callback)]
             (QJsonObject catalog) mutable {
        if (catalog.contains("error") || !catalog.contains("server")) {
          callback(catalog);
          return;
        }
        done = std::move(callback);
        requestBalance(this, token, [this, catalog](QJsonObject value) mutable {
          auto lines = catalog["server"].toString().split('\n');
          lines.insert(1, "Fish API balance · " + value["message"].toString(value["error"].toString()));
          catalog["server"] = lines.join('\n');
          finish(catalog);
        });
      };
    } else {
      done = std::move(callback);
    }
    limit.start(req["action"] == "load" ? 1280000 : (req["action"] != "generate" && req["action"] != "inpaint") ? 24000 : 240000);
    studio_helper::send(process, req.value("engine") == "installed" ? "dmspeaks_voices" : "dmspeaks_speech", req);
  }
};
class ConnectionsDialog final : public QDialog {
  Profiles &profiles;
  const bool batchOptions;
  SpeechCall call{this};
  QWidget *fields;
  QLabel *feedbackTitle;
  QProcess player;
  QComboBox *styleChoice;
  QPushButton *refreshVoices;
  QLineEdit *sample;
  QString wantedVoice, wantedStyle;
  bool installed() const { return engine->currentData()=="installed"; }
  void selectionChanged() {
    changed();
    if(!installed())return;
    stopSample();
    auto v=installedVoice->currentData().toString();
    const bool valid=!v.isEmpty() && styleChoice->currentIndex()>=0;
    test->setEnabled(valid);
    status->setText(valid?tr("Ready for preview"):tr("Choose an available voice and style."));
    response->setPlainText(valid?tr("%1  ·  %2\n\nRuns on this computer. No account, model download or voice reference required. "
      "Retro styles simulate vintage hardware. Performance directions are not interpreted.")
      .arg(installedVoice->currentText(),styleChoice->currentText()):
      tr("The saved voice or style is unavailable. Choose another or refresh the list."));
  }
  void stopSample() {
    if(player.state()!=QProcess::NotRunning) {
      player.kill();
      player.waitForFinished(500);
    }
    test->setText(installed()?tr("Preview voice"):tr("Test connection"));
    test->setIcon(installed()?this->style()->standardIcon(QStyle::SP_MediaPlay):QIcon());
  }
  void listVoices() {
    if(!installed()||call.busy())return;
    stopSample();
    busy(true);
    loading->show();
    test->setEnabled(false);
    status->setText(tr("Finding voices…"));
    call.start({{"engine","installed"},{"transport","local"},{"action","voices"}},[this](QJsonObject r){
      loading->hide();
      busy(false);
      QSignalBlocker lock(installedVoice), other(styleChoice);
      installedVoice->clear();
      styleChoice->clear();
      auto populate=[&](QComboBox *box,const QString &field){
        for(auto value:r[field].toArray()){
          auto item=value.toObject();
          box->addItem(item["label"].toString(),item["id"].toString());
        }
      };
      populate(installedVoice,"voices");
      populate(styleChoice,"styles");
      if(r.contains("error")) {
        status->setText(tr("No voices available"));
        response->setPlainText(r["error"].toString());
        return;
      }
      int idx=installedVoice->findData(wantedVoice);
      if(wantedVoice.isEmpty()) {
        idx=installedVoice->findData("espeak/English (America)");
        if(idx<0)idx=0;
      }
      installedVoice->setCurrentIndex(idx);
      styleChoice->setCurrentIndex(styleChoice->findData(wantedStyle.isEmpty()?QString("natural"):wantedStyle));
      selectionChanged();
    });
  }
  void previewVoice() {
    if(player.state()!=QProcess::NotRunning){stopSample();status->setText(tr("Stopped"));return;}
    if(call.busy())return;
    auto job=profile();
    job["action"]="generate"; job["tempo"]="1/1"; job["text"]=sample->text();
    busy(true); loading->show();status->setText(tr("Rendering sample…"));
    call.start(job,[this](QJsonObject r){
      loading->hide();busy(false);
      auto wav=QByteArray::fromBase64(r["audio"].toString().toLatin1());
      if(!wav.startsWith("RIFF")){
        status->setText(tr("Preview unavailable"));
        response->setPlainText(r["error"].toString());
        return;
      }
      test->setText(tr("Stop preview"));
      test->setIcon(style()->standardIcon(QStyle::SP_MediaStop));
      status->setText(tr("Playing on this computer…"));
      player.start("ffplay",{"-nodisp","-autoexit","-v","error","-f","wav","-i","pipe:0"});
      player.write(wav);player.closeWriteChannel();
    });
  }
  QFormLayout *form;
  QLabel *status, *voiceLabel;
  QPushButton *save, *add, *remove;
  QLineEdit *region, *language, *key;
  QCheckBox *rememberFish;
  bool keyringUnavailable=false;
  QComboBox *keySource=new QComboBox;
  QWidget *sourceRow=new QWidget;
  QCheckBox *linkMatches=new QCheckBox(tr("Link matching keys"));
  QString ownDraft;
  bool ownRemember=true,ownLocked=false;
  void chooseSource(){
    const auto ref=keySource->currentData().toString();
    const bool linked=!ref.isEmpty();
    if(linked&&!key->isReadOnly()){
      ownDraft=key->text();ownRemember=rememberFish->isChecked();ownLocked=keyringUnavailable;
    }
    key->setReadOnly(linked);
    if(linked){
      auto p=profile();p["credential_id"]=ref;
      key->setText(profiles.credential(p));
      keyringUnavailable=key->text().isEmpty();
    }else{
      key->setText(ownDraft);rememberFish->setChecked(ownRemember);keyringUnavailable=ownLocked;
    }
    form->setRowVisible(rememberFish,!linked&&fish_keyring::supported);
    linkMatches->setChecked(false);linkMatches->setEnabled(!linked);
    changed();
    if(linked)status->setText(keyringUnavailable?tr("Source key unavailable. Check the saved connection."):
                                               tr("Key managed by %1").arg(keySource->currentText()));
  }
  void resetSources(bool available){
    const QSignalBlocker block(keySource);
    keySource->clear();keySource->addItem(tr("This connection"),QString());
    key->setReadOnly(false);ownDraft.clear();ownLocked=false;
    linkMatches->setChecked(false);linkMatches->setEnabled(true);
    if(available)for(const auto &other:profiles.entries){
      if(fish_keyring::applies(other)&&Profiles::id(other)!=editing&&Profiles::source(other).isEmpty())
        keySource->addItem(profileLabel(other),Profiles::id(other));
    }
    form->setRowVisible(sourceRow,available);
  }
  QSpinBox *port, *remote;
  QPushButton *advanced;
  QLabel *modelLabel;
  QScrollArea *formView;
  // Discovery replaces the manual selector in the same row. The model adapter
  // still owns the wire values, even when there is only one possible model.
  bool detected() const { return found->currentIndex()>0; }
  bool needsModelId() const {
    const auto id=engine->currentData().toString();
    return !id.isEmpty() && id!="azure" && id!="google" && id!="installed";
  }
  void layoutOptions() {
    const auto id=engine->currentData().toString();
    const bool cloud=method->currentData()=="cloud", ssh=method->currentData()=="ssh";
    const bool detail=advanced->isChecked() && !cloud && !installed();
    const bool inventory=!cloud && !installed() && found->count()>0;
    modelLabel->setText(cloud ? tr("Provider") : tr("Speech model"));
    engine->setVisible(!inventory);
    modelLabel->setBuddy(inventory ? found : engine);
    found->setVisible(inventory);
    findModels->setVisible(!cloud && !installed());
    advanced->setVisible(!cloud && !installed() && !fromGenerate);
    form->setRowVisible(relay,detail && ssh);
    form->setRowVisible(port,detail && ssh);
    form->setRowVisible(family,detail);
    form->setRowVisible(remote,detail);
    form->setRowVisible(model,needsModelId() && id!="fish_omni" && !detected());
    form->setRowVisible(voice,!id.isEmpty() && !installed() &&
                        (id!="fish_omni" || batchOptions || detail));
  }
  QWidget *requestRow=new QWidget;
  QSpinBox *requestCount=new QSpinBox;
  QLabel *requestNames=new QLabel;
  QString editing;
  QLabel *settingsTitle;
  QHash<QString,QPushButton*> routeButtons;
  void rebuildSaved() {
    const QSignalBlocker lock(saved);
    saved->clear();
    routeButtons.clear();
    for (const QString &route : QStringList{"local","ssh","cloud"}) {
      auto *section = new QListWidgetItem(saved);
      // The button owns the click. Only saved profiles are selectable list items.
      section->setFlags(Qt::ItemIsEnabled);
      section->setData(Qt::UserRole+1,route);
      auto *heading = new QPushButton;
      heading->setObjectName("speechRoute_" + route);
      heading->setAutoDefault(false);
      heading->setCheckable(true);
      heading->setCursor(Qt::PointingHandCursor);
      heading->setStyleSheet("QPushButton { text-align:left; padding-left:10px; font-weight:600; }");
      heading->setToolTip(tr("Set up a new %1 connection").arg(routeLabel(route)));
      heading->setAccessibleName(heading->toolTip());
      saved->setItemWidget(section,heading);
      routeButtons.insert(route,heading);
      connect(heading, &QPushButton::clicked, this, [this,route] {
        if (editing.isEmpty() && method->currentData()==route) {
          indicateRoute();  // A second click must not erase a draft.
        } else {
          QJsonObject draft{{"transport",route}};
          if (editing.isEmpty()) draft["name"]=name->text();
          startNew(draft);
        }
        name->setFocus();
      });
      int count=0;
      for (const auto &p : profiles.entries) {
        if (p["transport"].toString("local")!=route) continue;
        ++count;
        const auto label=profileLabel(p);
        auto *item=new QListWidgetItem(label,saved);
        item->setData(Qt::UserRole,Profiles::id(p));
        item->setSizeHint({0, saved->fontMetrics().height()+14});
        item->setToolTip(label);
        item->setData(Qt::AccessibleTextRole,label);
        if(!Profiles::source(p).isEmpty()){
          const auto owner=profiles.keyOwner(p);
          item->setToolTip(label+tr("\nKey source · %1").arg(owner["name"].toString(tr("Unavailable"))));
        }
      }
      heading->setText(tr("%1  ·  %2").arg(routeLabel(route)).arg(count));
      section->setSizeHint({0, qMax(heading->sizeHint().height()+2, heading->fontMetrics().height()+20)});
      section->setData(Qt::AccessibleTextRole,heading->text());
    }
  }
  void indicateRoute() {
    const QString route=method->currentData().toString();
    for (auto it=routeButtons.cbegin();it!=routeButtons.cend();++it)
      it.value()->setChecked(editing.isEmpty() && it.key()==route);
    name->setPlaceholderText(route=="ssh" ? tr("e.g. Studio server") :
                             route=="cloud" ? tr("e.g. Online narration") : tr("e.g. Desktop speech"));
    settingsTitle->setText(editing.isEmpty()?tr("New %1 connection").arg(routeLabel(route))
                                           :tr("%1 connection settings").arg(routeLabel(route)));
  }
  void startNew(const QJsonObject &draft) {
    const QSignalBlocker lock(saved);
    saved->clearSelection();
    saved->setCurrentRow(-1);
    display(draft);
    for (int row=0;row<saved->count();++row) {
      auto *section=saved->item(row);
      if (section->data(Qt::UserRole+1)==method->currentData()) {
        saved->scrollToItem(section);
        break;
      }
    }
  }
  void selectActive() {
    if (profiles.entries.isEmpty()) { display({}); return; }
    selectProfile(profiles.entries.value(profiles.indexOf(profiles.activeId), profiles.entries.first()));
  }
  bool fromGenerate = false;
  bool ready = false;
  QProgressBar *loading;
  static QLabel *heading(QString text, int size) {
    auto label = new QLabel(text);
    auto font = label->font();
    font.setBold(true);
    font.setPointSize(size);
    label->setFont(font);
    return label;
  }
  void changed() {
    ready = false;
    status->setStyleSheet({});
    if(!installed())response->clear();
    offer->hide();
    approved = {};
    status->setText(tr("Connection not tested"));
    if(installed() && installedVoice->currentIndex()>=0) {
      status->setText(tr("Local voice selected"));
    }
  }
  void providers() {
    advanced->setChecked(false);
    forgetInventory();
    QSignalBlocker lock(engine);
    engine->clear();
    if (method->currentIndex() < 2) {
      engine->addItem(tr("Fish Audio  ·  Drama 3"), "fish_omni");
      engine->addItem(tr("OpenAI-compatible speech server"), "compatible");
      if (method->currentIndex() == 0)
        engine->addItem(tr("Installed voices & retro styles"), "installed");
    } else {
      engine->addItem("Fish Audio", "fish");
      engine->addItem("ElevenLabs", "elevenlabs");
      engine->addItem("OpenAI", "openai");
      engine->addItem("Azure Speech", "azure");
      engine->addItem("Google Cloud Text-to-Speech", "google");
      engine->addItem("Amazon Polly", "polly");
    }
    engine->setCurrentIndex(method->currentIndex() < 2 ? -1 : 0);
    configure();
  }
  void configure() {
    const auto id = engine->currentData().toString();
    const bool online = method->currentIndex() == 2, ssh = method->currentIndex() == 1;
    response->setPlaceholderText(online ? tr("Choose a provider and test the connection.") :
        ssh ? tr("Enter a destination and click Find models, or choose a model manually.") :
              tr("Click Find models to check this computer, or choose a model manually."));
    model->clear();
    model->setPlaceholderText(QString());
    model->setEditable(id == "compatible");
    if (id == "fish_omni")
      model->addItem("Drama 3", "drama-3");
    if (id == "compatible")
      model->setPlaceholderText(tr("Server model ID"));
    if (id == "fish") {
      model->addItem("Drama 3", "drama-3");
      model->addItem("S2.1 Pro", "s2.1-pro");
      model->addItem("S2 Pro", "s2-pro");
    }
    if (id == "openai")
      model->addItems({"gpt-4o-mini-tts", "tts-1", "tts-1-hd"});
    if (id == "elevenlabs") {
      model->addItem("Multilingual v2", "eleven_multilingual_v2");
      model->addItem("Eleven v3", "eleven_v3");
      model->addItem("Flash v2.5", "eleven_flash_v2_5");
    }
    if (id == "polly")
      model->addItems({"neural", "standard"});
    stopSample();
    response->clear();
    wantedVoice.clear();wantedStyle.clear();
    feedbackTitle->setText(installed()?tr("Voice details"):tr("Server response"));
    layoutOptions();
    form->setRowVisible(installedVoice, installed());
    form->setRowVisible(styleChoice, installed());
    form->setRowVisible(sample, installed());
    form->setRowVisible(refreshVoices, installed());
    if(installed()){
      forgetInventory();
      QSignalBlocker v(installedVoice),s(styleChoice);
      installedVoice->clear();
      styleChoice->clear();
      test->setEnabled(false);
      QTimer::singleShot(0,this,[this]{listVoices();});
    }
    test->setEnabled(!id.isEmpty()&&!installed());
    if (!model->isEditable() && model->count() > 0)
      model->setCurrentIndex(0);
    form->setRowVisible(host, ssh);
    form->setRowVisible(key, online && id != "polly");
    const bool fish=online&&id=="fish"&&fish_keyring::supported;
    resetSources(fish);
    form->setRowVisible(rememberFish,fish);
    const int limit=requestLimit(id);
    form->setRowVisible(requestRow,batchOptions&&online&&limit>1);
    requestCount->setRange(1,limit);
    requestCount->setValue(1);
    rememberFish->setChecked(fish);
    keyringUnavailable=false;
    key->setToolTip(fish?tr("Save and use remembers this key in your login keyring. Clear the field and save to forget it."):
                          tr("Kept for this session only."));
    key->setPlaceholderText(id == "google"  ? tr("OAuth access token")
                            : id == "azure" ? tr("Speech resource key")
                                            : tr("API key"));
    form->setRowVisible(region, id == "azure" || id == "polly");
    form->setRowVisible(language, id == "google" || id == "azure");
    voiceLabel->setText(id == "fish_omni" ? tr("Voice profile") : tr("Voice ID"));
    voice->setPlaceholderText(id == "fish_omni" ? tr("Profile on the speech computer")
                               : id == "fish" && batchOptions ? tr("Optional · blank for project recordings in batch export")
                                              : tr("Provider voice name or ID"));
    voice->setToolTip(id == "fish" && batchOptions ? tr("Enter a hosted voice ID, or leave blank to select a project recording in Split generation. Sending recordings requires confirmation.") : QString());
    key->clear();
    voice->clear();

    changed();
  }
  void display(QJsonObject p) {
    family->setCurrentIndex(0);
    editing = Profiles::id(p);
    name->setText(p["name"].toString());
    int i = method->findData(p["transport"].toString());
    { QSignalBlocker loadingProfile(method); method->setCurrentIndex(i < 0 ? 0 : i); }
    providers();
    indicateRoute();
    if (p.contains("engine"))
      engine->setCurrentIndex(engine->findData(p["engine"].toString()));
    configure();
    QString m = p["model"].toString();
    if (!m.isEmpty()) {
      auto idx = model->findData(m);
      if (idx < 0)
        idx = model->findText(m);
      if (idx >= 0)
        model->setCurrentIndex(idx);
      else if (model->isEditable())
        model->setEditText(m);
    }
    host->setText(p["host"].toString());relay->setText(p["relay"].toString());
    port->setValue(p["ssh_port"].toInt(22));
    remote->setValue(p["port"].toInt(0));
    region->setText(p["region"].toString());
    language->setText(p["language"].toString("en-US"));
    if(installed()){
      wantedVoice=p["voice"].toString();
      wantedStyle=p["style"].toString();
    } else voice->setText(p["voice"].toString());
    if (p["transport"]=="cloud" && !editing.isEmpty()) {
      requestCount->setValue(p["parallel"].toInt(1));
      if(fish_keyring::supported && fish_keyring::applies(p)){
        bool ok=false;
        const auto stored=fish_keyring::read(editing,&ok);
        keyringUnavailable=!ok;
        key->setText(profiles.secrets.value(editing,stored));
        rememberFish->setChecked(!stored.isEmpty() || key->text().isEmpty());
        const auto ref=Profiles::source(p);
        if(!ref.isEmpty()){
          if(keySource->findData(ref)<0)keySource->addItem(tr("Missing key source"),ref);
          keySource->setCurrentIndex(keySource->findData(ref));
        }
      }else key->setText(profiles.secrets.value(editing));
    }
    remove->setEnabled(!editing.isEmpty());
    changed();
    if(keyringUnavailable)status->setText(tr("Keyring unavailable. Unlock it and reselect the connection."));
  }
  void commit() {
    if (call.busy())return;
    if (fromGenerate) {
      if (ready)
        accept();
      return;
    }
    auto p = profile();
    if (p["engine"].toString().isEmpty() || (needsModelId() && p["model"].toString().isEmpty())) {
      status->setText(tr("Choose an engine and model."));
      return;
    }
    if (installed() && (p["voice"].toString().isEmpty() || p["style"].toString().isEmpty())) {
      status->setText(tr("Choose an installed voice and style."));
      return;
    }
    if (!installed() && p["transport"] != "cloud" && !p["port"].toInt()) {
      status->setText(tr("Test the host settings or enter a speech port."));
      return;
    }
    auto n = name->text().trimmed();
    if (n.isEmpty()) {
      status->setText(tr("Enter a connection name."));
      return;
    }
    const int index = profiles.indexOf(editing);
    if (!editing.isEmpty() && (index<0 || profiles.entries.at(index)["transport"]!=p["transport"])) {
      status->setText(tr("Select the saved connection again."));
      return;
    }
    for (int i=0; i<profiles.entries.size(); ++i) {
      const auto &old=profiles.entries.at(i);
      if (i!=index && old["transport"]==p["transport"] &&
          old["name"].toString().compare(n, Qt::CaseInsensitive)==0) {
        status->setText(tr("That name is already in %1. Select it to edit or choose another name.")
                        .arg(routeLabel(p["transport"].toString())));
        return;
      }
    }
    if (method->currentIndex() == 1 && host->text().trimmed().isEmpty()) {
      status->setText(tr("Enter an SSH destination."));
      return;
    }
    const auto ref=fish_keyring::applies(p)?keySource->currentData().toString():QString();
    if(!ref.isEmpty())p["credential_id"]=ref;
    if(profiles.ownsLinks(editing)&&(!ref.isEmpty()||!fish_keyring::applies(p)||key->text().trimmed().isEmpty())){
      status->setText(tr("Unlink the other connections before removing or redirecting their key."));return;
    }
    Profiles next=profiles;
    next.activeId=index<0 ? Profiles::newId() : editing;
    p["connection_id"]=next.activeId;
    if(p["transport"]=="cloud"&&requestCount->value()>1)p["parallel"]=requestCount->value();
    if (index<0) next.entries << p;
    else next.entries[index]=p;
    if(ref.isEmpty()){
      next.secrets.remove(next.activeId);
      if (p["transport"]=="cloud" && !key->text().trimmed().isEmpty())
        next.secrets.insert(next.activeId,key->text().trimmed());
    }else if(next.credential(p).isEmpty()){
      status->setText(tr("Choose a saved connection with an available key."));return;
    }
    int linked=0;
    if(linkMatches->isChecked()&&ref.isEmpty()&&fish_keyring::applies(p)){
      const auto value=key->text().trimmed();
      if(value.isEmpty()){status->setText(tr("Enter a key to match."));return;}
      for(auto &candidate:next.entries){
        const auto id=Profiles::id(candidate);
        if(id==next.activeId||!fish_keyring::applies(candidate)||!Profiles::source(candidate).isEmpty()||
           next.ownsLinks(id)||next.credential(candidate)!=value)continue;
        candidate["credential_id"]=next.activeId;++linked;
      }
    }
    try {
      require(!keyringUnavailable,"Unlock the login keyring and reselect the connection before saving.");
      next.saveChanges(profiles.entries.value(index),p,rememberFish->isChecked());
      ++next.revisions[next.activeId];
      for(const auto &entry:next.entries)
        if(Profiles::source(entry)==next.activeId)++next.revisions[Profiles::id(entry)];
      profiles=std::move(next);
      const bool matching=linkMatches->isChecked();
      rebuildSaved();selectActive();
      status->setText(matching?tr("Saved and active · %1 matching connections linked").arg(linked):
                      tr("Saved and active · %1").arg(profileLabel(p)));
      if(onSaved)onSaved();
    } catch (const std::exception &e) {
      status->setText(e.what());
    }
  }

public:
  QListWidget *saved;
  QComboBox *method, *engine, *model;
  QLineEdit *name, *voice, *host, *relay;
  QPushButton *test;
  QComboBox *installedVoice;
  std::function<void()> onSaved;
  void selectProfile(const QJsonObject &p) {
    const auto id=Profiles::id(p);
    if (id.isEmpty()) return;
    for (int i=0; i<saved->count(); ++i)
      if (saved->item(i)->data(Qt::UserRole).toString()==id) {
        saved->setCurrentRow(i);
        return;
      }
  }
  void newInstalledVoice() {
    add->click();
    method->setCurrentIndex(0);
    engine->setCurrentIndex(engine->findData("installed"));
  }
  QJsonObject profile() const {
    if(installed()){
      const auto id=installedVoice->currentData().toString();
      return {{"name",name->text().trimmed()},{"transport","local"},{"engine","installed"},
              {"model",id.section('/',0,0)},{"voice",id},{"style",styleChoice->currentData().toString()},
              {"voice_label",installedVoice->currentText()+" · "+styleChoice->currentText()}};
    }
    return {{"name", name->text().trimmed()},
            {"engine", engine->currentData().toString()},
            {"transport", method->currentData().toString()},
            {"host", method->currentData()=="ssh"?host->text().trimmed():QString()},
            {"relay",method->currentData()=="ssh"?relay->text().trimmed():QString()},
            {"ssh_port", port->value()},
            {"port", remote->value()},
            {"region", region->text().trimmed()},
            {"model", model->isEditable()
                          ? model->currentText().trimmed()
                          : (model->currentData().isValid() ? model->currentData().toString()
                                                            : model->currentText())},
            {"language", language->text().trimmed()},
            {"voice", voice->text().trimmed()}};
  }
  QWidget *offer;
  QLabel *question;
  QPushButton *proceed, *decline;
  QJsonObject approved;
  QPushButton *findModels;
  QComboBox *found, *family;
  QWidget *searchPanel;
  void forgetInventory() {
    QSignalBlocker lock(found);
    found->clear();
    layoutOptions();
  }
  QString availabilityLabel(const QJsonObject &row) const {
    const auto state = row["availability"].toString();
    if (state == "loaded") return tr("Loaded");
    if (state == "stopped") return tr("Installed, service stopped");
    if (state == "installed") return tr("Installed");
    return tr("Files found");
  }
  void useCandidate(int i) {
    if (i < 0)
      return;
    if (i == 0) {
      // Return to the manual selector with the last choice available for editing.
      forgetInventory();
      changed();
      engine->setFocus();
      return;
    }
    auto row = found->itemData(i).toJsonObject();
    if (row.empty())
      return;
    found->setItemText(0,tr("Choose manually…"));
    auto id = row["name"].toString();
    bool fish = row["family"] == "Fish Audio" && id == "drama-3";
    engine->setCurrentIndex(engine->findData(fish ? "fish_omni" : "compatible"));
    if (!fish)
      model->setEditText(id);
    else
      model->setCurrentIndex(model->findData(id));
    found->setCurrentIndex(i);
    layoutOptions();
    changed();
    status->setText(tr("Test the selected model."));
    response->setPlainText(tr("%1 · %2\n%3").arg(id, availabilityLabel(row),
        row["availability"] == "stopped"
          ? tr("Test connection to check whether this host allows startup. Starting a model requires your confirmation.")
          : tr("Test connection to verify the service before saving.")));
  }
  void destinationChanged() {
    if (detected()) {
      engine->setCurrentIndex(-1);
      remote->setValue(0);
    }
    forgetInventory();
  }
  void discover() {
    if (call.busy() || method->currentIndex() == 2)
      return;
    // Refresh is not a destination change. Preserve manually configured
    // service settings and an explicit port while refreshing the inventory.
    if (detected() && engine->currentData()!="fish_omni") engine->setCurrentIndex(-1);
    forgetInventory();
    changed();
    auto ssh = method->currentIndex() == 1;
    QJsonObject job{{"action", "discover"}, {"transport", method->currentData().toString()}};
    if (family->currentIndex() > 0)
      job["family"] = family->currentData().toString();
    if (ssh) {
      if (host->text().trimmed().isEmpty()) {
        status->setText(tr("Enter an SSH destination."));
        host->setFocus();
        return;
      }
      job["host"] = host->text().trimmed();job["relay"]=relay->text().trimmed();
      job["ssh_port"] = port->value();
    }
    busy(true);
    status->setText(tr("Looking for installed models…"));
    response->setPlainText(tr("Checking common model folders and the registered speech service. Nothing will be started."));
    call.start(job, [this](QJsonObject r) {
      busy(false);
      showInventory(r);
    });
  }
  void showInventory(const QJsonObject &result) {
    forgetInventory();
    showResult(result);
    if (result.contains("error"))
      return;
    const auto rows = result["candidates"].toArray();
    QSignalBlocker lock(found);
    if (!rows.empty()) {
      found->addItem(tr("Choose manually…"));
      for (const auto &candidate : rows) {
        const auto obj = candidate.toObject();
        const auto label = tr("%1  ·  %2  ·  %3").arg(obj["family"].toString(),
                                                       obj["name"].toString(), availabilityLabel(obj));
        found->addItem(label, obj);
        found->setItemData(found->count() - 1, label, Qt::ToolTipRole);
      }
      // A single result is unambiguous on a blank form. Do not silently
      // replace a saved voice or service when refreshing its inventory.
      const auto only=rows.first().toObject();
      const bool sameFish=engine->currentData()=="fish_omni" && only["family"]=="Fish Audio" && only["name"]=="drama-3";
      const bool manual=engine->currentIndex()>=0 && !(rows.size()==1 && sameFish);
      if (manual) found->setItemText(0,tr("%1  ·  Manual").arg(engine->currentText()));
      found->setCurrentIndex(manual ? 0 : -1);
      layoutOptions();
      if (!manual && rows.size()==1) {
        useCandidate(1);
        return;
      }
      found->setFocus();
    }
    status->setText(rows.empty() ? tr("No complete model found here")
                    : rows.size() == 1 ? tr("1 model found")
                                       : tr("%1 models found").arg(rows.size()));
  }
  void busy(bool active) {
    fields->setEnabled(!active);
    saved->setEnabled(!active && !fromGenerate);
    add->setEnabled(!active && !fromGenerate);
    remove->setEnabled(!active && !fromGenerate && !editing.isEmpty());
    bar->setEnabled(!active);
  }
  void submit(bool load) {
    if (call.busy())
      return;
    if (engine->currentIndex() < 0)
      return;
    auto job = profile();
    if (needsModelId() && job["model"].toString().isEmpty()) {
      status->setText(tr("Select a model or enter the server model ID."));
      return;
    }
    if (load) {
      if (approved.isEmpty() || approved["connection"].toObject() != job) {
        changed();
        return;
      }
      job["action"] = "load";
      job["load_confirmed"] = true;
      job["profile_id"] = approved["profile_id"];
    } else {
      job["action"] = "test";
      if (job["transport"] == "cloud") {
        job["token"] = key->text();
        if(job["engine"]=="fish"&&!key->text().isEmpty())job["include_balance"]=true;
      }
    }
    approved = {};
    offer->hide();
    ready = false;
    status->setStyleSheet({});
    if (fromGenerate)
      save->setEnabled(false);
    busy(true);
    loading->setVisible(load);
    auto progress = load ? tr("Loading %1 on %2… This can take several minutes.")
                               .arg(model->currentText(),
                                    method->currentIndex() == 1 ? host->text() : tr("this computer"))
                         : tr("Checking the speech service…");
    response->setPlainText(progress);
    status->setText(load ? tr("Waiting for the model to become ready…") : tr("Checking…"));
    call.start(job, [this](QJsonObject r) {
      loading->hide();
      busy(false);
      int value = r["service_port"].toInt();
      if (value > 0 && value <= 65535 && remote->value() == 0)
        remote->setValue(value);
      showResult(r);
    });
  }
  QPlainTextEdit *response;
  QDialogButtonBox *bar;
  void showResult(const QJsonObject &r) {
    bool error = r.contains("error");
    ready = !error && (r["ready"].toBool() || r["loaded"].toBool());
    if (fromGenerate)
      save->setEnabled(ready);
    status->setStyleSheet(ready
                              ? (palette().color(QPalette::Window).lightness() < 128
                                     ? QStringLiteral("QLabel { color: #61d69c; font-weight: bold; }")
                                     : QStringLiteral("QLabel { color: #146a40; font-weight: bold; }"))
                              : QString());
    auto message = error ? r["error"].toString() : r["message"].toString();
    status->setText(error ? tr("Review the response above") : tr("Connection successful"));
    auto raw = r["server"].toString(tr("No server response"));
    if (!r["detail"].toString().isEmpty())
      raw += "\n" + r["detail"].toString();
    if (raw.size() > 16384)
      raw = raw.left(16384) + tr("\n[Response truncated]");
    response->setPlainText(message.isEmpty() ? raw : message + "\n" + raw);
    response->moveCursor(QTextCursor::Start);
    const bool low = r["low_memory"].toBool();
    const bool can = r["installed"].toBool() && r["can_load"].toBool() &&
                     !r["profile_id"].toString().isEmpty() && method->currentIndex() != 2;
    approved = {};
    offer->setVisible(can || low);
    if (can || low) {
      approved = {{"connection", profile()}, {"profile_id", r["profile_id"]}, {"low", low}};
      auto where = method->currentIndex() == 1 ? host->text().trimmed() : tr("this computer");
      question->setText(
          low ? tr("Not enough memory on %1. Can you save your work and close unused files or apps "
                   "there, then check again?")
                    .arg(where)
              : tr("%1 is installed but stopped. Load it on %2?").arg(model->currentText(), where));
      proceed->setText(low ? tr("Check again") : tr("Load model"));
      status->setText(r["memory"].toString());
      decline->setFocus();
    }
    if (ready)
      status->setText(tr("Connected · Ready"));
    if (r["loaded"].toBool()) {
      status->setText(tr("%1 loaded successfully. Ready for speech.").arg(model->currentText()));
      status->setAccessibleName(status->text());
      status->setFocus();
    }
  }
  /// Keep the current batch and destination intact. Only a fresh successful
  /// connection or explicit load can allow speech to proceed.
  void prepareForGeneration(const QJsonObject &result) {
    fromGenerate = true;
    setWindowTitle(tr("Check speech service"));
    bar->setStandardButtons(QDialogButtonBox::Cancel);
    save->setText(tr("Continue"));
    save->setDefault(false);
    for (int i = 0; i < form->rowCount(); ++i) {
      auto item = form->itemAt(i, QFormLayout::FieldRole);
      if (item && item->widget())
        item->widget()->setEnabled(false);
    }
    advanced->hide();
    findModels->hide();
    auto value = result["service_port"].toInt();
    if (value > 0)
      remote->setValue(value);
    busy(false);
    showResult(result);
  }
  void reject() override {
    if (!call.busy())
      QDialog::reject();
  }
  ConnectionsDialog(QWidget *owner, Profiles &p, bool batch = true) : QDialog(owner), profiles(p), batchOptions(batch) {
    setWindowTitle(tr("Connections"));
    resize(842, 542);
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(20, 18, 20, 16);
    layout->setSpacing(14);
    auto *body = new QHBoxLayout;
    body->setSpacing(20);
    layout->addLayout(body, 1);
    auto *rail = new QVBoxLayout;
    body->addLayout(rail);
    auto *choice = new QHBoxLayout;
    choice->addWidget(heading(tr("Connections"), 10), 1);
    add = new QPushButton(tr("+  New"));
    add->setObjectName("newSpeechConnection");
    add->setAutoDefault(false);
    add->setToolTip(tr("Clear this form for a new connection of the selected type"));
    choice->addWidget(add);
    rail->addLayout(choice);
    saved = new QListWidget;
    saved->setFixedWidth(212);
    saved->setSpacing(2);
    saved->setAccessibleName(tr("Saved speech connections"));
    saved->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    rebuildSaved();
    rail->addWidget(saved);
    remove = new QPushButton(tr("Remove connection"));
    remove->setObjectName("removeSpeechConnection");
    remove->setAutoDefault(false);
    rail->addWidget(remove);
    fields = new QWidget;
    body->addWidget(fields, 1);
    auto *right = new QVBoxLayout(fields);
    right->setContentsMargins(0, 0, 0, 0);
    right->setSpacing(11);
    settingsTitle=heading({},12);
    settingsTitle->setObjectName("speechFormTitle");
    auto *formHeader = new QHBoxLayout;
    formHeader->addWidget(settingsTitle,1);
    advanced = new QPushButton(tr("Advanced"));
    advanced->setObjectName("speechAdvanced");
    advanced->setCheckable(true);
    advanced->setAutoDefault(false);
    advanced->setToolTip(tr("Show the search filter, port overrides and other optional settings"));
    formHeader->addWidget(advanced);
    right->addLayout(formHeader);
    form = new QFormLayout;
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    form->setHorizontalSpacing(17);
    form->setVerticalSpacing(8);
    form->setLabelAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    formView = new QScrollArea;
    formView->setWidgetResizable(true);
    formView->setFrameShape(QFrame::NoFrame);
    formView->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    formView->setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Ignored);
    auto *page = new QWidget;
    page->setLayout(form);
    form->setContentsMargins(1,1,6,1);
    form->setFormAlignment(Qt::AlignTop);
    formView->setWidget(page);
    formView->viewport()->setAutoFillBackground(false);
    page->setAutoFillBackground(false);
    formView->setStyleSheet("QScrollArea { background:transparent; border:0; }");
    right->addWidget(formView,1);
    name = new QLineEdit;
    name->setObjectName("connectionName");
    name->setMaxLength(64);
    method = new QComboBox;
    method->addItem(tr("This computer"), "local");
    method->addItem(tr("Remote computer · SSH"), "ssh");
    method->addItem(tr("Online service (API)"), "cloud");
    engine = new QComboBox;
    engine->setPlaceholderText(tr("Choose a model…"));
    engine->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    model = new QComboBox;
    found = new QComboBox;
    found->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    found->setPlaceholderText(tr("Choose a model…"));
    findModels = new QPushButton(tr("Find models"));
    findModels->setAutoDefault(false);
    findModels->setToolTip(
        tr("Check model files and the registered service on this computer or over SSH. "
           "Loaded means the service reported that model. This search never starts it."));
    relay=new QLineEdit;relay->setPlaceholderText(tr("Optional trusted SSH alias"));
    host = new QLineEdit;
    host->setPlaceholderText(tr("SSH alias or user@host"));
    port = new QSpinBox;
    remote = new QSpinBox;
    for (auto s : {port, remote})
      s->setRange(1, 65535);
    remote->setMinimum(0);
    remote->setSpecialValueText(tr("Automatic"));
    remote->setValue(0);
    key = new QLineEdit;
    key->setObjectName("speechSessionKey");
    key->setEchoMode(QLineEdit::Password);
    key->setPlaceholderText(tr("Enter a key or access token"));
    voice = new QLineEdit;
    region = new QLineEdit;
    language = new QLineEdit;
    form->addRow(tr("Name"), name);
    form->addRow(tr("Connect via"), method);
    form->addRow(tr("SSH destination"), host);
    searchPanel = new QWidget;
    auto *searchLayout = new QHBoxLayout(searchPanel);
    searchLayout->setContentsMargins(0, 0, 0, 0);
    family = new QComboBox;
    family->setAccessibleName(tr("Speech model family"));
    family->addItem(tr("All speech models"), "");
    family->addItem(tr("Fish Audio · Drama 3"), "Fish Audio");
    family->addItem(tr("Qwen3-TTS"), "Qwen TTS");
    family->addItem(tr("Breeze TTS 2"), "Breeze TTS");
    family->addItem(tr("Chatterbox"), "Chatterbox");
    family->addItem(tr("CosyVoice"), "CosyVoice");
    family->addItem(tr("Dia2"), "Dia2");
    family->addItem(tr("F5-TTS"), "F5-TTS");
    family->addItem(tr("IndexTTS"), "IndexTTS");
    family->addItem(tr("Kokoro"), "Kokoro");
    family->addItem(tr("Ming 3 TTS"), "Ming TTS");
    family->addItem(tr("MOSS-TTS"), "MOSS-TTS");
    family->addItem(tr("Voxtral TTS"), "Voxtral TTS");
    searchLayout->addWidget(engine,1);
    searchLayout->addWidget(found,1);
    searchLayout->addWidget(findModels);
    modelLabel=new QLabel;
    form->addRow(modelLabel,searchPanel);
    found->setAccessibleName(tr("Discovered speech models"));
    engine->setAccessibleName(tr("Speech model or provider"));
    installedVoice=new QComboBox;
    installedVoice->setObjectName("installedVoice");
    installedVoice->setPlaceholderText(tr("Select a voice on this computer"));
    installedVoice->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    installedVoice->setMinimumContentsLength(18);
    installedVoice->setMaxVisibleItems(14);
    installedVoice->setStyleSheet("QComboBox {combobox-popup: 0;}");
    styleChoice=new QComboBox;
    styleChoice->setPlaceholderText(tr("Choose a style"));
    styleChoice->setObjectName("voiceStyle");
    sample=new QLineEdit(tr("This is the Blue Line. The next stop is Central."));
    sample->setObjectName("sampleText");
    sample->setMaxLength(240);
    refreshVoices=new QPushButton(tr("Refresh voices"));
    refreshVoices->setAutoDefault(false);
    form->addRow(tr("Installed voice"),installedVoice);
    form->addRow(tr("Voice style"),styleChoice);
    form->addRow(tr("Sample text"),sample);
    form->addRow(QString(),refreshVoices);
    form->addRow(tr("Model"), model);
    form->addRow(tr("Region"), region);
    form->addRow(tr("Language"), language);
    voiceLabel = new QLabel;
    form->addRow(voiceLabel, voice);
    form->addRow(tr("SSH relay"),relay);
    form->addRow(tr("SSH port"),port);
    form->addRow(tr("Speech port"),remote);
    form->addRow(tr("Search filter"),family);
    connect(advanced,&QPushButton::toggled,this,[this] { layoutOptions(); });
    auto *sourceLayout=new QHBoxLayout(sourceRow);
    sourceLayout->setContentsMargins(0,0,0,0);
    keySource->setObjectName("speechKeySource");
    keySource->setToolTip(tr("Use a key from another connection to the same provider. Choose This connection to restore its independent key."));
    linkMatches->setObjectName("linkMatchingKeys");
    linkMatches->setToolTip(tr("On Save and use, other connections with this same key will follow future key changes here. Their own keys stay in the keyring until removed."));
    sourceLayout->addWidget(keySource,1);sourceLayout->addWidget(linkMatches);
    form->addRow(tr("Key source"),sourceRow);
    form->addRow(tr("API credential"), key);
    rememberFish=new QCheckBox(tr("Remember API key in this computer’s login keyring"));
    rememberFish->setObjectName("rememberFishKey");
    rememberFish->setToolTip(tr("Uncheck and save for session-only use. This removes the saved key from this computer."));
    form->addRow(QString(),rememberFish);
    requestCount->setObjectName("speechConcurrency");
    requestCount->setAccessibleName(tr("Concurrent requests"));
    requestCount->setToolTip(tr("Default number of simultaneous requests in Split generation. They share this connection’s API credential and text limit."));
    requestCount->setMinimumWidth(62);requestCount->setAlignment(Qt::AlignCenter);
    auto *requestLayout=new QHBoxLayout(requestRow);
    requestLayout->setContentsMargins(0,0,0,0);requestLayout->setSpacing(12);
    requestLayout->addWidget(requestCount);requestLayout->addWidget(requestNames,1);
    auto letters=[this](int count){
      QStringList names;
      for(int i=1;i<=count;++i)names<<requestLetter(i);
      requestNames->setText(count==1?tr("One request at a time"):tr("%1    ·    One shared key").arg(names.join("   ")));
    };
    connect(requestCount,&QSpinBox::valueChanged,this,letters);letters(1);
    form->addRow(tr("Concurrent requests"),requestRow);
    auto *cap = new QHBoxLayout;
    feedbackTitle=heading(tr("Server response"),10);
    cap->addWidget(feedbackTitle);
    cap->addStretch();
    auto *copy = new QPushButton(tr("Copy"));
    copy->setFlat(true);
    copy->setAutoDefault(false);
    cap->addWidget(copy);
    right->addLayout(cap);
    response = new QPlainTextEdit;
    response->setReadOnly(true);
    response->setFixedHeight(qMax(102, response->fontMetrics().lineSpacing()*5+20));
    response->setObjectName("serverResponse");
    response->setTabChangesFocus(true);
    response->setStyleSheet("QPlainTextEdit {padding: 6px;}");
    right->addWidget(response);
    connect(copy, &QPushButton::clicked, this,
            [this] { QApplication::clipboard()->setText(response->toPlainText()); });
    connect(response, &QPlainTextEdit::textChanged, copy,
            [this, copy] { copy->setEnabled(!response->toPlainText().isEmpty()); });
    copy->setEnabled(false);
    loading = new QProgressBar;
    loading->setRange(0, 0);
    loading->setFixedHeight(6);
    loading->setAccessibleName(tr("Waiting for the speech service"));
    loading->hide();
    right->addWidget(loading);
    offer = new QWidget;
    auto *prompt = new QHBoxLayout(offer);
    prompt->setContentsMargins(0, 0, 0, 0);
    question = new QLabel;
    question->setWordWrap(true);
    question->setTextFormat(Qt::PlainText);
    question->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    proceed = new QPushButton;
    decline = new QPushButton(tr("Cancel"));
    proceed->setAutoDefault(false);
    decline->setAutoDefault(false);
    prompt->addWidget(question, 1);
    prompt->addWidget(decline);
    prompt->addWidget(proceed);
    right->addWidget(offer);
    offer->hide();
    connect(decline, &QPushButton::clicked, this, [this] {
      offer->hide();
      approved = {};
      if (fromGenerate) {
        reject();
        return;
      }
      status->setText(tr("No load requested."));
      test->setFocus();
    });
    connect(proceed, &QPushButton::clicked, this, [this] {
      if (!approved.isEmpty())
        submit(!approved["low"].toBool());
    });
    auto *foot = new QHBoxLayout;
    test = new QPushButton(tr("Test connection"));
    status = new QLabel;
    status->setWordWrap(true);
    status->setTextFormat(Qt::PlainText);
    status->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    foot->addWidget(test);
    foot->addWidget(status, 1);
    right->addLayout(foot);
    auto *line = new QFrame;
    line->setFrameShape(QFrame::HLine);
    layout->addWidget(line);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close);
    connect(keySource,&QComboBox::currentIndexChanged,this,&ConnectionsDialog::chooseSource);
    bar = buttons;
    save = buttons->addButton(tr("Save and use"), QDialogButtonBox::AcceptRole);
    save->setObjectName("saveSpeechConnection");
    save->setDefault(true);
    layout->addWidget(buttons);
    connect(findModels, &QPushButton::clicked, this, &ConnectionsDialog::discover);
    connect(family, &QComboBox::activated, this, [this] {
      if (method->currentIndex() == 2 || call.busy())
        return;
      engine->setCurrentIndex(-1);
      remote->setValue(0);
      discover();
    });
    connect(found, &QComboBox::activated, this, &ConnectionsDialog::useCandidate);
    connect(relay, &QLineEdit::textChanged, this, &ConnectionsDialog::destinationChanged);
    connect(host, &QLineEdit::textChanged, this, &ConnectionsDialog::destinationChanged);
    connect(port, &QSpinBox::valueChanged, this, &ConnectionsDialog::destinationChanged);
    connect(method, &QComboBox::currentIndexChanged, this, [this] {
      // A transport change starts a separate draft. Keep compatible voice
      // defaults, but never take the old identity, credentials or SSH route.
      const auto route=method->currentData().toString();
      const auto old=profile();
      auto n=name->text().trimmed();
      const auto hop=relay->text().trimmed();
      const auto suffix=" via "+hop;
      if (route=="local" && !hop.isEmpty() && n.endsWith(suffix,Qt::CaseInsensitive))
        n=n.chopped(suffix.size()).trimmed();
      QJsonObject draft{{"transport",route},{"name",n}};
      if (!detected() && route!="cloud" && (old["engine"]=="fish_omni" || old["engine"]=="compatible"))
        for (auto field : {"engine","model","port","voice"}) draft[field]=old[field];
      startNew(draft);
    });
    connect(engine, &QComboBox::currentIndexChanged, this, [this] { configure(); });
    for (auto x : {name, voice, region, host, relay, key, language})
      connect(x, &QLineEdit::textChanged, this, &ConnectionsDialog::changed);
    for (auto x : {remote, port})
      connect(x, &QSpinBox::valueChanged, this, &ConnectionsDialog::changed);
    connect(model, &QComboBox::currentTextChanged, this, &ConnectionsDialog::changed);
    connect(saved,&QListWidget::currentItemChanged,this,[this](QListWidgetItem *item) {
      if (!item) return;
      const int index=profiles.indexOf(item->data(Qt::UserRole).toString());
      if (index>=0) display(profiles.entries.at(index));
    });
    connect(add,&QPushButton::clicked,this,[this] {
      startNew({{"transport",method->currentData().toString()}});
      name->setFocus();
    });
    connect(remove,&QPushButton::clicked,this,[this] {
      const int index=profiles.indexOf(editing);
      if (index<0) return;
      const auto original=profiles.entries.at(index);
      if(profiles.ownsLinks(editing)){
        status->setText(tr("Other connections use this key. Unlink them first."));return;
      }
      if (QMessageBox::question(this,tr("Remove connection"),
              tr("Remove %1 from saved connections?").arg(profileLabel(original)))!=QMessageBox::Yes)
        return;
      Profiles next=profiles;
      next.entries.removeAt(index);
      next.secrets.remove(editing);
      if (next.activeId==editing) next.activeId.clear();
      try {
        next.saveChanges(original,{});
        profiles=std::move(next);
      } catch (const std::exception &e) {
        status->setText(e.what());
        return;
      }
      rebuildSaved();
      selectActive();
    });
    connect(buttons, &QDialogButtonBox::accepted, this, &ConnectionsDialog::commit);
    connect(buttons, &QDialogButtonBox::rejected, this, &ConnectionsDialog::reject);
    connect(installedVoice,&QComboBox::currentIndexChanged,this,[this]{selectionChanged();});
    connect(styleChoice,&QComboBox::currentIndexChanged,this,[this]{selectionChanged();});
    connect(refreshVoices,&QPushButton::clicked,this,[this]{
      if(installedVoice->currentIndex()>=0)wantedVoice=installedVoice->currentData().toString();
      if(styleChoice->currentIndex()>=0)wantedStyle=styleChoice->currentData().toString();
      listVoices();
    });
    connect(test, &QPushButton::clicked, this, [this] { if(installed())previewVoice();else submit(false); });
    connect(&player,&QProcess::errorOccurred,this,[this](QProcess::ProcessError err){
      if(err==QProcess::FailedToStart){stopSample();status->setText(tr("Install ffplay for voice previews."));}
    });
    connect(&player,&QProcess::finished,this,[this](int rc,QProcess::ExitStatus){
      if(player.state()==QProcess::NotRunning){
        stopSample();status->setText(rc==0?tr("Preview finished"):tr("Preview stopped"));
      }
    });
    connect(this,&QDialog::finished,this,[this]{stopSample();});
    selectActive();
  }
};
} // namespace speech
