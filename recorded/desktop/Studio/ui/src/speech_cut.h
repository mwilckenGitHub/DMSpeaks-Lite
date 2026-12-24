#pragma once
/// @file speech_cut.h
/// @brief Find speech boundaries and verify individual masters and clip sequences.
// Speech edits use half-open bounds [start, stop) on the paced 48 kHz master.
// No model calls and no time stretching. TTS marks are evidence, not edits.
#include "dm/audio_io.h"
#include <QCryptographicHash>
#include <QJsonArray>
#include <QRegularExpression>
#include <QJsonObject>
#include <QJsonDocument>
#include <QTemporaryFile>
#include <QTemporaryDir>
#include <QDataStream>
#include <QProcess>
#include <QElapsedTimer>
#include <QtEndian>
#include <QFileInfo>
#include <QDir>
#include <QUuid>
#include <QFile>
#include <QStandardPaths>
#include <optional>
#include <algorithm>
#include <stdexcept>
#include <cmath>
#include <vector>
namespace speech {
using Pcm = std::vector<double>;
constexpr int Hz = 48000;
constexpr int maxFrames = 180 * Hz;
constexpr qint64 maxBytes = 64ll * 1024 * 1024;
inline void require(bool ok, const QString &message) {
  if (!ok)
    throw std::runtime_error(message.toStdString());
}
inline QByteArray digest(const QByteArray &bytes) {
  return QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex();
}
inline QByteArray readFile(const QString &path, qint64 limit = maxBytes) {
  QFile f(path);
  require(QFileInfo(path).isFile() && f.open(QIODevice::ReadOnly) && f.size() > 0 && f.size() <= limit,
          "Check file or size: " + path);
  auto data = f.read(limit + 1);
  require(data.size() == f.size() && data.size() <= limit && f.error() == QFile::NoError,
          "Incomplete read: " + path);
  return data;
}
inline int toFrame(double seconds) {
  require(std::isfinite(seconds) && seconds >= 0 && seconds <= 180, "Time outside recording.");
  return qRound(seconds * Hz);
}
struct Range {
  int start = 0, stop = 0;
  int size() const { return stop - start; }
  bool valid(int n) const { return 0 <= start && start < stop && stop <= n; }
};
struct Label {
  int start, stop;
  QString text;
}; // -1 is an unavailable end
using Labels = QList<Label>;
enum Mode {
  Free,
  WordStart,
  WordEnd,
  NextStart,
  PhoneStart,
  PhoneEnd,
  Decay,
  Onset,
  TtsStart,
  TtsEnd,
  TtsNext,
  Zero
};
inline QStringList names() {
  return {"Free",    "Word start",   "Word end",  "Next word start", "Phoneme start",  "Phoneme end",
          "Falloff", "Speech onset", "TTS start", "TTS end",         "Next TTS start", "Zero crossing"};
}
struct Point {
  int pos;
  QString note;
};
inline QString receiptPace(const QJsonObject& obj){
  const auto info=obj["speed"].toObject();
  auto value=obj["tempo"].toString().section(' ',0,0);
  if(value.isEmpty()||value.size()>16||!QRegularExpression("^[0-9]+([./][0-9]+)?$").match(value).hasMatch())return {};
  auto parts=value.split('/');
  double ratio=parts.first().toDouble()/(parts.size()==2?parts.last().toDouble():1.);
  if(!(ratio>=.5&&ratio<=2.))return {};
  if(!info.isEmpty()){
    auto n=info["numerator"].toDouble(),d=info["denominator"].toDouble();
    if(!info["applied_to_wav"].toBool()||d<=0||std::abs(n/d-ratio)>1e-9)return {};
  }else if(value!="1/1"&&!obj["tempo"].toString().endsWith(" once before conversion to 48 kHz"))return {};
  return value;
}
inline QString filePace(const QString& file,QByteArray hash={}){
  QFileInfo src(file);
  for(QString name:{src.completeBaseName()+".json",QString("receipt.json"),QString("manifest.json")}){
    QFile side(src.dir().filePath(name));
    if(!side.open(QIODevice::ReadOnly)||side.size()>4*1024*1024)continue;
    const auto obj=QJsonDocument::fromJson(side.readAll()).object();
    auto pace=receiptPace(obj);
    if(pace.isEmpty())continue;
    if(hash.isEmpty()){
      QFile audio(file); QCryptographicHash h(QCryptographicHash::Sha256);
      if(!audio.open(QIODevice::ReadOnly)||!h.addData(&audio))return {};
      hash=h.result().toHex();
    }
    if(hash==obj["paced_master"].toObject()["sha256"].toString().toLatin1())return pace;
    if(obj["format"]!="dmspeaks.sequence.1")continue;
    for(auto v:obj["clips"].toArray()){
      auto clip=v.toObject();
      if((clip["master"]==src.fileName()&&hash==clip["wav_sha256"].toString().toLatin1())||
         (clip["file"]==src.fileName()&&hash==clip["delivery_sha256"].toString().toLatin1()))return pace;
    }
  }
  return {};
}
struct Take {
  Pcm pcm;
  QString title;
  QByteArray hash;
  QString pace;
  Labels words, phones, tts;
  Range cut;
  int size() const { return int(pcm.size()); }
  static Take load(const QString &file) {
    Take t;
    auto bytes = readFile(file);
    require(bytes.size() >= 44 &&
                qFromLittleEndian<quint32>(bytes.constData() + 4) <= quint64(bytes.size() - 8),
            "Truncated WAV file.");
    auto w = dm::wav_read_bytes(bytes.toStdString());
    require(w.channels == 1 && w.sample_rate >= 8000 && w.sample_rate <= 192000 &&
                w.left.size() <= 180ull * w.sample_rate && w.left.size() > 1,
            "Choose a mono speech WAV of up to three minutes.");
    require(std::all_of(w.left.begin(), w.left.end(),
                        [](double x) { return std::isfinite(x) && std::abs(x) <= 1.; }),
            "Invalid or overloaded floating-point WAV.");
    t.pcm = w.sample_rate == Hz ? std::move(w.left) : dm::resample_linear(w.left, w.sample_rate, Hz);
    require(t.size() >= 2, "Too few samples.");
    t.hash = digest(bytes);
    t.pace=filePace(file,t.hash);
    t.title = QFileInfo(file).fileName();
    t.cut = {0, t.size()};
    return t;
  }
  void check(const Labels &rows) const {
    require(!rows.empty() && rows.size() <= 100000, "Expected at least one timed label.");
    int last = -1, stop = 0;
    for (const auto &r : rows) {
      require(!r.text.trimmed().isEmpty() && r.start > last && r.start >= stop && r.start < size() &&
                  (r.stop == -1 || (r.stop > r.start && r.stop <= size())),
              "Collapsed, overlapping, unordered or out-of-range timing near " + r.text.left(36) +
                  QString(" [%1, %2] after %3, %4").arg(r.start).arg(r.stop).arg(last).arg(stop));
      last = r.start;
      stop = std::max(0, r.stop);
    }
  }
  // A provider can supply a start alone. Text offsets never supply audio ends.
  void provider(const QByteArray &raw) {
    QJsonParseError error;
    const auto doc = QJsonDocument::fromJson(raw, &error);
    require(error.error == QJsonParseError::NoError, "Expected JSON speech marks.");
    const auto obj = doc.object();
    double speed = 1;
    const bool native = obj.contains("timestamps_on_native_wave");
    auto items =
        doc.isArray() ? doc.array() : obj[native ? "timestamps_on_native_wave" : "words"].toArray();
    if (native) {
      auto master = obj["paced_master"].toObject();
      require(!hash.isEmpty() && master["sha256"].toString().toLatin1() == hash &&
                  master["sample_rate"].toInt() == Hz && master["frames"].toInt() == size() &&
                  !receiptPace(obj).isEmpty(),
              "The timing receipt does not match this paced WAV or tempo.");
      pace=receiptPace(obj);
      const auto ratio=pace.split('/');
      speed=ratio.first().toDouble()/(ratio.size()==2?ratio.last().toDouble():1.);
    } else {
      require(doc.isArray() || obj.contains("words"), "Missing provider words.");
      if (obj.contains("audio_sha256"))
        require(!hash.isEmpty() && obj["audio_sha256"].toString().toLatin1() == hash,
                "Different audio source.");
      require(!obj.contains("tempo") && !obj.contains("speed"),
              "Convert these times to the loaded audio clock first.");
    }
    Labels next;
    for (auto value : items) {
      const auto e = value.toObject();
      auto number = [&](QString key) {
        auto x = e[key].toDouble(-1);
        require(std::isfinite(x) && x >= 0, "Missing or invalid provider time.");
        return x;
      };
      QString word = e["word"].toString(e["text"].toString());
      double a = 0, b = -1;
      if (e.contains("time") && e.contains("type")) {
        require(e["type"].toString() == "word" && !native, "Select only word speech marks.");
        word = e["value"].toString();
        a = number("time") / 1000;
      } else if (e.contains("audioOffset")) {
        require(!native, "Unexpected timing units.");
        a = number("audioOffset") / 1e7;
        if (e.contains("duration"))
          b = a + number("duration") / 1e7;
      } else if (e.contains("start_ms")) {
        a = number("start_ms") / 1000;
        if (e.contains("end_ms"))
          b = number("end_ms") / 1000;
      } else {
        require(!native && !e.contains("type") && !e.contains("value"), "Specify timestamp units.");
        a = number("start");
        if (e.contains("end"))
          b = number("end");
      }
      next.push_back({toFrame(a / speed), b < 0 ? -1 : toFrame(b / speed), word});
    }
    check(next);
    tts = std::move(next);
  }

