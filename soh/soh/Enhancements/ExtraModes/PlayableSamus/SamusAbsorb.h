#pragma once

#include <cstdint>

// True while Samus is absorbing this item and her suit hasn't burst with light yet.
[[nodiscard]] bool SamusAbsorb_IsHoldingBack(int32_t item);
