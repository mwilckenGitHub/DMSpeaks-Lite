#pragma once

#include <QJsonObject>

namespace dm::speech {

// Local discovery uses a bounded, read-only inventory. Callers can supply
// observations for deterministic tests. A local test without observations
// requests only loopback model inventory and health; registration takes
// an observation already verified by the host adapter.
QJsonObject discover(const QJsonObject &request, const QJsonObject &registration = {});

} // namespace dm::speech
