#include "fetch_ui.h"
#include "name_edit.h"
#include "personal.h"
#include "name_recovery.h"
#include <QtConcurrent>
#include "transport.h"
#include <QtWidgets>
#ifdef Q_OS_WIN
#include <windows.h>
#endif
namespace lite {
namespace {
class Progress final : public QWidget {
public:
    int phase=0, count=0, total=0;
    bool busy=false;
    QString title, detail;
    Progress() {setFixedSize(316,64);}
    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.setBrush(QColor("#1c1e1c"));
        p.setPen(QColor("#514c41"));
        p.drawRoundedRect(rect().adjusted(0,0,-1,-1),6,6);
        p.save();
        p.translate(24,28);
        for(int i=0;i<12;++i) {
            p.rotate(30);
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(232,192,119,busy?40+((12+i-phase)%12)*19:145));
            p.drawEllipse(QPointF(0,-11),2.1,2.1);
        }
        p.restore();
        p.setPen(QColor("#f5d79d"));
        p.drawText(46,21,fontMetrics().elidedText(title,Qt::ElideRight,259));
        p.setPen(QColor("#f0ede5"));
        p.drawText(46,43,fontMetrics().elidedText(detail,Qt::ElideRight,259));
        p.fillRect(12,54,292,3,QColor("#514c41"));
        if(total) p.fillRect(12,54,292*count/total,3,QColor("#e3bb73"));
    }
#ifdef Q_OS_WIN
    // No injection, memory access or input. Match the chosen client's foreground window.
    void overlayFor(const QString &exe) {
        HWND window=GetForegroundWindow();
        DWORD pid=0;
        if(exe.isEmpty() || !window || IsIconic(window) ||
           !IsWindowVisible(window) || !GetWindowThreadProcessId(window,&pid)) return hide();
        auto process=OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,FALSE,pid);
        if(!process) return hide();
        wchar_t image[32768]; DWORD size=32768;
        const bool match=QueryFullProcessImageNameW(process,0,image,&size) &&
            !exe.compare(QDir::fromNativeSeparators(QString::fromWCharArray(image,size)),Qt::CaseInsensitive);
        CloseHandle(process);
        RECT area{};
        if(!match || !GetClientRect(window,&area)) return hide();
        POINT bottom{area.right,area.bottom};
        if(!ClientToScreen(window,&bottom) || GetForegroundWindow()!=window) return hide();
        const auto scale=GetDpiForWindow(window)/96.0;
        const int w=qRound(scale*width()),h=qRound(scale*height());
        if(area.right<w+92*scale || area.bottom<h+104*scale) return hide();
        if(!isVisible()) show();
        SetWindowPos(reinterpret_cast<HWND>(winId()),HWND_TOPMOST,
                     bottom.x-w-qRound(scale*92),bottom.y-h-qRound(scale*104),
                     w,h,SWP_NOACTIVATE);
    }
