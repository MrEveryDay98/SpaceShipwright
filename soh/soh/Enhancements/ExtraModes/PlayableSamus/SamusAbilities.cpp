#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusAbilities.h"
#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/SaveManager.h"
#include "soh/ShipInit.hpp"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "variables.h"
}

static constexpr const char* ABILITIES_SAVE_SECTION = "playableSamusAbilities";
static constexpr uint32_t ALL_ABILITIES = (1u << static_cast<uint32_t>(SamusAbility::Count)) - 1;

static uint32_t sOwned = ALL_ABILITIES;
static uint32_t sSwitchedOff = 0;
static uint32_t sBeam = static_cast<uint32_t>(SamusBeamKind::Power);
static uint32_t sStanceOnR = 0;
static SamusSwordPower sSwordPower = SamusSwordPower::None;

[[nodiscard]] static uint32_t Bit(SamusAbility ability) {
    return 1u << static_cast<uint32_t>(ability);
}

// Button abilities are used from a button, and the Spring Ball has no switch, so none of them can be off.
[[nodiscard]] static bool HasNoSwitch(SamusAbility ability) {
    return (ability == SamusAbility::Missiles) || (ability == SamusAbility::GrappleBeam) ||
           (ability == SamusAbility::SuperMissile) || (ability == SamusAbility::LongBeam) ||
           (ability == SamusAbility::SpringBall);
}

bool SamusAbilities_Owns(SamusAbility ability) {
    switch (ability) {
        case SamusAbility::Missiles:
            return INV_CONTENT(ITEM_BOW) == ITEM_BOW;
        case SamusAbility::GrappleBeam:
            return INV_CONTENT(ITEM_HOOKSHOT) != ITEM_NONE;
        case SamusAbility::SuperMissile:
            return INV_CONTENT(ITEM_HAMMER) == ITEM_HAMMER;
        case SamusAbility::LongBeam:
            return INV_CONTENT(ITEM_SLINGSHOT) == ITEM_SLINGSHOT;
        case SamusAbility::SpaceJump:
            return CHECK_OWNED_EQUIP(EQUIP_TYPE_BOOTS, EQUIP_INV_BOOTS_HOVER);
        case SamusAbility::ScrewAttack:
            return gSaveContext.isDoubleDefenseAcquired != 0;
        case SamusAbility::PowerBomb:
            return CUR_UPG_VALUE(UPG_STRENGTH) >= 3;
        case SamusAbility::SpeedBooster:
            return INV_CONTENT(ITEM_NAYRUS_LOVE) == ITEM_NAYRUS_LOVE;
        default:
            return (sOwned & Bit(ability)) != 0;
    }
}

bool SamusAbilities_IsOn(SamusAbility ability) {
    return SamusAbilities_Owns(ability) && (HasNoSwitch(ability) || !(sSwitchedOff & Bit(ability)));
}

void SamusAbilities_ToggleOn(SamusAbility ability) {
    sSwitchedOff ^= Bit(ability);
}

bool SamusAbilities_OwnsBeam(SamusBeamKind beam) {
    switch (beam) {
        case SamusBeamKind::Ice:
            return INV_CONTENT(ITEM_ARROW_ICE) == ITEM_ARROW_ICE;
        case SamusBeamKind::Fire:
            return INV_CONTENT(ITEM_ARROW_FIRE) == ITEM_ARROW_FIRE;
        case SamusBeamKind::Light:
            return INV_CONTENT(ITEM_ARROW_LIGHT) == ITEM_ARROW_LIGHT;
        default:
            return true;
    }
}

SamusBeamKind SamusAbilities_GetBeam() {
    const auto beam = static_cast<SamusBeamKind>(sBeam);
    return SamusAbilities_OwnsBeam(beam) ? beam : SamusBeamKind::Power;
}

void SamusAbilities_SetBeam(SamusBeamKind beam) {
    sBeam = static_cast<uint32_t>(beam);
}

void SamusAbilities_ToggleBeam(SamusBeamKind beam) {
    SamusAbilities_SetBeam((SamusAbilities_GetBeam() == beam) ? SamusBeamKind::Power : beam);
}

