#include "speaker.h"
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QDateTime>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QSaveFile>
#include <QStandardPaths>
#include <QtConcurrentRun>
#include <QtEndian>
#ifdef Q_OS_WIN
#include <qt_windows.h>
#endif

namespace lite {
namespace {
constexpr int limit=1024*1024;
constexpr int edge=400;
constexpr qint64 lifetime=14*24*3600;
}
const QHash<QString,Speaker> &speakers() {
    static const auto result=[] {
        QHash<QString,Speaker> rows;
        QFile f(":/speakers.json");
        if (!f.open(QIODevice::ReadOnly)) return rows;
        const auto data=QJsonDocument::fromJson(f.readAll()).object();
        for (auto i=data.begin();i!=data.end();++i) {
            auto o=i.value().toObject();
            rows.insert(i.key(),Speaker{o["name"].toString(),o["title"].toString(),o["icon"].toString(),
                o["model"].toInt(),o["multiple"].toBool(),o["classic"].toBool()});
        }
        return rows;
    }();
    return result;
}

// A valid WebP can still have missing geometry. Match only reviewed bytes.
// A corrected upload at the same display ID remains eligible.
static const QMultiHash<int,QByteArray> &incompleteImages() {
    static const auto result=[] {
        QMultiHash<int,QByteArray> images;
        QFile f(":/incomplete_models.sha256");
        if (f.open(QIODevice::ReadOnly)) while (!f.atEnd()) {
            const auto entry=f.readLine().trimmed();
            const int id=entry.mid(66).split('.').first().toInt();
            if (id>0) images.insert(id,entry.left(64));
        }
        return images;
    }();
    return result;
}
static QByteArray webpDigest(const QByteArray &data) {
    return QCryptographicHash::hash(data,QCryptographicHash::Sha256).toHex();
}
bool incompleteModel(int id,const QByteArray &bytes) {
    return incompleteImages().contains(id,webpDigest(bytes));
}

QRect modelFrame(const QImage &image) {
    // The figure can be well off the canvas center. Ignore transparent
    // padding and use the upper silhouette so weapons don't move the face.
    if (image.isNull()) return {};
    const auto pixels=image.convertToFormat(QImage::Format_ARGB32);
    auto row=[&](int y){ return reinterpret_cast<const QRgb *>(pixels.constScanLine(y)); };
    int top=pixels.height(),bottom=-1;
    for (int y=0;y<pixels.height();++y) {
        const auto *line=row(y);
        int width=0;
        for (int x=0;x<pixels.width();++x) if (qAlpha(line[x])>=96) ++width;
        if (width<qMax(2,pixels.width()/100)) continue;
        top=qMin(top,y);
        bottom=y;
    }
    const int height=bottom-top+1;
    if (height<pixels.height()/4) return {};
    qint64 sum=0;
    int count=0;
    for (int y=top;y<=top+height/5;++y) {
        const auto *line=row(y);
        for (int x=0;x<pixels.width();++x)
            if (qAlpha(line[x])>=96) {sum+=x; ++count;}
    }
    if (!count) return {};
    const int h=qRound(height*0.46);
    const int w=qRound(h*double(speakerSize.width())/speakerSize.height());
    return {int(sum/count)-w/2,top-h/12,w,h};
}

QImage decodeModel(const QByteArray &data) {
    if (data.size()<30 || data.size()>limit || !data.startsWith("RIFF") ||
        qFromLittleEndian<quint32>(data.constData()+4)!=quint32(data.size()-8) || data.mid(8,4)!="WEBP") return {};
    if (data.mid(12,4)=="VP8X" && (data[20]&2)) return {}; // reject animation
    // Use only the same pipe-only FFmpeg shipped for name audio. No URL or path from the response.
    QProcess decoder;
#ifdef Q_OS_WIN
    const auto program=QCoreApplication::applicationDirPath()+"/ffmpeg.exe";
    decoder.setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments *args){args->flags|=CREATE_NO_WINDOW;});
#else
    const QString program="/usr/bin/ffmpeg";
#endif
    decoder.setStandardErrorFile(QProcess::nullDevice());
    decoder.start(program,{"-v","error","-nostdin","-max_pixels","1048576","-protocol_whitelist","pipe",
        "-f","webp_pipe","-i","pipe:0","-frames:v","1","-vf",
        QString("scale=%1:%1:force_original_aspect_ratio=decrease,format=rgba,pad=%1:%1:(ow-iw)/2:(oh-ih)/2:color=black@0").arg(edge),
        "-c:v","png","-f","image2pipe","pipe:1"});
    if (!decoder.waitForStarted(2000) || decoder.write(data)!=data.size()) return {};
    decoder.closeWriteChannel();
    if (!decoder.waitForFinished(4000) || decoder.exitStatus()!=QProcess::NormalExit || decoder.exitCode()!=0) return {};
    const auto png=decoder.readAllStandardOutput();
    return png.size()<=limit ? QImage::fromData(png,"PNG") : QImage{};
}

