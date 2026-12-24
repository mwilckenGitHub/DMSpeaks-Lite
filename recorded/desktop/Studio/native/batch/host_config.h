#pragma once

#include <QJsonObject>
#include <QStringList>

namespace dm::speech {
// Linux worker only. Only hostConfig accepts request data. Pass its trusted
// result, never a client-supplied object, to the other four functions.
// Read the owner's private, registered host only. Never try automatic startup.
QJsonObject registeredSpeech();
QJsonObject hostConfig(const QJsonObject &p);
QStringList hostArgs(const QJsonObject &cfg, bool write);
QJsonObject hostState(const QJsonObject &cfg);
bool hostPortOpen(const QJsonObject &cfg);
void checkInstallation(const QJsonObject &cfg);
} // namespace dm::speech
