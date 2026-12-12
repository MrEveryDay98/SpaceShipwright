#pragma once

#include <libultraship/libultra/types.h>

// A ReDead or Gibdo has latched onto Samus. Only a bomb in the morph ball shakes it off.
[[nodiscard]] bool SamusReDead_IsLatched();

// The morph ball rolls this much slower with a ReDead clinging to it.
[[nodiscard]] f32 SamusReDead_BallSpeedScale();
