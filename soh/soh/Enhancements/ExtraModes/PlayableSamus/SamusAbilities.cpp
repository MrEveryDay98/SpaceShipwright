#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusAbilities.h"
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

[[nodiscard]] static uint32_t Bit(SamusAbility ability) {
    return 1u << static_cast<uint32_t>(ability);
}

[[nodiscard]] static bool IsButtonAbility(SamusAbility ability) {
    return (ability == SamusAbility::Missiles) || (ability == SamusAbility::GrappleBeam) ||
           (ability == SamusAbility::SuperMissile);
}

bool SamusAbilities_Owns(SamusAbility ability) {
    switch (ability) {
        case SamusAbility::Missiles:
            return true;
        case SamusAbility::GrappleBeam:
            return INV_CONTENT(ITEM_HOOKSHOT) != ITEM_NONE;
        case SamusAbility::SuperMissile:
            return INV_CONTENT(ITEM_HAMMER) == ITEM_HAMMER;
        default:
            return (sOwned & Bit(ability)) != 0;
    }
}

bool SamusAbilities_IsOn(SamusAbility ability) {
    return SamusAbilities_Owns(ability) && (IsButtonAbility(ability) || !(sSwitchedOff & Bit(ability)));
}

void SamusAbilities_ToggleOn(SamusAbility ability) {
    sSwitchedOff ^= Bit(ability);
}

// Every file starts with all abilities on, including saves from before this section existed.
static void InitAbilities(bool isDebug) {
    sOwned = ALL_ABILITIES;
    sSwitchedOff = 0;
}

static void LoadAbilities() {
    SaveManager::Instance->LoadData("owned", sOwned, ALL_ABILITIES);
    SaveManager::Instance->LoadData("switchedOff", sSwitchedOff, 0u);
    sOwned &= ALL_ABILITIES;
    sSwitchedOff &= ALL_ABILITIES;
}

static void SaveAbilities(const SaveContext& saveContext, int sectionID, bool fullSave) {
    SaveManager::Instance->SaveData("owned", sOwned);
    SaveManager::Instance->SaveData("switchedOff", sSwitchedOff);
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
