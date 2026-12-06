#include <algorithm>

#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusMissiles.h"
#include "soh/SaveManager.h"
#include "soh/ShipInit.hpp"

static constexpr const char* SAMUS_SAVE_SECTION = "playableSamus";

static u8 sMissileCount = SAMUS_MISSILE_CAPACITY;

u8 SamusMissiles_GetCount() {
    return sMissileCount;
}

bool SamusMissiles_IsFull() {
    return sMissileCount >= SAMUS_MISSILE_CAPACITY;
}

bool SamusMissiles_Consume(u8 amount) {
    if (sMissileCount < amount) {
        return false;
    }
    sMissileCount = static_cast<u8>(sMissileCount - amount);
    return true;
}

void SamusMissiles_Add(u8 amount) {
    sMissileCount = static_cast<u8>(std::min<s32>(sMissileCount + amount, SAMUS_MISSILE_CAPACITY));
}

// Saves without this section (older or non-Samus files) start with a full supply.
static void InitMissiles(bool isDebug) {
    sMissileCount = SAMUS_MISSILE_CAPACITY;
}

static void LoadMissiles() {
    SaveManager::Instance->LoadData("missiles", sMissileCount, SAMUS_MISSILE_CAPACITY);
    sMissileCount = std::min(sMissileCount, SAMUS_MISSILE_CAPACITY);
}

static void SaveMissiles(const SaveContext& saveContext, int sectionID, bool fullSave) {
    SaveManager::Instance->SaveData("missiles", sMissileCount);
}

static void RegisterMissileSave() {
    static bool sRegistered = false;
    if (sRegistered) {
        return;
    }
    sRegistered = true;

    SaveManager::Instance->AddInitFunction(InitMissiles);
    SaveManager::Instance->AddSaveFunction(SAMUS_SAVE_SECTION, 1, SaveMissiles, true, SECTION_PARENT_NONE);
    SaveManager::Instance->AddLoadFunction(SAMUS_SAVE_SECTION, 1, LoadMissiles);
}

static RegisterShipInitFunc initFunc(RegisterMissileSave);
