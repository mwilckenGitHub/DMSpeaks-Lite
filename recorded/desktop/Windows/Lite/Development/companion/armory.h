#pragma once

#include <QCache>
#include <QImage>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QPointer>
#include <QUrl>
#include <functional>

namespace lite {
struct ArmoryId {
    QString region, first, surname;
    bool operator==(const ArmoryId &) const = default;
    QUrl page() const;
};
ArmoryId armoryId(QString region, QString name, const QString &realm);
QUrl avatarUrl(const ArmoryId &, const QByteArray &html);
QImage portraitImage(QByteArray data);

// One visible selection at a time. No account, credentials or on-disk cache.
class Armory : public QObject {
public:
    using Received = std::function<void(QByteArray)>;
    using Fetch = std::function<void(QUrl, int, Received)>;
    using Display = std::function<void(QImage)>;
    explicit Armory(Fetch fetch = {});
    void select(const ArmoryId &, bool refresh, Display);
    void cancel();
private:
    struct Entry { ArmoryId id; QImage image; qint64 expires; };
    QCache<QUrl,Entry> cache{128};
    QNetworkAccessManager network;
    QPointer<QNetworkReply> pending;
    quint64 selection = 0;
    Fetch fetch;
    void download(const QUrl &, int limit, Received);
};
}