  // Search near the user's mark only. Hysteresis and consecutive windows
  // keep brief dips and isolated noise from creating a false tail.
  std::optional<Point> activity(int at, int radius, bool decay, int db, int holdMs) const {
    require(db >= -80 && db <= -20 && holdMs >= 15 && holdMs <= 250, "Check falloff settings.");
    constexpr int hop = 48, window = 240, speechMs = 8;
    const double low = std::pow(10., db / 20.);
    const int begin = std::max(0, at - radius - (holdMs + 20) * hop);
    const int end = std::min(size(), at + radius + (holdMs + 20) * hop);
    std::optional<Point> found;
    bool talking = false, quiet = false;
    int up = 0, down = 0;
    auto offer = [&](int pos) {
      if (pos < 0 || pos > size() || std::abs(pos - at) > radius)
        return;
      if (!found || std::abs(pos - at) < std::abs(found->pos - at))
        found = Point{pos, decay ? "Measured decay · check final consonant" : "Measured onset"};
    };
    for (int i = begin; i + window <= end; i += hop) {
      double sum = 0, high = 0, peak = 0;
      for (int j = i; j < i + window; ++j) {
        const auto x = pcm[j], delta = x - pcm[std::max(j - 1, 0)];
        sum += x * x;
        high += delta * delta;
        peak = std::max(peak, std::abs(x));
      }
      const double energy = sum / window;
      // Protect low-level high-frequency releases and short plosives.
      const bool still = energy < low * low && high / window < low * low * .45 && peak < low * 3.5;
      down = still ? down + 1 : 0;
      up = energy > low * low * 4 ? up + 1 : 0;
      if (down == holdMs) {
        if (talking && decay)
          offer(i - (holdMs - 1) * hop + window / 2);
        quiet = true;
        talking = false;
      }
      if (up == speechMs) {
        if (quiet && !decay)
          offer(i - (speechMs - 1) * hop + window / 2);
        talking = true;
        quiet = false;
      }
    }
    return found;
  }
  std::optional<Point> nearest(Mode mode, int at, int radius, int db = -48, int hold = 45) const {
    require(at >= 0 && at <= size() && radius >= 0 && radius <= Hz * 3, "Invalid snap search.");
    if (mode == Free)
      return Point{at, "Free"};
    if (mode == Decay || mode == Onset)
      return activity(at, radius, mode == Decay, db, hold);
    std::optional<Point> found;
    auto offer = [&](int pos, const QString &text) {
      if (pos < 0 || std::abs(pos - at) > radius)
        return;
      if (!found || std::abs(pos - at) < std::abs(found->pos - at))
        found = Point{pos, text};
    };
    if (mode == Zero) {
      for (int i = std::max(1, at - std::min(radius, 480));
           i <= std::min(size() - 1, at + std::min(radius, 480)); ++i)
        if (pcm[i - 1] < 0 && pcm[i] >= 0)
          offer(i, "Rising zero crossing");
      return found;
    }
    const auto &lane = (mode == PhoneStart || mode == PhoneEnd)                  ? phones
                       : (mode == TtsStart || mode == TtsEnd || mode == TtsNext) ? tts
                                                                                 : words;
    const bool last = mode == WordEnd || mode == PhoneEnd || mode == TtsEnd;
    const bool following = mode == NextStart || mode == TtsNext;
    for (qsizetype i = 0; i < lane.size(); ++i) {
      const auto &r = lane[i];
      if (following) {
        // Anchor to the word containing the aimed sample or its gap.
        if (at < r.start || i + 1 == lane.size())
          continue;
        const auto &next = lane[i + 1];
        if (at < next.start) {
          offer(next.start, "Before " + next.text);
          break;
        }
      } else
        offer(last ? r.stop : r.start, r.text);
    }
    return found;
  }
};

/// A definition supplies choices across the corpus. A take supplies sound only
/// for this line. Keep each literal occurrence distinct, including repeated names.
struct Occurrence {
  QString literal, key, resolved;
  QStringList choices;
  int index = 0;
};
struct Line {
  QList<Occurrence> markers;
  QStringList fixed{""};
  QString spoken;
  QString sentence(int n, QString value) const {
    auto s = fixed.first();
    for (int i = 0; i < markers.size(); ++i) {
      auto v = i == n ? value : markers[i].resolved;
      require(!v.trimmed().isEmpty(), "Resolve " + markers[i].literal + " first.");
      s += v + fixed[i + 1];
    }
    return s;
  }
};
struct Edit {
  Take base, donor;
  int blendMs = 0;
  Line line;
  int length() const { return base.size() - base.cut.size() + donor.cut.size(); }
  Range inserted() const { return {base.cut.start, base.cut.start + donor.cut.size()}; }
  void validate() const {
    require(base.cut.valid(base.size()) && donor.cut.valid(donor.size()), "Select both audio ranges.");
    require(blendMs >= 0 && blendMs <= 25 && blendMs * 96 <= donor.cut.size() &&
                blendMs * 96 <= base.cut.size(),
            "Use a shorter blend for these ranges.");
  }
  // The overlap lives entirely within the insertion. No part of the next
  // word is pulled in from the donor. Outside frames stay bit-identical.
  Pcm render(Range range) const {
    validate();
    require(range.valid(length()), "Export start must precede stop inside the joined line.");
    auto span = inserted();
    const int fade = blendMs * 48;
    Pcm out;
    out.reserve(range.size());
    for (int i = range.start; i < range.stop; ++i) {
      int j = i - span.start;
      if (j < 0) {
        out.push_back(base.pcm[i]);
        continue;
      }
      int tail = span.stop - i - 1;
      if (tail < 0) {
        out.push_back(base.pcm[base.cut.stop - 1 - tail]);
        continue;
      }
      double x = donor.pcm[donor.cut.start + j];
      if (fade && ((j < fade && span.start > 0) || (tail < fade && base.cut.stop < base.size()))) {
        const auto a = j < fade ? base.cut.start + j : base.cut.stop - 1 - tail;
        const double gain = 0.5 - 0.5 * std::cos(3.141592653589793 * std::min(j, tail) / (fade - 1));
        x = gain * x + (1 - gain) * base.pcm[a];
      }
      out.push_back(x);
    }
    return out;
  }
};

// Serialize the exported PCM once. The encoder consumes the exact WAV bytes
// read back from disk. Use non-replacing renames for the two output files.
inline QByteArray wave(const Pcm &pcm) {
  require(!pcm.empty() && pcm.size() <= 2u * maxFrames, "Invalid export duration.");
  QByteArray bytes;
  bytes.reserve(44 + 2 * pcm.size());
  QDataStream out(&bytes, QIODevice::WriteOnly);
  out.setByteOrder(QDataStream::LittleEndian);
  auto tag = [&](const char *s) { out.writeRawData(s, 4); };
  tag("RIFF");
  out << quint32(36 + pcm.size() * 2);
  tag("WAVE");
  tag("fmt ");
  out << quint32(16) << quint16(1) << quint16(1) << quint32(Hz) << quint32(Hz * 2) << quint16(2)
      << quint16(16);
  tag("data");
  out << quint32(pcm.size() * 2);
  auto header = bytes.size();
  bytes.resize(header + pcm.size() * 2);
  auto p = bytes.data() + header;
  for (auto x : pcm) {
    const auto v = qint16(std::clamp(std::lround(x * 32768.), -32768l, 32767l));
    qToLittleEndian<qint16>(v, p);
    p += 2;
  }
  return bytes;
}

/// Formats for the optional delivery copy. Every export retains its PCM master.
enum class Format { Vorbis, Flac, Mp3, Wav };
inline QString extension(Format format) {
  switch (format) {
  case Format::Vorbis:
    return "ogg";
  case Format::Flac:
    return "flac";
  case Format::Mp3:
    return "mp3";
  case Format::Wav:
    return "wav";
  }
  throw std::invalid_argument("Unknown audio format.");
}

/// Output encoding is independent of the editor's 48 kHz timeline.
struct Quality {
  int rate = Hz, bits = 16, vorbis = 5, kbps = 192, compression = 5;
  void validate() const {
    require((rate == 32000 || rate == 44100 || rate == 48000) && (bits == 16 || bits == 24) &&
                vorbis >= -1 && vorbis <= 10 &&
                QList<int>{96, 128, 160, 192, 224, 256, 320}.contains(kbps) && compression >= 0 &&
                compression <= 12,
            "Invalid export quality.");
  }
  QJsonObject json() const {
    return {{"rate", rate},
            {"bits", bits},
            {"vorbis_quality", vorbis},
            {"mp3_kbps", kbps},
            {"flac_compression", compression}};
  }
};
inline QByteArray transcode(const QByteArray &input, QStringList args,
                            const QString &target = QStringLiteral("pipe:1")) {
  auto exe = QStandardPaths::findExecutable("ffmpeg");
  require(!exe.isEmpty(), "FFmpeg is required for conversion.");
  QProcess proc;
  args << target;
  proc.start(exe, args);
  require(proc.waitForStarted(3000) && (input.isEmpty() || proc.write(input) == input.size()),
          "Encoder could not read audio.");
  proc.closeWriteChannel();
  if (!proc.waitForFinished(30000)) {
    proc.kill();
    proc.waitForFinished();
    require(false, "Encoder timed out.");
  }
  require(proc.exitStatus() == QProcess::NormalExit && proc.exitCode() == 0,
          "Audio conversion failed. " + QString::fromUtf8(proc.readAllStandardError()).left(200));
  return proc.readAllStandardOutput();
}
/// Quantize only after resampling. Omit RIFF padding from sample counts.
inline QByteArray masterWave(const Pcm &pcm, Quality q) {
  q.validate();
  if (q.rate == Hz && q.bits == 16)
    return wave(pcm);
  require(!pcm.empty() && pcm.size() <= 2u * maxFrames, "Invalid export duration.");
  QByteArray raw(reinterpret_cast<const char *>(pcm.data()), qsizetype(pcm.size() * sizeof(double)));
  auto bytes = transcode(raw, {"-nostdin", "-v", "error", "-threads", "1", "-f",
                               QSysInfo::ByteOrder == QSysInfo::LittleEndian ? "f64le" : "f64be", "-ar",
                               QString::number(Hz), "-ac", "1", "-i", "pipe:0", "-ar",
                               QString::number(q.rate), "-f", q.bits == 24 ? "s24le" : "s16le"});
  const int stride = q.bits / 8;
  require(!bytes.isEmpty() && bytes.size() % stride == 0 &&
              std::abs(qint64(bytes.size() / stride) - qRound64(double(pcm.size()) * q.rate / Hz)) <= 1,
          "Unexpected resampled duration.");
  auto header = wave(Pcm{0.}).left(44);
  auto h = header.data();
  qToLittleEndian<quint32>(36 + bytes.size() + (bytes.size() % 2), h + 4);
  qToLittleEndian<quint32>(q.rate, h + 24);
  qToLittleEndian<quint32>(q.rate * stride, h + 28);
  qToLittleEndian<quint16>(stride, h + 32);
  qToLittleEndian<quint16>(q.bits, h + 34);
  qToLittleEndian<quint32>(bytes.size(), h + 40);
  if (bytes.size() % 2)
    bytes.append(char(0));
  return header + bytes;
}
inline int pcmBytes(const QByteArray &wav) {
  return int(qFromLittleEndian<quint32>(wav.constData() + 40));
}
inline int frameCount(const QByteArray &wav) {
  return pcmBytes(wav) / qFromLittleEndian<quint16>(wav.constData() + 32);
}
inline QByteArray convert(const QByteArray &input, bool decode, Format format = Format::Vorbis,
                          Quality q = {}) {
  q.validate();
  if (format == Format::Wav)
    return input;
  QStringList args = {
      "-nostdin", "-v",     "error", "-threads", "1", "-f", decode ? extension(format) : "wav",
      "-i",       "pipe:0", "-vn"};
  if (decode)
    args << "-f" << ((format == Format::Flac && q.bits == 24) ? "s24le" : "s16le");
  else if (format == Format::Vorbis)
    args << "-c:a" << "libvorbis" << "-q:a" << QString::number(q.vorbis) << "-f" << "ogg";
  else if (format == Format::Flac)
    args << "-c:a" << "flac" << "-compression_level" << QString::number(q.compression) << "-f"
         << "flac";
  else
    args << "-c:a" << "libmp3lame" << "-b:a" << (QString::number(q.kbps) + "k") << "-f" << "mp3";
  if (format != Format::Mp3)
    return transcode(input, args);

  // The MP3 muxer seeks back to write encoder delay and end padding.
  // Decoding from a file also lets FFmpeg trim that padding at the last frame.
  QTemporaryDir scratch(QDir::tempPath() + "/studio-mp3-XXXXXX");
  require(scratch.isValid(), "Cannot stage MP3 timing information.");
  const auto path = scratch.filePath("clip.mp3");
  if (decode) {
    QFile clip(path);
    require(clip.open(QIODevice::WriteOnly | QIODevice::NewOnly) &&
                clip.write(input) == input.size() && clip.flush(),
            "Cannot stage MP3 verification.");
    clip.close();
    args[args.indexOf("-i") + 1] = path;
    return transcode({}, args);
  }
  transcode(input, args, path);
  return readFile(path, 128LL * 1024 * 1024);
}
struct Receipt {
  QString stem;
  qint64 frames;
  qint64 elapsed;
};

inline qint64 checkDelivery(Format format, const QByteArray &master, const QByteArray &copy,
                            Quality q = {}) {
  const auto frames = frameCount(master);
  const int stride = format == Format::Flac ? q.bits / 8 : 2;
  if (format == Format::Wav) {
    require(master == copy, "WAV verification failed.");
    return frames;
  }
  const auto decoded = convert(copy, true, format, q);
  require(!decoded.isEmpty() && !(decoded.size() % stride), "Delivery file is not playable.");
  if (format == Format::Flac)
    require(decoded == master.mid(44, pcmBytes(master)), "FLAC did not preserve samples.");
  if (format == Format::Vorbis) {
    const auto end = copy.lastIndexOf("OggS");
    require(copy.startsWith("OggS") && copy.mid(29, 6) == "vorbis" && end >= 0 &&
                end + 27 <= copy.size() && (copy[end + 5] & 4) &&
                qFromLittleEndian<qint64>(copy.constData() + end + 6) == frames &&
                std::abs(decoded.size() / 2 - frames) <= 256,
            "Ogg duration does not match.");
  }
  if (format == Format::Mp3)
    require(decoded.size() / 2 == frames, "MP3 duration does not match.");
  return decoded.size() / stride;
}

/// Verify in the destination directory before publishing any output names.
inline Receipt savePcm(const Pcm &pcm, QString stem, Format format, Quality q = {}) {
  QElapsedTimer timer;
  timer.start();
  require(!stem.isEmpty() && !QFileInfo(stem).fileName().trimmed().isEmpty(), "Choose an output name.");
  const auto wav = stem + ".wav", delivery = stem + "." + extension(format);
  require(!QFileInfo::exists(wav) && !QFileInfo::exists(delivery),
          "An output exists. Choose a new name.");
  const auto master = masterWave(pcm, q);
  auto stage = [](QTemporaryFile &f, const QByteArray &data) {
    require(f.open() && f.write(data) == data.size() && f.flush(),
            "Could not save audio. Check free space.");
    f.close();
    auto bytes = readFile(f.fileName());
    require(bytes == data, "Saved audio did not verify.");
    return bytes;
  };
  QTemporaryFile a(stem + ".XXXXXX.wav"), b(stem + ".XXXXXX." + extension(format));
  auto actual = stage(a, master);
  if (format != Format::Wav)
    checkDelivery(format, actual, stage(b, convert(actual, false, format, q)), q);
  require(a.rename(wav), "Cannot create the WAV. Choose a new writable name.");
  a.setAutoRemove(false);
  if (format != Format::Wav) {
    require(b.rename(delivery), "Saved the WAV, but could not create the delivery file.");
    b.setAutoRemove(false);
  }
  return {stem, frameCount(master), timer.elapsed()};
}

inline Receipt exportPair(const Edit &edit, Range range, QString stem, Format format = Format::Vorbis,
                          Quality q = {}) {
  return savePcm(edit.render(range), stem, format, q);
}
// Expose independent masters and game assets only after the whole set verifies.
// The fallback is the removed base interval, never a full alternate line.
inline Receipt exportSequence(const Edit &edit, const QString &dest, Format format = Format::Vorbis,
                              Quality q = {}) {
  edit.validate();
  QElapsedTimer elapsed;
  elapsed.start();
  require(!dest.isEmpty() && QFileInfo(dest).isAbsolute() && !QFileInfo::exists(dest) &&
              !QFileInfo(dest).fileName().trimmed().isEmpty(),
          "Choose a new sequence folder.");
  QTemporaryDir stage(QFileInfo(dest).dir().absoluteFilePath(".speech-XXXXXX"));
  require(stage.isValid(), "Cannot stage the sequence here.");
  auto put = [&](QString file, const QByteArray &bytes) {
    auto path = stage.filePath(file);
    QFile f(path);
    require(f.open(QIODevice::WriteOnly | QIODevice::NewOnly) && f.write(bytes) == bytes.size() &&
                f.flush(),
            "Cannot save " + file);
    f.close();
    auto verified = readFile(path);
    require(verified == bytes, "Write did not verify: " + file);
    return verified;
  };
  QJsonObject assets;
  QByteArray lua = "-- DMSpeaks clip sequence. Playback uses decoded sample counts.\nlocal _, state = "
                   "...\nstate.sequence = { version=1, rate=" +
                   QByteArray::number(q.rate) + ", clips={\n";
  auto piece = [&](QByteArray id, const Take &source, Range r) {
    if (r.size() == 0)
      return;
    const bool insert = id == "infill";
    const auto samples = insert ? edit.render(edit.inserted())
                                : Pcm(source.pcm.begin() + r.start, source.pcm.begin() + r.stop);
    const auto key = QString::fromLatin1(id);
    const auto master = put(key + ".wav", masterWave(samples, q));
    auto ext = extension(format);
    auto encoded =
        format == Format::Wav ? master : put(key + "." + ext, convert(master, false, format, q));
    const auto frames = checkDelivery(format, master, encoded, q);
    assets[key] = QJsonObject{{"source", insert ? "replacement" : "base"},
                              {"bounds", QJsonArray{r.start, r.stop}},
                              {"file", key + "." + ext},
                              {"frames", frameCount(master)},
                              {"decode_check_frames", qint64(frames)},
                              {"wav_sha256", QString::fromLatin1(digest(master))},
                              {ext + "_sha256", QString::fromLatin1(digest(encoded))}};
    lua += "  " + id + "={ file=\"" + id + ".ogg\", samples=" + QByteArray::number(frameCount(master)) +
           " },\n";
  };
  const auto &b = edit.base;
  piece("before", b, {0, b.cut.start});
  piece("infill", edit.donor, edit.donor.cut);
  piece("fallback", b, b.cut);
  piece("after", b, {b.cut.stop, b.size()});
  lua += "}, order={";
  QJsonArray order;
  for (auto id : {"before", "infill", "after"}) {
    if (assets.contains(id)) {
      lua += "\"" + QByteArray(id) + "\",";
      order.append(id);
    }
  }
  lua += "}, fallback=\"fallback\" }\n";
  if (format == Format::Vorbis)
    put("Sequence.lua", lua);
  QJsonObject details{{"format", "dmspeaks.sequence.1"},
                      {"rate", q.rate},
                      {"source_rate", Hz},
                      {"channels", 1},
                      {"bits", q.bits},
                      {"quality", q.json()},
                      {"order", order},
                      {"fallback", "fallback"},
                      {"clips", assets},
                      {"blend_ms", edit.blendMs},
                      {"base_sha256", QString::fromLatin1(b.hash)},
                      {"replacement_sha256", QString::fromLatin1(edit.donor.hash)},
                      {"delivery", extension(format)}};
  if (format == Format::Vorbis)
    details["sequence_sha256"] = QString::fromLatin1(digest(lua));
  put("manifest.json", QJsonDocument(details).toJson());
  require(QDir().rename(stage.path(), dest), "Sequence destination in use. Pick a new location.");
  stage.setAutoRemove(false);
  return {dest, edit.length(), elapsed.elapsed()};
}

// Explicit command-line export only. A project can never execute a recipe.
// Require source hashes and integral offsets, refusing ambiguous input.
inline int run(const QString &recipe) {
  try {
    QElapsedTimer total;
    total.start();
    auto info = QFileInfo(recipe);
    const auto obj = QJsonDocument::fromJson(readFile(recipe, 128 * 1024)).object();
    require(obj["format"] == "dmspeaks.infill.1", "Expected a version 1 infill job.");
    auto integer = [](QJsonValue v) {
      int n = v.toInt(-1);
      require(n >= 0, "Expected a nonnegative integer.");
      return n;
    };
    auto span = [&](QJsonValue v) {
      auto bounds = v.toArray();
      require(bounds.size() == 2, "Expected start and stop in samples.");
      return Range{integer(bounds[0]), integer(bounds[1])};
    };
    auto source = [&](QString key) {
      auto o = obj[key].toObject();
      auto t = Take::load(info.dir().absoluteFilePath(o["file"].toString()));
      require(t.hash == o["sha256"].toString().toLatin1(), "Audio changed since cuts were measured.");
      t.cut = span(o["bounds"]);
      require(t.cut.valid(t.size()), "Invalid source range.");
      return t;
    };
    Edit edit{source("base"), source("replacement"), integer(obj["blend_ms"])};
    edit.validate();
    const bool sequence = obj["export"] == "sequence";
    auto range = (sequence || obj["export"] == "infill") ? edit.inserted() : span(obj["export"]);
    auto name = obj["output"].toString();
    require(!name.isEmpty() && name == QFileInfo(name).fileName() && !name.contains('\\') &&
                !name.contains(':'),
            "Expected an output name beside the job.");
    auto target = info.dir().absoluteFilePath(name);
    const auto ext = obj["delivery"].toString("ogg");
    const int idx = QStringList{"ogg", "flac", "mp3", "wav"}.indexOf(ext);
    require(idx >= 0 && (!obj.contains("delivery") || obj["delivery"].isString()),
            "Invalid delivery format.");
    const auto fmt = Format(idx);
    Quality q;
    if (obj.contains("quality")) {
      require(obj["quality"].isObject(), "Expected quality settings.");
      auto settings = obj["quality"].toObject();
      auto find = [&](QString key, int fallback) {
        return settings.contains(key) ? settings.take(key).toInt(-999) : fallback;
      };
      q = {find("rate", Hz), find("bits", 16), find("vorbis_quality", 5), find("mp3_kbps", 192),
           find("flac_compression", 5)};
      require(settings.empty(), "Unknown quality setting.");
      q.validate();
    }
    const auto receipt =
        sequence ? exportSequence(edit, target, fmt, q) : exportPair(edit, range, target, fmt, q);
    std::printf("frames=%lld export_ms=%lld total_ms=%lld\n", static_cast<long long>(receipt.frames),
                static_cast<long long>(receipt.elapsed), static_cast<long long>(total.elapsed()));
    return 0;
  } catch (const std::exception &e) {
    std::fprintf(stderr, "Infill: %s\n", e.what());
    return 1;
  }
}
} // namespace speech
