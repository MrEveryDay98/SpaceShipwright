#pragma once

#include <libultraship/libultra/gbi.h>

extern "C" {
#include "z64math.h"
}

struct PlayState;

// Aims env-mapped (texture gen) reflections from the camera at `pos` for what's drawn next on `gfx`, re-aimed on every
// displayed frame so they follow a turning camera smoothly. Without it they keep the last object's aim and smear.
[[nodiscard]] Gfx* SamusReflection_Aim(PlayState* play, Gfx* gfx, const Vec3f& pos);
