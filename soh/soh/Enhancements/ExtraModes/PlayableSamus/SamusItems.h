#pragma once

#include <libultraship/libultra/types.h>

// Mod-only C button items, past SoH's own custom items and below the magic arrow equip ids (0xBF).
inline constexpr u8 SAMUS_ITEM_MISSILE = 0xA0;
inline constexpr u8 SAMUS_ITEM_SUPER_MISSILE = 0xA1;

enum class SamusIcon : u8 {
    Missile,
    Grapple,
    SuperMissile,
    Bomb,
    BeamRing,
    BeamCore,
    MorphBall,
    Gravity,
    ChargeBeam,
    ScrewAttack,
    SpaceJump,
    Parry,
    PrismLens,
    SpeedBooster,
    PowerBomb,
    PowerSuit,
    VariaSuit,
    EnergyTank24,
    EnergyTankQuest,
    EnergyTankQuestFill1,
    EnergyTankQuestFill2,
    EnergyTankQuestFill3,
    Lasso,
};

[[nodiscard]] bool SamusItems_IsCustom(s32 item);
[[nodiscard]] bool SamusItems_IsGrapple(s32 item);
// The Boomerang, which Samus uses as the Plasma Lasso.
[[nodiscard]] bool SamusItems_IsLasso(s32 item);
// Items Samus never puts on a button: absorbed into her suit, or ones she doesn't use.
[[nodiscard]] bool SamusItems_IsUnequippable(s32 item);
// The user's icon from the mod archive, or a vanilla stand-in when it isn't installed (nullptr for the beam icons).
[[nodiscard]] const char* SamusItems_Icon(SamusIcon icon);
[[nodiscard]] bool SamusItems_IsIconInstalled(SamusIcon icon);
// The icon a button item shows as Samus, or nullptr for items that keep their vanilla icon.
[[nodiscard]] const char* SamusItems_ButtonIcon(s32 item);
