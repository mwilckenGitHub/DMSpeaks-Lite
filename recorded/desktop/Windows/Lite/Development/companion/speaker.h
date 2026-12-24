#pragma once
#include "armory.h"
#include <QElapsedTimer>
#include <QTimer>
#include <QHash>
namespace lite {
struct Speaker {
    QString name,title,icon;
    int model=0;
    bool multiple=false,classic=false;
};
const QHash<QString,Speaker> &speakers();
QImage decodeModel(const QByteArray &data);
bool incompleteModel(int id,const QByteArray &bytes);
inline constexpr QSize speakerSize{76,92};
QRect modelFrame(const QImage &image);

// The caller renders the fallback immediately. Only the display ID leaves Lite.
class Models final : public QObject {
public:
    using Display=std::function<void(QImage)>;
    explicit Models(QString cacheFolder={},Armory::Fetch transport={});
    void select(int model,Display apply);
    static QUrl url(int model);
private:
    void schedule();
    void start();
    void receive(int model,QByteArray data);
    void finish(int model,QImage image);
    QString path(int model) const;
    QImage read(int model);
    QNetworkAccessManager network;
    QPointer<QNetworkReply> active;
    QTimer timer;
    QElapsedTimer last;
    QString folder;
    Armory::Fetch fetch;
    QCache<int,QImage> hot{48};
    QHash<int,qint64> failed;
    int wanted=0,loading=0;
    Display display;
};
}
