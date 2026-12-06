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

enum class SamusBeamKind : uint8_t {
    Power,
    Ice,
};

// Missiles are always owned, the grapple beam once the Hookshot is found and super missiles once the Hammer is.
[[nodiscard]] bool SamusAbilities_Owns(SamusAbility ability);
// Owned and switched on in the pause menu; the C button abilities can't be switched off.
[[nodiscard]] bool SamusAbilities_IsOn(SamusAbility ability);
void SamusAbilities_ToggleOn(SamusAbility ability);
// The beam picked on the Items page; the Ice Beam needs the Ice Arrows.
[[nodiscard]] bool SamusAbilities_OwnsBeam(SamusBeamKind beam);
[[nodiscard]] SamusBeamKind SamusAbilities_GetBeam();
void SamusAbilities_SetBeam(SamusBeamKind beam);
