#pragma once

#include <QJsonObject>
#include <QString>
#include <QList>
#include <functional>
#include <memory>
#include <stdexcept>

namespace dm::installed {
struct Voice {
    QString id, label;
    std::function<QByteArray(const QString &)> render;
};
using Voices = QList<Voice>;

// System APIs are process-global. The helper handles exactly one JSON request.
// Keep the speech engine initialized until all voice callbacks have been freed.
class System {
public:
    virtual ~System() = default;
    virtual Voices voices() = 0;
};
std::unique_ptr<System> openSystem();
// Lite converts the unpaced source directly to its game format.
QJsonObject handle(const QJsonObject &request, QByteArray *liteSource);
} // namespace dm::installed
