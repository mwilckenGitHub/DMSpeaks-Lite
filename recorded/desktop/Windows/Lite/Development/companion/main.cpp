#include "check_infills.h"
#include "fetch_ui.h"
#include "name_recovery.h"
#include "ui_workspace.h"
#include "profiles.h"
#include "race_pack.h"
#include "name_connections.h"
#include <QStandardPaths>
#include <QSettings>
#include "speaker.h"
#include <QVBoxLayout>
#include <QBuffer>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QButtonGroup>
#include <QToolButton>
#include <QGridLayout>
#include <QRadioButton>
#include <QDataStream>
#include <QRadialGradient>
#include <QRegularExpression>
#include <QPointer>
#include "transport.h"
#include <QApplication>
#include <QClipboard>
#include <QCommandLineParser>
#include <QFileDialog>
#include <QFileSystemWatcher>
#include <QUuid>
#include <QSaveFile>
#include <QFutureWatcher>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMenu>
#include <QMainWindow>
#include <QMenuBar>
#include <QMessageBox>
#include <QPainter>
#include <QPainterPath>
#include <QScrollArea>
#include <QShortcut>
#include <QScrollBar>
#include <QStyledItemDelegate>
#include <QtConcurrent>
#include <algorithm>
#include <stdexcept>
#include <memory>
#include <optional>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QProcess>
#include <QTemporaryDir>
#include <QEventLoop>

namespace lite {
QString aboutText() {
    return QStringLiteral("DM Speaks Lite\nVersion %1\nRecorded edition · Private preview\n\n"
        "NPC data from Efficient Games and the game catalog.\nOptional model images from Warcraft Hub.").arg(QCoreApplication::applicationVersion());
}
QString clockText(qint64 ms) {
    return QString("%1:%2").arg(ms/60000).arg(ms/1000%60,2,10,QChar('0'));
}
// A cosmetic fallback only. Missing profile fields must stay unknown for playback.
void drawAdventurer(QPainter &p,int size,const QString &profession) {
    p.save();
    p.scale(size/100.,size/100.);
    const auto job=profession.toLower();
    const bool plate=job=="warrior" || job=="paladin";
    const bool scout=job=="rogue" || job=="hunter";
    const QColor cloth(plate?"#893b29":scout?"#397c69":"#405888");
    const QColor edge(plate?"#f7ba57":scout?"#b9e09c":"#f8cb78");
    QRadialGradient sky(42,24,78);
    sky.setColorAt(0,QColor("#ffedb3"));sky.setColorAt(.58,cloth.lighter(135));
    sky.setColorAt(1,cloth.darker(300));
    p.fillRect(QRect(0,0,100,100),sky);
    auto plateColor=plate ? QColor("#8298ae") : cloth;
    auto shape=[&](QColor color,QPolygonF points) {
        p.setBrush(color); p.setPen(Qt::NoPen);p.drawPolygon(points);
    };
    shape(plateColor.darker(320),{{-4,100},{5,81},{22,72},{17,60},{24,24},{35,12},{51,6},
          {69,13},{80,29},{86,61},{78,73},{96,81},{104,100}});
    shape(plateColor,{{17,68},{26,28},{35,14},{50,7},{68,15},{78,30},{85,66},{68,54},{45,32},{31,52}});
    shape(plateColor.lighter(150),{{21,45},{27,26},{36,14},{50,7},{62,13},{44,14},{33,23}});
    shape(plateColor.darker(155),{{49,8},{68,16},{78,31},{83,60},{66,43},{56,37}});
    shape(QColor("#11121d"),{{22,63},{30,40},{46,29},{72,42},{78,63},{62,82},{43,89},{28,73}});
    shape(edge,{{19,61},{28,37},{45,25},{74,39},{82,60},{71,45},{46,32},{31,42}});
    shape(edge.darker(145),{{46,31},{70,44},{62,51},{45,46},{32,49},{31,43}});
    shape(QColor("#241b22"),{{25,45},{42,54},{68,45},{59,62},{40,70}});
    shape(QColor("#fff1af"),{{28,47},{39,51},{33,53}});
    shape(QColor("#fff1af"),{{49,52},{64,47},{57,54}});
    shape(plateColor.lighter(125),{{26,58},{43,54},{66,58},{58,73},{42,83},{31,72}});
    shape(plateColor.darker(153),{{43,54},{66,58},{57,73},{42,83}});
    if(plate) {
        shape(edge,{{40,10},{45,2},{53,10},{46,32},{41,63},{38,47}});
        for(int i=0;i<3;i++)
            shape(QColor("#1c2430"),{{47.+4*i,61},{49.+4*i,60},{48.+4*i,68},{46.+4*i,69}});
    } else {
        shape(plateColor.darker(185),{{25,60},{44,65},{66,59},{44,71}});
        shape(edge,{{40,23},{45,17},{50,23},{45,31}});
        shape(cloth.darker(170),{{42,23},{45,20},{48,23},{45,27}});
    }
    shape(cloth,{{-3,101},{6,82},{24,73},{45,86},{71,71},{96,82},{103,101}});
    shape(cloth.darker(190),{{0,101},{10,89},{24,78},{45,94},{76,75},{94,89},{100,101}});
    shape(edge,{{5,85},{22,71},{45,86},{73,69},{98,84},{74,75},{44,92},{21,76}});
    shape(edge,{{59,78},{67,81},{69,89},{61,95},{53,90},{52,82}});
    shape(cloth.lighter(155),{{60,81},{66,86},{61,91},{55,86}});
    p.restore();
}
QPixmap characterIcon(const QString &path) {
    static const auto tiles=[] {
        QHash<QString,QPixmap> result;
        QFile f(":/creation.dat");
        if(!f.open(QIODevice::ReadOnly)) return result;
        QDataStream in(&f);
        in.setVersion(QDataStream::Qt_6_0);
        for(int race=1;race<=8;++race) for(int sex=0;sex<2;++sex) {
            QImage image;
            in>>image;
            if(in.status()!=QDataStream::Ok || image.size()!=QSize(146,146)) {
                result.clear();
                return result;
            }
            result.insert(QString(":/art/blizzard-avatars/%1-%2.jpg").arg(race).arg(sex),QPixmap::fromImage(image));
        }
        return result;
    }();
    if(tiles.contains(path)) return tiles.value(path);
    return QPixmap(path);
}
// The Dungeon Master is the guide in Help. A plain hood remains available
// for an unsynced character without inventing a race or a gender.
QPixmap storyteller(int size) {
    QPixmap icon(size,size);
    icon.fill(Qt::transparent);
    QPainter paint(&icon);
    paint.setRenderHint(QPainter::Antialiasing);
    paint.scale(size/100.,size/100.);
    QPainterPath edge;
    edge.addRoundedRect(1,1,98,98,18,18);
    paint.setClipPath(edge);
    drawAdventurer(paint,100,{});
    const QColor gold("#f6c372");
    auto facet=[&](const QColor &color,const QPolygonF &points){
        paint.setBrush(color);
        paint.setPen(Qt::NoPen);
        paint.drawPolygon(points);
    };
    facet(QColor("#201a2a"),{{8,69},{34,71},{50,76},{66,71},{92,69},{86,96},{50,102},{14,96}});
    facet(gold,{{10,71},{50,79},{90,71},{84,94},{50,100},{16,94}});
    facet(QColor("#793c29"),{{12,73},{50,79},{88,73},{82,92},{50,98},{18,92}});
    facet(QColor("#ffdf98"),{{14,68},{31,69},{50,78},{50,96},{31,89},{20,89}});
    facet(QColor("#fff0c6"),{{50,78},{65,70},{86,68},{80,89},{66,90},{50,96}});
    facet(QColor("#cb5537"),{{62,83},{66,82},{64,98},{62,95},{59,98}});
    paint.setPen(QPen(QColor("#af703d"),1.3));
    for(int i=0;i<3;++i) {
        paint.drawLine(24+i,75+i*4,42,81+i*4);
        paint.drawLine(57,81+i*4,76-i,75+i*4);
    }
    paint.setClipping(false);
    paint.setBrush(Qt::NoBrush);
    paint.setPen(QPen(gold,1.6));
    paint.drawPath(edge);
    return icon;
}
QPixmap framedPortrait(const Character &c,QSize size,const QString &speakerIcon={}) {
    QPixmap image;
    if(!c.photo.isNull()) image=QPixmap::fromImage(c.photo);
    else if(!c.portrait.isEmpty() && !c.portrait.endsWith("/0-0.jpg")) image=characterIcon(c.portrait);
    else if(!c.temporaryIcon.isEmpty()) image=characterIcon(c.temporaryIcon);
    QPixmap canvas(size);
    canvas.fill(Qt::transparent);
    QPainter p(&canvas);
    p.setRenderHints(QPainter::Antialiasing|QPainter::SmoothPixmapTransform);
    QPainterPath path;
    const int side=qMin(size.width(),size.height());
    path.addRoundedRect(QRectF(1,1,size.width()-2,size.height()-2),side/6.,side/6.);
    p.setClipPath(path);
    if(!image.isNull()) {
        if(image.hasAlphaChannel()) p.fillRect(canvas.rect(),QColor("#39332b"));
        auto source=image.rect();
        if (!speakerIcon.isEmpty()) {
            // Creation tiles face inward. Keep the eyes near the middle of
            // the tighter frame, with headroom above the brow.
            const auto race=speakerIcon.section('-',0,0).toInt();
            const bool left=race==2 || race==5 || race==6 || race==8;
            source.setSize(size.scaled(image.size()*0.9,Qt::KeepAspectRatio));
            source.moveTop((image.height()-source.height())/2);
            if (!left) source.moveRight(image.rect().right());
        }
        p.drawPixmap(canvas.rect(),image,source);
    } else {
        p.save();
        if (size.width()!=size.height()) p.fillRect(canvas.rect(),QColor("#39332b"));
        p.translate((size.width()-side)/2,(size.height()-side)/2);
        drawAdventurer(p,side,c.traits.value("c"));
        p.restore();
    }
    p.setClipping(false);
    p.setPen(QPen(QColor("#b89762"),1.3));
    p.drawPath(path);
    return canvas;
}
QPixmap face(const Character &c,int size) {
    return framedPortrait(c,{size,size});
}
struct Card : QStyledItemDelegate {
    using QStyledItemDelegate::QStyledItemDelegate;
    void paint(QPainter *p,const QStyleOptionViewItem &option,const QModelIndex &idx) const override {
        auto opt=option;
        initStyleOption(&opt,idx);
        opt.text.clear();
        opt.icon={};
        opt.state&=~QStyle::State_HasFocus;
        opt.widget->style()->drawControl(QStyle::CE_ItemViewItem,&opt,p,opt.widget);
        auto r=opt.rect.adjusted(10,0,-10,-5);
        p->save();
        p->drawPixmap(r.x(),r.center().y()-22,idx.data(Qt::DecorationRole).value<QPixmap>());
        r.setLeft(r.left()+56);
        auto font=opt.font;
        font.setPixelSize(15);
        font.setBold(true);
        p->setFont(font);
        p->setPen(opt.state&QStyle::State_Selected?QColor("#f5d79d"):QColor("#f0ede5"));
        auto draw=[&](int top,const QString &text) {
            p->drawText(QRect(r.x(),top,r.width(),20),Qt::AlignVCenter|Qt::AlignLeft,
                        p->fontMetrics().elidedText(text,Qt::ElideRight,r.width()));
        };
        draw(r.center().y()-21,idx.data().toString());
        p->setPen(QColor("#c5bfb2"));
        font.setPixelSize(13);
        font.setBold(false);
        p->setFont(font);
        draw(r.center().y()+1,idx.data(Qt::UserRole+1).toString());
        p->restore();
    }
};
QString stage(const QString &key) {
    static const QHash<QString,QString> labels={{"accept","Quest offer"},{"description","Description"},
        {"complete","Turn-in"},{"completionText","Completion"},{"greeting","Greeting"},
        {"progress","In progress"},{"gossip","Conversation"},{"CHAT_MSG_MONSTER_SAY","World dialogue"},
        {"CHAT_MSG_MONSTER_EMOTE","World emote"}};
    return labels.value(key,key);
}
// The helper runs in a separate process. No shell command or network adapter.
QByteArray installed(QJsonObject request) {
    request["engine"]="installed";
    request["transport"]="local";
    QProcess process;
    auto program=QCoreApplication::applicationDirPath()+"/dmspeaks_voices";
#ifdef Q_OS_WIN
    program+=".exe";
#endif
    process.start(program,{"--lite"});
    if(!process.waitForStarted(5000)) return {};
    process.write(QJsonDocument(request).toJson(QJsonDocument::Compact));
    process.closeWriteChannel();
    if(!process.waitForFinished(30000)) {
        process.kill();
        process.waitForFinished();
        return {};
    }
    return process.exitCode()==0 && process.exitStatus()==QProcess::NormalExit?process.readAllStandardOutput():QByteArray{};
}

// Both pinned catalogs have identical clip identities. A name slot can
// include neighbouring speech and a line can have several different slots.
QString namePhrase(const Line &line,int index) {
    static const QJsonObject phrases=[]{
        QFile file(":/name_phrases.json");
        return file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.readAll()).object() : QJsonObject{};
    }();
    return phrases.value(line.file(index)).toString();
}

static QStringList nameTemplates(const Line *line) {
    QStringList texts;
    if (line) for(const auto &step:line->order) {
        if(step.key!="n") continue;
        auto phrase=namePhrase(*line,step.fallback);
        if(phrase.count("Adventurer")!=1) return {};
        if(!texts.contains(phrase)) texts.append(phrase);
    }
    // A line without a splice point can still audition the name on its own.
    if(texts.isEmpty()) texts.append("Adventurer");
    return texts;
}

struct Window : QMainWindow {
    QScrollArea *scroll=new QScrollArea;
    QAction *location=nullptr;
    quint64 portraitScan=0;
    Ui::Workspace ui;
    QList<Character> roster;
    QString source,client,preferencesFile;
    QFileSystemWatcher changes;
    QTimer refreshTimer;
    quint64 rosterVersion=0;
    bool scanning=false, repeatScan=false;
    using NameAudio=QHash<QString,QByteArray>;
    NameAudio nameAudio;
    QString previewLine;
    // Name lookups are offline. Each result belongs to one roster and ZIP revision.
    struct SavedNames {
        FetchQueue::Saved applied, generated;
    } saved;
    quint64 savedEpoch=0;
    bool checkingNames=false;
    // Only the current whole-line selection owns a pending request. A scan
    // may be followed by a second asynchronous splice for a fixed recording.
    struct PendingPlay { bool audition; int startClip; };
    std::optional<PendingPlay> pendingPlay;
    QSet<QString> preparing,assembled;
    QAction *generic=nullptr;
    personal::Clips namesFor(const Line &row) const {
        if(!person() || !row.canName() || (generic && generic->isChecked())) return {};
        if(previewLine==row.id && !nameAudio.isEmpty()) {
            personal::Clips clips;
            if(row.recovered) {
                const auto n=row.recovered->clip;
                const auto b=nameAudio.value(row.file(n));
                if(!b.isEmpty()) clips.insert(n,b);
            } else for(const auto &part:row.order) if(part.key=="n") {
                // Inpainted takes belong to individual gaps, even for repeated names.
                const auto b=nameAudio.value(row.file(part.fallback),nameAudio.value(namePhrase(row,part.fallback)));
                if(b.isEmpty()) {clips.clear();break;}
                clips.insert(part.fallback,b);
            }
            // An incomplete audition must not hide a whole installed line.
            if(!clips.isEmpty()) return clips;
        }
        const auto installed=saved.applied.constFind(row.id);
        if(installed!=saved.applied.cend()) return installed.value();
        return row.recovered && !assembled.contains(row.id) ? personal::Clips{} : saved.generated.value(row.id);
    }
    bool hasPreview(const Line &row) const {return !namesFor(row).isEmpty();}
    void savedLineReady() {
        if(!line() || ui.part->currentIndex()!=0 || player.state!=Transport::Stopped) return;
        const auto request=pendingPlay;
        showLine(false);
        if(request) toggle(request->audition,request->startClip);
    }
    void scanNames() {
        const auto stamp=++savedEpoch;
        pendingPlay.reset();
        checkingNames=false;
        saved={};
        preparing.clear();assembled.clear();
        if(!library || !person() || generic->isChecked()) return;
        const auto folder=client==source && !client.isEmpty() && person()->verified
            ?client+"/Interface/AddOns/DMSpeaksLiteQuest":QString{};
        const auto routes=connections.routes();
        if(folder.isEmpty() && routes.isEmpty()) return;
        checkingNames=true;
        // Avoid queueing scans for every intermediate selection on a fast scroll.
        QTimer::singleShot(60,this,[this,stamp,folder,routes]{
            if(stamp!=savedEpoch || !person() || !library) return;
            const auto cache=QFileInfo(preferencesFile).absolutePath()+"/names";
            const auto rows=library->lines;
            const auto p=*person();
            auto *watch=new QFutureWatcher<SavedNames>(this);
            connect(watch,&QFutureWatcherBase::finished,this,[this,watch,stamp]{
                watch->deleteLater();
                if(stamp!=savedEpoch) return;
                checkingNames=false;
                saved=watch->result();
                if(!saved.applied.isEmpty() || !saved.generated.isEmpty()) updateRows();
                // An empty scan also completes a waiting Play, using Adventurer.
                if(pendingPlay || (line() && (saved.generated.contains(line()->id) ||
                   saved.applied.contains(line()->id)))) savedLineReady();
            });
            watch->setFuture(QtConcurrent::run([cache,folder,routes,rows,p]{
                SavedNames result;
                result.applied=personal::installed(folder,{p.region,p.name,p.realm,p.traits},rows);
                result.generated=FetchQueue::playback(cache,rows,p,routes);
                return result;
            }));
        });
    }
    void prepareFixed(const Line &r) {
        if(!r.recovered || hasPreview(r) || !saved.generated.contains(r.id) ||
           preparing.contains(r.id) || generic->isChecked()) return;
        const auto stamp=savedEpoch;
        const auto id=r.id;
        const auto cut=r.recovered;
        const auto phrases=saved.generated.take(id);
        QByteArray stock;
        try {stock=library->ogg(r,cut->clip);} catch(...) {return;}
        preparing.insert(id);
        auto *job=new QFutureWatcher<QByteArray>(this);
        connect(job,&QFutureWatcherBase::finished,this,[this,job,id,stamp,cut]{
            job->deleteLater();
            if(stamp!=savedEpoch) return;
            preparing.remove(id);
            const auto b=job->result();
            if(!b.isEmpty()) saved.generated.insert(id,{{cut->clip,b}});
            if(!b.isEmpty()) assembled.insert(id);
            updateRows();
            if(line() && line()->id==id) savedLineReady();
        });
        job->setFuture(QtConcurrent::run([stock,phrases,cut]{
            try {return cut->render(stock,phrases);} catch(...) {return QByteArray{};}
        }));
    }

