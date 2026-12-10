#pragma once

extern "C" {
#include "z64.h"
}

// Whether this is the Ice Cavern's Piece of Heart, which holds the Ice Arrows (the Ice Beam) outside the randomizer.
[[nodiscard]] bool SamusVanillaPlacements_IsIceBeamPickup(const Actor& actor);
