#pragma once

extern "C" {
#include "z64.h"
}

// A projectile lobbed in an arc onto a spot on the floor. Through the whole flight embers rise from that spot, a
// glowing ring marks how far its landing reaches, and a shadow grows and darkens inside it.
struct SamusArcShot {
    Vec3f start;
    Vec3f target;
    f32 arcHeight;
    s16 duration;
    f32 markRadius;
    s16 frame = 0;
};

// Carries the projectile one step along the arc and marks where it will land. True on the frame it lands.
[[nodiscard]] bool SamusArcShot_Update(SamusArcShot& shot, Actor& projectile, PlayState* play);

// Draws the landing mark. Call it from a draw while the shot is in flight.
void SamusArcShot_DrawMark(const SamusArcShot& shot, PlayState* play);