    int nameRequest=0;
    NameConnections connections;
    std::shared_ptr<Library> library;
    Transport player;
    QTimer tick;
    qint64 nominal=0;
    int revision=0;
    QAction *copy=nullptr;
    Armory armory;
    Models models;
    QStringList standardNPCs;
    QAction *standardSpeaker=nullptr;
    QAction *onlineModels=nullptr,*pickPortrait=nullptr;
    QAction *onlinePortraits=nullptr;
    explicit Window(const QString &preferences,Armory::Fetch fetch={},QString modelCache={},Armory::Fetch tests={})
        : connections(preferences,this),armory(std::move(fetch)),models(std::move(modelCache),std::move(tests)) {
        preferencesFile=preferences;
        auto *content=new QWidget;
        ui.setupUi(content);
        setCentralWidget(scroll);
        scroll->setWidget(content);
        scroll->setWidgetResizable(true);
        scroll->setFrameShape(QFrame::NoFrame);
        content->setMinimumSize(870,590);
        resize(1180,826);
        setWindowTitle("DM Speaks Lite");
        setWindowIcon(QIcon(":/art/dmspeaks-mark.png"));
        ui.state->setTextFormat(Qt::PlainText);

        ui.profiles->setMinimumWidth(288);
        ui.profiles->setMaximumWidth(365);
        ui.body->setStretch(0,29);
        ui.body->setStretch(1,71);
        ui.page->setStretch(1,1);
        ui.people->setSpacing(0);
        ui.people->setItemDelegate(new Card(ui.people));
        ui.people->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
        ui.people->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        ui.people->setAccessibleName("Character profiles");
        ui.portrait->setFixedSize(74,74);
        ui.speakerPortrait->setFixedSize(speakerSize);
        ui.detailRow->setAlignment(ui.speakerDetails,Qt::AlignVCenter);
        ui.portrait->installEventFilter(this);
        ui.crest->setFixedSize(52,52);
        ui.character->setMinimumWidth(0);
        ui.character->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);
        ui.hero->setStretch(0,1);
        ui.identity->setStretch(3,0);
        ui.identity->setStretch(1,1);
        ui.identity->setStretch(2,0);
        ui.findRow->setStretch(0,1);
        ui.kind->addItems({"All lines","Name infills","Class infills","Race infills","Gender infills"});
        ui.kind->setAccessibleName("Filter recordings by infill");
        ui.search->setAccessibleName("Search dialogue");
        ui.filter->setAccessibleName("Search characters");
        ui.lines->setRootIsDecorated(false);
        ui.lines->setUniformRowHeights(true);
        ui.lines->setTextElideMode(Qt::ElideRight);
        ui.lines->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
        auto *header=ui.lines->header();
        header->setStretchLastSection(false);
        header->setSectionResizeMode(1,QHeaderView::Stretch);
        header->resizeSection(0,74);
        header->resizeSection(2,134);
        ui.script->setMinimumHeight(117);
        ui.script->setMaximumHeight(133);
        ui.script->setAccessibleName("Selected dialogue");
        ui.content->setStretch(4,3);
        ui.content->setStretch(6,1);
        ui.position->setAccessibleName("Position in recording");
        ui.loop->setToolTip("Repeat the selected line or clip");
        ui.part->setAccessibleName("Recording to play");
        ui.part->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        ui.part->setMinimumContentsLength(13);
        ui.part->setEnabled(false);
        connect(ui.part,&QComboBox::currentIndexChanged,this,[this]{showLine(false);});
        ui.namePreview->setToolTip("Fetch or manage name recordings for the selected character (Ctrl+I)");
        ui.play->setIcon(style()->standardIcon(QStyle::SP_MediaPlay));
        ui.play->setToolTip("Play or resume (Space)");
        ui.pause->setIcon(style()->standardIcon(QStyle::SP_MediaPause));
        ui.pause->setToolTip("Pause at the current position (Space)");
        ui.skip->setIcon(style()->standardIcon(QStyle::SP_MediaSkipForward));
        ui.skip->setAccessibleName("Skip to next infill");
        ui.skip->setToolTip("Skip to the next infill in this line or the next matching line (Ctrl+Right)");
        ui.stop->setIcon(style()->standardIcon(QStyle::SP_MediaStop));
        ui.stop->setToolTip("Stop and return to the start");
        for(auto *label:findChildren<QLabel*>()) label->setTextFormat(Qt::PlainText);
        auto *file=menuBar()->addMenu("&File");
        auto *view=menuBar()->addMenu("&View");
        auto *playback=menuBar()->addMenu("&Playback");
        auto *settings=menuBar()->addMenu("&Settings");
        auto *help=menuBar()->addMenu("&Help");
        file->addAction("&Open recording ZIP…",QKeySequence::Open,this,[this]{openPack();});
        file->addSeparator();
        location=file->addAction("&WoW folder && characters…",this,[this]{showLocation();});
        file->addAction("Use WoW characters",this,[this]{
            if(client.isEmpty()) chooseGame(); else scanGame(client,true);
        });
        file->addAction("Open character roster…",QKeySequence("Ctrl+R"),this,[this]{openRoster();});
        file->addAction("&Refresh characters",QKeySequence(Qt::Key_F5),ui.refresh,&QPushButton::click);
        file->addSeparator();
        copy=file->addAction("Copy game command",this,[this]{QApplication::clipboard()->setText(ui.command->text());});
        file->addSeparator();
        file->addAction("E&xit",QKeySequence::Quit,this,&QWidget::close);
        ui.command->setTextInteractionFlags(Qt::TextSelectableByMouse);
        view->addAction("Find &dialogue",QKeySequence::Find,this,[this]{ui.search->setFocus();ui.search->selectAll();});
        view->addAction("Find &character",QKeySequence("Ctrl+Shift+F"),this,[this]{ui.filter->setFocus();ui.filter->selectAll();});
        view->addSeparator();
        playback->addAction("&Play / pause",QKeySequence("Ctrl+Return"),this,[this]{toggle();});
        playback->addAction("Skip to &next infill",QKeySequence("Ctrl+Right"),ui.skip,&QPushButton::click);
        playback->addAction("&Stop",QKeySequence("Ctrl+."),ui.stop,&QPushButton::click);
        playback->addSeparator();
        auto *infillAction=playback->addAction("&Fetch Names…",QKeySequence("Ctrl+I"),this,[this]{infill();});
        infillAction->setObjectName("openInfills");
        generic=playback->addAction("Use &Adventurer");
        generic->setCheckable(true);
        connect(generic,&QAction::toggled,this,[this]{
            ++nameRequest;
            nameAudio.clear();previewLine.clear(); scanNames();updateRows();showLine();
        });
        auto *speechSettings=settings->addAction("&Connections…",this,[this]{
            ++nameRequest;
            ui.namePreview->setEnabled(person()!=nullptr);
            pendingPlay.reset();
            player.stop();
            connections.edit(this);scanNames();updateRows();showLine();
        });
        speechSettings->setObjectName("manageSpeech");
        settings->addSeparator();
        pickPortrait=settings->addAction("Choose a temporary character portrait…",this,[this]{choosePortrait();});
        onlineModels=settings->addAction("Look up speaker portraits on Warcraft Hub");
        onlineModels->setCheckable(true);
        onlineModels->setToolTip("Look up supported NPC models by display number. Incomplete models use standard portraits.");
        standardNPCs=QSettings(preferencesFile,QSettings::IniFormat).value("portraits/standardNPCs").toStringList();
        ui.speakerPortrait->setContextMenuPolicy(Qt::ActionsContextMenu);
        standardSpeaker=ui.speakerPortrait->addAction("Use standard portrait for this NPC");
        standardSpeaker->setCheckable(true);
        connect(standardSpeaker,&QAction::triggered,this,[this](bool standard){
            const auto *r=line();
            if(!r || r->npc.isEmpty()) return;
            standardNPCs.removeAll(r->npc);
            if(standard) standardNPCs.append(r->npc);
            QSettings(preferencesFile,QSettings::IniFormat).setValue("portraits/standardNPCs",standardNPCs);
            showSpeaker(r);
        });
        connect(onlineModels,&QAction::toggled,this,[this](bool enabled){
            QSettings(preferencesFile,QSettings::IniFormat).setValue("portraits/npcs",enabled);
            showSpeaker(line());
        });
        onlinePortraits=settings->addAction("Look up portraits on Blizzard Armory");
        onlinePortraits->setCheckable(true);
        settings->setToolTipsVisible(true);
        onlinePortraits->setToolTip("Retrieve portraits for visible level 10+ WoW profiles. Sends their name and region to Blizzard.");
        connect(onlinePortraits,&QAction::toggled,this,[this](bool enabled){
            QSettings(preferencesFile,QSettings::IniFormat).setValue("portraits/enabled",enabled);
            ++portraitScan;armory.cancel();
            if(!enabled) for(int i=0;i<roster.size();++i) if(roster[i].fromGame) {
                roster[i].photo={};
                ui.people->item(i)->setData(Qt::DecorationRole,face(roster[i],44));
            }
            showPortrait();
            if(enabled) queuePortraits(false);
        });
        auto *loop=playback->addAction("&Loop playback",QKeySequence("Ctrl+L"));
        loop->setCheckable(true);
        connect(loop,&QAction::toggled,ui.loop,&QPushButton::setChecked);
        connect(ui.loop,&QPushButton::toggled,loop,&QAction::setChecked);
        connect(ui.loop,&QPushButton::toggled,this,[this](bool on){player.loop=on;});
        auto *wrap=view->addAction("Show full dialogue");
        wrap->setCheckable(true);
        wrap->setChecked(true);
        connect(wrap,&QAction::toggled,ui.script,&QWidget::setVisible);
        help->addAction("&About DM Speaks Lite",this,[this]{QMessageBox about(QMessageBox::NoIcon,"About DM Speaks Lite",aboutText(),QMessageBox::Ok,this);
            about.setIconPixmap(storyteller(98));
            about.exec();});
        help->addAction("&Using Lite",QKeySequence::HelpContents,this,[this]{
            QMessageBox::information(this,"DM Speaks Lite",
                "File → WoW folder & characters shows where Lite looks for local saves. Press F5 to scan again. "
                "Enable DMSpeaks Lite in AddOns, enter the world, then log out or type /reload in WoW "
                "to save level, race and class. Older folders can include deleted characters. "
                "File also opens a roster JSON or a saved DMSpeaksLite.lua.\n\n"
                "Settings → Look up portraits on Blizzard Armory sends eligible visible characters’ names and regions to Blizzard. "
                "At level 10 or above, log out of the game and try Refresh if a portrait is still missing.\n\n"
                "Select a character and choose Fetch Names beside Recorded dialogue. If the selected line has no name, Lite finds one. "
                "Start with Selected line, or choose Starting area for a batch. Check the service, pronunciation and request count before fetching. "
                "Local and SSH Drama 3 connections use the surrounding dialogue when available. Missing names play as Adventurer. "
                "Listen previews a complete line. Apply line to WoW saves the selected character’s name for that line. Class, race and gender use the available recordings. "
                "Press Space to play or pause. Copy the command under the player to try that line in game.\n\n"
                "Settings → Connections manages speech services. Online requests can incur charges. Playing bundled recordings never uses a service.");
        });
        connect(ui.namePreview,&QPushButton::clicked,this,[this]{infill();});
        connect(ui.openPack,&QPushButton::clicked,this,[this]{openPack();});
        ui.older->hide();
        ui.refresh->setToolTip("Rescan characters (F5)");
        connect(ui.openRoster,&QPushButton::clicked,this,[this]{chooseGame();});
        connect(ui.older,&QCheckBox::toggled,this,[this]{filterPeople();});
        connect(ui.refresh,&QPushButton::clicked,this,[this]{
            if(!client.isEmpty() && source==client) scanGame(client,true);
            else if(!source.isEmpty()) tryProfiles(source,true);
            else chooseGame();
        });
        refreshTimer.setSingleShot(true);
        refreshTimer.setInterval(450);
        connect(&changes,&QFileSystemWatcher::directoryChanged,this,[this]{refreshTimer.start();});
        connect(&changes,&QFileSystemWatcher::fileChanged,this,[this]{refreshTimer.start();});
        connect(&refreshTimer,&QTimer::timeout,this,[this]{
            if(!client.isEmpty() && source==client) scanGame(client,false);
        });
        connect(ui.filter,&QLineEdit::textChanged,this,[this]{filterPeople();});
        connect(ui.people,&QListWidget::currentRowChanged,this,[this]{showPerson();});
        connect(ui.search,&QLineEdit::textChanged,this,[this]{filterLines();});
        connect(ui.kind,&QComboBox::currentIndexChanged,this,[this]{filterLines();});
        connect(ui.lines,&QTreeWidget::currentItemChanged,this,[this]{showLine();});
        connect(ui.lines,&QTreeWidget::itemDoubleClicked,this,[this]{toggle();});
        connect(ui.play,&QPushButton::clicked,this,[this]{if(player.state!=Transport::Playing) toggle();});
        connect(ui.pause,&QPushButton::clicked,this,[this]{if(player.state==Transport::Playing) player.play();});
        connect(ui.skip,&QPushButton::clicked,this,[this]{skipInfill();});
        connect(ui.stop,&QPushButton::clicked,this,[this]{pendingPlay.reset();player.stop();updateClock();});
        connect(ui.position,&QSlider::valueChanged,this,[this](int n) {
            if(!ui.position->isSliderDown()) player.seek(n);
        });
        connect(ui.position,&QSlider::sliderReleased,this,[this]{player.seek(ui.position->value());});

