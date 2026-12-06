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
    SuperMissile,
    Count,
};

// Missiles are always owned, the grapple beam once the Hookshot is found and super missiles once the Hammer is.
[[nodiscard]] bool SamusAbilities_Owns(SamusAbility ability);
// Owned and switched on in the pause menu; the C button abilities can't be switched off.
[[nodiscard]] bool SamusAbilities_IsOn(SamusAbility ability);
void SamusAbilities_ToggleOn(SamusAbility ability);
