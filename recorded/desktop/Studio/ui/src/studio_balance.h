#pragma once
#include <QJsonObject>
#include <functional>

namespace speech {
QJsonObject parseBalance(int status, const QByteArray &body);
using BalanceResult = std::function<void(QJsonObject)>;
void requestBalance(QObject *owner, const QString &key, BalanceResult complete);
}