        new QShortcut(QKeySequence(Qt::Key_Space),this,[this]{
            if (!qobject_cast<QLineEdit*>(QApplication::focusWidget())) toggle();
        });
        player.report=[this](QString s) {
            ui.state->setText(s);
            updateClock();
        };
        connect(&tick,&QTimer::timeout,this,[this]{updateClock();});
        tick.start(100);
        ui.refresh->setEnabled(true);
        showPerson();
    }
    ~Window() override {player.report={};player.clear();}
    const Line *line() const {
        auto *item=ui.lines->currentItem();
        return !library || !item || item->isHidden()?nullptr:&library->lines.at(item->data(0,Qt::UserRole).toInt());
    }
    const Character *person() const {
        auto *p=ui.people->currentItem();
        return !p || p->isHidden()?nullptr:&roster.at(ui.people->currentRow());
    }
    Traits who() const { return person()?person()->traits:Traits{}; }
    void openRoster() {
        auto path=QFileDialog::getOpenFileName(this,"Open a character roster",{},"Lite characters (*.json DMSpeaksLite.lua DMSpeaksLiteQuest.lua)");
        if (!path.isEmpty()) tryProfiles(path);
    }
    void tryProfiles(const QString &path,bool refresh=false) {
        try {setProfiles(path,refresh);}
        catch(const std::exception &e){QMessageBox::warning(this,"Cannot open roster",e.what());}
    }
    QPointer<QDialog> locationDialog;
    void updateLocation() {
        if(!locationDialog) return;
        auto *list=locationDialog->findChild<QComboBox*>("locationRoster");
        auto *status=locationDialog->findChild<QLabel*>("locationStatus");
        QSignalBlocker block(list);
        list->clear();
        for(int i=0;i<roster.size();++i) {
            if(ui.people->item(i)->isHidden()) continue;
            const auto &p=roster.at(i);
            list->addItem(QIcon(face(p,32)),p.displayName(),i);
        }
        list->setCurrentIndex(list->findData(ui.people->currentRow()));
        list->setPlaceholderText(scanning?"Looking for characters…":"No character selected");
        list->setEnabled(list->count()>0);
        status->setText(scanning?"Checking the WoW folder…":source.isEmpty()?
            "Choose the folder containing Wow.exe to find your characters.":ui.source->text());
        auto *path=locationDialog->findChild<QLineEdit*>("gameFolder");
        path->setText(QDir::toNativeSeparators(client));
        path->setToolTip(path->text());
        path->setCursorPosition(0);
        if(!source.isEmpty() && source!=client) status->setText("Using a separate roster. Choose File → Use WoW characters to switch back.");
        locationDialog->findChild<QPushButton*>("locationRefresh")->setEnabled(!scanning && !source.isEmpty());
    }
    void showLocation() {
        if(locationDialog) {locationDialog->raise();return;}
        auto *d=new QDialog(this);
        locationDialog=d;
        d->setWindowTitle("WoW folder & characters");
        d->setAttribute(Qt::WA_DeleteOnClose);
        d->setMinimumWidth(552);
        auto *box=new QVBoxLayout(d);
        box->setContentsMargins(26,22,26,22);
        box->setSpacing(10);
        auto label=[&](const QString &text) {
            auto *l=new QLabel(text,d);
            l->setStyleSheet("color:#edca8b; font-size:16px; font-weight:600;");
            box->addWidget(l);
        };
        label("WoW client folder");
        auto *location=new QHBoxLayout;
        auto *path=new QLineEdit(d);
        path->setObjectName("gameFolder");
        path->setAccessibleName("WoW client folder");
        path->setReadOnly(true);
        path->setPlaceholderText("Select the folder containing Wow.exe");
        location->addWidget(path,1);
        auto *choose=new QPushButton("Choose folder…",d);
        location->addWidget(choose);
        box->addLayout(location);
        box->addSpacing(6);
        label("Character");
        auto *row=new QHBoxLayout;
        auto *list=new QComboBox(d);
        list->setObjectName("locationRoster");
        list->setAccessibleName("WoW character");
        list->setIconSize(QSize(26,26));
        list->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        row->addWidget(list,1);
        auto *refresh=new QPushButton("Refresh",d);
        refresh->setObjectName("locationRefresh");
        row->addWidget(refresh);
        box->addLayout(row);
        auto *status=new QLabel(d);
        status->setObjectName("locationStatus");
        status->setTextFormat(Qt::PlainText);
        status->setWordWrap(true);
        status->setStyleSheet("color:#c5bfb2; font-size:13px;");
        box->addWidget(status);
        auto *hint=new QLabel("Missing details? Enable Lite in AddOns, enter the world, then type <b>/reload</b> or log out. Lite reads the updated saves automatically.",d);
        hint->setStyleSheet("color:#d2ccc0;");
        hint->setWordWrap(true);
        box->addWidget(hint);
        box->addSpacing(4);
        auto *footer=new QHBoxLayout;
        footer->addStretch();
        auto *done=new QPushButton("Done",d);
        done->setObjectName("locationDone");
        done->setDefault(true);
        footer->addWidget(done);
        box->addLayout(footer);
        connect(list,&QComboBox::activated,d,[this,list](int i){
            if(i>=0) ui.people->setCurrentRow(list->itemData(i).toInt());
        });
        connect(choose,&QPushButton::clicked,d,[this,d]{chooseGame(d);});
        connect(refresh,&QPushButton::clicked,ui.refresh,&QPushButton::click);
        connect(done,&QPushButton::clicked,d,&QDialog::accept);
        connect(d,&QDialog::finished,this,[this]{locationDialog=nullptr;});
        updateLocation();
        d->open();
    }
    void chooseGame(QWidget *parent=nullptr) {
        if(!parent) parent=this;
        const auto choice=QFileDialog::getExistingDirectory(parent,"Choose the WoW folder containing Wow.exe",client);
        if(choice.isEmpty()) return;
        const QDir dir(choice);
        if(!dir.exists("WTF") && !dir.exists("Wow.exe") && !dir.exists("WowClassic.exe") && !dir.exists("Wow-64.exe")) {
            QMessageBox::warning(parent,"Choose a WoW client","Select the game folder containing Wow.exe or WTF.");
            return;
        }
        QSettings(preferencesFile,QSettings::IniFormat).setValue("roster/client",choice);
        scanGame(choice,true);
    }
    void startGame(QString game) {
        if(game.isEmpty()) game=QSettings(preferencesFile,QSettings::IniFormat).value("roster/client").toString();
#ifdef Q_OS_WIN
        if(game.isEmpty()) {
            QSettings setup(R"(HKEY_CURRENT_USER\Software\Microsoft\Windows\CurrentVersion\Uninstall\DMSpeaksLiteRecorded)",QSettings::NativeFormat);
            game=setup.value("GameFolder").toString();
        }
#endif
        if(!game.isEmpty()) scanGame(game,true);
    }
    void watchPaths(const QStringList &paths) {
        const auto previous=changes.directories()+changes.files();
        QStringList add,remove;
        for(const auto &path:previous) if(!paths.contains(path)) remove.append(path);
        for(const auto &path:paths) if(!previous.contains(path)) add.append(path);
        if(!remove.isEmpty()) changes.removePaths(remove);
        if(!add.isEmpty()) changes.addPaths(add);
    }
    void scanGame(QString game,bool manual) {
        game=QDir::cleanPath(QDir::fromNativeSeparators(game));
        const bool switching=source!=game;
        if(!switching && scanning) {repeatScan=true;return;}
        const auto token=++rosterVersion;
        source=client=game;
        scanning=true;
        if(switching) {
            refreshTimer.stop();
            watchPaths({});
            ui.older->setChecked(false);
            displayProfiles({},false,false);
            ui.source->setText("Finding WoW characters…");
        }
        updateLocation();
        auto *job=new QFutureWatcher<GameRoster>(this);
        connect(job,&QFutureWatcherBase::finished,this,[this,job,token,manual]{
            job->deleteLater();
            if(token!=rosterVersion) return;
            scanning=false;
            auto found=job->result();
            if(!found.watch.isEmpty()) {
                watchPaths(found.watch);
                displayProfiles(std::move(found.players),manual,true);
            } else ui.source->setText("WoW folder unavailable. Choose its new location or retry Refresh.");
            updateLocation();
            if(repeatScan) {repeatScan=false;refreshTimer.start();}
        });
        job->setFuture(QtConcurrent::run([game]{return fetchCharacters(game);}));
    }
    void setProfiles(const QString &path,bool refresh=false) {
        auto next=profiles(path);
        ++rosterVersion;
        scanning=repeatScan=false;
        refreshTimer.stop();
        watchPaths({});
        source=path;
        displayProfiles(std::move(next),refresh,false);
    }
    void displayProfiles(QList<Character> next,bool refresh,bool live) {
        const QString previous=person()?person()->id:QString();
        const auto old=person()?*person():Character{};
        const QSignalBlocker b(ui.people),c(ui.filter);
        if(!live) ui.filter->clear();
        ui.people->clear();
        roster=std::move(next);
        int current=roster.isEmpty()?-1:0, matched=0;
        for (int i=0;i<roster.size();++i) {
            auto &p=roster[i];
            applyTemporary(p);
            if(p.id==previous || (previous.isEmpty() && p.current)) current=i;
            if(live && p.id==previous && p.armory==old.armory && !refresh) p.photo=old.photo;
            if(p.recent || p.verified) ++matched;
            auto *item=new QListWidgetItem(p.displayName(),ui.people);
            item->setData(Qt::DecorationRole,face(p,44));
            QString detail=p.description();
            if(live) {
                if(p.recent) detail="Recently seen in WoW";
                else if(!p.verified) detail=detail.isEmpty()?"Saved folder":detail+" · Saved";
                else if(detail.isEmpty()) detail="On the character list";
            }
            item->setData(Qt::UserRole+1,detail);
            item->setSizeHint(QSize(200,63));
            item->setToolTip(p.displayName()+"\n"+detail);
        }
        ui.older->setVisible(live && matched>0 && matched<roster.size());
        ui.older->setText(QString("Show %1 other saved characters").arg(roster.size()-matched));
        ui.people->setCurrentRow(current);
        filterPeople(false);
        if(live) {
            ui.source->setToolTip(client);
            ui.source->setText(roster.isEmpty()?"No characters saved yet. Enter the world, then type /reload.":
                matched?"WoW · Watching for changes":"WoW · Saved folders may include older characters");
        } else {
            ui.source->setToolTip({});
            ui.source->setText(source.startsWith(":")?"Example characters":QFileInfo(source).fileName());
        }
        ++portraitScan;
        armory.cancel();
        if(live) queuePortraits(refresh);
        if(live && person()) ui.portrait->setPixmap(face(*person(),74));
        // A save by a different character must not interrupt an audition.
        if(live && !refresh && person() && person()->id==previous && person()->traits==old.traits &&
            person()->level==old.level && person()->armory==old.armory && person()->faction==old.faction &&
            person()->name==old.name && person()->realm==old.realm && person()->region==old.region &&
            person()->verified==old.verified) return;
        showPerson(refresh);
    }
    void filterPeople(bool update=true) {
        int first=-1;
        const QSignalBlocker b(ui.people);
        int count=0;
        const auto query=ui.filter->text().trimmed();
        for(int j=0;j<roster.size();++j) {
            const auto &p=roster.at(j);
            const bool visible=ui.older->isHidden() || ui.older->isChecked() || p.verified || p.recent || !query.isEmpty();
            const bool ok=visible && (p.name+" "+p.realm+" "+p.description()).contains(query,Qt::CaseInsensitive);
            ui.people->item(j)->setHidden(!ok);
            if(ok) {++count;if(first<0) first=j;}
        }
        ui.profileCount->setText(QString::number(count));
        if(!person()) {ui.people->setCurrentRow(first);if(update) showPerson();}
    }
    bool selectNameLine() {
        const auto traits=who();
        const auto eligible=[&](const Line &row) {
            return row.canName() && !row.sequence(traits).isEmpty();
        };
        if(line() && eligible(*line())) return true;
        // Filtering runs synchronously. Keep an existing search if it has a
        // playable match, and keep the dialog tied to the visible selection.
        ui.kind->setCurrentIndex(1);
        auto selectVisible=[&] {
            if(line() && eligible(*line())) return true;
            for(int i=0;i<ui.lines->topLevelItemCount();++i) {
                auto *item=ui.lines->topLevelItem(i);
                if(item->isHidden() || !eligible(library->lines.at(item->data(0,Qt::UserRole).toInt()))) continue;
                ui.lines->setCurrentItem(item);
                return true;
            }
            return false;
        };
        if(selectVisible()) return true;
        if(ui.search->text().isEmpty()) return false;
        ui.search->clear();
        return selectVisible();
    }
    void infill() {
        if(!person() || !library) {ui.state->setText("Choose a character and recording first.");return;}
        if(!selectNameLine()) {
            ui.state->setText("This recording pack has no playable name lines for this character.");
            return;
        }
        pendingPlay.reset();
        player.clear();
        ++nameRequest;
        const Selection selected{*person(),*line(),source==client?client:QString{},
                              QFileInfo(preferencesFile).absolutePath()+"/names",library};
        auto current=[&] {
            return library==selected.library && person() && person()->id==selected.player.id &&
                person()->name==selected.player.name && person()->region==selected.player.region &&
                person()->realm==selected.player.realm && person()->traits==selected.player.traits &&
                line() && line()->id==selected.line.id &&
                (selected.client.isEmpty() || (selected.client==client && client==source && person()->verified==selected.player.verified));
        };
        fetchNames(this,connections,selected,current,[&](NameAudio takes){
            if(!current()) return;
            if(!takes.isEmpty()) generic->setChecked(false);
            nameAudio=std::move(takes);
            previewLine=selected.line.id;
            updateRows();showLine();
        });
        scanNames();
        updateRows();
        showLine();
    }
    void nameSettings() {
        if (!person()) return;
        pendingPlay.reset();
        player.stop();
        const int request=++nameRequest;
        ui.namePreview->setEnabled(false);
        ui.state->setText("Checking installed voices…");
        auto *voices=new QFutureWatcher<QByteArray>(this);
        connect(voices,&QFutureWatcherBase::finished,this,[this,voices,request]{
            voices->deleteLater();
            if(request!=nameRequest || !person()) return;
            auto data=QJsonDocument::fromJson(voices->result()).object();
            ui.namePreview->setEnabled(true);
            ui.state->setText("Ready");
            const auto texts=nameTemplates(line());
            if(texts.isEmpty()) {
                ui.state->setText("Missing name phrase. The original recording is still available.");
                return;
            }
            const auto choice=connections.choose(this,person()->name,data,texts);
            if(request!=nameRequest || !person() || choice.action==NameConnections::Choice::Cancel) return;
            if(choice.action==NameConnections::Choice::Reset) {
                showPerson();

            } else {
                previewConnection(choice,true);
            }
        });
        voices->setFuture(QtConcurrent::run([]{ return installed({{"action","voices"}}); }));
    }
    int startName() {
        pendingPlay.reset();
        ++nameRequest;
        player.clear();
        ui.namePreview->setEnabled(false);
        ui.state->setText("Preparing name…");
        return nameRequest;
    }
    void previewConnection(const NameConnections::Choice &choice,bool audition) {
        const auto texts=nameTemplates(line());
        if(texts.isEmpty() || choice.action!=NameConnections::Choice::Preview) return;
        nextPhrase(startName(),choice,audition,texts,{});
    }
    void makeName(QString name,QString voice,QString style,bool audition) {
        previewConnection({NameConnections::Choice::Preview,name,voice,style,{}},audition);
    }
    void nextPhrase(int request,NameConnections::Choice choice,bool audition,
                    QStringList texts,NameAudio staged) {
        if(request!=nameRequest || !person()) return;
        const auto phrase=texts.at(staged.size());
        ui.state->setText(QString("Preparing name · %1 of %2").arg(staged.size()+1).arg(texts.size()));
        auto done=[this,request,choice,audition,texts,staged,phrase](QByteArray wav,NameConnections::Failure failure) mutable {
            const auto &error=failure.message;
            if(request!=nameRequest || !person()) return;
            if(!wav.startsWith("RIFF") || wav.mid(8,4)!="WAVE") {
                ui.namePreview->setEnabled(true);
                ui.state->setText(error.isEmpty()?"Name unavailable. Check the voice or connection.":error);
                return;
            }
            staged.insert(phrase,std::move(wav));
            if(staged.size()<texts.size()) nextPhrase(request,choice,audition,texts,std::move(staged));
            else finishName(request,audition,std::move(staged));
        };
        // Render the same phrases shown in the picker. Only one may be in flight.
        choice.text=QString(phrase).replace("Adventurer",choice.text);
        if(!choice.profile.isEmpty()) return connections.preview(choice,std::move(done));
        auto *job=new QFutureWatcher<QByteArray>(this);
        connect(job,&QFutureWatcherBase::finished,this,[job,done=std::move(done)]() mutable {
            job->deleteLater();
            done(job->result(),{});
        });
        job->setFuture(QtConcurrent::run([choice]{return installed({{"action","generate"},{"voice",choice.voice},
            {"style",choice.style},{"text",choice.text},{"tempo","1/1"}});}));
    }
    void finishName(int request,bool audition,NameAudio staged) {
        if(request!=nameRequest || !person()) return;
        ui.namePreview->setEnabled(true);
        const auto texts=nameTemplates(line());
        if(texts.isEmpty() || !std::all_of(texts.begin(),texts.end(),[&](const auto &t){return staged.contains(t);})) {
            ui.state->setText("Incomplete name preview. Try again.");
            return;
        }
        previewLine=line() ? line()->id : QString{};
        nameAudio=std::move(staged);
        updateRows();
        showLine();
        if(line() && line()->hasSlot("n") && ui.play->isEnabled()) toggle(audition);
        else if (audition) {
            // A standalone name must never be cached as the selected line.
            auto *sample=new Transport;
            auto *dialog=new QDialog(this);
            dialog->setAttribute(Qt::WA_DeleteOnClose);
            dialog->setWindowTitle("Name preview");
            auto *layout=new QVBoxLayout(dialog);
            auto *stop=new QPushButton("Close preview");
            auto *status=new QLabel;
            layout->addWidget(status);
            layout->addWidget(stop);
            sample->setParent(dialog);
            sample->report=[status](const QString &message){status->setText(message);};
            connect(stop,&QPushButton::clicked,dialog,&QDialog::reject);
            connect(dialog,&QDialog::finished,sample,[sample]{sample->clear();});
            dialog->open();
            sample->load({nameAudio.value(texts.first())});
        }
    }
    void updateRows() {
        const auto *p=person();
        if(library) {
            const auto traits=who();
            QSignalBlocker signalsBlocked(ui.lines);
            const bool repaint=ui.lines->updatesEnabled();
            ui.lines->setUpdatesEnabled(false);
            for(int i=0;i<ui.lines->topLevelItemCount();++i) {
                auto *item=ui.lines->topLevelItem(i);
                auto &r=library->lines.at(item->data(0,Qt::UserRole).toInt());
                if(!r.text.contains('$')) continue;
                const auto text=r.rendered(traits,(p && hasPreview(r))?p->name:"Adventurer").simplified();
                if(item->text(1)!=text) item->setText(1,text);
            }
            if(repaint) ui.lines->setUpdatesEnabled(true);
        }
        if (!ui.search->text().isEmpty()) filterLines();
    }
    // One public Armory request at a time. Never send retired, hidden, example
    // or unconfirmed folder-only identities for background lookup.
    void queuePortraits(bool refresh) {
        const auto token=++portraitScan;
        if(!onlinePortraits->isChecked() || client.isEmpty() || client!=source) return;
        armory.cancel();
        fetchNextPortrait(0,token,refresh);
    }
    void fetchNextPortrait(int start,quint64 token,bool refresh) {
        if(token!=portraitScan || !onlinePortraits->isChecked()) return;
        for(int i=start;i<roster.size();++i) {
            const auto &c=roster.at(i);
            if(!c.fromGame || !c.verified || c.armory.region.isEmpty() || ui.people->item(i)->isHidden()) continue;
            armory.select(c.armory,refresh,[this,i,token,refresh,identity=c.armory,id=c.id](QImage photo){
                if(token!=portraitScan || i>=roster.size() || roster[i].id!=id ||
                   roster[i].armory!=identity || !onlinePortraits->isChecked()) return;
                if(!photo.isNull()) {
                    auto &row=roster[i];
                    row.photo=std::move(photo);
                    ui.people->item(i)->setData(Qt::DecorationRole,face(row,44));
                    if(person()==&row) {
                        ui.portrait->setPixmap(face(row,74));
                        ui.portrait->setToolTip("Blizzard Armory portrait");
                        pickPortrait->setEnabled(false);
                    }
                }
                QTimer::singleShot(100,this,[this,i,token,refresh]{fetchNextPortrait(i+1,token,refresh);});
            });
            break;
        }
    }
    static bool mayChoose(const Character &p) {
        return p.fromGame && p.photo.isNull() && p.portrait.endsWith("/0-0.jpg");
    }
    void applyTemporary(Character &p) {
        p.temporaryIcon.clear();
        if(!mayChoose(p)) return;
        auto key="portraits/temporary/"+p.id;
        auto code=QSettings(preferencesFile,QSettings::IniFormat).value(key).toString();
        if(QRegularExpression("^[1-8]-[01]$").match(code).hasMatch())
            p.temporaryIcon=":/art/blizzard-avatars/"+code+".jpg";
    }
    bool eventFilter(QObject *object,QEvent *event) override {
        if(object==ui.portrait && person() && mayChoose(*person())) {
            if(event->type()==QEvent::MouseButtonRelease &&
                static_cast<QMouseEvent*>(event)->button()==Qt::LeftButton) { choosePortrait();return true; }
            if(event->type()==QEvent::KeyPress) {
                auto *key=static_cast<QKeyEvent*>(event);
                if(!key->isAutoRepeat() && (key->key()==Qt::Key_Space || key->key()==Qt::Key_Return)) {
                    choosePortrait();return true;
                }
            }
        }
        return QMainWindow::eventFilter(object,event);
    }
    void choosePortrait() {
        const auto *p=person();
        if(!p || !mayChoose(*p)) return;
        const auto id=p->id;
        QDialog dialog(this);
        dialog.setWindowTitle("Character portrait");
        auto *form=new QVBoxLayout(&dialog);
        auto *intro=new QLabel("Choose an image for "+p->displayName()+".\nThis only changes the picture until WoW saves the character details.");
        intro->setTextFormat(Qt::PlainText);
        form->addWidget(intro);
        QButtonGroup options(&dialog);
        auto *automatic=new QRadioButton("Automatic until WoW syncs");
        options.addButton(automatic);
        automatic->setChecked(true);
        form->addWidget(automatic);
        auto *grid=new QGridLayout;
        form->addLayout(grid);
        grid->setHorizontalSpacing(8);
        grid->setVerticalSpacing(6);
        const QStringList races={"Human","Orc","Dwarf","Night Elf","Undead","Tauren","Gnome","Troll"};
        const int ids[2][4]={{1,3,4,7},{2,5,6,8}};
        for(int side=0;side<2;++side) {
            int start=side*4;
            auto *heading=new QLabel(side?"Horde":"Alliance");
            heading->setStyleSheet("font-weight: bold; color:#f0c77f;");
            grid->addWidget(heading,0,start,1,3,Qt::AlignCenter);
            grid->addWidget(new QLabel("Male"),1,start+1,Qt::AlignCenter);
            grid->addWidget(new QLabel("Female"),1,start+2,Qt::AlignCenter);
            grid->setColumnMinimumWidth(3,16);
            for(int row=0;row<4;++row) {
                int race=ids[side][row];
                grid->addWidget(new QLabel(races.at(race-1)),row+2,start);
                for(int gender=0;gender<2;++gender) {
                    auto code=QString("%1-%2").arg(race).arg(gender);
                    auto file=":/art/blizzard-avatars/"+code+".jpg";
                    auto *tile=new QToolButton;
                    tile->setIcon(QIcon(characterIcon(file)));
                    tile->setIconSize(QSize(60,60));
                    tile->setCheckable(true);
                    tile->setStyleSheet("QToolButton{padding:2px;border:2px solid #574831;border-radius:6px;} "
                                        "QToolButton:hover,QToolButton:focus{border-color:#b19159;} "
                                        "QToolButton:checked{border-color:#ffcf6e;background:#8a6126;}");
                    tile->setAccessibleName(races.at(race-1)+(gender?" female":" male"));
                    tile->setToolTip(tile->accessibleName());
                    tile->setObjectName("tile-"+code);
                    tile->setProperty("portrait",code);
                    options.addButton(tile);
                    grid->addWidget(tile,row+2,start+gender+1,Qt::AlignCenter);
                    if(file==p->temporaryIcon) tile->setChecked(true);
                }
            }
        }
        auto *buttons=new QDialogButtonBox(QDialogButtonBox::Ok|QDialogButtonBox::Cancel);
        connect(buttons,&QDialogButtonBox::accepted,&dialog,&QDialog::accept);
        connect(buttons,&QDialogButtonBox::rejected,&dialog,&QDialog::reject);
        form->addWidget(buttons);
        if(!dialog.exec() || !person() || person()->id!=id || !mayChoose(*person())) return;
        QSettings store(preferencesFile,QSettings::IniFormat);
        const auto key="portraits/temporary/"+id;
        if(automatic->isChecked()) store.remove(key);
        else store.setValue(key,options.checkedButton()->property("portrait"));
        store.sync();
        auto &row=roster[ui.people->currentRow()];
        applyTemporary(row);
        ui.people->currentItem()->setData(Qt::DecorationRole,face(row,44));
        showPortrait();
    }
    void showSpeaker(const Line *r) {
        const auto id=r?r->npc:QString();
        const auto info=speakers().value(id);
        const bool identified=!info.name.isEmpty();
        const bool canChoose=identified && onlineModels->isChecked() && info.model>0 && !info.icon.isEmpty();
        standardSpeaker->setVisible(canChoose);
        standardSpeaker->setChecked(canChoose && standardNPCs.contains(id));
        const QString hint=canChoose?"\nRight-click for portrait options.":"";
        ui.speakerPortrait->setVisible(identified);
        ui.speakerName->setVisible(r!=nullptr);
        ui.speakerName->setText(!r?QString():identified?info.name+(info.title.isEmpty()?QString():"  ·  "+info.title):
            id.isEmpty()?QStringLiteral("Speaker not recorded"):QStringLiteral("NPC %1").arg(id));
        ui.speakerPortrait->clear();
        ui.speakerPortrait->setToolTip({});
        ui.speakerPortrait->setAccessibleName(info.name);
        ui.speakerName->setToolTip(info.title);
        if(identified) {
            Character icon;
            icon.name=info.name;
            if(!info.icon.isEmpty()) icon.portrait=":/art/blizzard-avatars/"+info.icon+".jpg";
            ui.speakerPortrait->setPixmap(framedPortrait(icon,speakerSize,info.icon));
            const QString kind=info.multiple?"Multiple appearances":info.icon.isEmpty()?"No model portrait":
                "Standard race and gender portrait";
            ui.speakerPortrait->setToolTip(kind+" · NPC "+id+hint);
        }
        const auto model=onlineModels->isChecked() && !standardSpeaker->isChecked()?info.model:0;
        models.select(model,[this,id,model,hint,classic=info.classic](const QImage &image) {
            if(!line() || line()->npc!=id || !onlineModels->isChecked() || standardSpeaker->isChecked()) return;
            const auto frame=modelFrame(image);
            if (frame.isEmpty()) {
                ui.speakerPortrait->setToolTip("Listed model incomplete or unavailable · NPC "+id+hint);
                return;
            }
            Character rendered;
            rendered.photo=image.copy(frame);
            ui.speakerPortrait->setPixmap(framedPortrait(rendered,speakerSize));
            QBuffer png;
            png.open(QIODevice::WriteOnly);
            image.scaled(200,200,Qt::KeepAspectRatio,Qt::SmoothTransformation).save(&png,"PNG");
            ui.speakerPortrait->setToolTip(QString("<center><img src='data:image/png;base64,%1'><br>"
                "%2 model %3 · Warcraft Hub · NPC %4%5</center>")
                .arg(QString::fromLatin1(png.data().toBase64()),classic?"Classic reference":"Forever",QString::number(model),
                     id.toHtmlEscaped(),hint.isEmpty()?QString():"<br>"+hint.trimmed()));
        });
    }
    void showPortrait(bool refresh=false) {
        if(client.isEmpty() || source!=client) armory.cancel();
        auto *p=person();
        ui.portrait->setPixmap(face(p?*p:Character{},74));
        pickPortrait->setEnabled(p && mayChoose(*p));
        ui.portrait->setCursor(pickPortrait->isEnabled()?Qt::PointingHandCursor:Qt::ArrowCursor);
        ui.portrait->setAccessibleName(pickPortrait->isEnabled()?"Choose temporary portrait":"Character portrait");
        ui.portrait->setFocusPolicy(pickPortrait->isEnabled()?Qt::StrongFocus:Qt::NoFocus);
        if (!p) {ui.portrait->setToolTip({});return;}
        if (mayChoose(*p) && p->armory.region.isEmpty()) {
            ui.portrait->setToolTip("Click to choose a picture. Type /reload in WoW to sync race and gender.");
            return;
        }
        if (!p->photo.isNull() && !refresh) {
            ui.portrait->setToolTip("Character portrait");
            return;
        }
        if (p->armory.region.isEmpty() || !onlinePortraits->isChecked()) {
            const bool low=p->level.toInt()>0 && p->level.toInt()<10;
            ui.portrait->setToolTip(!p->photo.isNull()?"Character portrait":
                low?"Armory portraits can appear after logging out at level 10.":
                p->armory.region.isEmpty()?"Default portrait":"Enable Blizzard Armory portraits in Settings.");
            return;
        }
        if(p->fromGame) {
            ui.portrait->setToolTip(p->photo.isNull()?"Using the generic portrait until the Armory image is available.":"Blizzard Armory portrait");
            return;
        }
        ui.portrait->setToolTip("Checking Blizzard Armory…");
        const auto row=ui.people->currentRow();
        armory.select(p->armory,refresh,[this,row,id=p->id,identity=p->armory](QImage image){
            if (!person() || ui.people->currentRow()!=row || person()->id!=id || person()->armory!=identity) return;
            if (!image.isNull()) {
                roster[row].photo=std::move(image);
                ui.people->item(row)->setData(Qt::DecorationRole,face(*person(),44));
                ui.portrait->setPixmap(face(*person(),74));
            }
            ui.portrait->setToolTip(person()->photo.isNull()
                ?"Portrait unavailable. Log out of the game and try Refresh later."
                :"Character portrait");
        });
    }
    void showPerson(bool refresh=false) {
        ++nameRequest;
        nameAudio.clear();
        previewLine.clear();
        ui.namePreview->setEnabled(person()!=nullptr);
        const auto *p=person();
        scanNames();
        updateRows();
        showPortrait(refresh);
        const QString name=p?p->displayName():roster.isEmpty()?"Choose a character":"No matches";
        ui.character->setToolTip(name);
        ui.character->setText(ui.character->fontMetrics().elidedText(name,Qt::ElideRight,390));
        QStringList fields;
        if(p) {
            fields<<p->description();
            if(!p->fromGame) fields<<p->realm;
            fields<<p->faction;
            if(p->fromGame && p->level.isEmpty()) fields<<"Type /reload in WoW to sync details";
        }
        fields.removeAll("");
        ui.meta->setText(p?fields.join("   ·   "):"Use the default recording or open a roster.");
        ui.crest->clear();
        if (p && (p->faction=="Horde" || p->faction=="Alliance"))
            ui.crest->setPixmap(QPixmap(":/art/"+p->faction.toLower()+".png").scaled(48,48,Qt::KeepAspectRatio,Qt::SmoothTransformation));
        showLine();
    }
    void openPack() {
        auto path=QFileDialog::getOpenFileName(this,"Open Lite recording ZIP",{},"Lite recording pack (*.zip)");
        if(!path.isEmpty()) loadPack(path);
    }
    void loadPack(const QString &path) {
        int id=++revision;
        pendingPlay.reset();
        player.stop();
        ui.packInfo->setText("Checking the recording pack…");
        auto *watch=new QFutureWatcher<std::shared_ptr<Library>>(this);
        connect(watch,&QFutureWatcherBase::finished,this,[this,watch,id]{
            watch->deleteLater();
            if(revision!=id) return;
            try {setLibrary(watch->result());}
            catch (...) {
                ui.packInfo->setText(library?"Previous ZIP retained":"No recordings loaded");
                QMessageBox::warning(this,"Cannot open recordings","Choose the complete, unmodified Lite beta 3 through 7 ZIP.");
            }
        });
        auto *thread=this->thread();
        watch->setFuture(QtConcurrent::run([path,thread]{
            auto pack=std::make_shared<Library>(path);
            recovery::attach(*pack);
            pack->moveTo(thread);
            return pack;
        }));
    }
    void setLibrary(std::shared_ptr<Library> value) {
        QSignalBlocker b(ui.lines), c(ui.search), d(ui.kind);
        pendingPlay.reset();
        player.clear();
        ++nameRequest;
        nameAudio.clear();
        previewLine.clear();
        library=std::move(value);
        scanNames();
        ui.lines->clear();
        ui.search->clear();
        ui.kind->setCurrentIndex(0);
        ui.lines->setUpdatesEnabled(false);
        int i=0;
        for (auto &row:library->lines) {
            auto *item=new QTreeWidgetItem(ui.lines,{row.id,row.rendered(who(),!person() || !hasPreview(row) ? "Adventurer":person()->name).simplified(),stage(row.stage)});
            item->setData(0,Qt::UserRole,i++);
        }
        ui.lines->setCurrentItem(ui.lines->topLevelItem(0));
        ui.lines->setUpdatesEnabled(true);
        filterLines();
        showLine();
    }
    void filterLines() {
        if(!library) return;
        QSignalBlocker b(ui.lines);
        int count=0;
        QTreeWidgetItem *first=nullptr,*exact=nullptr;
        const auto query=ui.search->text().simplified();
        const auto k=ui.kind->currentIndex();
        ui.lines->setUpdatesEnabled(false);
        for(int i=0;i<ui.lines->topLevelItemCount();++i) {
            auto *item=ui.lines->topLevelItem(i);
            const auto &r=library->lines.at(item->data(0,Qt::UserRole).toInt());
            bool found=!k || (k==1 && r.recovered) || std::any_of(r.order.cbegin(),r.order.cend(),[k](auto &s){return s.key==QString(" ncrg").at(k);});
            found=found && (query.isEmpty() || r.id==query || r.npc==query || r.quest==query ||
                             item->text(1).contains(query,Qt::CaseInsensitive));
            item->setHidden(!found);
            if(found) {
                ++count;
                if(!first) first=item;
                if(r.id==query) exact=item;
            }
        }
        ui.lines->setUpdatesEnabled(true);
        ui.packInfo->setText((count==4021?"4,021":QString::number(count)+" of 4,021")+QString(" lines   ·   %1 Ogg recordings").arg(QLocale(QLocale::English).toString(library->recordingCount)));
        auto *next=exact?exact:line()?ui.lines->currentItem():first;
        if(ui.lines->currentItem()!=next) {
            ui.lines->setCurrentItem(next);
            showLine();
        }
        if(next) ui.lines->scrollToItem(next,QAbstractItemView::PositionAtCenter);
    }
    QList<int> selectedSequence() const {
        const auto *r=line();
        if(!r) return {};
        const int n=ui.part->currentIndex();
        return n>0 ? QList<int>{n} : r->sequence(who());
    }
    void showLine(bool resetPart=true) {
        pendingPlay.reset();
        player.clear();
        nominal=0;
        auto *r=line();
        if(person() && !ui.namePreview->isEnabled()) {
            ++nameRequest;
            ui.namePreview->setEnabled(true);
        }
        if(resetPart) {
            const QSignalBlocker block(ui.part);
            ui.part->clear();
            ui.part->addItem("Whole line");
            if(r) for(int i=1;i<=r->durations.size();++i) {
                QString label=QString("Clip %1").arg(i);
                for (const auto &part:r->order) {
                    const auto value=part.choices.key(i);
                    if (!value.isEmpty()) label+=" · "+value;
                }
                ui.part->addItem(label);
            }
            ui.part->setEnabled(r);
        }
        ui.play->setEnabled(r);
        showSpeaker(r);
        ui.detail->setToolTip({});
        copy->setEnabled(r);
        ui.detail->setText(!library?"Recording preview":!r?"No matching dialogue":"");
        ui.command->setText(r?"/dmlite line "+r->id:"");
        ui.script->setPlainText(library?"":"Open the Lite recording ZIP to browse and listen to dialogue.");
        if(r) {
            auto seq=selectedSequence();
            const int part=ui.part->currentIndex();
            if(!part) prepareFixed(*r);
            const auto selectedNames=part?personal::Clips{}:namesFor(*r);
            if (part>0) ui.command->setText(QString("/dmlite clip %1 %2").arg(r->id).arg(part));
            QStringList details{stage(r->stage)};
            if(!r->quest.isEmpty()) details<<"Quest "+r->quest;
            if(!r->npc.isEmpty()) details<<"NPC "+r->npc;
            if(seq.isEmpty()) {
                details<<"No matching recording. Use the game voice or choose a clip.";
                ui.state->setText("Game speech");
            } else if(part>0) {
                details<<r->file(part);
                ui.state->setText("Original clip");
            } else {
                details<<QString("%1 clip%2").arg(seq.size()).arg(seq.size()==1?"":"s");
            }
            for(auto n:seq) {
                if(selectedNames.value(n).startsWith("OggS"))
                    nominal+=qRound64(personal::frames(selectedNames.value(n))/48.0);
                else nominal+=qRound64(1000*r->durations.at(n-1));
            }
            ui.detail->setText(details.join("   ·   "));
            auto text=r->rendered(who(),"Adventurer",part);
            if(!part && !seq.isEmpty() && person() && hasPreview(*r)) {
                text=r->rendered(who(),person()->name);
                ui.state->setText(selectedNames==saved.applied.value(r->id)
                    ? "Name applied · enable Use my name in WoW" : "Desktop name · apply in Name infills for WoW");
            } else if(!part && preparing.contains(r->id)) {
                ui.state->setText("Preparing saved name…");
            }
            ui.script->setPlainText(text);
            QStringList files;
            for(auto n:seq) files<<r->file(n);
            ui.detail->setToolTip(files.join(" → "));
        }
        updateClock();
    }
    void updateClock() {
        auto length=player.prepared()?player.duration():nominal;
        QSignalBlocker block(ui.position);
        ui.position->setEnabled(player.prepared());
        const bool ready=player.state!=Transport::Loading && length>0;
        ui.play->setEnabled(ready && !pendingPlay && player.state!=Transport::Playing);
        ui.pause->setEnabled(player.state==Transport::Playing);
        ui.skip->setEnabled(line() && player.state!=Transport::Loading);
        ui.stop->setEnabled(pendingPlay || player.state!=Transport::Stopped || player.position()>0);
        if(!ui.position->isSliderDown()) {
            ui.position->setRange(0,length);
            ui.position->setValue(player.position());
        }
        ui.clock->setText(clockText(ui.position->value())+" / "+clockText(length));
    }
    // Walk the resolved sequence, never the raw list of alternative recordings.
    // A recovered name is inside one recording, so cue that recording intact.
    void skipInfill(bool audition=true) {
        if(!line() || player.state==Transport::Loading) return;
        const int filter=ui.kind->currentIndex();
        const auto current=ui.lines->indexOfTopLevelItem(ui.lines->currentItem());
        const auto traits=who();
        for(int i=current;i<ui.lines->topLevelItemCount();++i) {
            auto *item=ui.lines->topLevelItem(i);
            if(!item || item->isHidden()) continue;
            const auto &row=library->lines.at(item->data(0,Qt::UserRole).toInt());
            const auto seq=row.sequence(traits);
            const int first=i==current ? row.stepForClip(ui.part->currentIndex())+1 : 0;
            for(int j=first;j<seq.size();++j) {
                auto key=row.order.at(j).key;
                if(row.recovered && row.recovered->clip==seq[j]) key="n";
                if(key.isEmpty() || (filter && key!=QString(" ncrg").at(filter))) continue;
                if(i==current && ui.part->currentIndex()==0 && player.prepared()) {
                    const auto at=player.clipStart(j);
                    if(at<=player.position()) continue;
                    player.seek(at);
                    if(audition && player.state==Transport::Stopped) player.play();
                    updateClock();
                    return;
                }
                if(i!=current) {
                    ui.lines->setCurrentItem(item);
                    ui.lines->scrollToItem(item);
                } else ui.part->setCurrentIndex(0);
                toggle(audition,j);
                return;
            }
        }
        ui.state->setText("No more infills in the current results.");
    }
    void toggle(bool audition=true,int startClip=0) {
        if(!line()) return;
        if(person() && !ui.namePreview->isEnabled()) {
            ++nameRequest;
            ui.namePreview->setEnabled(true);
        }
        if (player.prepared() || player.state==Transport::Loading) return player.play();
        try {
            QList<QByteArray> data;
            const auto clips=selectedSequence();
            if (clips.isEmpty()) return;
            const auto &row=*line();
            if(!ui.part->currentIndex() && row.canName() && !hasPreview(row) &&
               (checkingNames || preparing.contains(row.id))) {
                pendingPlay=PendingPlay{audition,startClip};
                ui.state->setText(checkingNames?"Checking saved names…":"Preparing saved name…");
                updateClock();
                return;
            }
            const auto replacements=ui.part->currentIndex()==0 ? namesFor(row) : personal::Clips{};
            for(int i=0;i<clips.size();++i) {
                const int clip=clips.at(i);
                if(replacements.contains(clip)) data<<replacements.value(clip);
                else data<<library->ogg(row,clip);
            }
            player.load(std::move(data),audition,startClip);
        } catch(const std::exception &e) {
            ui.state->setText(e.what());
        }
    }
};

