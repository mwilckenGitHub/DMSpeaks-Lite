#pragma once

#include <QJsonObject>

namespace dm::speech {
// Blocking Linux host helper. Only an explicitly confirmed local load may start a service.
QJsonObject controlHost(const QJsonObject &p);
QJsonObject lookupHost(const QJsonObject &p);
} // namespace dm::speech

#ifdef DM_HOST_CONTROL_INTERNAL
#include <functional>
#include <memory>

namespace dm::speech::host_control_detail {
// Only compiled C++ callers supply these operations. Requests carry no hooks.
struct Retry {};
struct StartupIO {
    using Object = QJsonObject;
    std::function<Object(const Object &)> config;
    std::function<std::shared_ptr<void>(const Object &)> acquire;
    std::function<Object(const Object &)> inspect;
    std::function<void(const Object &)> verifyStopped;
    std::function<void(const Object &)> start;
    std::function<Object(const Object &)> state;
    std::function<bool(const Object &)> portOpen;
    std::function<Object(const QString &,bool)> get;
    std::function<void(const Object &,const QString &,const Object &)> record;
    std::function<qint64()> nowMs;
    std::function<void(unsigned long)> sleepMs;
};
QJsonObject control(const QJsonObject &,const StartupIO &);
} // namespace dm::speech::host_control_detail
#endif
