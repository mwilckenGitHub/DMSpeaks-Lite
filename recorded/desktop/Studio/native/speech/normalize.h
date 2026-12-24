#pragma once
#include "assembly.h"

namespace dm::speech {
// Decode native provider data and pace it once. A split take must pass the
// concatenated native audio, never the already paced section masters.
LineAudio normalizeLine(const QByteArray &native, const QJsonArray &marks,
                        const QJsonObject &request, const QJsonValue &source);
} // namespace dm::speech
