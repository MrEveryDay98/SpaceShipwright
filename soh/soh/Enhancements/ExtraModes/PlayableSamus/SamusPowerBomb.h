#pragma once

extern "C" {
#include "z64math.h"
}

struct Actor;
struct Player;
struct PlayState;

// Switched on, with ammo left and no other power bomb out.
[[nodiscard]] bool SamusPowerBomb_CanLay(PlayState* play);
void SamusPowerBomb_Lay(Player& player, PlayState* play);
[[nodiscard]] bool SamusPowerBomb_IsPowerBomb(const Actor& actor);
// Whether a power bomb's blast covers this point right now.
[[nodiscard]] bool SamusPowerBomb_BlastReaches(PlayState* play, const Vec3f& pos);
