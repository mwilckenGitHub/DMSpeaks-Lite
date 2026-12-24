#pragma once
#include "library.h"
#include <QJsonObject>
#include <functional>

namespace lite::recovery {
inline constexpr auto mapHash="892e64a924fba11b1c9a0fc559ddde7453dd7e41cecfda5915a92fa14bd32851";
// One-based stock clip number. Sample boundaries are relative to that file,
// not to the master or the complete line (which may include narration).
struct Span { int begin, end; QString phrase; };
struct Plan {
    QString line, npc, quest, stage, voice;
    int clip, frames;
    QByteArray digest;
    QList<Span> parts;
    QStringList requests(const QString &pronunciation) const;
    QByteArray decode(Library &,const Line &) const;
    // Convert ordered cached phrases into a whole Ogg on a worker. No shared QFile access.
    QByteArray render(const QByteArray &stock,const QHash<int,QByteArray> &phrases) const;
    QByteArray assemble(const QByteArray &original,const QList<QByteArray> &phrases) const;
};
// All PCM here is 48 kHz signed mono little-endian, 16 bits per sample.
QHash<QString,Plan> load(const QByteArray &data,const Library &);
QByteArray wav(const QByteArray &pcm);
QByteArray decodeStock(const QByteArray &encoded);
void attach(Library &);
}
