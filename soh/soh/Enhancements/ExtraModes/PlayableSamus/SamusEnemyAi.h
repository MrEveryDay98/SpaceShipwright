#pragma once

extern "C" {
#include "z64.h"
}

// Samus is locked onto it, or faces it closely enough to be aiming at it.
[[nodiscard]] bool SamusEnemyAi_IsAimedAt(const Actor& enemy, const Player& player);

// Samus is charging a shot, at least partly, aimed at this enemy within maxDistance.
[[nodiscard]] bool SamusEnemyAi_SeesChargeAimed(const Actor& enemy, const Player& player, f32 maxDistance);

// Samus is busy with another enemy (locked onto it, or facing it) and isn't aiming at this one.
[[nodiscard]] bool SamusEnemyAi_IsDistracted(const Actor& enemy);
