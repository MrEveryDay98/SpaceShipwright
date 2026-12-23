#pragma once

#include <optional>
#include <string>

extern "C" {
#include "z64math.h"
}

// For a sound played at `pos`: empty when it isn't Ivan's, otherwise whether the vanilla sound should still play.
[[nodiscard]] std::optional<bool> SamusIvan_ReplaceSfx(u16 sfxId, const Vec3f* pos);

// Loads `text` into the open message as Ivan speaking as himself: light blue in a black box at the top, ^ starting
// each new box.
void SamusIvan_LoadSpeech(const std::string& text);