bool SamusAbilities_UsesStanceOnR() {
    return sStanceOnR != 0;
}

bool SamusAbilities_UsesPrismLens() {
    return SamusAbilities_UsesStanceOnR() && CHECK_OWNED_EQUIP(EQUIP_TYPE_SHIELD, EQUIP_INV_SHIELD_MIRROR);
}

void SamusAbilities_ToggleStanceOnR() {
    sStanceOnR = !sStanceOnR;
}

SamusSwordPower SamusAbilities_GetOwnedSwordPower() {
    // A broken Giant's Knife has no health left.
    if (CHECK_OWNED_EQUIP(EQUIP_TYPE_SWORD, EQUIP_INV_SWORD_BIGGORON) &&
        ((gSaveContext.bgsFlag != 0) || (gSaveContext.swordHealth > 0))) {
        return SamusSwordPower::BigSword;
    }
    if (CHECK_OWNED_EQUIP(EQUIP_TYPE_SWORD, EQUIP_INV_SWORD_MASTER)) {
        return SamusSwordPower::MasterSword;
    }
    return SamusSwordPower::None;
}

bool SamusAbilities_HasArmCannon() {
    return CHECK_OWNED_EQUIP(EQUIP_TYPE_SWORD, EQUIP_INV_SWORD_KOKIRI) ||
           CHECK_OWNED_EQUIP(EQUIP_TYPE_SWORD, EQUIP_INV_SWORD_MASTER) ||
           CHECK_OWNED_EQUIP(EQUIP_TYPE_SWORD, EQUIP_INV_SWORD_BIGGORON);
}

bool SamusAbilities_BeamsReplaceMagicArrows() {
    return CVAR_PLAYABLE_SAMUS_VALUE != 0;
}

bool SamusAbilities_ShootsCratesInsteadOfRolling() {
    return CVAR_PLAYABLE_SAMUS_VALUE != 0;
}

bool SamusAbilities_EnemiesNeedSpecificWeapons() {
    return (CVAR_PLAYABLE_SAMUS_VALUE != 0) && (CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_VALUE != 0);
}

SamusSwordPower SamusAbilities_GetSwordPower() {
    return sSwordPower;
}

void SamusAbilities_SetSwordPower(SamusSwordPower power) {
    sSwordPower = power;
}

// Every file starts with all abilities on, including saves from before this section existed.
static void InitAbilities(bool isDebug) {
    sOwned = ALL_ABILITIES;
    sSwitchedOff = 0;
    sBeam = static_cast<uint32_t>(SamusBeamKind::Power);
    sStanceOnR = 0;
}

static void LoadAbilities() {
    SaveManager::Instance->LoadData("owned", sOwned, ALL_ABILITIES);
    SaveManager::Instance->LoadData("switchedOff", sSwitchedOff, 0u);
    SaveManager::Instance->LoadData("beam", sBeam, static_cast<uint32_t>(SamusBeamKind::Power));
    SaveManager::Instance->LoadData("prismLens", sStanceOnR, 0u);
    sOwned &= ALL_ABILITIES;
    sSwitchedOff &= ALL_ABILITIES;
}

static void SaveAbilities(const SaveContext& saveContext, int sectionID, bool fullSave) {
    SaveManager::Instance->SaveData("owned", sOwned);
    SaveManager::Instance->SaveData("switchedOff", sSwitchedOff);
    SaveManager::Instance->SaveData("beam", sBeam);
    SaveManager::Instance->SaveData("prismLens", sStanceOnR);
}

static void RegisterAbilitiesSave() {
    static bool sRegistered = false;
    if (sRegistered) {
        return;
    }
    sRegistered = true;

    SaveManager::Instance->AddInitFunction(InitAbilities);
    SaveManager::Instance->AddSaveFunction(ABILITIES_SAVE_SECTION, 1, SaveAbilities, true, SECTION_PARENT_NONE);
    SaveManager::Instance->AddLoadFunction(ABILITIES_SAVE_SECTION, 1, LoadAbilities);
}

static RegisterShipInitFunc initFunc(RegisterAbilitiesSave);
