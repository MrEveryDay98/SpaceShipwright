#pragma once

extern "C" {
#include "z64math.h"
}

struct Actor;
struct Player;
struct PlayState;

void SamusBombs_TryDrop(Player& player, PlayState* play);
// Called each frame the ball can lay bombs: B drops a bomb, or held lays a power bomb when one is ready.
void SamusBombs_UpdateDropButton(Player& player, PlayState* play);
// True once for each Samus bomb whose explosion catches the ball.
[[nodiscard]] bool SamusBombs_ConsumeBombJump(PlayState* play, const Vec3f& ballCenter);
[[nodiscard]] bool SamusBombs_IsSamusBomb(const Actor& actor);
