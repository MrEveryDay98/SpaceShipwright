#pragma once

extern "C" {
#include "z64math.h"
}

struct PlayState;

// The bronze rock that only the hammer, or a super missile, breaks: drawn at the current matrix (scale 0.4, y offset
// 80).
void SamusHammerRock_DrawModel(PlayState* play);
void SamusHammerRock_Shatter(PlayState* play, const Vec3f& pos);
