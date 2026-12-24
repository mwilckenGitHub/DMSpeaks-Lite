#pragma once
#include <QFile>
#include <QHash>
#include <QList>
#include <QStringList>
#include <memory>

namespace lite {
namespace recovery { struct Plan; }
using Traits = QHash<QString,QString>;
struct Step {
    QString key;
    int fallback;
    QHash<QString,int> choices;
};
struct Line {
    QString id, npc, quest, stage, text;
    QList<double> durations;
    QList<Step> order;
    QString fixedGender;
    std::shared_ptr<const recovery::Plan> recovered;
    QString packRevision;
    QByteArray catalogPin;
    bool matchesInstalledSequence(const QByteArray &catalog,const QByteArray &pin,const Traits &who) const;
    bool canName() const { return recovered || hasSlot("n"); }
    bool hasSlot(const QString &key) const;
    QList<int> sequence(const Traits &who) const;
    int stepForClip(int clip) const;
    QString rendered(const Traits &who,const QString &name="Adventurer",int originalClip=0) const;
    QString file(int n) const;
};
struct Library {
    explicit Library(const QString &zip);
    void moveTo(QThread *target) { file.moveToThread(target); }
    QList<Line> lines;
    int recordingCount=0;
    bool retakeCatalog=false;
    QByteArray ogg(const Line &line, int n);
private:
    friend struct PackInstaller;
    friend struct InfillTest;
    QFile file;
    struct Entry { quint32 offset, crc, packed, size; };
    QHash<QByteArray,Entry> members;
    QByteArray read(const QByteArray &name);
    QByteArray member(const QByteArray &path);
};
}