#endif
};
struct Dialog final : QDialog {
    FetchQueue &queue;
    Dialog(QWidget *p,FetchQueue &q) : QDialog(p),queue(q) {}
    void reject() override {
        if(queue.active()) {queue.pause();return;}
        QDialog::reject();
    }
};
}
void fetchNames(QWidget *parent,NameConnections &connections,const Selection &s,
                std::function<bool()> current,std::function<void(QHash<QString,QByteArray>)> use) {
    FetchQueue queue(s.cache,[&](auto choice,auto done){ submitName(s,connections,&queue,std::move(choice),std::move(done)); });
    Dialog dialog(parent,queue);
    Transport sound;
    if(QCoreApplication::arguments().contains("--test")) sound.muteDeviceForTest();
    dialog.setObjectName("fetchNames");
    dialog.setWindowTitle("Name infills");
    auto *layout=new QVBoxLayout(&dialog);
    layout->setContentsMargins(20,18,20,16);
    layout->setSpacing(10);
    auto label=[&](const QString &text) {
        auto *l=new QLabel;
        l->setTextFormat(Qt::PlainText);
        l->setWordWrap(true);
        l->setText(text);
        layout->addWidget(l);
        return l;
    };
    label(QString("%1    ·    NPC %2    ·    Line %3").arg(s.player.displayName(),s.line.npc,s.line.id))->setObjectName("heading");
    auto *serviceNote=label("");
    auto *form=new QFormLayout;
    layout->addLayout(form);
    auto *route=new QComboBox;
    route->setObjectName("nameService");
    route->setPlaceholderText("Choose a speech service…");
    auto *edit=new QPushButton("Connections…");
    edit->setObjectName("nameServiceEditor");
    auto *row=new QHBoxLayout;
    row->addWidget(route,1);row->addWidget(edit);
    form->addRow("Speech service",row);
    auto *voice=new QLineEdit;
    voice->setObjectName("nameVoice");
    voice->setPlaceholderText("NPC voice ID or provider voice name");
    voice->setMaxLength(160);
    auto *voiceRow=new QHBoxLayout;
    auto *remember=new QPushButton("Save for speaker");
    remember->setAutoDefault(false);
    voiceRow->addWidget(voice,1);
    voiceRow->addWidget(remember);
    form->addRow("Voice",voiceRow);
    auto *name=new QLineEdit(s.player.name);
    name->setObjectName("pronunciation");
    name->setMaxLength(80);
    form->addRow("Pronunciation",name);
    auto *scope=new QComboBox;
    scope->setObjectName("coverageScope");
    scope->addItems({"Selected line","Matching lines for this speaker","Starting area","Nearby zones","All areas"});
    auto *unknown=new QCheckBox("Include lines without location data");
    form->addRow("Fetch for",scope);
    form->addRow("",unknown);
    auto *coverage=label("");
    coverage->setObjectName("coverageInfo");
    auto *phrases=new QPlainTextEdit;
    phrases->setReadOnly(true);
    phrases->setMaximumHeight(92);
    phrases->setAccessibleName("Phrases to speak");
    layout->addWidget(phrases);
    auto *status=label("");
    status->setMinimumHeight(40);
    auto buttons=[&] {auto *r=new QHBoxLayout;layout->addLayout(r);return r;};
    auto button=[](QHBoxLayout *r,const QString &t) {auto *b=new QPushButton(t);b->setAutoDefault(false);r->addWidget(b);return b;};
    auto *actions=buttons();
    auto *start=button(actions,"Fetch"); start->setObjectName("startPreview");
    auto *pause=button(actions,"Pause");
    auto *stop=button(actions,"Stop");
    actions->addStretch();
    auto *listen=button(actions,"Listen");
    auto *apply=button(actions,"Apply line to WoW…");
    auto *restore=button(actions,"Restore Adventurer…");
    listen->setObjectName("listenName");
    apply->setObjectName("applyName");
    restore->setObjectName("restoreName");
    auto *bottom=buttons();
    auto *close=button(bottom,"Close");
    bottom->addStretch();
    auto *progress=new Progress;
    bottom->addWidget(progress);
    QList<VoiceRoute> routes;
    const auto actor=FetchPlan::binding(s.line);
    QHash<QString,QString> bindings;
    // The selected host determines whether dialogue-aware edits are supported.
    auto active=[&]{return routes.value(route->currentIndex());};
    QSettings voices(s.cache+"/speakers.ini",QSettings::IniFormat);
    QTimer debounce;
    debounce.setSingleShot(true);
    int bytes=0;
    auto scopeMode=[&]{return FetchPlan::Scope(scope->currentIndex());};
    bool reviewed=false, rendering=false;
    quint64 revision=0;
    personal::Clips prepared;
    auto invalidate=[&]{
        ++revision;
        reviewed=false;
        prepared.clear();
        sound.clear();
    };
    auto tracked=[&]{ return s.player.fromGame && s.player.verified && !s.client.isEmpty() &&
                               !s.player.region.isEmpty() && current(); };
    qint64 previousWait=0;
    auto display=[&]{
        progress->count=queue.plan.requests.size()-queue.pending();
        progress->total=queue.plan.requests.size();
        progress->title=QString("%1 of %2 phrases    ·    %3 lines ready").arg(progress->count)
                            .arg(progress->total).arg(queue.covered());
        const int eta=queue.estimateSeconds();
        const auto seconds=queue.waitSeconds();
        progress->detail=seconds?QString("Provider limit · %1s left").arg(seconds):rendering?"Preparing whole line…":queue.scanning()?"Checking saved recordings…":
            queue.active()?QString("%1   ·   %2s   ·   %3").arg(queue.speakerNow()).arg(queue.elapsed())
                .arg(queue.state!=FetchQueue::Running?"Finishing request":
                   eta>0?QString("~%1s left").arg(eta):QString("Estimating…")):
            (queue.covered()?"Saved on this computer":"Using Adventurer");
        progress->busy=rendering || queue.active() || queue.scanning();
        progress->update();
    };
    auto refresh=[&] {
        const bool idle=!rendering && !queue.active() && !queue.scanning() && !debounce.isActive();
        for(auto *field:QList<QWidget*>{route,voice,name,scope,edit,unknown,close}) field->setEnabled(!queue.active());
        remember->setEnabled(!queue.active() && !actor.isEmpty() && active().usesBindings() &&
                        (!voice->text().trimmed().isEmpty() || bindings.contains(actor)));
        remember->setText(voice->text().trimmed().isEmpty() && bindings.contains(actor)?"Forget voice":"Save for speaker");
        previousWait=queue.waitSeconds();
        start->setEnabled(idle && current() && !queue.uncertain && !previousWait && queue.pending()>0);
        QStringList rows;
        bytes=0;
        int letters=0;
        for(int i=0;i<queue.plan.requests.size();++i) {
            const auto &item=queue.plan.requests.at(i);
            if(!queue.saved(i)) {bytes+=item.text.toUtf8().size();letters+=item.text.toUcs4().size();}
            const int declined=queue.rejectedStatus(i);
            const QString state=queue.scanning()?"…":queue.saved(i)?"Saved":declined?
                QString("Declined (%1)").arg(declined):"New";
            rows<<QString("%1   %2   ·   %3   ·   %4").arg(state,
                item.npc.isEmpty()?"Line "+item.line:"NPC "+item.npc,item.voice,item.text);
        }
        auto *bar=phrases->verticalScrollBar();
        const int offset=bar->value();
        phrases->setPlainText(rows.join("\n"));bar->setValue(offset);
        QString totals=QString("%1 of %2 lines ready    ·    %3 new requests    ·    %4 characters (%5 UTF-8 bytes)")
            .arg(queue.covered()).arg(queue.plan.placements.size()).arg(queue.pending()).arg(letters).arg(bytes);
        if(active().inpaint) {
            int gaps=0;
            for(int i=0;i<queue.plan.requests.size();++i)
                if(!queue.saved(i) && queue.plan.requests.at(i).slot) ++gaps;
            const int greetings=queue.pending()-gaps;
            totals=QString("%1 of %2 ready").arg(queue.covered()).arg(queue.plan.placements.size());
            if(gaps) totals+=QString(gaps==1?"    ·    %1 edit":"    ·    %1 edits").arg(gaps);
            if(greetings) totals+=QString(greetings==1?"    ·    %1 whole greeting":"    ·    %1 whole greetings").arg(greetings);
        }
        if(queue.plan.unmatched) totals+=QString("    ·    %1 without voice matches").arg(queue.plan.unmatched);
        if(unknown->isChecked()==false && (scopeMode()==FetchPlan::Starting || scopeMode()==FetchPlan::Nearby))
            totals+=QString("    ·    %1 unlocated excluded").arg(queue.plan.unlocated);
        coverage->setText(debounce.isActive() || queue.scanning()?"Checking coverage…":totals);
        start->setText(queue.state==FetchQueue::Paused?"Resume":queue.hasRejections()?"Retry…":"Fetch");
        pause->setEnabled(queue.state==FetchQueue::Running);
        stop->setEnabled(queue.state==FetchQueue::Running || queue.state==FetchQueue::Paused || queue.state==FetchQueue::Pausing);
        listen->setEnabled(idle && current() && queue.completeLine(s.line.id));
        apply->setEnabled(listen->isEnabled() && reviewed && tracked());
        restore->setEnabled(idle && tracked());
        QString text=rendering?"Preparing the full recording for review…":queue.detail;
        if(text.isEmpty()) {
            if(routes.isEmpty()) text="Set up a connection to fetch personal names. Recorded playback works offline.";
            else if(active().identity.isEmpty()) text="Choose a speech service to fetch names.";
            else if(active().usesBindings() && scopeMode()>=FetchPlan::Starting && bindings.isEmpty()) text="Save a provider voice for each speaker you want to include.";
            else if(active().usesBindings() && scopeMode()<FetchPlan::Starting && voice->text().trimmed().isEmpty()) text="Enter the correct voice for this NPC before fetching.";
            else if(queue.plan.requests.isEmpty()) text="No matching name slots for this selection.";
            else if(!queue.pending()) text="Already saved. Listen to the selected line before applying it.";
            else if(queue.pending()==1) text="1 new request. Review the phrase before sending.";
            else text=QString("%1 new requests. Review the phrases before sending.").arg(queue.pending());
        }
        if(idle && !rendering && !queue.uncertain && !queue.plan.requests.isEmpty() &&
           !queue.pending() && !queue.completeLine(s.line.id) && (queue.state==FetchQueue::Complete || queue.state==FetchQueue::Idle))
            text="Batch saved. Choose a line from this batch under Recorded dialogue to listen.";
        if(previousWait && !queue.uncertain)
            text="The provider limited this connection. Wait for the countdown, then confirm Fetch or Retry. Nothing resumes automatically.";
        if(!current()) text="The selection changed. Reopen Name infills.";
        if(!tracked() && idle && text.size()<90) text+=" Sync your character in WoW with /reload to apply a line.";
        status->setText(text);
        display();
    };
    queue.stillCurrent=current;
    queue.changed=refresh;
    auto scan=[&] {
        queue.scan(FetchPlan::build(s.library->lines,s.line,s.player,active(),voice->text(),name->text(),
            scopeMode(),bindings,unknown->isChecked()));
    };
    QObject::connect(&debounce,&QTimer::timeout,&dialog,scan);
    auto plan=[&] {
        if(queue.active()) return;
        invalidate();
        unknown->setVisible(scopeMode()==FetchPlan::Starting || scopeMode()==FetchPlan::Nearby);
        debounce.start(140);
        queue.scan({});
    };
    auto selectRoute=[&]{
        const auto r=active();
        bindings.clear();
        if(r.usesBindings()) {
            voices.beginGroup(r.identity);
            for(const auto &key:voices.childKeys()) bindings.insert(key,voices.value(key).toString());
            voices.endGroup();
        }
        QSignalBlocker block(voice);
        serviceNote->setText(r.inpaint ? "Drama 3 uses the surrounding dialogue automatically. Until a name is ready, you’ll hear Adventurer." :
            r.installed() ? "This computer will use the same installed voice for every speaker in the selection." :
            r.nativeFish() ? "Names use the recorded voice for each speaker. Until a name is ready, you’ll hear Adventurer." :
            r.usesBindings() ? "Choose a voice for this speaker. Area batches use the voices you save for each speaker." :
            "Until a name is ready, you’ll hear Adventurer.");
        remember->setVisible(r.usesBindings());
        voice->setReadOnly(!r.usesBindings());
        voice->setText(r.nativeFish()?FetchPlan::recordedVoice(s.line):r.installed()?r.installedVoice:bindings.value(actor));
        plan();
    };
    QObject::connect(remember,&QPushButton::clicked,&dialog,[&] {
        if(actor.isEmpty() || !active().usesBindings() || queue.active()) return;
        const auto path=active().identity+"/"+actor;
        const auto value=voice->text().trimmed();
        if(value.isEmpty()) voices.remove(path); else voices.setValue(path,value);
        voices.sync();
        if(voices.status()!=QSettings::NoError) return status->setText("Could not save the speaker assignment.");
        selectRoute();
    });
    auto populate=[&](const QString &preferred,bool initial){
        QSignalBlocker block(route);
        routes=connections.routes();route->clear();
        for(const auto &r:routes) route->addItem(r.label,r.profile);
        if(routes.isEmpty()) route->addItem("No speech service configured");
        // Only infer a service for a single legacy profile. A missing or removed
        // choice must never silently route the next request to another host.
        else if(initial && preferred.isEmpty() && routes.size()==1) route->setCurrentIndex(0);
        else route->setCurrentIndex(route->findData(preferred));
        selectRoute();
    };
    populate(connections.activeProfile(),true);
    QObject::connect(edit,&QPushButton::clicked,&dialog,[&]{
        const auto prior=active().profile;
        const bool saved=connections.edit(&dialog);
        if(!saved && connections.routes().size()==routes.size()) return;
        populate(saved?connections.activeProfile():prior,false);
    });
    QObject::connect(route,&QComboBox::currentIndexChanged,&dialog,selectRoute);
    QObject::connect(scope,&QComboBox::currentIndexChanged,&dialog,plan);
    QObject::connect(unknown,&QCheckBox::toggled,&dialog,plan);
    QObject::connect(voice,&QLineEdit::textChanged,&dialog,plan);
    QObject::connect(name,&QLineEdit::textChanged,&dialog,plan);
    QObject::connect(start,&QPushButton::clicked,&dialog,[&] {
        if(!current()) return status->setText("The selection changed. Reopen Name infills.");
        if(!start->isEnabled() || queue.scanning() || debounce.isActive()) return;
        const auto r=active();
        QMessageBox confirm(QMessageBox::Question,"Confirm name infills",QString(),
            QMessageBox::Yes|QMessageBox::No,&dialog);
        confirm.setDefaultButton(QMessageBox::No);
        confirm.setTextFormat(Qt::PlainText);
        confirm.setText(QString("Send up to %1 requests (%2 UTF-8 bytes of text) to %3 (%4) for %5?\n\n"
            "Review each phrase and voice in the list. The provider may charge for each new request.")
            .arg(queue.pending()).arg(bytes).arg(r.label,r.method,scope->currentText()));
        if(r.installed()) confirm.setText(QString("Generate %1 on this computer for %2?\n\nAll speakers will use %3.")
            .arg(queue.pending()==1?QStringLiteral("1 phrase"):QString("%1 phrases").arg(queue.pending()),scope->currentText(),r.label));
        if(r.inpaint) confirm.setText(QString("Send %1 to %2 for %3?\n\nEach edit sends the revised dialogue and surrounding audio. The speech host checks each take and tries up to three times if needed. Greetings without surrounding audio use the recorded voice reference.")
             .arg(queue.pending()==1?QStringLiteral("1 request"):QString("%1 requests").arg(queue.pending()),r.label,scope->currentText()));
        const auto approvedRevision=revision;
        if(queue.hasRejections())
            confirm.setInformativeText("Previously declined phrases are included. Saved recordings will be reused.");
        if(confirm.exec()==QMessageBox::Yes && approvedRevision==revision && current() && start->isEnabled()) {
            invalidate();queue.start();
        }
    });
    QObject::connect(pause,&QPushButton::clicked,&queue,&FetchQueue::pause);
    QObject::connect(stop,&QPushButton::clicked,&queue,&FetchQueue::stop);
    QObject::connect(close,&QPushButton::clicked,&dialog,&QDialog::reject);
    sound.report=[&](const QString &message){
        if(sound.state==Transport::Playing && !reviewed && !prepared.isEmpty() && current()) {
            reviewed=true;
            QHash<QString,QByteArray> takes;
            for(auto it=prepared.cbegin();it!=prepared.cend();++it)
                takes.insert(s.line.file(it.key()),it.value());
            const bool remembered=queue.selectPlayback(s.line.id);
            use(takes);
            refresh();
            if(!remembered) status->setText("Playing this pronunciation. Lite could not save the choice for next time.");
        }
        if(!message.isEmpty()) status->setText(message);
    };
    auto audition=[&](const personal::Clips &audio) {
        if(!current() || audio.isEmpty()) return;
        try {
            QList<QByteArray> clips;
            for(int n:s.line.sequence(s.player.traits)) {
                if(audio.contains(n)) clips<<audio.value(n);
                else clips<<s.library->ogg(s.line,n);
            }
            if(clips.isEmpty()) return;
            prepared=audio;
            sound.load(clips);
        } catch(const std::exception &e) {status->setText(e.what());}
    };
    QObject::connect(listen,&QPushButton::clicked,&dialog,[&] {
        if(sound.state==Transport::Playing || sound.state==Transport::Loading) {sound.clear();return;}
        if(rendering || !current() || !listen->isEnabled()) return;
        if(!prepared.isEmpty()) return audition(prepared);
        const auto phrases=queue.phrases(s.line.id);
        if(phrases.isEmpty()) return;
        const auto cut=s.line.recovered;
        if(!cut) return audition(phrases);
        QByteArray source;
        try {source=s.library->ogg(s.line,cut->clip);}
        catch(const std::exception &e) {status->setText(e.what());return;}
        // The shared ZIP belongs to the UI thread. Only immutable bytes enter the worker.
        const auto ticket=++revision;
        rendering=true;
        refresh();
        auto *job=new QFutureWatcher<QByteArray>(&dialog);
        job->setObjectName("assemblingName");
        QObject::connect(job,&QFutureWatcherBase::finished,&dialog,[&,ticket,job,cut]{
            job->deleteLater();
            rendering=false;
            refresh();
            if(ticket!=revision || !current()) return;
            const auto result=job->result();
            if(result.isEmpty()) return status->setText("Unable to assemble this name. Adventurer is unchanged.");
            audition({{cut->clip,result}});
        });
        job->setFuture(QtConcurrent::run([cut,source,phrases]{
            try { return cut->render(source,phrases); }
            catch(const std::exception &) {return QByteArray{};}
        }));
    });
    auto update=[&](bool reset){
        if(rendering || !tracked() || (!reset && (prepared.isEmpty() || !reviewed))) return;
        const auto ticket=revision;
        const auto takes=prepared;
        if(QMessageBox::question(&dialog,reset?"Restore Adventurer":"Use personal recordings",
            QString("%1 line %2 for %3 in this add-on?\n%4\n\nThe original recordings are kept. Restart WoW to load the changes.")
            .arg(reset?"Restore":"Update",s.line.id,s.player.displayName(),QDir::toNativeSeparators(s.client)),
            QMessageBox::Yes|QMessageBox::No,QMessageBox::No)!=QMessageBox::Yes ||
            !tracked() || ticket!=revision || (!reset && (!reviewed || takes!=prepared))) return;
        try {
            personal::update(s.client+"/Interface/AddOns/DMSpeaksLiteQuest",
                {s.player.region,s.player.name,s.player.realm,s.player.traits},s.line,reset?personal::Clips{}:takes);
            if(reset) {invalidate();use({});refresh();}
            status->setText(reset?"Adventurer restored. Restart WoW.":"Saved. Restart WoW and enable Use my name in /dmlite.");
        } catch(const std::exception &e) {status->setText(e.what());}
    };
    QObject::connect(apply,&QPushButton::clicked,&dialog,[&]{update(false);});
    QObject::connect(restore,&QPushButton::clicked,&dialog,[&]{update(true);});
#ifdef Q_OS_WIN
    Progress hud;
    hud.setWindowFlags(Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint |
                       Qt::WindowDoesNotAcceptFocus | Qt::WindowTransparentForInput);
    hud.setAttribute(Qt::WA_ShowWithoutActivating);
    hud.setWindowOpacity(0.85);
    const auto exe=s.client.isEmpty()?QString{}:QFileInfo(s.client+"/Wow.exe").canonicalFilePath();
#endif
    QTimer clock;
    QObject::connect(&clock,&QTimer::timeout,&dialog,[&] {
        if(queue.active() && !current()) queue.pause();
        if(previousWait && !queue.waitSeconds()) refresh();
        progress->phase=(progress->phase+1)%12;
        display();
        listen->setText(sound.state==Transport::Playing?"Stop audio":"Listen");
#ifdef Q_OS_WIN
        if(!queue.active()) return hud.hide();
        hud.phase=progress->phase;hud.title=progress->title;hud.detail=progress->detail;
        hud.busy=true;hud.total=progress->total;hud.count=progress->count;
        hud.overlayFor(exe);hud.update();
#endif
    });
    clock.start(75);
    dialog.resize(760,540);
    dialog.exec();
    debounce.stop();queue.changed={};sound.report={};
}
}