void check(bool ok,const char *reason) {
    if(!ok) throw std::runtime_error(reason);
}
// No real names, credentials, network or game files in this integration test.
void checkPortraits(const QString &folder) {
    QList<QUrl> requests;
    QList<Armory::Received> replies;
    Window w(folder+"/portraits.ini",[&](QUrl url,int,Armory::Received answer){
        requests<<url; replies<<std::move(answer);
    });
    const QString file=folder+"/players.json";
    auto write=[&](QByteArray bytes) {
        QFile out(file);
        check(out.open(QIODevice::WriteOnly|QIODevice::Truncate) && out.write(bytes)==bytes.size(),"portrait fixture");
    };
    write(R"({"players":[
        {"id":"abcdef0123456789abcd","name":"Birch","realm":"Glen","race":"Troll","gender":"female","level":9,"region":"us","portrait":"/character-portraits/us/abcdef0123456789abcd.jpg"},
        {"name":"Briar Bright","race":"Human","level":"10","region":"US"},
        {"name":"Stone","realm":"Dur","race":"Dwarf","level":14,"region":"eu"},
        {"name":"Stone","realm":"Dur","client":"other","level":40,"region":"us"}]})");
    QFile avatar(":/art/blizzard-avatars/1-1.jpg");
    check(avatar.open(QIODevice::ReadOnly),"fixture avatar");
    const auto jpg=avatar.readAll();
    const auto local=folder+"/character-portraits/us/abcdef0123456789abcd.jpg";
    QFile localPhoto(local);
    check(QDir().mkpath(QFileInfo(local).path()) && localPhoto.open(QIODevice::WriteOnly) &&
          localPhoto.write(jpg)==jpg.size(),"local portrait");
    localPhoto.close();
    w.setProfiles(file);
    auto select=[&](int row){w.ui.people->setCurrentRow(row);};
    select(1);
    check(requests.isEmpty(),"portraits start offline");
    select(0);
    w.onlinePortraits->setChecked(true);
    check(requests.isEmpty() && w.person()->photo.isNull() && w.person()->portrait.endsWith("/8-1.jpg"),"under level 10");
    select(3);
    check(requests.isEmpty(),"unrelated client");
    select(1);
    check(requests.size()==1 && requests[0].path()=="/en-us/forever/us/armory/character/briar-bright","level 10");
    const QByteArray html=R"(<script type="text/javascript" id="character-profile-mount-initial-state">
       var characterProfileInitialState = {"character":{"region":"us","name":"Briar","surname":"Bright","avatar":{"url":"https://render.worldofwarcraft.com/forever-us/character/234/567-avatar.jpg"}}};</script>)";
    auto id=w.person()->armory;
    check(!avatarUrl(id,QByteArray(html).replace("/234/567-","/234/123/567-")).isEmpty(),"Armory realm and character directories");
    for (const auto &bad:{QByteArray(html).replace("Briar","Other"),QByteArray(html).replace("us","eu"),
                         QByteArray(html).replace("render.","elsewhere."),QByteArray(html).replace("https","http"),
                         QByteArray(html).replace("567-avatar","567-other"),QByteArray("not json")})
        check(avatarUrl(id,bad).isEmpty(),"mismatched portrait");
    check(armoryId("us","Bad/name","Realm").page().isEmpty() &&
          armoryId("au","First Last","").page().isEmpty() &&
          armoryId("us","Dóra O'Vale","").page().toEncoded().endsWith("d%C3%B3ra-o%27vale"),"Armory path");
    auto reply=[&](QByteArray body){
        check(!replies.isEmpty(),"no portrait request");
        auto deliver=replies.takeFirst();
        deliver(body);
    };
    reply(html);
    check(requests.size()==2 && requests.last().host()=="render.worldofwarcraft.com","avatar URL");
    select(2);
    reply(jpg);
    check(w.person()->photo.isNull() && w.roster.at(1).photo.isNull(),"late image");
    reply({});
    select(0);
    select(2);
    check(requests.size()==3 && w.person()->photo.isNull(),"missing profile cooldown");
    w.ui.refresh->click();
    check(requests.size()==4 && requests.last().path().endsWith("/eu/armory/character/stone-dur"),"manual retry");
    select(1);
    reply(html);
    check(requests.size()==5,"late page");
    reply(html);
    reply(jpg);
    check(!w.person()->photo.isNull() && !w.ui.portrait->pixmap().isNull(),"display portrait");
    w.setProfiles(file);
    check(requests.size()==6 && !w.person()->photo.isNull(),"cached success");
    w.ui.refresh->click();
    w.onlinePortraits->setChecked(false);
    reply(html);
    check(requests.size()==7 && replies.isEmpty(),"turn off during lookup");
    w.setProfiles(":/examples.json");
    w.onlinePortraits->setChecked(true);
    check(requests.size()==7,"never look up fictional examples");
    w.onlinePortraits->setChecked(false);
    write(R"([{"id":"abcdef0123456789abcd","name":"Birch","realm":"Glen","level":10,"gender":"female","race":"Troll","portrait":"/character-portraits/us/abcdef0123456789abcd.jpg"}])");
    w.setProfiles(file);
    check(!w.person()->photo.isNull(),"local portrait at 10");
    QFile broken(local);
    check(broken.open(QIODevice::WriteOnly|QIODevice::Truncate) && broken.write("bad")==3,"corrupt fixture");
    broken.close();
    w.setProfiles(file);
    check(w.person()->photo.isNull() && w.person()->portrait.endsWith("/8-1.jpg"),"bad local image fallback");
    qInfo("PASS Armory 9/10, offline defaults, identity, local JPEG, cache, retry, delayed replies and opt-out");
}

