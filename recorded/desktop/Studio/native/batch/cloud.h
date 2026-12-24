#pragma once

#include "assembly.h"

#include <QList>
#include <QPair>
#include <QUrl>

namespace dm::speech {

using CloudHeaders = QList<QPair<QByteArray, QByteArray>>;

struct CloudHttpRequest {
    QUrl url;
    QByteArray method;
    CloudHeaders headers;
    QByteArray body;
    int timeoutMs = 150000;
};

struct CloudHttpResponse {
    int status = 0;
    QString reason;
    CloudHeaders headers;
    QByteArray body;
    // If the connection failed with no usable HTTP response, leave status 0.
    bool timedOut = false;
    bool exceededLimit = false;
};

struct CloudAdapters {
    std::function<CloudHttpResponse(const CloudHttpRequest &)> exchange;
    NormalizeLine normalize;
    // The host resolves/signs an explicitly selected Polly profile in memory.
    // It owns credential lookup, keeps the fixed origin, and may not retry.
    std::function<CloudHttpResponse(const CloudHttpRequest &, const QString &profile)> signedPolly;
    // Return bytes for the pinned project reference. The recorder verifies them.
    std::function<QByteArray(const QJsonObject &reference)> readReference;
};

// Blocking. Run in a host worker and supply credentials only from its session.
// A catalog test never includes speech. Generating requires confirmed=true.
QJsonObject cloud(const QJsonObject &request);
QJsonObject cloud(const QJsonObject &request, const CloudAdapters &adapters);

// The caller holds the exclusive take and the already reserved budget.
// Production sample uploads use the same registered profile and transcript as local speech.
// An existing receipt suppresses any send. A failed or ambiguous send throws.
QJsonObject recordCloud(const SpeechRequest &item, const QJsonObject &spec,
                        const QString &token, const QString &tempo);
QJsonObject recordCloud(const SpeechRequest &item, const QJsonObject &spec,
                        const QString &token, const QString &tempo, const CloudAdapters &adapters);

} // namespace dm::speech
