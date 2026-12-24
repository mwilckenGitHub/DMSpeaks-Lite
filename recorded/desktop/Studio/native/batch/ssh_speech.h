#pragma once
#include <QJsonObject>

namespace dm::speech {
QJsonObject sshSpeech(const QJsonObject &p);
}

#ifdef DM_SSH_SPEECH_INTERNAL
#include <QByteArray>
#include <QStringList>
#include <functional>

namespace dm::speech::ssh_detail {
// Only native tests can replace the transport. No JSON field selects it.
struct Call {
    QStringList arguments;
    QByteArray input;
    int timeoutMs;
    qsizetype outputLimit;
    qsizetype errorLimit;
};
struct Result {
    enum State { Finished, StartFailed, TimedOut, Overflow, Interrupted } state = Finished;
    int exitCode = 0;
    QByteArray output;
    qsizetype errorBytes = 0;
};
using Transport = std::function<Result(const Call &)>;
QJsonObject run(const QJsonObject &p, const Transport &transport);
}
#endif