// Enter a whole-line playback request in the same event turn as a profile
// change. No service is used. These two Ogg markers are exactly 100 ms each.
static void checkEarlyPlayback(const std::shared_ptr<Library> &library,auto wait) {
    QTemporaryDir dir;
    check(dir.isValid() && QDir(dir.path()).mkdir("names"),"playback cache fixture");
    const auto prefs=dir.filePath("speech.ini");
    {
        QSettings settings(prefs,QSettings::IniFormat);
        const QJsonObject route{{"connection_id","offline"},{"name","Offline test"},
            {"transport","local"},{"engine","fish_omni"},{"model","drama-3"}};
        settings.setValue("speech/profiles",QJsonDocument(QJsonArray{route}).toJson(QJsonDocument::Compact));
    }
    const auto offline=[](QUrl,int,Armory::Received done){done({});};
    Window f(prefs,offline,dir.filePath("models"),offline);
    auto &u=f.ui;
    f.player.muteDeviceForTest();
    f.setProfiles(":/examples.json");
    const auto &rows=library->lines;
    const auto pair=std::find_if(rows.cbegin(),rows.cend(),[](const Line &r){return r.id=="813";});
    check(pair!=rows.cend() && f.person() && f.connections.routes().size()==1,"missing early playback fixture");
    auto seed=[&](const Line &row){
        const auto plan=FetchPlan::build(rows,row,*f.person(),f.connections.routes().first(),{},
                                        f.person()->name,FetchPlan::Selected,{});
        check(!plan.requests.isEmpty(),"empty playback test plan");
        for(const auto &item:plan.requests) {
            const auto bytes=personal::encode(InfillTest::wave(86+item.slot));
            const auto pin=QCryptographicHash::hash(item.key.toLatin1()+bytes,QCryptographicHash::Sha256).toHex();
            InfillTest::write(dir.filePath("names/"+item.key+".take"),pin+bytes);
        }
    };
    const auto fixed=std::find_if(rows.cbegin(),rows.cend(),[&](const Line &r){
        return r.recovered && r.recovered->clip>1 && !r.sequence(f.who()).isEmpty();
    });
    check(fixed!=rows.cend(),"missing embedded name");
    seed(*pair);
    seed(*fixed);
    f.setLibrary(library);
    u.search->setText(pair->id);
    check(f.line()==&*pair && !f.hasPreview(*pair),"expected a pending first scan");
    f.toggle(false);
    check(f.player.state==Transport::Stopped && !f.player.prepared() && u.stop->isEnabled(),
          "Play loaded Adventurer before checking for saved names");
    wait([&]{return f.player.prepared();});
    check(f.namesFor(*pair).size()==2 && u.script->toPlainText().contains(f.person()->name),
          "first playback missing the saved pair");
    const auto sequence=f.selectedSequence();
    int checked=0;
    for(int i=0;i<sequence.size();++i) if(pair->order[i].key=="n") {
        const auto end=i+1==sequence.size()?f.player.duration():f.player.clipStart(i+1);
        check(qAbs(end-f.player.clipStart(i)-100)<=1,"first playback decoded a stock name");
        ++checked;
    }
    check(checked==2,"expected two timed names");
    qInfo("PASS fast Play waits for both saved name clips before decoding");

    // Queue Stop and rapid A -> B -> A inside the same scan delay.
    f.showPerson();
    u.play->click();
    check(f.pendingPlay && f.pendingPlay->audition && u.stop->isEnabled(),"Play intent lost");
    u.stop->click();
    check(!f.pendingPlay && !u.stop->isEnabled(),"pending Play did not stop");
    wait([&]{return !f.checkingNames;});
    check(f.hasPreview(*pair) && !f.player.prepared() && f.player.state==Transport::Stopped,
          "Stop allowed delayed playback");
    f.showPerson();
    f.toggle(false);
    u.people->setCurrentRow(1);
    u.people->setCurrentRow(0);
    wait([&]{return !f.checkingNames;});
    check(f.hasPreview(*pair) && !f.pendingPlay && !f.player.prepared(),
          "an old Play followed a round trip between characters");
    u.people->setCurrentRow(1);
    f.toggle(false);
    wait([&]{return f.player.prepared();});
    check(!f.hasPreview(*pair) && u.script->toPlainText().contains("Adventurer") &&
          qAbs(f.nominal-f.player.duration())<100,"empty lookup did not play the fallback");
    u.people->setCurrentRow(0);
    u.part->setCurrentIndex(1);
    f.toggle(false);
    check(!f.pendingPlay && f.player.state==Transport::Loading,"isolated clip waited on a name");
    u.part->setCurrentIndex(0);
    f.generic->setChecked(true);
    f.toggle(false);
    check(!f.pendingPlay && f.player.state==Transport::Loading,"explicit Adventurer was delayed");
    f.generic->setChecked(false);
    u.kind->setCurrentIndex(1);
    u.search->setText(fixed->id);
    check(f.line()==&*fixed,"cannot select recovered name");
    f.skipInfill(false);
    const int position=fixed->stepForClip(fixed->recovered->clip);
    check(position>0 && f.pendingPlay && f.pendingPlay->startClip==position,
          "Skip failed to remember the name position");
    wait([&]{return f.player.prepared();});
    check(f.assembled.contains(fixed->id) && f.hasPreview(*fixed) &&
          f.player.position()==f.player.clipStart(position) &&
          qAbs(f.player.duration()-f.nominal)<100,"Skip did not cue the rebuilt clip");
    // Deliver a second saved splice synchronously so the test enters the
    // exact interval before the worker can notify the window of completion.
    const auto cached=FetchQueue::playback(dir.filePath("names"),{*fixed},*f.person(),f.connections.routes());
    f.assembled.clear();
    f.saved.generated=cached;
    f.showLine();
    check(f.preparing.contains(fixed->id),"local splice was not queued");
    f.skipInfill(false);
    check(f.pendingPlay && u.stop->isEnabled(),"Skip ignored during local splice");
    u.stop->click();
    wait([&]{return f.assembled.contains(fixed->id);});
    check(!f.player.prepared() && !f.pendingPlay,"cancelled splice restarted playback");
    qInfo("PASS Stop, A-B-A, empty name lookup, original clip, explicit Adventurer and fixed Skip");
}

