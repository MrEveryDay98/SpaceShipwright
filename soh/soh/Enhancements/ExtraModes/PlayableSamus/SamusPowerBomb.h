#pragma once

#include <ship/utils/color.h>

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
// A flat, translucent shell around `center`, seen from inside or out. `owner` keys its frame interpolation.
void SamusPowerBomb_DrawShell(PlayState* play, const void* owner, const Vec3f& center, f32 radius,
                              const Color_RGBA8& color);
