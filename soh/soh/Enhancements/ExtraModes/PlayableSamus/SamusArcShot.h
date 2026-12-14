#pragma once

extern "C" {
#include "z64.h"
}

// A projectile lobbed in an arc onto a spot on the floor. Through the whole flight embers rise from that spot, and a
// shadow on the floor under it grows and darkens as it comes down.
struct SamusArcShot {
    Vec3f start;
    Vec3f target;
    f32 arcHeight;
    s16 duration;
    f32 shadowRadius;
    s16 frame = 0;
};

// Carries the projectile one step along the arc and marks where it will land. True on the frame it lands.
[[nodiscard]] bool SamusArcShot_Update(SamusArcShot& shot, Actor& projectile, PlayState* play);

// Draws its shadow on the floor under it. Call it from a draw while the shot is in flight.
void SamusArcShot_DrawShadow(const SamusArcShot& shot, PlayState* play);