void exercise(Window &w,const QString &path,const QString &oracle,const QString &preview) {
    auto &u=w.ui;
    w.setProfiles(":/examples.json");
    check(w.roster.size()==8 && w.person() && w.person()->name=="Aveline","example roster");
    for(const auto &c:w.roster) check(!QPixmap(c.portrait).isNull(),"portrait resource");
    u.filter->setText("Highpass");
    check(u.profileCount->text()=="2" && w.person()->name=="Bromrik","realm search");
    u.filter->setText("nonexistent");
    check(!w.person(),"empty selection");
    u.filter->clear();
    u.people->setCurrentRow(2);
    u.refresh->click();
    check(w.person()->name=="Lunarae","refresh lost profile");
    u.people->setCurrentRow(0);
    u.loop->click();
    check(w.player.loop,"loop");
    u.loop->click();
    qInfo("PASS profiles, portraits, search, reload and controls");
    auto waitFor=[](auto done,int seconds=20) {
        if(done()) return;
        // Let the decoder drain normally between checks. Sleeping after
        // every buffer throttles long Ogg clips on Windows.
        QEventLoop events;
        QTimer checkReady, deadline;
        deadline.setSingleShot(true);
        QObject::connect(&deadline,&QTimer::timeout,&events,&QEventLoop::quit);
        QObject::connect(&checkReady,&QTimer::timeout,&events,[&]{
            if(done()) events.quit();
        });
        deadline.start(seconds*1000);
        checkReady.start(10);
        events.exec();
        check(done(),"timed out");
    };
    QTemporaryDir scratch;
    check(scratch.isValid(),"roster test folder");
    check(!QCoreApplication::applicationVersion().isEmpty() &&
          aboutText().startsWith("DM Speaks Lite\nVersion "+QCoreApplication::applicationVersion()+"\n"),"About product and version");
    {
        QList<QUrl> urls;
        QList<Armory::Received> pending;
        const auto cache=scratch.filePath("npc");
        auto fetch=[&](QUrl u,int,Armory::Received answer){urls<<u;pending<<std::move(answer);};
        Models model(cache,fetch);
        QImage silhouette(192,192,QImage::Format_ARGB32);
        silhouette.fill(Qt::transparent);
        check(modelFrame(silhouette).isEmpty(),"empty speaker model");
        for (int offset:{23,137}) {
            silhouette.fill(Qt::transparent);
            QPainter paint(&silhouette);
            paint.fillRect(offset,25,30,145,Qt::white);
            paint.end();
            const auto frame=modelFrame(silhouette);
            check(qAbs(frame.center().x()-(offset+15))<=2 && frame.top()<25 && frame.bottom()<120 &&
                frame.width()<frame.height(),"center upper body without canvas padding");
        }
        int seen=0;
        model.select(1,[&](QImage){seen=1;});
        model.select(2,[&](QImage){seen=2;});
        waitFor([&]{return !pending.isEmpty();},3);
        check(urls.size()==1 && urls.first()==Models::url(2),"debounced model");
        model.select(3,[&](QImage im){seen=im.isNull()?3:-1;});
        pending.takeFirst()("bad response");
        waitFor([&]{return !pending.isEmpty();},4);
        check(seen==0 && urls.last()==Models::url(3),"stale lookup");
        model.select(0,{});
        pending.takeFirst()({});
        check(!seen,"cancelled lookup");
        const auto fixtures=qEnvironmentVariable("LITE_NPC_FIXTURES");
        if(!fixtures.isEmpty()) {
            int count=0;
            bool checkedCache=false;
            for (const auto &file:QDir(fixtures).entryInfoList({"*.webp"},QDir::Files)) {
                const int key=file.baseName().toInt();
                check(key>0,"fixture ID");
                QFile input(file.filePath());
                check(input.open(QIODevice::ReadOnly),"fixture read");
                auto data=input.readAll();
                const auto image=decodeModel(data);
                check(image.size()==QSize(400,400) && decodeModel(data.chopped(1)).isNull(),"model decoder");
                if(!checkedCache && !incompleteModel(key,data)) {
                    checkedCache=true;
                    QImage live;
                    model.select(key,[&](QImage im){live=im;});
                    waitFor([&]{return !pending.isEmpty();},4);
                    pending.takeFirst()(data);
                    waitFor([&]{return !live.isNull();},9);
                    Models reopened(cache,fetch);
                    QImage hit;
                    reopened.select(key,[&](QImage im){hit=im;});
                    check(hit.size()==live.size() && urls.size()==3,"persistent portrait hit");
                    QFile damage(cache+"/"+QString::number(key)+".png");
                    check(damage.open(QIODevice::WriteOnly|QIODevice::Truncate) && damage.write("invalid")==7,"damage fixture");
                    damage.close();
                    Models cold(cache,fetch);
                    cold.select(key,[&](QImage im){seen=im.isNull()?3:-1;});
                    waitFor([&]{return !pending.isEmpty();},3);
                    pending.takeFirst()({});
                    check(seen==3,"corrupt portrait fallback");
                }
                ++count;
            }
            check(count>0,"missing model fixtures");
            qInfo("PASS %d WebP models, cache reopen and corrupt fallback",count);
        }
        qInfo("PASS About version, debounce, stale speaker and cancellation");
    }
    // Build unrelated, freshly generated identities on each run. Watch the
    // same client paths and save transitions as the installed application.
    {
        auto id=[](){return QUuid::createUuid().toString(QUuid::Id128).left(8);};
        const QString account=scratch.filePath("WTF/Account/"+id());
        const QString realm=account+"/"+QString::number(qHash(id())%100000);
        const QString first=id(),last=id(),other=id(),retired=id();
        const QString folder=realm+"/"+first+"-"+last;
        const auto stamp=[](const QString &file,const QString &text) {
            check(QDir().mkpath(QFileInfo(file).path()),"create saved game directory");
            QSaveFile out(file);
            auto bytes=text.toUtf8();
            check(out.open(QIODevice::WriteOnly) && out.write(bytes)==bytes.size() && out.commit(),"save game data");
        };
        const auto prefix=QString::number(qHash(id())%99999+1)+"-";
        const QString a=prefix+id(),b=prefix+id(),gone=prefix+id();
        auto line=[](QString guid,int slot){return "1 "+guid+" "+QString::number(slot)+"\n";};
        const auto order=account+"/character-list-order.txt";
        stamp(order,"Version: 2\n"+line(a,1)+line(b,2));
        auto entry=[&](QString f,QString guid) {
            return "[\""+f+" "+last+"\"] = {\n[\"sub\"] = {\n[\"guid\"] = \"Player-"+gone+"\",\n},\n[\"guid\"] = \"Player-"+guid+"\",\n},\n";
        };
        stamp(account+"/SavedVariables/Questie.lua","QuestieConfig = {\n[\"char\"] = {\n"+entry(other,b)+entry(retired,gone)+"},\n}\n");
        stamp(realm+"/"+retired+"-"+last+"/AddOns.txt","");
        stamp(realm+"/"+other+"-"+last+"/AddOns.txt","");
        stamp(folder+"/AddOns.txt","");
        w.startGame(scratch.path());
        waitFor([&]{return !w.scanning;});
        check(w.roster.size()==3 && u.profileCount->text()=="2" && w.person() && w.person()->recent &&
              w.person()->displayName()==first+" "+last && w.person()->level.isEmpty(),"pre-login roster discovery");
        check(!w.locationDialog,"library opens without a dialog");
        check(w.menuBar()->actions().size()==5 && w.location,"native menu bar");
        w.location->trigger();
        check(w.locationDialog && w.locationDialog->isVisible(),"File opens the location dialog");
        check(QDir::fromNativeSeparators(w.locationDialog->findChild<QLineEdit*>("gameFolder")->text())==w.client,"selected WoW client");
        auto *choices=w.locationDialog->findChild<QComboBox*>("locationRoster");
        check(choices && choices->count()==2 && choices->currentText()==w.person()->displayName(),"current roster");
        choices->activated(1);
        check(w.person() && w.person()->name==other,"location dialog selection");
        choices->activated(0);
        w.locationDialog->findChild<QPushButton*>("locationRefresh")->click();
        waitFor([&]{return !w.scanning;});
        check(choices->currentText()==w.person()->displayName(),"refresh selection");
        if(!preview.isEmpty()) w.locationDialog->grab().save(preview+".folder.png");
        w.locationDialog->findChild<QPushButton*>("locationDone")->click();
        check(!w.locationDialog,"close location dialog");
        qInfo("PASS File menu WoW folder, current path, selection, refresh and close");
        const auto who=w.person()->id;
        check(w.pickPortrait->isEnabled(),"editable pre-login portrait");
        auto original=w.who();
        for(int size:{44,74}) {
            Character p;
            const auto automatic=face(p,size).toImage();
            p.name=id();p.fromGame=true;p.realm=id();p.portrait=":/art/blizzard-avatars/0-0.jpg";
            check(face(p,size).toImage()==automatic,"unsynced face depends on a name");
            p.traits.insert("c","Warrior");
            check(face(p,size).toImage()!=automatic,"plate portrait");
            p.portrait=":/art/blizzard-avatars/2-0.jpg";
            const auto confirmed=face(p,size).toImage();
            p.traits.clear();
            check(face(p,size).toImage()==confirmed && confirmed!=automatic,"confirmed face priority");
        }
        check(u.portrait->pixmap().toImage()==face(*w.person(),74).toImage() &&
              u.people->currentItem()->data(Qt::DecorationRole).value<QPixmap>().toImage()==face(*w.person(),44).toImage(),
              "default portraits in both views");
        QList<QImage> distinct;
        for(int i=1;i<=8;++i) for(int j=0;j<=1;++j) {
            auto img=characterIcon(QString(":/art/blizzard-avatars/%1-%2.jpg").arg(i).arg(j)).toImage();
            check(img.size()==QSize(146,146) && !distinct.contains(img),"character creation tile");
            distinct<<img;
        }
        if(!preview.isEmpty()) storyteller(160).save(preview+".guide.png");
        qInfo("PASS sixteen race portraits, automatic adventurer, both sizes, sync priority");
        QTimer::singleShot(0,&w,[&]{
            auto *box=qobject_cast<QDialog*>(QApplication::activeModalWidget());
            if(!box) return;
            auto *tile=box->findChild<QToolButton*>("tile-3-1");
            if(tile && box->findChildren<QToolButton*>().size()==16) {
                tile->click();
                if(!preview.isEmpty()) box->grab().save(preview+".chooser.png");
                box->accept();
            } else box->reject();
        });
        QKeyEvent choose(QEvent::KeyPress,Qt::Key_Space,Qt::NoModifier);
        QCoreApplication::sendEvent(u.portrait,&choose);
        check(w.person()->temporaryIcon.endsWith("3-1.jpg") && w.who()==original,"portrait choice must never change infills");
        u.older->click();
        check(u.profileCount->text()==QString::number(w.roster.size()),"older folders accessible");
        u.older->click();
        u.filter->setText(first);
        const auto details=folder+"/SavedVariables/DMSpeaksLiteQuest.lua";
        const auto snapshot=[&](QString given,int level) {
            return "DMSpeaksLiteQuestPrefs = {\n[\"schema\"] = 2,\n[\"playerGUID\"] = \"Player-"+a+
                "\",\n[\"playerName\"] = \""+given+"\",\n[\"playerRealm\"] = \""+last+"\",\n[\"playerClass\"] = \"WARRIOR\",\n"
                "[\"playerRace\"] = \"Orc\",\n[\"playerSex\"] = \"male\",\n[\"playerLevel\"] = "+QString::number(level)+",\n}\n";
        };
        const int level=1+qHash(id())%59;
        stamp(details,snapshot(first,level));
        waitFor([&]{return w.person() && w.person()->verified && w.person()->level.toInt()==level;},8);
        check(w.person()->temporaryIcon.isEmpty() && w.person()->portrait.endsWith("2-0.jpg") &&
              !w.pickPortrait->isEnabled(),"synced portrait supersedes temporary icon");
        check(w.person()->id==who && u.filter->text()==first && w.who()["c"]=="Warrior" && w.who()["r"]=="Orc","live character detail");
        stamp(account+"/SavedVariables/DMSpeaksLite.lua",snapshot(first,level).replace("DMSpeaksLiteQuestPrefs","DMSpeaksLiteSettings"));
        stamp(details,snapshot(first,level+1));
        u.refresh->click();
        waitFor([&]{return !w.scanning;});
        check(w.person() && w.person()->level.toInt()==level+1 && who==w.person()->id,"manual refresh and snapshot precedence");
        u.filter->clear();
        stamp(order,"Version: 2\n"+line(b,1));
        waitFor([&]{return !w.scanning && w.person() && w.person()->name==other && u.profileCount->text()=="1";},8);
        check(w.person()->verified,"removed GUID is no longer active");
        check(QFile::remove(account+"/SavedVariables/Questie.lua"),"remove optional index");
        stamp(order,"Version: 2\n"+line(a,1));
        u.refresh->click();
        waitFor([&]{return !w.scanning;});
        check(std::any_of(w.roster.begin(),w.roster.end(),[&](const Character &p){return p.id==who && p.verified;}),"standalone without Questie");
        {
            // Older clients store Account/Realm/Name. An account-wide snapshot
            // from one realm must not supply another character's GUID or traits.
            QTemporaryDir roots;
            check(roots.isValid(),"temporary two-realm profile folder");
            const QString base=roots.path()+"/WTF/Account/Fiction";
            const QString north=base+"/North Vale/"+first, south=base+"/South Vale/"+first;
            const auto saved=snapshot(first,level).replace(last,"North Vale");
            stamp(base+"/character-list-order.txt","Version: 2\n"+line(a,1)+line(b,2));
            stamp(base+"/SavedVariables/DMSpeaksLite.lua",QString(saved).replace("DMSpeaksLiteQuestPrefs","DMSpeaksLiteSettings"));
            stamp(north+"/AddOns.txt","");stamp(south+"/AddOns.txt","");
            const auto pair=fetchCharacters(roots.path()).players;
            // A newly created folder can sort ahead of a verified character.
            check(pair.size()==2 && std::count_if(pair.cbegin(),pair.cend(),[](const Character &p){
                return p.verified&&p.realm=="North Vale"&&p.traits.value("c")=="Warrior";
            })==1 && std::any_of(pair.cbegin(),pair.cend(),[](const Character &p){
                return !p.verified&&p.realm=="South Vale"&&p.traits.value("c").isEmpty();
            }),"Account-wide save crossed realms");
            stamp(south+"/SavedVariables/DMSpeaksLiteQuest.lua",saved);
            stamp(base+"/SavedVariables/Questie.lua","QuestieConfig = {\n[\"char\"] = {\n[\""+first+
                  " - South Vale\"] = {\n[\"guid\"] = \"Player-"+b+"\",\n[\"townsfolkClass\"] = \"MAGE\",\n},\n},\n}\n");
            const auto second=fetchCharacters(roots.path()).players;
            check(second.size()==2 && second[0].verified && second[1].verified &&
                  second[0].traits.value("c")=="Warrior" && second[1].traits.value("c")=="Mage" &&
                  second[1].realm=="South Vale" && second[1].traits.value("r").isEmpty() &&
                  second[0].id!=second[1].id,"Stale per-character save or Questie crossed realms");
            stamp(base+"/4567/"+first+"/AddOns.txt","");
            const auto unknown=fetchCharacters(roots.path()).players;
            check(unknown.size()==3 && std::any_of(unknown.cbegin(),unknown.cend(),[](const Character &p){
                return !p.verified&&p.realm.isEmpty()&&p.traits.value("c").isEmpty();
            }),"Numeric realm guessed from account save");
            stamp(base+"/4567/"+first+"/SavedVariables/DMSpeaksLiteQuest.lua",
                  QString(saved).replace("North Vale","West Vale").replace("WARRIOR","ROGUE"));
            const auto synced=fetchCharacters(roots.path()).players;
            check(std::any_of(synced.begin(),synced.end(),[](const Character &p){
                return p.realm=="West Vale"&&p.traits.value("c")=="Rogue";
            }),"Numeric realm lost its own saved details");
            qInfo("PASS Same name on two realms, account save, Questie and numbered folders");
        }
        qInfo("PASS generated roster, first save, automatic refresh, F5, identity, old folders and standalone sync");
    }
    QFile input(scratch.filePath("roster.json"));
    auto write=[&](const QByteArray &bytes) {
        check(input.open(QIODevice::WriteOnly|QIODevice::Truncate) && input.write(bytes)==bytes.size(),"roster fixture");
        input.close();
    };
    write(R"({"characters":[{"name":"Rowan","realm":"A"},{"values":{"name":"Rowan","realm":"B","race":"NightElf","gender":"female"}}]})");
    w.setProfiles(input.fileName());
    u.people->setCurrentRow(1);
    write(R"({"players":[{"name":"Rowan","realm":"B","level":14,"race":"NightElf","gender":"female"},{"name":"Rowan","realm":"A"}]})");
    u.refresh->click();
    check(w.person()->realm=="B" && w.person()->level=="14" && w.person()->portrait.endsWith("/4-1.jpg"),"identity on refresh");
    write(R"({"players":[{"name":"Rowan"},{"name":"Rowan"}]})");
    bool rejected=false;
    try {w.setProfiles(input.fileName());} catch(const std::runtime_error &) {rejected=true;}
    check(rejected && w.person()->realm=="B","invalid roster must preserve previous selection");
    input.setFileName(scratch.filePath("DMSpeaksLite.lua"));
    write("DMSpeaksLiteSettings = {\n[\"schema\"] = 2,\n[\"playerName\"] = \"Rowan\",\n[\"playerRealm\"] = \"River\",\n"
          "[\"playerLevel\"] = 10,\n[\"playerRegion\"] = \"us\",\n[\"playerRace\"] = \"Dwarf\",\n[\"playerClass\"] = \"PALADIN\",\n[\"playerSex\"] = \"male\",\n}\n");
    w.setProfiles(input.fileName());
    check(w.person()->armory.page().path().endsWith("/us/armory/character/rowan-river") && w.person()->name=="Rowan" && w.who()["c"]=="Paladin" && w.person()->portrait.endsWith("3-0.jpg"),"snapshot");
    bool bad=false;
    try {Library invalid(input.fileName());} catch(const std::runtime_error &) {bad=true;}
    check(bad,"non-ZIP must fail");
    w.setProfiles(":/examples.json");
    w.resize(670,510);
    QCoreApplication::processEvents();
    check(w.scroll->horizontalScrollBar()->maximum()>0 && w.scroll->verticalScrollBar()->maximum()>0,"small-window scrolling");
    w.resize(1180,826);
    QCoreApplication::processEvents();
    qInfo("PASS identity, rollback, SavedVariables, invalid ZIP and resize");
    if(qEnvironmentVariableIsSet("LITE_TEST_SILENCE")) {
        Transport probe;
        int starts=0;
        probe.report=[&](const QString &s){ if(s=="Playing") ++starts; else if(s!="Ready" && s!="Paused") qWarning()<<s; };
        probe.testSilence();
        check(probe.state==Transport::Playing,"no audio device");
        waitFor([&]{return probe.position()>80;},3);
        probe.play();
        check(probe.state==Transport::Paused,"pause");
        probe.play();
        check(probe.state==Transport::Playing,"resume");
        probe.loop=true;
        probe.seek(500);
        waitFor([&]{return starts>=4;},4);
        probe.loop=false;
        waitFor([&]{return probe.state==Transport::Stopped;},4);
        probe.play();
        probe.stop();
        QCoreApplication::processEvents();
        check(probe.state==Transport::Stopped && probe.position()==0,"replay and stop");
        qInfo("PASS silent device playback, pause, resume, seek, loop, end, replay and stop");
    }
    if(path.isEmpty()) return;
    w.loadPack(path);
    waitFor([&]{return bool(w.library);});
    if(w.library->retakeCatalog) checkEarlyPlayback(w.library,waitFor);
    const auto &catalog=w.library->lines;
    check(!catalog.isEmpty() && w.line()==&catalog.first() && u.search->text().isEmpty() &&
          u.lines->currentItem()==u.lines->topLevelItem(0) && u.kind->currentIndex()==0,"initial catalog order");
    qInfo()<<"PASS initial selection follows catalog order"<<w.line()->id;
    if(qEnvironmentVariableIsSet("LITE_TEST_SWITCH")) {
        // Use the actual output and decoder without putting on a show in the test room.
        const bool device=qEnvironmentVariableIsSet("LITE_TEST_SILENCE");
        w.player.muteDeviceForTest();
        input.setFileName(scratch.filePath("switch.json"));
        const auto randomName=[] {return QUuid::createUuid().toString(QUuid::Id128).left(8);};
        QJsonArray users;
        for(const auto &job:QStringList{"","Mage","Rogue","Warrior"}) {
            QJsonObject row{{"name",randomName()},{"realm",randomName()},{"class",job}};
            if(job=="Mage") {
                row.insert("race","Human");
                row.insert("gender","male");
                row.insert("level",19);
            }
            users.append(row);
        }
        write(QJsonDocument(QJsonObject{{"characters",users}}).toJson());
        w.setProfiles(input.fileName());
        u.people->setCurrentRow(0);
        if(!preview.isEmpty()) check(w.grab().save(preview+".adventurers.png"),"profile preview");
        // Exercise a long multi-clip reading with class choices, independently of startup.
        auto multi=std::find_if(catalog.cbegin(),catalog.cend(),[&](const Line &row) {
            if(!row.hasSlot("n") || !row.hasSlot("c") || &row==&catalog.first()) return false;
            for(const auto &profile:w.roster) {
                double seconds=0;
                for(int clip:row.sequence(profile.traits)) seconds+=row.durations.at(clip-1);
                if(seconds<10) return false;
            }
            return true;
        });
        check(multi!=catalog.cend(),"missing long class reading");
        // Select by content, never by a demo line or player name.
        const auto full=std::find_if(catalog.cbegin(),catalog.cend(),[](const Line &r) {
            if(!r.hasSlot("n") || !r.hasSlot("c")) return false;
            for(const auto &t:r.order) if(t.key=="c" && t.choices.size()<10) return false;
            return true;
        });
        check(full!=catalog.cend(),"missing complete class and name row");
        for(int i=0;i<u.people->count();++i) {
            u.people->setCurrentRow(i);
            if(!w.who().value("c").isEmpty()) break;
        }
        u.search->setText(full->id);
        for(int filter:{0,1,2}) {
            u.kind->setCurrentIndex(filter);
            check(w.line()==&*full && u.script->toPlainText()==full->rendered(w.who()),"filter changed character resolution");
            for(const auto &step:full->order) if(step.key=="c") {
                const auto cls=w.who().value("c").toLower();
                check(step.choices.contains(cls) && w.selectedSequence().contains(step.choices.value(cls)),
                      "class filter fell back on available voice");
            }
        }
        w.skipInfill(false);
        waitFor([&]{return w.player.prepared();});
        int classIndex=0;
        while(full->order.at(classIndex).key!="c") ++classIndex;
        check(w.player.position()==w.player.clipStart(classIndex),"class skip used raw alternate");
        u.stop->click();
        u.kind->setCurrentIndex(0);u.search->clear();
        qInfo("PASS whole-line and mixed name/class filters use identical recording slots");
        if(catalog.first().packRevision==racepack::pairedDirectory ||
           catalog.first().packRevision==racepack::infillDirectory ||
           catalog.first().packRevision==racepack::joinDirectory ||
           catalog.first().packRevision==racepack::classDirectory) {
            u.search->setText("1337");
            const auto *mixed=w.line();
            check(mixed && mixed->id=="1337" && mixed->hasSlot("r") && mixed->hasSlot("c"),
                  "missing mixed race/class fixture");
            const auto assigned=w.who();
            const int race=mixed->stepForClip(7),profession=mixed->stepForClip(22);
            check(race==1 && profession==3 && mixed->stepForClip(0)==-1,"source order mismatch");
            const auto alternate=assigned.value("r")=="Orc" ? "human" : "orc";
            const auto clip=mixed->order.at(race).choices.value(alternate);
            u.part->setCurrentIndex(clip);
            check(clip && w.selectedSequence()==QList<int>{clip} && w.who()==assigned &&
                  u.script->toPlainText().contains(QString("the %1 lands").arg(alternate)) &&
                  u.script->toPlainText().contains("a "+assigned.value("c").toLower()+" to prove"),
                  "individual race caption or profile changed");
            w.skipInfill(false);
            waitFor([&]{return w.player.prepared();});
            check(!u.part->currentIndex() && w.who()==assigned &&
                  w.player.position()==w.player.clipStart(profession) &&
                  u.script->toPlainText()==mixed->rendered(assigned),"skip restarted the current race infill");
            u.stop->click();
            u.part->setCurrentIndex(22);
            check(u.script->toPlainText().contains("a warrior to prove"),"individual class caption");
            u.search->clear();
            qInfo("PASS isolated race and class captions, forward skip, whole-line profile restoration");
        }
        if(catalog.first().packRevision==racepack::classDirectory ||
           catalog.first().packRevision==racepack::pairedDirectory) {
            const QStringList jobs{"druid","hunter","mage","paladin","priest","rogue","shaman","warlock","warrior"};
            int slotsChecked=0;
            for(const auto &row:catalog) {
                for(int pos=0;pos<row.order.size();++pos) {
                    const auto &step=row.order[pos];
                    if(step.key!="c") continue;
                    check(step.choices.value("traveler")==step.fallback &&
                          row.sequence({{"g","male"}}).value(pos)==step.fallback,"unknown class fallback");
                    QSet<int> played;
                    for(const auto &job:jobs) {
                        const auto choice=step.choices.value(job);
                        check(choice>0 && choice!=step.fallback &&
                              row.sequence({{"g","male"},{"c",job}}).value(pos)==choice,"missing class choice");
                        played.insert(choice);
                    }
                    check(played.size()==jobs.size(),"two classes share an alternate");
                    ++slotsChecked;
                }
            }
            check(slotsChecked>0,"no class slots");
            qInfo("PASS all nine class selections and Traveler on %d slots",slotsChecked);
        }
        const auto selectedId=multi->id;
        u.search->setText(selectedId);
        u.search->clear();
        const int n=u.people->count();
        check(n==4 && w.line() && w.line()->id==selectedId && w.nominal>9500,"switch prerequisites");
        auto change=[&] {
            const auto id=w.person()->id;
            QElapsedTimer elapsed;
            elapsed.start();
            u.people->setCurrentRow((u.people->currentRow()+1)%n);
            QCoreApplication::processEvents();
            check(w.person() && w.person()->id!=id && w.line() && w.line()->id==selectedId,"profile selection");
            check(w.player.state==Transport::Stopped && !w.player.prepared() &&
                  w.player.position()==0 && u.part->currentIndex()==0,"stale audio on switch");
            check(elapsed.elapsed()<2500,"character change stalled");
            return elapsed.elapsed();
        };
        qint64 longest=0;
        for(int i=0;i<24;++i) {
            if(!device || i%4==3) {
                // This test switches during actual decoding. The pending
                // request and cancel cases are covered in checkEarlyPlayback.
                waitFor([&]{return !w.checkingNames;});
                w.toggle(false);
                check(w.player.state==Transport::Loading,"switch during load");
                if(i%2==0) waitFor([&]{return w.player.prepared();});
            } else {
                u.play->click();
                waitFor([&]{return w.player.state==Transport::Playing;},6);
                if(i==0) waitFor([&]{return w.player.position()>=9000;},14);
                else {
                    w.player.seek(8920);
                    waitFor([&]{return w.player.position()>=9000;},3);
                }
                if(i%4!=2) {
                    u.pause->click();
                    check(w.player.state==Transport::Paused,"not paused");
                    if(i%4==1) {
                        w.player.seek(4300);
                        check(w.player.position()==4300 && w.player.state==Transport::Paused,"paused seek");
                        u.play->click();
                        waitFor([&]{return w.player.position()>4340;},3);
                        u.pause->click();
                    }
                }
            }
            qInfo()<<"Switch"<<i<<w.player.state<<w.player.position();
            longest=qMax(longest,change());
            if(i%6==4) u.loop->click();
            if(i%6==2) {
                const auto selected=w.person()->id;
                u.refresh->click();
                check(w.person() && w.person()->id==selected,"refresh lost character");
            }
            if(i%8==7) {
                for(int j=0;j<20;++j) longest=qMax(longest,change());
            }
        }
        if(u.loop->isChecked()) u.loop->click();
        u.people->setCurrentRow(0);
        w.setProfiles(":/examples.json");
        u.people->setCurrentRow(0);
        qInfo()<<"PASS 84 character changes, actual sink"<<device<<"longest ms"<<longest;
    }
    {
        int resolved=0,unassigned=0,modeled=0;
        for(const auto &r:w.library->lines) {
            if(r.npc.isEmpty()) {++unassigned; continue;}
            const auto info=speakers().value(r.npc);
            if(!info.name.isEmpty()) ++resolved;
            if(info.model>0) ++modeled;
            check(info.icon.isEmpty() || !QPixmap(":/art/blizzard-avatars/"+info.icon+".jpg").isNull(),"NPC profile asset");
            check(!info.multiple || !info.model,"ambiguous model");
        }
        if(w.library->lines.size()==4021)
            check(resolved+unassigned==4021 && modeled==3063,"catalog speaker coverage");
        // Explicitly visit the two Quest 1130 retakes for the speaker and splice regression.
        u.search->setText("3134");
        const auto selected=u.speakerName->text();
        const auto player=w.person()->id;
        u.search->setText("3133");
        check(u.speakerName->text().startsWith("Jorn Skyseer") && !u.speakerPortrait->pixmap().isNull()
              && selected.startsWith("Melor Stonehoof") && w.person()->id==player,"speaker follows line");
        u.search->setText("no such quest here");
        check(u.speakerName->text().isEmpty() && u.speakerPortrait->pixmap().isNull(),"clear selection");
        Line unknown;
        w.showSpeaker(&unknown);
        check(u.speakerName->text()=="Speaker not recorded" && u.speakerPortrait->pixmap().isNull(),"unattributed speaker");
        u.search->clear();
        u.search->setText("3134");
        check(w.line() && w.line()->id=="3134" && u.speakerName->text()==selected,"restore speaker");
        const auto fixtures=qEnvironmentVariable("LITE_NPC_FIXTURES");
        if(!fixtures.isEmpty()) {
            const QString previous=w.line()->id;
            QSet<int> tested;
            int shown=0;
            for (const auto &row:w.library->lines) {
                const auto sample=speakers().value(row.npc);
                QFile fixture(fixtures+"/"+QString::number(sample.model)+".webp");
                if(!sample.model || tested.contains(sample.model) || !fixture.open(QIODevice::ReadOnly)) continue;
                const auto bytes=fixture.readAll();
                const bool broken=incompleteModel(sample.model,bytes);
                tested.insert(sample.model);
                u.search->setText(row.id);
                check(w.line()==&row && u.speakerName->text().startsWith(sample.name),"selected speaker");
                w.onlineModels->setChecked(true);
                const auto hasModel=[&]{return u.speakerPortrait->toolTip().contains("Warcraft Hub");};
                if(!broken) {
                    waitFor(hasModel,7);
                    check(u.speakerPortrait->toolTip().contains(QString::number(sample.model)),"wrong model");
                    if(!sample.icon.isEmpty()) {
                        w.standardSpeaker->trigger();
                        check(!hasModel() && w.standardNPCs.contains(row.npc),"per-NPC standard portrait");
                        w.standardSpeaker->trigger();
                        check(hasModel() && !w.standardNPCs.contains(row.npc),"restore listed portrait");
                    }
                    ++shown;
                } else {
                    check(!incompleteModel(sample.model,bytes+"changed"),"replacement image blocked");
                    waitFor([&]{return u.speakerPortrait->toolTip().contains("incomplete or unavailable");},7);
                    check(!hasModel(),"broken model displayed");
                }
                check(u.speakerPortrait->pixmap().size()==speakerSize && w.person()->id==player,"speaker size and profile");
                w.onlineModels->setChecked(false);
                check(!hasModel(),"model opt out");
                w.onlineModels->setChecked(true);
                check(hasModel()==!broken,"model reuse and fallback");
            }
            // Revisit the requested lines from the offline test pack. These are
            // test-only captures and never change the player's startup selection.
            if(!preview.isEmpty()) {
                for (const auto &id:qEnvironmentVariable("LITE_NPC_PREVIEW_LINES").split(',',Qt::SkipEmptyParts)) {
                    u.search->setText(id);
                    check(w.line() && w.line()->id==id,"speaker preview line");
                    QCoreApplication::processEvents();
                    check(u.panel->grab(u.detailRow->geometry()).save(preview+".speaker-"+id+".png"),"speaker preview");
                }
            }
            w.onlineModels->setChecked(false);
            u.search->setText(previous);
            qInfo("PASS %d model and %d standard speaker fixtures, opt out and reuse",shown,int(tested.size())-shown);
        }
        qInfo("PASS NPC names %d, mapped lines %d, no speaker %d, selection isolation",resolved,modeled,unassigned);
    }
    u.search->clear();
    check(w.line() && w.line()->sequence(w.who())==QList<int>{1,2,4,8},"Mage playback");
    w.toggle(false);
    u.people->setCurrentRow(1);
    check(w.player.state==Transport::Stopped && !w.player.prepared() &&
        w.line()->sequence(w.who())==QList<int>{1,2,5,8},"cancel and switch to Paladin");
    int restricted=0,paired=0;
    for (const auto &row:catalog) {
        if(row.fixedGender.isEmpty() && !row.hasSlot("g")) continue;
        const auto id=row.id;
        u.search->setText(id);
        check(w.line() && w.line()->id==id && u.play->isEnabled(),"male full recording");
        u.people->setCurrentRow(0);
        if(row.fixedGender.isEmpty() && std::all_of(row.order.begin(),row.order.end(),[](const Step &step){
                return step.key!="g" || step.choices.contains("female");})) {
            check(u.play->isEnabled() && !w.selectedSequence().isEmpty(),"paired female playback");
            ++paired;
            u.people->setCurrentRow(1);
            continue;
        }
        ++restricted;
        check(!u.play->isEnabled() && !u.position->isEnabled() && w.selectedSequence().isEmpty() &&
              u.state->text()=="Game speech" && w.nominal==0,"mismatched profile");
        w.toggle(false);
        check(w.player.state==Transport::Stopped,"no wrong gender via shortcut");
        u.part->setCurrentIndex(1);
        check(u.play->isEnabled() && w.selectedSequence()==QList<int>{1} &&
              u.command->text()==QString("/dmlite clip %1 1").arg(id),"explicit clip");
        w.toggle(false);
        u.people->setCurrentRow(1);
        check(u.part->currentIndex()==0 && !w.player.prepared() &&
              u.command->text()==QString("/dmlite line %1").arg(id),"clip cancels on profile switch");
    }
    u.search->setText("3134");
    u.part->setCurrentIndex(8);
    check(w.selectedSequence()==QList<int>{8},"clip beyond order count");
    u.search->setText("10285");
    check(w.line() && w.line()->id=="10285","search by ID");
    u.kind->setCurrentIndex(1);
    check(!w.line() && !u.play->isEnabled(),"no result");
    u.search->clear();
    u.kind->setCurrentIndex(0);
    u.search->setText("1554");
    check(w.line() && !w.line()->hasSlot("n") &&
          !w.line()->rendered(w.who(),"Bromrik").contains("Bromrik"),"fixed take cannot replace name");
    u.search->setText("3134");
    u.search->clear();
    u.people->setCurrentRow(0);
    check(w.line() && w.line()->id=="3134" && u.script->toPlainText().contains("Adventurer"),"name fallback");
    if(catalog.first().packRevision==racepack::pairedDirectory)
        check(restricted==0 && paired==30,"incomplete paired gender coverage");
    else
        check(restricted>0 && paired>0,"missing gender test coverage");
    qInfo("PASS %d restricted, %d paired gender lines, direct clips, profile changes and fixed names",restricted,paired);
    {
        // Pick a full, fixed Adventurer recording from the catalog without using a fixture name.
        for(auto it=w.library->lines.cbegin();it!=w.library->lines.cend();++it) {
            const auto matches=[&](const Line &r){
            return !r.hasSlot("n") && r.order.size()==1 && r.rendered({}).startsWith("Adventurer,") &&
                !r.sequence({}).isEmpty();
            };
            if(!matches(*it)) continue;
        const auto bytes=w.library->ogg(*it,it->sequence({}).first());
        for(int rate:{44100,48000,96000}) {
            QAudioFormat out;
            out.setChannelCount(2);out.setSampleRate(rate);
            out.setSampleFormat(rate==48000?QAudioFormat::Int16:QAudioFormat::Float);
            Transport test;
            test.prepare({bytes},out);
            waitFor([&]{return test.state!=Transport::Loading;});
            check(test.prepared() && test.outputFormat()==out && test.duration()>0,"stereo Adventurer audio");
            test.seek(test.duration()/2);
            check(test.position()==test.duration()/2,"stereo timebase");
            test.stop();
            qInfo("PASS Adventurer line %s decoded at %d Hz stereo",qPrintable(it->id),rate);
        }
        }
    }
    if(w.library->retakeCatalog){
        const auto &lines=w.library->lines;
        const auto row=std::find_if(lines.cbegin(),lines.cend(),[](const Line &r){return r.id=="5";});
        check(row!=lines.cend(),"missing name timing fixture");
        const auto clip=w.library->ogg(*row,1);
        const auto n=personal::frames(clip);
        for(const int rate:{44100,48000,96000}){
            QAudioFormat out;
            out.setSampleRate(rate);out.setChannelCount(2);
            out.setSampleFormat(rate==48000?QAudioFormat::Int16:QAudioFormat::Float);
            Transport test;
            test.prepare({clip,clip},out);
            waitFor([&]{return test.state!=Transport::Loading;});
            const auto frames=qRound64(n*(rate/48000.));
            check(test.prepared()&&test.clipStart(1)==frames*1000/rate&&test.duration()==2*frames*1000/rate,
                  "short Vorbis decode advanced the second clip");
        }
        qInfo("PASS sequential name clips follow the Ogg clock on line 5");
    }
    InfillTest::run(w.library,waitFor);
    if(w.library->retakeCatalog) {
        const auto &rows=w.library->lines;
        const auto found=std::find_if(rows.cbegin(),rows.cend(),[&](const auto &row){
            return row.recovered && row.recovered->clip>1 && !row.sequence(w.who()).isEmpty();
        });
        check(found!=rows.cend(),"no fixed line with surrounding audio");
        InfillTest::checkServiceSelection(&w,w.library,*found,*w.person());
        InfillTest::checkRetryDialog(&w,w.library,*found,*w.person());
        const auto before=w.line()->id;
        u.kind->setCurrentIndex(1);
        u.search->setText(found->id);
        check(w.line() && w.line()->id==found->id && !w.hasPreview(*found),"fixed line missing from filter");
        if(qEnvironmentVariableIsSet("LITE_TEST_SILENCE")) {
            InfillTest::exerciseListen(&w,w.library,*found,*w.person(),waitFor,[&](auto takes){
                w.nameAudio=std::move(takes);
                w.previewLine=found->id;
                w.updateRows();w.showLine();
            });
            check(w.hasPreview(*found) && u.script->toPlainText().contains(w.person()->name),"missing personal text");
            w.toggle(false);
            waitFor([&]{return w.player.state!=Transport::Loading;});
            check(w.player.prepared() && qAbs(w.player.duration()-w.nominal)<100,"desktop edited recording");
            u.part->setCurrentIndex(found->recovered->clip);
            check(u.script->toPlainText().contains("Adventurer"),"direct clip must be original");
            w.nameAudio.clear();w.previewLine.clear();w.updateRows();
        }
        u.kind->setCurrentIndex(0);
        u.search->setText(before);u.search->clear();
        check(w.line() && w.line()->id==before,"restore selected dialogue");
    }
    {
        const auto originalLine=w.line()->id;
        const auto originalPerson=u.people->currentRow();
        u.lines->setCurrentItem(u.lines->topLevelItem(0));
        check(w.line() && !w.line()->canName(),"initial non-name line");
        const auto &rows=w.library->lines;
        const auto repeated=std::find_if(rows.cbegin(),rows.cend(),[](const Line &r){return r.id=="813";});
        check(repeated!=rows.cend(),"missing two-name preview");
        personal::Clips installedPair;
        for(const auto &part:repeated->order) if(part.key=="n")
            installedPair.insert(part.fallback,("old-"+repeated->file(part.fallback)).toUtf8());
        check(installedPair.size()==2,"wrong number of preview placements");
        {
            // The folder can stay the same while its GUID disappears from the
            // client list or the portal changes. A previous overlay is stale.
            const auto roster=w.roster;
            auto twin=*w.person();
            twin.fromGame=twin.recent=twin.verified=true;
            twin.region="us";twin.realm="North Vale";twin.armory={};
            w.displayProfiles({twin},false,true);
            w.saved.applied.insert(repeated->id,installedPair);
            const auto scan=w.savedEpoch;
            w.displayProfiles({twin},false,true);
            check(w.namesFor(*repeated)==installedPair && w.savedEpoch==scan,
                  "unchanged refresh interrupted preview");
            twin.verified=false;
            w.displayProfiles({twin},false,true);
            check(w.namesFor(*repeated).isEmpty() && w.savedEpoch>scan,
                  "unverified folder retained installed audio");
            w.saved.generated.insert(repeated->id,installedPair);
            twin.region="eu";
            w.displayProfiles({twin},false,true);
            check(w.namesFor(*repeated).isEmpty(),"portal change kept generated audio");
            w.saved.generated.insert(repeated->id,installedPair);
            twin.realm="South Vale";
            w.displayProfiles({twin},false,true);
            check(w.namesFor(*repeated).isEmpty(),"realm change kept generated audio");
            w.displayProfiles(roster,false,false);
            u.people->setCurrentRow(originalPerson);
            qInfo("PASS Verified name rescans, unchanged selection, portal and realm changes");
        }
        w.saved.applied.insert(repeated->id,installedPair);
        w.previewLine=repeated->id;
        w.nameAudio.insert(repeated->file(installedPair.constBegin().key()),"first new name");
        check(w.namesFor(*repeated)==installedPair,"partial audition hid installed names");
        u.people->setCurrentRow(originalPerson==0 ? 1 : 0);
        check(w.namesFor(*repeated).isEmpty() && w.nameAudio.isEmpty() && w.previewLine.isEmpty(),
              "personal pair followed the next character");
        qInfo("PASS complete installed pair survives partial audition and clears on character switch");
        const auto expectedName=w.person()->name;
        bool ok=false;
        QTimer::singleShot(0,&w,[&] {
            auto *dialog=qobject_cast<QDialog*>(QApplication::activeModalWidget());
            if(!dialog) return;
            auto *scope=dialog->findChild<QComboBox*>("coverageScope");
            auto *name=dialog->findChild<QLineEdit*>("pronunciation");
            if(!name || name->text()!=expectedName || !w.line() || !w.line()->canName() ||
               !scope || scope->count()!=5 || scope->currentIndex()!=0 ||
               scope->currentText()!="Selected line" || scope->itemText(2)!="Starting area" ||
               dialog->findChild<QCheckBox*>("nameInpainting")) {dialog->reject();return;}
            for(int i=0;i<scope->count();++i) scope->setCurrentIndex(i);
            auto *start=dialog->findChild<QPushButton*>("startPreview");
            auto *info=dialog->findChild<QLabel*>("coverageInfo");
            auto *service=dialog->findChild<QComboBox*>("nameService");
            auto *voice=dialog->findChild<QLineEdit*>("nameVoice");
            if(!start || !info || !service || !voice) {dialog->reject();return;}
            // Wait for the actual coverage scan, including a cold installed voice profile.
            waitFor([&]{return !info->text().isEmpty() && info->text()!="Checking coverage…";});
            if(qEnvironmentVariableIsSet("LITE_TEST_VOICE"))
                ok=service->currentData()=="test-installed" && start->isEnabled() &&
                   voice->isReadOnly() && voice->text()==qEnvironmentVariable("LITE_TEST_VOICE");
            else
                ok=service->currentData().toString().isEmpty() && !start->isEnabled();
            if(!preview.isEmpty()) dialog->grab().save(preview+".fetch.png");
            dialog->reject();
        });
        u.namePreview->click();
        check(ok,"Fetch Names must open on the first click after switching profiles");
        qInfo("PASS all five name coverage options with %s",
              qEnvironmentVariableIsSet("LITE_TEST_VOICE")?"the saved installed voice":"no service");
        u.search->setText("no matching name dialogue");
        check(!w.line() && w.selectNameLine() && u.search->text().isEmpty(),"blocked name search");
        u.kind->setCurrentIndex(0);
        u.search->setText(originalLine);
        check(w.selectNameLine() && w.line()->id==originalLine &&
              u.kind->currentIndex()==0 && u.search->text()==originalLine,"retain eligible line and filter");
        u.search->clear();
        u.people->setCurrentRow(originalPerson);
        qInfo("PASS first-click Fetch Names, current character, stale search and retained selection");
    }
    {
        Line twice;
        twice.text="$R then $r. $g sir : madam; $N";
        twice.order={{"r",1,{{"orc",1},{"night elf",2}}},{"r",3,{{"orc",3},{"night elf",4}}},
                     {"g",5,{{"male",5},{"female",6}}},{"n",7,{{"adventurer",7}}}};
        const Traits chosen{{"r","Orc"},{"g","male"}};
        check(twice.rendered(chosen,"Kelvara",2)=="Night Elf then orc. sir Adventurer" &&
              twice.rendered(chosen,"Kelvara",4)=="Orc then night elf. sir Adventurer" &&
              twice.rendered(chosen,"Kelvara",6)=="Orc then orc. madam Adventurer" &&
              twice.rendered(chosen,"Kelvara")=="Orc then orc. sir Kelvara",
              "original clip caption changed another occurrence or used a personal take");
    }
    if(!oracle.isEmpty()) {
        QFile f(oracle);
        check(f.open(QIODevice::ReadOnly),"reference file");
        const auto reference=QJsonDocument::fromJson(f.readAll()).object();
        const auto rows=reference.value("rows").toObject();
        int count=0;
        for(const auto &line:w.library->lines) {
            const auto cases=rows.value(line.id).toArray();
            check(!cases.isEmpty(),"missing reference");
            for(auto it:cases) {
                auto a=it.toArray();
                QStringList names;
                for(auto n:line.sequence({{a.at(0).toString(),a.at(1).toString()}})) names<<line.file(n);
                check(names.join(",")==a.at(2).toString(),"native order differs from add-on");
                ++count;
            }
        }
        qInfo("PASS %d native vs Lua choices",count);
        if(reference.contains("mixed")) {
            // Exercise actual preview resolution with distinct markers in place of
            // personal audio, including repeated slots and names in a fixed clip.
            const auto expected=reference.value("mixed").toObject();
            const auto originalAudio=w.nameAudio;
            const auto originalLine=w.previewLine;
            int examined=0, overlays=0, lines=0;
            for(const auto &row:w.library->lines) {
                if(!row.canName() && !row.hasSlot("c") && !row.hasSlot("r") &&
                   !row.hasSlot("g") && row.fixedGender.isEmpty()) continue;
                const auto combos=expected.value(row.id).toArray();
                check(!combos.isEmpty(),"missing mixed reference");
                ++lines;
                w.previewLine=row.id;
                w.nameAudio.clear();
                for(const auto &step:row.order) {
                    if(step.key!="n" && !(row.recovered && step.fallback==row.recovered->clip)) continue;
                    const auto file=row.file(step.fallback);
                    w.nameAudio.insert(file,("Name-"+file).toUtf8());
                    ++overlays;
                }
                const auto labeled=w.namesFor(row);
                for(const auto &item:combos) {
                    const auto a=item.toArray();
                    check(a.size()==6 && a.at(3).isBool(),"invalid mixed case");
                    const Traits subject{{"c",a.at(0).toString()},{"r",a.at(1).toString()},{"g",a.at(2).toString()}};
                    const bool named=a.at(3).toBool();
                    QStringList files;
                    for(int n:row.sequence(subject))
                        files << (named && labeled.contains(n) ? QString::fromUtf8(labeled.value(n)) : row.file(n));
                    const auto caption=files.empty() ? QString{} :
                        row.rendered(subject,named && !labeled.isEmpty() ? "Kelvara" : "Adventurer").simplified();
                    if(files.join(",")!=a.at(4).toString() || caption!=a.at(5).toString()) {
                        qWarning()<<row.id<<subject<<files<<caption<<a;
                        check(false,"preview clips or caption differ from the mixed reference");
                    }
                    ++examined;
                }
            }
            w.nameAudio=originalAudio;
            w.previewLine=originalLine;
            check(lines==expected.size() && examined>0,"unexpected mixed rows");
            qInfo("PASS %d mixed cases on %d lines using %d distinct name clips",examined,lines,overlays);
        }
    }
    int nameSlots=0, namedRows=0;
    for(const auto &record:w.library->lines) if(record.hasSlot("n")) {
        check(!nameTemplates(&record).isEmpty(),"missing name template");
        ++namedRows;
        for(const auto &step:record.order) if(step.key=="n") ++nameSlots;
    }
    check(nameSlots==862 && namedRows==831,"name coverage");
    qInfo("PASS %d name placements on %d records",nameSlots,namedRows);
    w.toggle(false);
    waitFor([&]{return !w.pendingPlay && w.player.state!=Transport::Loading;},18);
    if (!w.player.prepared()) qWarning()<<u.state->text();
    check(w.player.prepared() && qAbs(w.player.duration()-w.nominal)<100,"four-clip decode duration");
    w.player.seek(2100);
    check(w.player.position()==2100,"seek");
    w.player.stop();
    check(w.player.position()==0,"stop");
    qInfo("PASS %lld ms decoded in memory, seek and stop",w.player.duration());
    if(!preview.isEmpty()) {
        w.activateWindow();
        u.lines->setFocus();
        QCoreApplication::processEvents();
        u.lines->scrollToItem(u.lines->currentItem(),QAbstractItemView::PositionAtCenter);
        QCoreApplication::processEvents();
        check(w.grab().save(preview),"save preview");
    }
    if(qEnvironmentVariableIsSet("LITE_TEST_VOICE")) {
        w.makeName("Aveline",qEnvironmentVariable("LITE_TEST_VOICE"),"natural",false);
        waitFor([&]{return u.namePreview->isEnabled() && w.player.state!=Transport::Loading;});
        check(w.nameAudio.value("So, Adventurer").startsWith("RIFF") && w.player.prepared() && u.script->toPlainText().contains("Aveline"),
            "installed name preview");
        check(w.player.duration()>w.nominal-1964 && w.player.duration()<w.nominal+5000,"name substituted into sequence");
        qInfo("PASS name generated locally, %lld bytes, combined preview %lld ms",w.nameAudio.value("So, Adventurer").size(),w.player.duration());
        u.people->setCurrentRow(1);
        check(w.nameAudio.isEmpty() && !w.player.prepared() && u.script->toPlainText().contains("Adventurer"),"name isolation");
        w.makeName("Bromrik",qEnvironmentVariable("LITE_TEST_VOICE"),"natural",false);
        u.people->setCurrentRow(0);
        QThreadPool::globalInstance()->waitForDone();
        QCoreApplication::processEvents();
        check(w.nameAudio.isEmpty() && !w.player.prepared(),"stale render ignored");
        qInfo("PASS name cleared and in-flight render ignored after profile switch");
        const NameConnections::Choice saved{NameConnections::Choice::Preview,"Aveline",
            qEnvironmentVariable("LITE_TEST_VOICE"),{},"test-installed"};
        w.previewConnection(saved,false);
        waitFor([&]{return u.namePreview->isEnabled() && w.player.state!=Transport::Loading;});
        if(!w.player.prepared()) qWarning()<<u.state->text();
        check(w.nameAudio.value("So, Adventurer").startsWith("RIFF") && w.player.prepared() && u.script->toPlainText().contains("Aveline"),
            "saved connection did not play");
        for(const QString id:{"562","13605"}) {
            u.search->setText(id);
            check(w.line() && w.line()->id==id && u.script->toPlainText().contains("Adventurer"),
                  "unprepared name slots must stay generic");
            const QString context=id=="562" ? "Please, Adventurer" : "for Adventurer";
            check(nameTemplates(w.line())==QStringList{"Adventurer",context},"distinct requests in order");
            w.makeName("Aveline",qEnvironmentVariable("LITE_TEST_VOICE"),"natural",false);
            waitFor([&]{return u.namePreview->isEnabled() && w.player.state!=Transport::Loading;});
            check(w.player.prepared() && w.nameAudio.size()==2 && w.nameAudio.contains(context) &&
                  w.nameAudio.value("Adventurer")!=w.nameAudio.value(context) &&
                  u.script->toPlainText().count("Aveline")== (id=="562" ? 2 : 3),"repeated name preview");
            const auto keep=w.nameAudio;
            w.finishName(w.startName(),false,{{"Adventurer",keep.value("Adventurer")}});
            check(w.nameAudio==keep,"partial render replaced working audio");
            u.part->setCurrentIndex(1);
            check(u.script->toPlainText().contains("Adventurer"),"original clip must remain unchanged");
        }
        qInfo("PASS two and three name slots, contextual words, duplicate reuse and partial failure");
        const int older=w.startName();
        const auto late=w.nameAudio;
        u.people->setCurrentRow(1);
        w.finishName(older,false,late);
        check(w.nameAudio.isEmpty() && !w.player.prepared(),"late name applied to another character");
        qInfo("PASS saved connection, name substitution and late callback isolation");
    }
}
}

