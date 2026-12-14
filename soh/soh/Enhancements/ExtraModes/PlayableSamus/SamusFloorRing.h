#pragma once

extern "C" {
#include "z64.h"
}

// A soft band of colour lying flat on the floor: clear at inner and outer, solid at peak, and solid all the way in if
// filled (a disc, with inner 0).
struct SamusFloorRing {
    f32 inner;
    f32 peak;
    f32 outer;
    Color_RGBA8 color;
    bool filled = false;
};

void SamusFloorRing_Draw(PlayState* play, const Vec3f& center, const SamusFloorRing& ring);
