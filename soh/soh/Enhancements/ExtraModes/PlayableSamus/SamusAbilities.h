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
    LongBeam,
    PowerBomb,
    Count,
};

enum class SamusBeamKind : uint8_t {
    Power,
    Ice,
    Fire,
    Light,
};

// Missiles are owned once the Bow is found, the grapple beam once the Hookshot is found, super missiles once the Hammer
// is, the long beam once the Slingshot is and power bombs once the Golden Gauntlets are.
[[nodiscard]] bool SamusAbilities_Owns(SamusAbility ability);
// Owned and switched on in the pause menu; the C button abilities can't be switched off.
[[nodiscard]] bool SamusAbilities_IsOn(SamusAbility ability);
void SamusAbilities_ToggleOn(SamusAbility ability);
// The beam picked on the Items page; the Ice and Fire Beams need their magic arrows.
[[nodiscard]] bool SamusAbilities_OwnsBeam(SamusBeamKind beam);
[[nodiscard]] SamusBeamKind SamusAbilities_GetBeam();
void SamusAbilities_SetBeam(SamusBeamKind beam);
