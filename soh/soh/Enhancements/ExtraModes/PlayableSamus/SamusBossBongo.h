#pragma once

#include <libultraship/libultra/types.h>

inline constexpr s16 SAMUS_BONGO_EYE_HEALTH = 24;

// While a Bongo Bongo hand grips the morph ball, it can lay bombs even without the Bomb Bag.
[[nodiscard]] bool SamusBossBongo_LetsBallLayBombs();
