// Use the companion's bounded ZIP reader. Never execute the add-on or its Lua.
#include "../companion/library.h"
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDirIterator>
#include <QTemporaryDir>
#include <QFileInfo>
#include <QLockFile>
#include <QSet>
#include <QDebug>
#include <stdexcept>
#ifdef Q_OS_WIN
#include <windows.h>
#include <tlhelp32.h>
#endif

namespace lite {
namespace {
const QString addon = QStringLiteral("DMSpeaksLiteQuest");
const QByteArray packDigest = "7bbaa528607654f8b244ec87fcdc750431997b1f4c4a6a0423f5f156e983f7f6";
void check(bool ok, const char *why) { if (!ok) throw std::runtime_error(why); }

bool link(const QString &path) {
#ifdef Q_OS_WIN
    DWORD attr = GetFileAttributesW(reinterpret_cast<LPCWSTR>(QDir::toNativeSeparators(path).utf16()));
    if (attr != INVALID_FILE_ATTRIBUTES) return (attr & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
    DWORD err = GetLastError();
    return err != ERROR_FILE_NOT_FOUND && err != ERROR_PATH_NOT_FOUND;
#else
    return QFileInfo(path).isSymLink();
#endif
}

bool playing(const QString &root) {
#ifdef Q_OS_WIN
    HANDLE h = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    check(h != INVALID_HANDLE_VALUE, "Close WoW and retry.");
    PROCESSENTRY32W e{};
    e.dwSize = sizeof(e);
    bool busy = false;
    for (BOOL more=Process32FirstW(h,&e); more; more=Process32NextW(h,&e)) {
        QString name = QString::fromWCharArray(e.szExeFile).toLower();
        if (name!="wow.exe" && name!="wowclassic.exe" && name!="wow-64.exe") continue;
        HANDLE process=OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,FALSE,e.th32ProcessID);
        if (!process) { busy=true; break; }
        WCHAR exe[32768];
        DWORD length=32768;
        bool known=QueryFullProcessImageNameW(process,0,exe,&length);
        CloseHandle(process);
        busy=!known || QFileInfo(QString::fromWCharArray(exe,length)).canonicalPath().compare(root,Qt::CaseInsensitive)==0;
        if (busy) break;
    }
    CloseHandle(h);
    return busy;
#else
    Q_UNUSED(root)
    return false;
#endif
}

QByteArray digest(QFile &f) {
    QCryptographicHash hash(QCryptographicHash::Sha256);
    check(f.seek(0) && hash.addData(&f) && !f.error(), "Could not read recording pack.");
    return hash.result().toHex();
}
// Recognize the original beta 4 and 5 release files, including the sync overlay.
// Do not treat personal infills or other edited files as stock recordings.
bool originalStock(const QString &folder,const QString &name) {
    static const QHash<QString,QByteArray> pins{
        {"Recordings/3133-1.ogg","504968e0b90baff3f21646922f6716f2cd55a094f5b3757f007bb5a2de4a4d50"},
        {"Recordings/3134-1.ogg","1b7c27e48b521d204c8bc86e985af0a00a1ee69f447ab3e7971131eafa594aaf"},
        {"Recordings/3134-2.ogg","cd204aab2ab760d3954e92870e62ec509719a92a72220e571f4dc6e025068aba"},
        {"Recordings/3134-8.ogg","7bfe98318ac725c7d517cedf2098ea65e81a80c996e4eeadb1c50555d1f2e735"},
        {"Recordings/3134-3.ogg","8d1b421f5b73ba2e0c822c0d8e00a07bbcbd7b6854386d867c8e3ac70d4f8335"},
        {"Recordings/3134-4.ogg","40893c03697d52a016e53c58b30d085a0df1d88fdd0c6d1a6ea6a4b98acfba54"},
        {"Recordings/3134-5.ogg","dc3497f576b8391299501e0a1d527c7a3d16bd7d663539563cb7e4102d7544ef"},
        {"Recordings/3134-6.ogg","12bc7d50f55b94ae1c1cdc36d344d6501ff32cd08ed7220fc45d765a6045895f"},
        {"Recordings/3134-7.ogg","d1ebc348feb320a94097d4f65ee7348e4759f402a00f601a2d72493117914691"},
        {"DMSpeaksLiteQuest.toc","1acb62630631ed4e2242a74adf428afa918c197c1c9dbd04fe816428e6d3ed81"},
        {"Catalog.lua","554026416c35f3e105f8a73c42b15cbe97701d22b98d64e77770564faee6dd0a"},
    };
    static const QMultiHash<QString,QByteArray> priorPins{
        {"DMSpeaksLiteQuest.toc","3c3b30b4e39b17a260a44b17b14f3da3903264a86c2f85be418145a9d9cf7bd5"},
        {"Speech.lua","b04a27e8fdcf33ee9e851f45373f765f7fb9575954064be006bf78454443f78e"},
        {"Panel.lua","9831af6312a9eeeebf5070ddd85a20b0a62665e641b2bde38f818a4dd30b7b1a"},
        {"Panel.lua","5bc698b2daf411b08869b004c0f532f80e7d8906eb3d8377a138ed40858a128e"},
        {"Panel.lua","bc686ddb9e5bed333be260109fedca72e41d2e91f7bb85bab6a4549e0e87b87e"},
        {"Panel.lua","62fb3039ba8acf4bc8ededd4d349ceb2a3bd3596ac5f6ba4c73a33cb1e7c65eb"}
    };
    if (!pins.contains(name) && !priorPins.contains(name)) return false;
    QFile prior(folder+"/"+name);
    return !link(prior.fileName()) && QFileInfo(prior).isFile() && prior.size()<=8388608 &&
           prior.open(QIODevice::ReadOnly) && [&] {
               const auto sha=digest(prior);
               return sha==pins.value(name) || priorPins.contains(name,sha);
           }();
}
bool identical(const QString &name, const QByteArray &bytes) {
    QFile f(name);
    return !link(name) && QFileInfo(name).isFile() && f.size()==bytes.size() &&
           f.open(QIODevice::ReadOnly) && f.readAll()==bytes && !f.error();
}
}

struct PackInstaller {
    static int run(const QString &command, const QString &game, const QString &source) {
        if (command=="check-pack") {
            QFile archive(source);
            return archive.open(QIODevice::ReadOnly) && digest(archive)==packDigest ? 0 : 1;
        }
        const bool remove=command=="remove";
        check(remove || command=="install" || command=="verify", "Unexpected operation.");
        check(QDir::isAbsolutePath(game) && !link(game), "Select the actual WoW game folder.");
        const QString base=QFileInfo(game).canonicalFilePath();
        check(!base.isEmpty() && !QDir(base).isRoot(), "Missing game folder.");
        const QString ui=base+"/Interface", dest=ui+"/AddOns";
        const QStringList roots={addon,addon+"Quests",addon+"Gossip",addon+"World",addon+"Names",addon+"Status"};
        check(!link(ui) && !link(dest), "Select a game folder without linked add-on folders.");
        bool any=false;
        for(const auto &name:roots) {
            QString path=dest+"/"+name;
            check(!link(path) && (!QFileInfo::exists(path) || QFileInfo(path).isDir()),"Invalid add-on directory.");
            any=any || QDir(path).exists();
        }
        if(remove && !any) return 0;
        check(QFileInfo(base+"/Wow.exe").isFile() || QFileInfo(base+"/WowClassic.exe").isFile() ||
              QFileInfo(base+"/Wow-64.exe").isFile(), "Select the folder containing Wow.exe or WowClassic.exe.");
        if(playing(base)) return 8;
        Library pack(source);
        check(digest(pack.file)==packDigest && pack.members.size()==9022, "This installer requires the matching infill preview pack.");
        if(command=="install") check(QDir().mkpath(dest), "Cannot write to Interface/AddOns.");
        QLockFile lock(ui+"/.DMSpeaksLiteQuest.lock");
        check(lock.tryLock(), "Another setup is active or the folder is read only.");
        QTemporaryDir work(ui+"/.DMSpeaks-install-XXXXXX");
        check(work.isValid(), "Cannot create staging area.");
        QHash<QString,QSet<QString>> entries;
        QSet<QString> preserve;
        const bool install=command=="install";
        // Setup holds the previous installation in old/ until the swap commits.
        // Only authenticated beta 6 bytes may retire without a backup. Unknown
        // packs, personal clips, additions and edits keep the normal protection.
        std::unique_ptr<Library> previous;
        if(install && any) {
            const auto path=QFileInfo(source).dir().absoluteFilePath("../old/DMSpeaks-WoW.zip");
            try {
                if(!link(path) && QFileInfo(path).size()==864877258) {
                    auto candidate=std::make_unique<Library>(path);
                    if(digest(candidate->file)=="01fa5ec59ba81368e5202e0c7be73cd0702325ab3bfda47ac7c512c77e9464b0")
                        previous=std::move(candidate);
                }
            } catch(const std::exception &) { /* retain a changed tree */ }
        }
        auto priorFile=[&](const QString &file,const QString &key) {
            const auto member=key.toUtf8();
            return previous && previous->members.contains(member) && identical(file,previous->member(member));
        };
        if(install) for(const auto &root:roots)
            check(QDir().mkpath(work.path()+"/"+root+(root==addon?"/Recordings":"")),"Cannot stage game files.");
        for(auto it=pack.members.cbegin();it!=pack.members.cend();++it) {
            const auto key=QString::fromUtf8(it.key());
            const auto root=key.section('/',0,0), name=key.section('/',1);
            check(roots.contains(root) && !name.isEmpty() && !name.contains("..") &&
                  !name.contains(':') && !name.contains('\\') &&
                  (!name.contains('/') || (root==addon && name.startsWith("Recordings/") &&
                   name.count('/')==1 && name.endsWith(".ogg"))), "Unexpected game file.");
            entries[root].insert(name);
            const auto data=pack.member(it.key());
            if(install) {
                QFile file(work.path()+"/"+key);
                check(file.open(QIODevice::NewOnly|QIODevice::WriteOnly) && file.write(data)==data.size() &&
                      file.flush(), "Insufficient disk space or cannot write game files.");
            }
            const auto live=dest+"/"+root;
            const auto full=live+"/"+name;
            if(link(full) || (root==addon && link(live+"/Recordings"))) {
                preserve.insert(root);
            } else if(QFileInfo::exists(full)) {
                if(!identical(full,data) && !priorFile(full,key) && !(install && root==addon && originalStock(live,name))) preserve.insert(root);
            } else if(command=="verify") return 9;
        }
        for(const auto &root:roots) {
            const auto live=dest+"/"+root;
            check(entries.value(root).contains(root+".toc"),"Missing module manifest.");
            if(!QDir(live).exists()) continue;
            QDirIterator it(live,QDir::AllEntries|QDir::NoDotAndDotDot|QDir::Hidden|QDir::System,QDirIterator::Subdirectories);
            while(it.hasNext()) {
                const QString entry=it.next(), name=entry.mid(live.size()+1);
                // A retired numbered choice is absent from the new ZIP. Include
                // it in post-commit cleanup only after an exact prior-stock match.
                if(it.fileInfo().isFile() && !link(entry) && !entries[root].contains(name)
                   && priorFile(entry,root+"/"+name)) entries[root].insert(name);
                if(link(entry) || (it.fileInfo().isDir() ? !(root==addon && name=="Recordings") :
                         !entries[root].contains(name))) {
                    preserve.insert(root);
                    break;
                }
            }
        }
        if(command=="verify") return preserve.isEmpty()?0:9;
        if(playing(base)) return 8;
        // Keep originals outside disposable staging until ALL six renames commit.
        QDir dir;
        QMap<QString,QString> old;
        QStringList moved,installed;
        const QString backup=ui+"/DMSpeaks-backup-"+QFileInfo(work.path()).fileName().right(6);
        auto rollback=[&](){
            bool ok=true;
            while(!installed.isEmpty()) {
                const auto root=installed.takeLast();
                if(!dir.rename(dest+"/"+root,work.path()+"/"+root)) ok=false;
            }
            while(!moved.isEmpty()) {
                const auto root=moved.takeLast();
                if(!dir.rename(old[root],dest+"/"+root)) ok=false;
            }
            return ok?1:10;
        };
        for(const auto &root:roots) {
            const auto live=dest+"/"+root;
            if(!QFileInfo::exists(live)) continue;
            old[root]=backup+(root==addon?QString{}:"-"+root);
            if(link(live) || !dir.rename(live,old[root])) return rollback();
            moved.append(root);
        }
        if(install) for(const auto &root:roots) {
            if(!dir.rename(work.path()+"/"+root,dest+"/"+root)) return rollback();
            installed.append(root);
        }
        bool kept=false;
        for(const auto &root:moved) {
            const auto path=old[root];
            if(!preserve.contains(root) && !link(path) && !link(path+"/Recordings")) {
                for(const auto &name:entries[root]) QFile::remove(path+"/"+name);
                if(root==addon) dir.rmdir(path+"/Recordings");
                dir.rmdir(path);
            }
            if(QFileInfo::exists(path)) {
                qInfo().noquote()<<"Preserved modified add-on in"<<path;
                kept=true;
            }
        }
        return kept?2:0;
    }
};
}

int main(int argc,char **argv) {
    QCoreApplication app(argc,argv);
    auto args=app.arguments();
    if(args.size()!=4) return 1;
    try { return lite::PackInstaller::run(args[1],args[2],args[3]); }
    catch(const std::exception &e){qCritical()<<e.what();return 1;}
}
