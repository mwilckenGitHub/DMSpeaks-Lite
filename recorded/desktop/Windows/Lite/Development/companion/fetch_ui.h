#pragma once
#include "fetch.h"
namespace lite {
struct Selection {
    Character player;
    Line line;
    QString client, cache;
    std::shared_ptr<Library> library;
};
void fetchNames(QWidget *, NameConnections &, const Selection &,
    std::function<bool()> stillCurrent, std::function<void(QHash<QString,QByteArray>)> use);
}
