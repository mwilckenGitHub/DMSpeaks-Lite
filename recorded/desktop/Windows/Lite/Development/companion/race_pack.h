#pragma once
#include <QByteArray>

namespace lite::racepack {
// The infill preview merges redundant fixed fragments into complete phrases.
// The class edition only appends choices. Existing clip IDs and audio are identical.
inline constexpr qint64 classBytes = 883223108;
inline constexpr qint64 classOffset = 882454497;
inline constexpr auto classDirectory = "e904fbc96011d0663f62962a22f137a2e6853379b5b34c624ab070964fba76fc";
inline constexpr auto classCatalog = "5939f8f4d59d869e6813f4304cc19c444eb8609d6db16034ac8e3d2e8e052c34";
inline constexpr int classClips = 8997;
// Second pass. The prior infill archive remains playable.
inline constexpr qint64 joinBytes = 883055335;
inline constexpr qint64 joinOffset = 882287578;
inline constexpr auto joinDirectory = "08ec8ce2b2ac5955950eb14489ac86f85da1feb679b795fd372abab0620b14f8";
inline constexpr auto joinCatalog = "9f4019d5754aaad40699047702651a6bb09009d09c839c65c3c0231c8236fc86";
inline constexpr qint64 infillBytes = 882771243;
inline constexpr qint64 infillOffset = 882003486;
inline constexpr auto infillDirectory = "cc21682f20ebd01c715b2d18d0af90a3fbfad1039b010ab19dbd88d541df5ebf";
inline constexpr auto infillCatalog = "3f15ce43f9fd7dc8368755b42064edcf37e746314802ffb51527b891ccf36991";
inline constexpr int infillClips = 8987;

inline constexpr qint64 bytes = 879369152;
inline constexpr qint64 offset = 878600447;
inline constexpr auto directory = "535ed69140c2c08bcaf029a105b088ba84f5b65613bdedaa97e77cd4e9248c39";
inline constexpr auto catalog = "5c11ff7850314adf6765c9ef9a1f6a29de44b042bdf44b554d949045b2f4e405";
inline constexpr auto original = "1c672f41cad1d714cebe254987fea513afb8bce1fb7abaa4e347277eb7de8645";
inline bool hasTraits(const QByteArray &pin) {
    return pin == original || pin == catalog || pin == infillCatalog || pin == joinCatalog || pin == classCatalog;
}
}
