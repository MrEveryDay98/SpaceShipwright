#pragma once

#include <optional>

extern "C" {
#include "z64math.h"
}

// For a sound played at `pos`: empty when it isn't Ivan's, otherwise whether the vanilla sound should still play.
[[nodiscard]] std::optional<bool> SamusIvan_ReplaceSfx(u16 sfxId, const Vec3f* pos);