int main(int argc,char **argv) {
    QApplication app(argc,argv);
    app.setApplicationDisplayName(QStringLiteral("DM Speaks Lite"));
    app.setApplicationVersion(QStringLiteral(LITE_DISPLAY));
    QCommandLineParser parser;
    parser.addHelpOption();
    parser.addVersionOption();
    parser.addOptions({{"test","Run offline checks without sound output."},
        {"connections-preview","Capture the isolated connection editor during tests.","image"},
        {"game","Read saved characters from this WoW client.","folder"},{"examples","Open fictional profiles."},{"roster","Open a saved roster.","file"},
        {"pack","Open a supported private recording ZIP.","zip"},
        {"reference","Compare selections with test_catalog.reference().","json"},
        {"preview","Capture the test workspace.","image"}});
    parser.process(app);
    QPalette palette=app.palette();
    palette.setColor(QPalette::Window,QColor("#222320"));
    palette.setColor(QPalette::Base,QColor("#181a18"));
    palette.setColor(QPalette::Text,QColor("#f0ede5"));
    palette.setColor(QPalette::WindowText,QColor("#f0ede5"));
    palette.setColor(QPalette::Highlight,QColor("#735428"));
    palette.setColor(QPalette::HighlightedText,QColor("#fff0cc"));
    app.setPalette(palette);
    QFile theme(":/theme.qss");
    if(theme.open(QIODevice::ReadOnly)) app.setStyleSheet(QString::fromUtf8(theme.readAll()));
    QCoreApplication::setOrganizationName("DMSpeaks");
    QCoreApplication::setApplicationName("Lite");
    std::unique_ptr<QTemporaryDir> isolated;
    if(parser.isSet("test")) {
        isolated=std::make_unique<QTemporaryDir>();
        if(!isolated->isValid()) return 1;
    }
    const QString folder=isolated?isolated->path():QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
    if (folder.isEmpty()) return 1;
    if (isolated && qEnvironmentVariableIsSet("LITE_TEST_VOICE")) {
        QSettings fixture(folder+"/speech.ini",QSettings::IniFormat);
        const QJsonObject saved{{"name","Synthetic voice"},{"connection_id","test-installed"},
            {"engine","installed"},{"transport","local"},{"model","flite"},{"style","natural"},
            {"voice",qEnvironmentVariable("LITE_TEST_VOICE")}};
        fixture.setValue("speech/profiles",QJsonDocument(QJsonArray{saved}).toJson(QJsonDocument::Compact));
        fixture.setValue("speech/activeId","test-installed");
        fixture.sync();
        if(fixture.status()!=QSettings::NoError) return 1;
    }
    lite::Armory::Fetch offline;
    if(isolated) offline=[](QUrl url,int limit,lite::Armory::Received send) {
        const auto root=qEnvironmentVariable("LITE_NPC_FIXTURES");
        QFile file(root+"/"+url.fileName());
        send(!root.isEmpty() && file.open(QIODevice::ReadOnly)?file.read(limit+1):QByteArray{});
    };
    lite::Window w(folder+"/speech.ini",{},isolated?folder+"/models":QString{},offline);
    w.show();
    const auto zip=parser.value("pack");
    if(parser.isSet("test")) {
        try {
            lite::checkPortraits(folder);
            lite::checkConnections(folder,parser.value("connections-preview"));
            lite::exercise(w,zip,parser.value("reference"),parser.value("preview"));
            return 0;
        }
        catch(const std::exception &e){qCritical()<<e.what();return 1;}
    }
    if(!parser.isSet("roster") && !parser.isSet("examples"))
        w.onlinePortraits->setChecked(QSettings(folder+"/speech.ini",QSettings::IniFormat).value("portraits/enabled",true).toBool());
    w.onlineModels->setChecked(QSettings(folder+"/speech.ini",QSettings::IniFormat).value("portraits/npcs",true).toBool());
    if(parser.isSet("roster")) w.tryProfiles(parser.value("roster"));
    else if (parser.isSet("examples")) w.tryProfiles(":/examples.json");
    else {
        // Installer shortcuts supply the initial folder. Keep a later explicit choice.
        const auto saved=QSettings(folder+"/speech.ini",QSettings::IniFormat).value("roster/client").toString();
        w.startGame(!saved.isEmpty() && QDir(saved).exists()?saved:parser.value("game"));
    }
    if(!zip.isEmpty()) w.loadPack(zip);
    return app.exec();
}
