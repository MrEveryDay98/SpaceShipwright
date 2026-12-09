#pragma once

extern "C" {
#include "z64math.h"
#include <libultraship/color.h>
}

struct Player;

[[nodiscard]] bool ArmCannon_IsCharging();
[[nodiscard]] f32 ArmCannon_GetChargeProgress();
[[nodiscard]] Vec3f ArmCannon_GetCannonTip(const Player& player);
[[nodiscard]] Color_RGB8 ArmCannon_GetButtonTint(u8 item);
[[nodiscard]] bool ArmCannon_IsActiveModeItem(u8 item);
// Spends magic until the meter has drained, as the vanilla spells do; false (with the error sound) if it can't.
[[nodiscard]] bool ArmCannon_SpendMagic(s16 cost);
