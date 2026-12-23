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
    SpringBall,
    Count,
};

enum class SamusBeamKind : uint8_t {
    Power,
    Ice,
    Fire,
    Light,
};

// Missiles are owned once the Bow is found, the grapple beam once the Hookshot is found, super missiles once the Hammer
// is, the long beam once the Slingshot is, power bombs once the Golden Gauntlets are and the speed booster once Nayru's
// Love is.
[[nodiscard]] bool SamusAbilities_Owns(SamusAbility ability);
// Owned and switched on in the pause menu; the C button abilities can't be switched off.
[[nodiscard]] bool SamusAbilities_IsOn(SamusAbility ability);
void SamusAbilities_ToggleOn(SamusAbility ability);
// The beam picked on the Items page; the Ice and Fire Beams need their magic arrows.
[[nodiscard]] bool SamusAbilities_OwnsBeam(SamusBeamKind beam);
[[nodiscard]] SamusBeamKind SamusAbilities_GetBeam();
void SamusAbilities_SetBeam(SamusBeamKind beam);
// Picks a beam, or goes back to the Power Beam when it's the one already picked.
void SamusAbilities_ToggleBeam(SamusBeamKind beam);
// R holds a stance instead of parrying, switched on the Suit page: a crouch, which is the Prism Lens once the Mirror
// Shield is owned.
[[nodiscard]] bool SamusAbilities_UsesStanceOnR();
[[nodiscard]] bool SamusAbilities_UsesPrismLens();
void SamusAbilities_ToggleStanceOnR();

// Beam damage tiers absorbed from the swords: half damage, then the Master Sword's normal damage, then the Biggoron's
// Sword or Giant's Knife's double damage.
enum class SamusSwordPower : uint8_t {
    None,
    MasterSword,
    BigSword,
};

// The highest tier the owned swords give.
[[nodiscard]] SamusSwordPower SamusAbilities_GetOwnedSwordPower();
// The arm cannon only fires once a sword is owned.
[[nodiscard]] bool SamusAbilities_HasArmCannon();
// With the mod on, randomizer logic counts the fire, ice and light beams, which need the cannon but no Bow.
[[nodiscard]] bool SamusAbilities_BeamsReplaceMagicArrows();
// Samus has no roll, so large crates take a shot instead (randomizer logic).
[[nodiscard]] bool SamusAbilities_ShootsCratesInsteadOfRolling();
// With Tougher Enemies, some enemies only fall to certain weapons (randomizer logic).
[[nodiscard]] bool SamusAbilities_EnemiesNeedSpecificWeapons();
// The tier Samus has absorbed so far, which her beam uses. A file starts with what its swords give.
[[nodiscard]] SamusSwordPower SamusAbilities_GetSwordPower();
void SamusAbilities_SetSwordPower(SamusSwordPower power);
