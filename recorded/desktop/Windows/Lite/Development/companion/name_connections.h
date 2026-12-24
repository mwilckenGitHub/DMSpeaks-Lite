#pragma once
#include <QJsonObject>
#include <QObject>
#include <QStringList>
#include <functional>
#include <memory>

class QWidget;
namespace lite {
struct VoiceRoute {
    QString label, profile, identity, method, engine;
    bool inpaint=false;
    QString installedVoice;
    bool nativeFish() const {return engine=="fish_omni" && (method=="local" || method=="ssh");}
    bool installed() const {return engine=="installed" && method=="local";}
    bool usesBindings() const {return !identity.isEmpty() && !nativeFish() && !installed();}
};
// The desktop, never the add-on or the roster file, owns speech credentials.
class NameConnections final : public QObject {
public:
    explicit NameConnections(QString settingsPath, QWidget *parent);
    ~NameConnections() override;
    QList<VoiceRoute> routes() const;
    QString activeProfile() const;
    // Save and use commits immediately. Closing the editor alone changes no selection.
    bool edit(QWidget *parent);
    struct Choice {
        enum Action { Cancel, Reset, Preview } action = Cancel;
        QString text, voice, style, profile, pin, transcript;
        QString line, pronunciation;
        int slot=0, occurrence=0;
        QJsonObject edit;
        QString contextDigest;
    };
    Choice choose(QWidget *parent, const QString &name, const QJsonObject &installed,
                  const QStringList &phrases);
    struct Failure {
        QString message;
        int rejectedStatus=0;
        qint64 retrySeconds=0;
        bool unsent=false, rejectedEdit=false;
    };
    using Completion = std::function<void(QByteArray, Failure)>;
    void preview(const Choice &choice, Completion done);
private:
    struct Data;
    std::unique_ptr<Data> d;
};
void checkConnections(const QString &folder, const QString &screenshot);
}
