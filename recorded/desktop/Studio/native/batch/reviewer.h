#pragma once
#include <QJsonObject>
#include <QMap>
#include <QUrl>
#include <QStringList>
#include <functional>
#include <memory>
namespace dm::review {
// Measurements for 24 kHz mono signed 16-bit little-endian reviewer input.
QJsonObject measurePcm(const QByteArray &pcm);
QJsonValue clipTranscript(const QString &directory, const QJsonObject &manifest,
                          const QJsonObject &clip);
struct Call {
    // A present but empty object still selects POST.
    void setJson(const QJsonObject *payload);
    QUrl url;
    QByteArray method, body;
    QMap<QByteArray,QByteArray> headers;
    QStringList ssh;
    int timeoutSeconds = 85;
    int readLimit = 1048577;
};
struct Reply {
    enum Failure { None, Connection, Startup, Tunnel } failure = None;
    int status = 200;
    QByteArray data, diagnostics;
    bool expired = false;
    int exitCode = -1;
};
// Host-only capabilities. No adapter or privileged option comes from project JSON.
struct Host {
    QJsonObject profiles;
    std::function<Reply(const Call&)> exchange;
    std::function<std::shared_ptr<void>(QString)> acquire;
    std::function<void(int)> waitMs;
    std::function<QJsonObject(const QJsonObject&)> facts;
    std::function<QJsonObject(const QString&)> spark; // null QString = residency check
};
QJsonObject handle(const QJsonObject &request, const Host &host);
QJsonObject handle(const QJsonObject &request);
} // namespace dm::review
