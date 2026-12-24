#pragma once

#include <QByteArray>
#include <QDir>
#include <QJsonObject>
#include <QList>
#include <QString>
#include <stdexcept>

namespace dm::studio_verify {
struct Settings {
    QString tempo;
    QString format;
    int quality;
    int bitrateKbps = 192;
};
struct Failure : std::runtime_error {
    using std::runtime_error::runtime_error;
};
struct VorbisPackets {
    QList<QByteArray> packets;
    quint64 granule = 0;
    bool operator==(const VorbisPackets &) const = default;
};

// All offsets are sample frames. These functions neither create files nor touch the UI.
struct MonoAudio {
    quint32 rate;
    QByteArray pcm;
};
MonoAudio readMonoWav(const QByteArray &wav);
QByteArray monoWav(const QByteArray &pcm, quint32 rate);
QByteArray pcm16(const QByteArray &wav);
VorbisPackets vorbis(const QByteArray &stream);
// Blocking. Run from a batch worker. Returns counters compatible with verification.json.
QJsonObject validate(const QDir &record, const Settings &settings);
}
