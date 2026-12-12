#pragma once

#include <initializer_list>

extern "C" {
#include "z64.h"
}

// Samus is locked onto it, or faces it closely enough to be aiming at it.
[[nodiscard]] bool SamusEnemyAi_IsAimedAt(const Actor& enemy, const Player& player);

// Samus is charging a shot, at least partly, aimed at this enemy within maxDistance.
[[nodiscard]] bool SamusEnemyAi_SeesChargeAimed(const Actor& enemy, const Player& player, f32 maxDistance);

// Samus is busy with another enemy (locked onto it, or facing it) and isn't aiming at this one.
[[nodiscard]] bool SamusEnemyAi_IsDistracted(const Actor& enemy);

// A bomb explosion or a Power Bomb blast reaches this point, as when Samus bombs herself in the morph ball.
[[nodiscard]] bool SamusEnemyAi_BlastReaches(const Vec3f& point);

// Advances frame by frameStep and poses the given limbs from that frame of a looping animation, after the enemy's own
// animation has posed the rest. Lets legs walk while the body holds another pose.
void SamusEnemyAi_PoseLimbsFromAnimation(SkelAnime& skelAnime, const char* animation, f32& frame, f32 frameStep,
                                         std::initializer_list<s32> limbs);
