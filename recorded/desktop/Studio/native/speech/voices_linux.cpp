#include "voices.h"
#include "studio_verify.h"

#include <QFile>
#include <QFileInfo>
#include <QLibrary>

namespace dm::installed {
namespace {
// The public prefix of espeak_VOICE. Link at runtime so a missing eSpeak
// package doesn't prevent using FFmpeg's Flite voices.
struct Descriptor {
    const char *name, *languages, *identifier;
};
class Espeak final : public System {
    QLibrary lib{"libespeak-ng.so.1"};
    template<class F> F symbol(const char *name)
    {
        const auto fp = lib.resolve(name);
        if (!fp) throw std::runtime_error("eSpeak NG installation incomplete.");
        return reinterpret_cast<F>(fp);
    }
    using Callback = int (*)(short *, int, void *);
    static constexpr auto missing = "eSpeak NG voice data unavailable.";
    const int rate;
    struct Capture {
        QByteArray pcm;
        qsizetype max;
        bool overflow = false;
    };
    // AUDIO_OUTPUT_SYNCHRONOUS invokes the callback on this thread.
    static inline thread_local Capture *active = nullptr;
    static int collect(short *buffer, int count, void *)
    {
        if (!active) return 1;
        if (!buffer || count <= 0) return 0;
        const qsizetype bytes = qsizetype(count) * 2;
        if (bytes > active->max - active->pcm.size()) {
            active->overflow = true;
            return 1;
        }
        active->pcm.append(reinterpret_cast<const char *>(buffer), bytes);
        return 0;
    }
    bool select(const QByteArray &id)
    {
        return symbol<int (*)(const char *)>("espeak_SetVoiceByName")(id.constData()) == 0;
    }
    QByteArray render(const QByteArray &voice, const QString &text)
    {
        if (!select(voice)) throw std::runtime_error("eSpeak NG could not select this voice.");
        symbol<int (*)(int,int,int)>("espeak_SetParameter")(2, 78, 0);
        symbol<void (*)(Callback)>("espeak_SetSynthCallback")(collect);
        const auto synth = symbol<int (*)(const void *, size_t, unsigned, int, unsigned, unsigned,
                                          unsigned *, void *)>("espeak_Synth");
        auto data = text.toUtf8();
        Capture capture{{}, qsizetype(rate) * 364 * 2};
        active = &capture;
        const int status = synth(data.constData(), data.size()+1, 0, 1, 0, 1, nullptr, nullptr);
        active = nullptr;
        if (status || capture.overflow || capture.pcm.isEmpty())
            throw std::runtime_error("Choose a shorter line with speakable text.");
        return studio_verify::monoWav(capture.pcm, rate);
    }
public:
    Espeak() : rate(symbol<int (*)(int,int,const char *,int)>("espeak_Initialize")(2,0,nullptr,0x8000))
    {
        if (rate <= 0) throw std::runtime_error(missing);
    }
    ~Espeak() override
    {
        if (auto end = lib.resolve("espeak_Terminate")) reinterpret_cast<int (*)()>(end)();
    }
    Voices voices() override
    {
        Voices out;
        auto append = [&](const QByteArray &id, const QString &caption) {
            out.append(Voice{"espeak/" + QString::fromUtf8(id), "eSpeak NG · " + caption,
                             [this,id](const QString &text){ return render(id,text); }});
        };
        auto list = symbol<const Descriptor **(*)(const Descriptor *)>("espeak_ListVoices")(nullptr);
        for (; list && *list; ++list) {
            const auto &v = **list;
            if (!v.name || !*v.name || !v.languages || !*v.languages || !v.identifier ||
                !*v.identifier || QByteArrayView(v.identifier).startsWith("mb/")) continue;
            append(v.name, QString::fromUtf8(v.name) + " (" + QString::fromUtf8(v.languages+1) + ")");
        }
        const char *root = nullptr;
        symbol<const char *(*)(const char **)>("espeak_Info")(&root);
        if (root) {
            const auto dir = QFile::decodeName(root) + "/voices/!v/";
            struct Variant { const char *name, *label; };
            for (auto [name,label] : {Variant{"klatt","Klatt formant"}, Variant{"robosoft","RoboSoft"},
                                     Variant{"robosoft3","RoboSoft 3"}}) {
                const auto id = QByteArray("en-us+") + name;
                if (QFileInfo(dir + name).isFile() && select(id))
                    append(id, QString::fromLatin1(label) + " (en-us)");
            }
        }
        return out;
    }
};
}
std::unique_ptr<System> openSystem() { return std::make_unique<Espeak>(); }
} // namespace dm::installed
