#pragma once
#include <QJsonObject>

namespace dm::speech {
QJsonObject dispatchSpeech(const QJsonObject &request);
}