Models::Models(QString cacheFolder,Armory::Fetch transport) : folder(std::move(cacheFolder)),fetch(std::move(transport)) {
    if (folder.isEmpty()) {
        auto base=QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
        if(!base.isEmpty()) folder=base+"/npc/hub-v1";
    }
    timer.setSingleShot(true);
    timer.setTimerType(Qt::PreciseTimer);
    connect(&timer,&QTimer::timeout,this,&Models::start);
}
QUrl Models::url(int id) {
    return id>0 ? QUrl(QStringLiteral("https://warcrafthub.com/assets/game/npcs/%1.webp").arg(id)) : QUrl{};
}
QString Models::path(int id) const {return folder+"/"+QString::number(id)+".png";}
QImage Models::read(int id) {
    if(auto image=hot.object(id)) return *image;
    if(folder.isEmpty()) return {};
    QFileInfo fi(path(id));
    if(!fi.isFile() || fi.isSymLink() || fi.size()>limit ||
       fi.lastModified().toSecsSinceEpoch()+lifetime<QDateTime::currentSecsSinceEpoch()) return {};
    QFile file(fi.filePath());
    if(!file.open(QIODevice::ReadOnly)) return {};
    auto bytes=file.read(limit+1);
    if(bytes.size()>limit || bytes.size()<24 || !bytes.startsWith("\x89PNG\r\n\x1a\n")) return {};
    const auto side=qFromBigEndian<quint32>(bytes.constData()+16);
    // Reuse valid, older 192px images until their normal expiration.
    if ((side!=edge && side!=192) || qFromBigEndian<quint32>(bytes.constData()+20)!=side) return {};
    auto photo=QImage::fromData(bytes,"PNG");
    if (incompleteImages().contains(id)) {
        // A legacy PNG has no source digest. Recheck this model once online.
        const auto original=photo.text("WebP-SHA256").toLatin1();
        if (original.isEmpty() || incompleteImages().contains(id,original)) return {};
    }
    if(!photo.isNull()) hot.insert(id,new QImage(photo));
    return photo;
}
void Models::select(int id,Display apply) {
    timer.stop();
    wanted=id;
    display=std::move(apply);
    if (!wanted) {
        if (active) active->abort();
        return;
    }
    if (auto existing=read(wanted); !existing.isNull()) {
        wanted=0;
        display(existing);
        return;
    }
    schedule();
}
void Models::schedule() {
    if(!wanted || loading) return;
    if (failed.value(wanted)>QDateTime::currentSecsSinceEpoch()) {
        wanted=0;
        if(display) display({});
        return;
    }
    timer.start(last.isValid()?qMax(350,1000-int(qMin<qint64>(last.elapsed(),1000))):350);
}
void Models::start() {
    loading=wanted;
    last.start();
    if(fetch) {
        fetch(url(loading),limit,[self=QPointer<Models>(this),id=loading](QByteArray bytes){
            if(self) self->receive(id,std::move(bytes));
        });
        return;
    }
    QNetworkRequest request(url(loading));
    request.setTransferTimeout(6000);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,QNetworkRequest::ManualRedirectPolicy);
    request.setAttribute(QNetworkRequest::CookieLoadControlAttribute,QNetworkRequest::Manual);
    request.setAttribute(QNetworkRequest::CookieSaveControlAttribute,QNetworkRequest::Manual);
    request.setRawHeader("Accept","image/webp");
    request.setRawHeader("User-Agent","DMSpeaksLite/"+QCoreApplication::applicationVersion().toLatin1());
    auto *reply=network.get(request);
    active=reply;
    reply->setReadBufferSize(limit+1);
    connect(reply,&QIODevice::readyRead,reply,[reply]{if(reply->bytesAvailable()>limit) reply->abort();});
    QTimer::singleShot(8500,reply,[reply]{if(reply->isRunning()) reply->abort();});
    connect(reply,&QNetworkReply::finished,this,[this,reply,id=loading]{
        active=nullptr;
        reply->deleteLater();
        const bool ok=!reply->error() && reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt()==200 &&
            reply->header(QNetworkRequest::ContentTypeHeader).toString().section(';',0,0).trimmed().toLower()=="image/webp";
        receive(id,ok?reply->read(limit+1):QByteArray{});
    });
}
void Models::receive(int id,QByteArray data) {
    if (id!=loading) return;
    if (!wanted || data.isEmpty() || data.size()>limit) {finish(id,{});return;}
    const auto digest=webpDigest(data);
    if (incompleteImages().contains(id,digest)) {finish(id,{});return;}
    auto *watch=new QFutureWatcher<QImage>(this);
    connect(watch,&QFutureWatcher<QImage>::finished,this,[this,watch,id,digest]{
        watch->deleteLater();
        auto image=watch->result();
        if (!image.isNull()) image.setText("WebP-SHA256",QString::fromLatin1(digest));
        finish(id,image);
    });
    watch->setFuture(QtConcurrent::run(decodeModel,std::move(data)));
}
void Models::finish(int id,QImage image) {
    loading=0;
    if (!wanted) return;
    if (image.isNull()) failed.insert(id,QDateTime::currentSecsSinceEpoch()+300);
    else {
        hot.insert(id,new QImage(image));
        if(!folder.isEmpty() && QDir().mkpath(folder)) {
            QSaveFile out(path(id));
            if(out.open(QIODevice::WriteOnly) && image.save(&out,"PNG")) out.commit();
        }
    }
    if (wanted==id) {
        wanted=0;
        if (display) display(image);
    } else schedule();
}
}
