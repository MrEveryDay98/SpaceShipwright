#pragma once

extern "C" {
#include "z64math.h"
}

struct Player;

[[nodiscard]] bool ArmCannon_IsCharging();
[[nodiscard]] f32 ArmCannon_GetChargeProgress();
[[nodiscard]] Vec3f ArmCannon_GetCannonTip(const Player& player);
