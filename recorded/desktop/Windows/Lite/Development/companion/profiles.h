#pragma once
#include "library.h"
#include "armory.h"
namespace lite {
struct Character {
    QString id, name, realm, level, faction, portrait;
    Traits traits;
    bool current = false;
    ArmoryId armory;
    QImage photo;
    QString region;
    bool fromGame=false, verified=false, recent=false;
    QString temporaryIcon;
    QString displayName() const {return fromGame && !realm.isEmpty()?name+" "+realm:name;}
    QString description() const;
};
struct GameRoster {
    QList<Character> players;
    QStringList watch;
};
GameRoster fetchCharacters(const QString &client);
QList<Character> profiles(const QString &file);
}
