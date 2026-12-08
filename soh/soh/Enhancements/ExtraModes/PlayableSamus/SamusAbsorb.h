#pragma once

#include <cstdint>

// True while Samus is absorbing this item and her suit hasn't burst with light yet.
[[nodiscard]] bool SamusAbsorb_IsHoldingBack(int32_t item);
// Plays the absorb scene and text for an item Samus already has, with nothing held up first. False if one is playing.
bool SamusAbsorb_Start(int32_t item);
