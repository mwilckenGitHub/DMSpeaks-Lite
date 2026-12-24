#pragma once
#include "library.h"

namespace lite::personal {
struct Identity { QString region, name, realm; Traits traits{}; };
using Clips=QHash<int,QByteArray>; // one-based recording number -> mono 48 kHz Ogg bytes
QByteArray encode(const QByteArray &wav);
qint64 frames(const QByteArray &ogg);
// Read only the exact local player overlay written by update().
QHash<QString,Clips> installed(const QString &folder,const Identity &player,const QList<Line> &lines);
struct Result {
    int placements = 0;
    QStringList retained;
};
// Save only complete lines. An empty clip set removes this player's line.
Result update(const QString &folder, const Identity &player, const Line &line, const Clips &clips);
}
