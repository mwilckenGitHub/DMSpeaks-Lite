#pragma once
#include "library.h"
#include "name_connections.h"
#include "profiles.h"
#include <QElapsedTimer>
#include <QLockFile>
#include <QMap>
#include <QTimer>
#include <memory>

namespace lite {
QString namePhrase(const Line &,int index);
struct FetchPlan {
    enum Scope {Selected, SpeakerLines, Starting, Nearby, All, Playback};
    struct Item {QString phrase, text, key, line, npc, voice, pin, transcript, lookup, pronunciation; int slot=0, occurrence=0;};
    static QString recordedVoice(const Line &);
    static QString binding(const Line &);
    static FetchPlan build(const QList<Line>&,const Line &,const Character &,const VoiceRoute &,
                           QString voice,QString pronunciation,Scope,const QHash<QString,QString> &bindings,
                           bool unlocated=false);
    int unmatched=0, unlocated=0;
    QString issue,identity,providerKey;
    QString owner,npc,profile,voice;
    QList<Item> requests;
    // Explicit slots use clip numbers. Recovered lines use 1-based occurrence
    // numbers until every phrase has been rendered into the target clip.
    QMap<QString,QMap<int,int>> placements;
    static FetchPlan make(const QList<Line>&, const Line &,const Character &,
                          const VoiceRoute &,QString voice,QString pronunciation,bool includeNpc);
};
class FetchQueue : public QObject {
public:
    enum State {Idle, Running, Pausing, Paused, Stopping, Stopped, Complete, Held};
    using Send=std::function<void(NameConnections::Choice,NameConnections::Completion)>;
    FetchQueue(QString root,Send send,QObject *parent=nullptr);
    using Saved=QHash<QString,QHash<int,QByteArray>>;
    static Saved playback(const QString &root,const QList<Line> &lines,const Character &player,
                          const QList<VoiceRoute> &routes);
    void check(const FetchPlan &);
    void scan(FetchPlan);
    bool scanning() const {return reading;}
    bool saved(int index) const {return ready.contains(index);}
    bool completeLine(const QString &) const;
    bool selectPlayback(const QString &line) const;
    int estimateSeconds() const;
    QString speakerNow() const;
    void start();
    void pause();
    void stop();
    bool active() const {return state==Running || state==Pausing || state==Stopping;}
    int covered() const;
    int pending() const {return plan.requests.size()-ready.size();}
    QHash<int,QByteArray> phrases(const QString &line) const;
    FetchPlan plan;
    State state=Idle;
    QString detail;
    int uncertain=0;
    int rejectedStatus(int index) const;
    qint64 waitSeconds() const;
    bool hasRejections() const {return !rejected.isEmpty();}
    int elapsed() const;
    std::function<void()> changed;
    std::function<bool()> stillCurrent;
private:
    QString root;
    Send send;
    std::unique_ptr<QLockFile> lease;
    QMap<int,QByteArray> ready;
    QElapsedTimer timer;
    QTimer next;
    int current=-1;
    quint64 generation=0;
    QString path(int index) const;
    struct Snapshot {
        QMap<int,QByteArray> ready,rejected;
        int uncertain=0,backoff=0;
        qint64 retryAt=0;
    };
    QMap<int,QByteArray> rejected;
    int backoff=0;
    qint64 retryAt=0;
    void remember(Snapshot cache);
    bool reserve(int index);
    void decline(int index,const NameConnections::Failure &failure);
    bool reading=false;
    QElapsedTimer service;
    int averageMs=0;
    static Snapshot snapshot(const QString &,const FetchPlan &);
    void acceptCache(Snapshot);
    void launch(Snapshot);
    void load(FetchPlan,bool);
    bool background=false;
    void pump();
    void finish(State,const QString &);
    void receive(quint64 ticket,int index,QByteArray wav,NameConnections::Failure failure);
};
}
