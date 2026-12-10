#pragma once

extern "C" {
#include "z64.h"
}

// How many Metroid larvae are latched onto the player, at most 4.
[[nodiscard]] int MetroidLarva_LatchedCount(PlayState* play);
// A larva floating about `pos`, patrolling up to `patrolRadius` from it.
Actor* MetroidLarva_Spawn(PlayState* play, const Vec3f& pos, float patrolRadius);
