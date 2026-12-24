#include "transport.h"
#include "personal.h"
#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <QMediaDevices>
#include <QAudioDevice>

namespace lite {
Transport::Transport() {
    format.setSampleRate(48000);
    format.setChannelCount(1);
    format.setSampleFormat(QAudioFormat::Int16);
}

void Transport::notify(const QString &text) { if (report) report(text); }

void Transport::stop() {
    ++revision;
    if (reader) {
        reader->disconnect(this);
        reader->stop();
        reader->deleteLater();
        reader=nullptr;
        pcm.buffer().clear();
    }
    if (speaker) {
        auto *retired=speaker;
        speaker=nullptr;
        retired->disconnect(this);
        retired->reset();
        retired->deleteLater();
    }
    queue.clear();
    pcm.close();
    offset=0;
    state=Stopped;
    notify("Ready");
}
void Transport::clear() {
    stop();
    pcm.buffer().clear();
    original.clear();
    boundaries.clear();
}
void Transport::fail(const QString &reason) {
    clear();
    notify(reason);
}
void Transport::load(QList<QByteArray> clips, bool audition, int startClip) {
    // The pack is mono, but the endpoint may require stereo or another clock.
    // Request conversion in Qt's decoder before appending the pieces.
    QAudioFormat target;
    if(audition) target=QMediaDevices::defaultAudioOutput().preferredFormat();
    if(!target.isValid()) {
        target.setSampleRate(48000);
        target.setChannelCount(1);
        target.setSampleFormat(QAudioFormat::Int16);
    }
    prepare(std::move(clips),target,audition,0,startClip);
}
void Transport::prepare(QList<QByteArray> clips,const QAudioFormat &target,bool audition,qint64 from,int startClip) {
    clear();
    format=target;
    offset=from;
    firstClip=startClip;
    original=clips;
    queue=std::move(clips);
    autoplay=audition;
    state=Loading;
    notify("Loading…");
    next();
}
void Transport::next() {
    if(queue.isEmpty()) {
        if(pcm.buffer().isEmpty()) return fail("Empty recording");
        if(firstClip>0) offset=boundaries.value(firstClip,0);
        state=Stopped;
        if(autoplay) start(offset);
        else notify("Decoded");
        return;
    }
    boundaries.append(format.durationForBytes(pcm.buffer().size())/1000);
    auto *decoder=reader=new QAudioDecoder(this);
    auto *data=new QBuffer(decoder);
    const auto clip=queue.takeFirst();
    const auto firstByte=pcm.buffer().size();
    qint64 frames=0;
    if(clip.startsWith("OggS")){
        try {frames=personal::frames(clip);}
        catch(const std::runtime_error &) {} // Other decoder-supported media use their own clock.
    }
    data->setData(clip);
    data->open(QIODevice::ReadOnly);
    decoder->setSourceDevice(data);
    decoder->setAudioFormat(format);
    const auto stamp=revision;
    connect(decoder,&QAudioDecoder::bufferReady,this,[this,decoder,stamp]{
        if(stamp!=revision || decoder!=reader) return;
        const auto block=decoder->read();
        if(!block.isValid() || block.format()!=format) return fail("Unsupported audio format");
        pcm.buffer().append(block.constData<char>(),block.byteCount());
    });
    connect(decoder,&QAudioDecoder::finished,this,[this,decoder,stamp,firstByte,frames]{
        if(stamp!=revision || decoder!=reader) return;
        // The game schedules the next clip by its 48 kHz Vorbis granule.
        // Some Qt decoders stop up to 128 source frames early. Restore only
        // that small interval, after conversion to the device's timebase.
        const auto bytes=pcm.buffer().size()-firstByte;
        if(bytes<=0) return fail("The recording contained no playable audio.");
        if(frames>0){
            const double scale=format.sampleRate()/48000.;
            const double missing=frames*scale-format.framesForBytes(bytes);
            // Rate conversion can also leave 16 frames at the lower
            // sample rate in the filter. Allow one frame for rounding.
            const auto filter=scale==1. ? 0. : std::ceil(16*std::max(1.,scale))+1;
            if(missing>=.5 && missing<=std::ceil(128*scale)+filter)
                pcm.buffer().append(format.bytesForFrames(qRound64(missing)),
                                    format.sampleFormat()==QAudioFormat::UInt8 ? char(128) : char(0));
        }
        reader=nullptr;
        decoder->deleteLater();
        next();
    });
    connect(decoder,qOverload<QAudioDecoder::Error>(&QAudioDecoder::error),this,[this,decoder,stamp](auto){
        if(stamp==revision && reader==decoder) fail("Cannot decode Ogg · "+decoder->errorString());
    });
    decoder->start();
}

qint64 Transport::duration() const { return format.durationForBytes(pcm.size())/1000; }
qint64 Transport::position() const {
    return qMin(duration(),offset+(speaker ? speaker->processedUSecs()/1000 : 0));
}
void Transport::start(qint64 ms) {
    const auto device=QMediaDevices::defaultAudioOutput();
    if(device.isNull()) return fail("Choose an audio output in system settings and try Play again.");
    // A device can change between decoding, a manual seek and playback.
    const auto preferred=device.preferredFormat();
    if(!device.isFormatSupported(format)) {
        if(!original.isEmpty() && preferred.isValid() && preferred!=format)
            return prepare(original,preferred,true,ms);
        return fail("Could not open this audio output. Check the default device.");
    }
    stop();
    offset=qBound<qint64>(0,ms,duration());
    pcm.open(QIODevice::ReadOnly);
    pcm.seek(format.bytesForDuration(offset*1000));
    auto *output=speaker=new QAudioSink(device,format,this);
    const auto stamp=revision;
    connect(output,&QAudioSink::stateChanged,this,[this,stamp](auto s){
        if (stamp!=revision || !speaker) return;
        if (s==QtAudio::IdleState && pcm.atEnd()) {
            if (loop && state==Playing) start(0);
            else stop();
        }
        else if (s==QtAudio::StoppedState && speaker->error()!=QtAudio::NoError)
            fail("Check your audio output");
    },Qt::QueuedConnection);
    state=Playing;
    if(silentTest) output->setVolume(0);
    output->start(&pcm);
    if(output->error()==QtAudio::NoError) notify("Playing");
    else fail("Audio output unavailable. Check the default device.");
}
// Inject zeroes for the optional output-device test without changing any mixer setting.
void Transport::testSilence() {
    clear();
    const auto preferred=QMediaDevices::defaultAudioOutput().preferredFormat();
    if(preferred.isValid()) format=preferred;
    pcm.setData(QByteArray(format.bytesForDuration(850000), '\0'));
    play();
}
void Transport::play() {
    if (state==Loading) stop();
    else if(state==Playing) {
        // Bookmark decoded PCM and release the device while it is still running.
        // A profile change or device removal must never reset a suspended sink.
        const qint64 bookmark=position();
        stop();
        offset=bookmark;
        state=Paused;
        notify("Paused");
    } else if (prepared()) start(offset>=duration()?0:offset);
}
void Transport::seek(qint64 ms) {
    if (!prepared()) return;
    ms=qBound<qint64>(0,ms,duration());
    if(state==Playing) start(ms);
    else if(state==Paused) {
        offset=ms;
        notify("Paused");
    } else {
        stop();
        offset=ms;
    }
}
}
