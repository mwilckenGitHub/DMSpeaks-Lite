#pragma once
#include <QByteArray>
#include <QJsonArray>
#include <QJsonObject>
#include <QStringList>
#include <functional>
#include <optional>
#include <stdexcept>

namespace dm::speech {

// These positions are frames in the paced base WAV. A marker span belongs
// to a replacement and must stay in one piece, whatever the selected value.
struct BaseSpan {
    QString id;
    qint64 start, stop;
    bool marker = false;
};
struct NarrationCue {
    QString id;
    std::optional<qint64> frame;
};
struct PlaybackPlan {
    QStringList order;
    QList<BaseSpan> parts; // default reading, without the narrator
    QStringList pending;
};
PlaybackPlan planPlayback(qint64 frames, const QList<BaseSpan> &base,
                          const QList<NarrationCue> &cues);

// The transport throws IncompleteTake only for confirmed truncation.
// Other failures propagate without attempting another provider request.
struct IncompleteTake : std::runtime_error {
    using std::runtime_error::runtime_error;
};
struct LineAudio {
    QByteArray nativeWav, pacedWav;
    QJsonObject receipt;
};
using SendLine = std::function<LineAudio(const QJsonObject &request)>;
using NormalizeLine = std::function<LineAudio(const QByteArray &wav, const QJsonArray &marks,
                                                const QJsonObject &request, const QJsonValue &source)>;
struct LineTransport {
    SendLine send;
    std::function<void()> rememberSplit;
    std::function<void(qsizetype index, const QByteArray &wav)> saveSection;
    NormalizeLine normalize;
};

// Run inside one worker slot. An intact short response is returned directly.
// Split takes use native mono PCM throughout and apply the requested pace once.
LineAudio requestLine(const QJsonObject &request, bool splitRequired, const LineTransport &transport);

struct SpeechRequest;
// Called by a local or SSH lane under exclusive ownership of the take path.
// Preserve a recorded split requirement across restarts. Publish the receipt
// only after the native and paced WAVs are complete. Returns true for a new take.
bool recordLocal(const SpeechRequest &item, QJsonObject connection,
                 const SendLine &send, const NormalizeLine &normalize);
} // namespace dm::speech
