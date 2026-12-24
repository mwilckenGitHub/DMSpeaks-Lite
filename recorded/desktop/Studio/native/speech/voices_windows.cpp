#include "voices.h"
#include "studio_verify.h"

#include <windows.h>
#include <sapi.h>
#include <memory>
#include <QSet>
#include <utility>

namespace dm::installed {
namespace {
void check(HRESULT hr)
{
    if (FAILED(hr)) throw std::runtime_error("Windows speech is unavailable. Check your installed voices.");
}
template<class T> struct Release {
    void operator()(T *obj) const { obj->Release(); }
};
template<class T> using Ptr = std::unique_ptr<T, Release<T>>;
template<class T> Ptr<T> create(REFCLSID cls, REFIID iid)
{
    T *ptr = nullptr;
    check(CoCreateInstance(cls, nullptr, CLSCTX_INPROC_SERVER, iid, reinterpret_cast<void **>(&ptr)));
    return Ptr<T>(ptr);
}
QString property(ISpDataKey *key, LPCWSTR name)
{
    LPWSTR raw = nullptr;
    check(key->GetStringValue(name, &raw));
    std::unique_ptr<WCHAR, decltype(&CoTaskMemFree)> value(raw, CoTaskMemFree);
    return QString::fromWCharArray(raw);
}
QByteArray speak(ISpObjectToken *token, const QString &line)
{
    IStream *raw = nullptr;
    check(CreateStreamOnHGlobal(nullptr, TRUE, &raw));
    Ptr<IStream> pcm(raw);
    auto stream = create<ISpStream>(CLSID_SpStream, IID_ISpStream);
    WAVEFORMATEX format{WAVE_FORMAT_PCM,1,22050,44100,2,16,0};
    // MinGW 13 declares SPDFID_WaveFormatEx without exporting it in libsapi.
    // This is SAPI.SpAudioFormat.Guid for PCM, also used by System.Speech.
    constexpr GUID waveFormat{0xc31adbae,0x527f,0x4ff5,{0xa2,0x30,0xf6,0x2b,0xb6,0x1f,0xf7,0x0c}};
    check(stream->SetBaseStream(pcm.get(), waveFormat, &format));
    auto synth = create<ISpVoice>(CLSID_SpVoice, IID_ISpVoice);
    check(synth->SetVoice(token));
    check(synth->SetOutput(stream.get(), FALSE));
    check(synth->Speak(reinterpret_cast<LPCWSTR>(line.utf16()), SPF_IS_NOT_XML, nullptr));
    synth.reset();
    STATSTG info{};
    check(pcm->Stat(&info, STATFLAG_NONAME));
    const auto n = info.cbSize.QuadPart;
    if (!n || n > 44100U * 365) throw std::runtime_error("Choose a shorter line with speakable text.");
    check(pcm->Seek(LARGE_INTEGER{}, STREAM_SEEK_SET, nullptr));
    QByteArray data(qsizetype(n), Qt::Uninitialized);
    ULONG count = 0;
    check(pcm->Read(data.data(), ULONG(n), &count));
    if (count != n) throw std::runtime_error("Incomplete Windows audio.");
    return studio_verify::monoWav(data, format.nSamplesPerSec);
}

class Sapi final : public System {
public:
    Sapi() { check(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)); }
    ~Sapi() override { CoUninitialize(); }
    Voices voices() override
    {
        auto category = create<ISpObjectTokenCategory>(CLSID_SpObjectTokenCategory, IID_ISpObjectTokenCategory);
        check(category->SetId(SPCAT_VOICES, FALSE));
        IEnumSpObjectTokens *list = nullptr;
        check(category->EnumTokens(nullptr, nullptr, &list));
        Ptr<IEnumSpObjectTokens> entries(list);
        Voices result;
        ISpObjectToken *raw = nullptr;
        for (;;) {
            const auto status = entries->Next(1, &raw, nullptr);
            if (status == S_FALSE) break;
            check(status);
            std::shared_ptr<ISpObjectToken> token(raw, Release<ISpObjectToken>{});
            try {
                LPWSTR key = nullptr;
                check(token->GetId(&key));
                std::unique_ptr<WCHAR, decltype(&CoTaskMemFree)> path(key, CoTaskMemFree);
                // The saved System.Speech VoiceInfo.Id is the leaf of the SAPI key.
                const QString id = QString::fromWCharArray(key).section(u'\\', -1);
                ISpDataKey *attrs = nullptr;
                check(token->OpenKey(L"Attributes", &attrs));
                Ptr<ISpDataKey> meta(attrs);
                const auto code = property(attrs, L"Language").section(u';',0,0).toUInt(nullptr,16);
                WCHAR culture[LOCALE_NAME_MAX_LENGTH]{};
                if (!code || !LCIDToLocaleName(code, culture, LOCALE_NAME_MAX_LENGTH, 0)) continue;
                const QString label = property(attrs, L"Name") + " (" + QString::fromWCharArray(culture) + ")";
                result.append(Voice{"sapi/" + id, "Windows · " + label,
                                    [token](const QString &text){return speak(token.get(), text);}});
            } catch (const std::runtime_error &) {
                // An incomplete registry entry must not hide other installed voices.
            }
        }
        // Only expose unambiguous legacy VoiceInfo IDs.
        QSet<QString> ids, duplicates;
        for (const auto &v : std::as_const(result)) {
            if (ids.contains(v.id)) duplicates.insert(v.id);
            ids.insert(v.id);
        }
        result.removeIf([&](const Voice &v){return duplicates.contains(v.id);});
        return result;
    }
};
}
std::unique_ptr<System> openSystem() { return std::make_unique<Sapi>(); }
} // namespace dm::installed
