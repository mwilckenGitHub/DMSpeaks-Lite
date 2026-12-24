#pragma once
#include <QJsonObject>

namespace dm::speech {
QByteArray checkedProjectReference(const QJsonObject &ref);
QJsonObject localSpeech(const QJsonObject &request);
}

#ifdef DM_LOCAL_SPEECH_INTERNAL
#include "normalize.h"
namespace dm::speech::local_detail {
// Private seam for in-memory protocol tests. Never selected by request fields.
struct CatalogRefused {};
struct Reply {
    QByteArray body;
    QByteArray marks = "[]";
    int status = 200;
    bool truncated = false;
    QByteArray editMode;
};
struct Dependencies {
    std::function<Reply(const QString &, const QByteArray &, int)> send;
    std::function<QByteArray(const QString &, qint64)> read;
    std::function<bool(const QString &)> exists;
    std::function<QString(const QString &, const std::function<void()> &)> lease;
    decltype(&normalizeLine) normalize;
    std::function<QJsonObject(const QJsonObject &)> inventory;
};
QByteArray checkedProjectReference(const QJsonObject &ref, const Dependencies &io);
QJsonObject handle(QJsonObject request, const Dependencies &io);
}
#endif
