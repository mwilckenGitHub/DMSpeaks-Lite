#include "normalize.h"
#include "connection_limits.h"
#include "studio_verify.h"

#include <QCryptographicHash>
#include <QProcess>

namespace dm::speech {
namespace {
QString sha(const QByteArray &data)
{
    return QString::fromLatin1(QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex());
}
}

LineAudio normalizeLine(const QByteArray &native, const QJsonArray &marks,
                        const QJsonObject &request, const QJsonValue &source)
{
    if (native.size() < 44 || native.size() > 36 * 1024 * 1024)
        throw std::invalid_argument("No usable provider audio.");
    for (const auto key : {"engine", "model", "voice", "text"})
        if (!request.value(key).isString()) throw std::invalid_argument("Missing speech metadata.");
    if (!request.value("actual_reference").toString().isEmpty() &&
        request.value("actual_transcript").toString().isEmpty())
        throw std::invalid_argument("Missing reference transcript.");
    const auto engine = request.value("engine").toString();
    const auto tempo = request.value("tempo").toString();
    const auto speed = speedFraction(tempo);
    const double factor = double(speed.first) / speed.second;
    const bool mp3 = engine == "polly" || engine == "elevenlabs";
    QStringList args{"-nostdin", "-v", "error", "-protocol_whitelist", "pipe",
                     "-f", mp3 ? "mp3" : "wav", "-i", "pipe:0", "-vn"};
    if (factor != 1.0)
        args << "-af" << "atempo=" + QString::number(factor, 'g', 17);
    args << "-ar" << "48000" << "-ac" << "1" << "-t" << "181" << "-f" << "s16le" << "pipe:1";
    QProcess decode;
    decode.start("ffmpeg", args);
    if (!decode.waitForStarted(5000))
        throw std::runtime_error("FFmpeg is unavailable. Check the installation.");
    decode.write(native);
    decode.closeWriteChannel();
    if (!decode.waitForFinished(25000)) {
        decode.kill();
        decode.waitForFinished();
        throw std::runtime_error("Connection timed out. Check the service before retrying.");
    }
    if (decode.exitStatus() != QProcess::NormalExit || decode.exitCode())
        throw std::runtime_error("Unable to decode the provider audio.");
    const auto pcm = decode.readAllStandardOutput();
    if (pcm.size() < 4 || pcm.size() > 48000 * 180 * 2)
        throw std::runtime_error("Unsupported take length.");
    LineAudio result{native, studio_verify::monoWav(pcm, 48000), {}};
    result.receipt = {
        {"native_sha256", sha(native)}, {"source", source}, {"engine", engine},
        {"model", request.value("model")}, {"voice", request.value("voice")},
        {"text", request.value("text")},
        {"tempo", tempo == "1/1" ? tempo : tempo + " once before conversion to 48 kHz"},
        {"paced_master", QJsonObject{{"sample_rate", 48000}, {"frames", qint64(pcm.size()/2)},
                                     {"sha256", sha(result.pacedWav)}}},
        {"timestamps_on_native_wave", marks},
        {"speed", QJsonObject{{"numerator", speed.first}, {"denominator", speed.second},
                              {"applied_to_wav", true}, {"playback_multiplier", 1}}}
    };
    if (!request.value("actual_reference").toString().isEmpty()) {
        result.receipt["reference_sha256"] = request.value("actual_reference");
        result.receipt["transcript_sha256"] = request.value("actual_transcript");
    }
    return result;
}
} // namespace dm::speech
