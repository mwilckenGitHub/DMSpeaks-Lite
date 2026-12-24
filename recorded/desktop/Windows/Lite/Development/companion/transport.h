#pragma once
#include <QAudioDecoder>
#include <QAudioSink>
#include <QBuffer>
#include <QObject>
#include <QTimer>
#include <functional>

namespace lite {
class Transport : public QObject {
public:
    Transport();
    ~Transport() override { report={}; stop(); }
    void testSilence();
    void muteDeviceForTest() { silentTest=true; }
    enum State { Stopped, Loading, Playing, Paused };
    State state=Stopped;
    std::function<void(QString)> report;
    bool loop=false;
    void stop();
    void load(QList<QByteArray> clips, bool audition=true, int startClip=0);
    // Use the same decoder for offline format checks and real playback.
    void prepare(QList<QByteArray> clips, const QAudioFormat &target, bool audition=false, qint64 from=0, int startClip=0);
    // Boundaries are measured after output conversion, including personal audio.
    qint64 clipStart(int index) const {return boundaries.value(index,-1);}
    QAudioFormat outputFormat() const {return format;}
    void play();
    void seek(qint64 ms);
    qint64 position() const;
    qint64 duration() const;
    bool prepared() const {return state!=Loading && !pcm.data().isEmpty();}
    void clear();
private:
    void next();
    void fail(const QString &reason);
    void start(qint64 ms);
    void notify(const QString &text);
    QAudioFormat format;
    QList<QByteArray> queue,original;
    QList<qint64> boundaries;
    int firstClip=0;
    QBuffer pcm;
    QAudioDecoder *reader=nullptr;
    QAudioSink *speaker=nullptr;
    qint64 offset=0;
    bool autoplay=false, silentTest=false;
    quint64 revision=0;
};
}
