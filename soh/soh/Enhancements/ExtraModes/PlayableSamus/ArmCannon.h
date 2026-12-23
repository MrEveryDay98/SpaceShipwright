#pragma once

#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusAbilities.h"

extern "C" {
#include "z64math.h"
#include <libultraship/color.h>
}

struct Player;

enum class ArmCannonMissileMode : u8 {
    None,
    Missile,
    SuperMissile,
};

[[nodiscard]] bool ArmCannon_IsCharging();
// The beam whose charged shot a full charge fires: the selected one, or the Power Beam's when it lacks its spell.
[[nodiscard]] SamusBeamKind ArmCannon_GetChargedShotBeam();
[[nodiscard]] f32 ArmCannon_GetChargeProgress();
[[nodiscard]] Vec3f ArmCannon_GetCannonTip(const Player& player);
// None while the cannon fires beams or can't fire at all.
[[nodiscard]] ArmCannonMissileMode ArmCannon_GetMissileMode();
// 1 as a missile leaves the cannon, falling to 0 over a few frames.
[[nodiscard]] f32 ArmCannon_GetMissileShotFlash();
[[nodiscard]] Color_RGB8 ArmCannon_GetButtonTint(u8 item);
[[nodiscard]] bool ArmCannon_IsActiveModeItem(u8 item);
// B holds a sword (or nothing), or the bow the game puts there while riding, so B is the cannon.
[[nodiscard]] bool ArmCannon_IsCannonOnB();
// Riding, aiming the cannon from the bow's first-person view.
[[nodiscard]] bool ArmCannon_IsRidingAim(const Player& player);
// Spends magic until the meter has drained, as the vanilla spells do; false (with the error sound) if it can't.
[[nodiscard]] bool ArmCannon_SpendMagic(s16 cost);
// Raises the cannon arm straight ahead, as when firing; the upper body's rotation aims it.
void ArmCannon_ApplyAimPose(Player* player);
