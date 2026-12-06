#pragma once

#include <cstdint>

enum class SamusAbility : uint8_t {
    MorphBall,
    Bombs,
    ChargeBeam,
    Missiles,
    GrappleBeam,
    SpaceJump,
    ScrewAttack,
    SpeedBooster,
    Count,
};

[[nodiscard]] bool SamusAbilities_Owns(SamusAbility ability);
// Owned and switched on in the pause menu.
[[nodiscard]] bool SamusAbilities_IsOn(SamusAbility ability);
void SamusAbilities_ToggleOn(SamusAbility ability);
