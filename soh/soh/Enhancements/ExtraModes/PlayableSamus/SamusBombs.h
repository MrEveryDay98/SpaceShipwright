#pragma once

extern "C" {
#include "z64math.h"
}

struct Player;
struct PlayState;

void SamusBombs_TryDrop(Player& player, PlayState* play);
// True once for each Samus bomb whose explosion catches the ball.
[[nodiscard]] bool SamusBombs_ConsumeBombJump(PlayState* play, const Vec3f& ballCenter);
