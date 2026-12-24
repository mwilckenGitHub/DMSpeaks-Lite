#pragma once
#include <QJsonObject>
#include <QJsonValue>
#include <QList>
#include <QPair>
#include <QByteArray>
#include <QString>
#include <QStringView>

namespace dm::speech {

// Port studio_speech.py reported_concurrency (lines 71-82).
// Returns QJsonObject with "maximum" (int) and optional "current" (int).
// Returns empty QJsonObject for unknown engine, missing maximum, or maximum==0.
QJsonObject reportedConcurrency(QStringView engine,
                                 const QList<QPair<QByteArray, QByteArray>>& headers);

// Port studio_speech.py port (lines 84-86).
// Throws std::invalid_argument("Invalid service port.") if port is not
// an integer in [1, 65535]. Returns QString of the decimal representation.
QString servicePort(QJsonValue v);

// Parse the canonical request tempo. UI callers trim the input first.
QPair<qint64, qint64> speedFraction(QStringView value);
double speedRatio(QStringView value);

} // namespace dm::speech
