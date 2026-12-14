#pragma once

#include <libultraship/libultra/types.h>
#include <ship/utils/color.h>

// The screen melt: the current frame freezes, glitches, then falls away in columns that take on a tint, leaving black.
struct SamusMeltColors {
    Color_RGB8 tint;
    Color_RGB8 edge;
};

inline constexpr SamusMeltColors SAMUS_MELT_GREEN = { { 40, 255, 90 }, { 170, 255, 190 } };
inline constexpr SamusMeltColors SAMUS_MELT_RED = { { 255, 40, 40 }, { 255, 180, 170 } };

enum class SamusMeltStage { None, Capturing, Glitching, Melting, Black };

// Starts the melt. Once black, it stays black until stopped. With `coverPauseBackground`, a pause or game over menu
// opened while it is black opens over black instead of the frozen game.
void SamusScreenMelt_Start(const SamusMeltColors& colors, bool coverPauseBackground);
void SamusScreenMelt_Stop();
[[nodiscard]] SamusMeltStage SamusScreenMelt_GetStage();
