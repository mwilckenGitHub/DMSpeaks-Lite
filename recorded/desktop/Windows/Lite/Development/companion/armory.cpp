#include "armory.h"
#include <QBuffer>
#include <QDateTime>
#include <QImageReader>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>

namespace lite {
constexpr int MaxPage = 2 * 1024 * 1024, MaxPhoto = 256 * 1024;

ArmoryId armoryId(QString region, QString name, const QString &realm) {
    region=region.toLower();
    if (!QStringList{"us","eu","kr","tw"}.contains(region)) return {};
    auto parts=name.simplified().split(' ');
    if (parts.size()==1) parts<<realm;
    static const QRegularExpression word(R"(\A\p{L}+(?:['-]\p{L}+)*\z)");
    if (parts.size()!=2) return {};
    for (const auto &part:parts)
        if (part.size()>100 || !word.match(part).hasMatch()) return {};
    return {region,parts[0].toLower(),parts[1].toLower()};
}

QUrl ArmoryId::page() const {
    if (region.isEmpty()) return {};
    return QUrl::fromEncoded("https://worldofwarcraft.blizzard.com/en-us/forever/"+region.toLatin1()+
                             "/armory/character/"+QUrl::toPercentEncoding(first+"-"+surname));
}

QUrl avatarUrl(const ArmoryId &id,const QByteArray &html) {
    if (id.region.isEmpty() || html.size()>MaxPage) return {};
    // Only parse the JSON assignment used by the public character page.
    static const QRegularExpression start(R"re(<script\b[^>]*\sid\s*=\s*["']character-profile-mount-initial-state["'][^>]*>\s*var\s+characterProfileInitialState\s*=\s*)re");
    const auto page=QString::fromUtf8(html);
    const auto marker=start.match(page);
    if (!marker.hasMatch()) return {};
    const auto end=page.indexOf("</script>",marker.capturedEnd());
    if (end<0) return {};
    auto json=page.mid(marker.capturedEnd(),end-marker.capturedEnd()).trimmed();
    if (json.endsWith(';')) json.chop(1);
    const auto c=QJsonDocument::fromJson(json.toUtf8()).object().value("character").toObject();
    const auto field=[&](const char *k){return c.value(k).toString().toLower();};
    if (field("region")!=id.region || field("name")!=id.first || field("surname")!=id.surname) return {};
    const auto url=c.value("avatar").toObject().value("url").toString();
    static const QRegularExpression jpg(R"(\Ahttps://render\.worldofwarcraft\.com/forever-(us|eu|kr|tw)/character/[0-9]+/(?:[0-9]+/)?[0-9]+-avatar(?:-sd)?\.jpg(?:\?[^#\s]*)?\z)");
    if (jpg.match(url).captured(1)!=id.region) return {};
    return QUrl(url,QUrl::StrictMode);
}

QImage portraitImage(QByteArray data) {
    if (data.size()>MaxPhoto || !data.startsWith("\xff\xd8\xff") || !data.endsWith("\xff\xd9")) return {};
    QBuffer buf(&data);
    buf.open(QIODevice::ReadOnly);
    QImageReader reader(&buf,"jpeg");
    const QSize size=reader.size();
    if (size.isEmpty() || size.width()>2048 || size.height()>2048) return {};
    reader.setScaledSize(size.scaled(148,148,Qt::KeepAspectRatio));
    return reader.read();
}

Armory::Armory(Fetch get):fetch(std::move(get)) {
    if (!fetch) fetch=[this](QUrl url,int limit,Received receive){ download(url,limit,std::move(receive)); };
}

void Armory::cancel() {
    ++selection;
    if (pending) pending->abort();
    pending=nullptr;
}

void Armory::download(const QUrl &url,int limit,Received receive) {
    QNetworkRequest req(url);
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute,QNetworkRequest::ManualRedirectPolicy);
    req.setAttribute(QNetworkRequest::CookieLoadControlAttribute,QNetworkRequest::Manual);
    req.setAttribute(QNetworkRequest::CookieSaveControlAttribute,QNetworkRequest::Manual);
    req.setTransferTimeout(8000);
    auto *reply=network.get(req);
    pending=reply;
    reply->setReadBufferSize(limit+1);
    connect(reply,&QNetworkReply::readyRead,reply,[reply,limit]{
        if (reply->bytesAvailable()>limit) reply->abort();
    });
    connect(reply,&QNetworkReply::finished,this,[this,reply,limit,receive=std::move(receive)]{
        reply->deleteLater();
        if (reply!=pending) return;
        pending=nullptr;
        const bool ok=reply->error()==QNetworkReply::NoError &&
            reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt()==200 && reply->bytesAvailable()<=limit;
        receive(ok?reply->readAll():QByteArray{});
    });
}

void Armory::select(const ArmoryId &id,bool refresh,Display show) {
    cancel();
    const auto page=id.page();
    if (page.isEmpty()) return;
    if (auto *saved=cache.object(page); !refresh && saved && saved->id==id &&
        saved->expires>QDateTime::currentSecsSinceEpoch()) {
        show(saved->image);
        return;
    }
    const auto token=selection;
    auto finish=[this,token,show=std::move(show),id,page](QImage image){
        if (token!=selection) return;
        const auto expires=QDateTime::currentSecsSinceEpoch()+(image.isNull()?900:86400);
        cache.insert(page,new Entry{id,image,expires});
        show(image);
    };
    fetch(page,MaxPage,[this,id,token,finish](QByteArray html){
        if (token!=selection) return;
        auto url=avatarUrl(id,html);
        if (url.isEmpty()) {finish({});return;}
        fetch(url,MaxPhoto,[finish](QByteArray data){finish(portraitImage(std::move(data)));});
    });
}
}
