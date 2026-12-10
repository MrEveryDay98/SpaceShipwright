#include <algorithm>
#include <string>

#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusMissiles.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusPickup.h"
#include "soh/Enhancements/custom-message/CustomMessageManager.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/SaveManager.h"
#include "soh/ShipInit.hpp"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "variables.h"
extern PlayState* gPlayState;
}

static constexpr const char* SAMUS_SAVE_SECTION = "playableSamus";
// Every capacity upgrade past the first of each kind is a missile expansion instead.
static constexpr u8 EXPANSION_UPGRADES[] = { UPG_BOMB_BAG, UPG_QUIVER, UPG_BULLET_BAG, UPG_STICKS, UPG_NUTS };

// Stored unclamped, so a save starts full whatever its capacity turns out to be.
static u8 sMissileCount = UINT8_MAX;
static u8 sKnownCapacity = SAMUS_MISSILE_BASE_CAPACITY;
static u16 sExpansionTextId = 0;
// Expansions bought rather than found as capacity upgrades.
static u8 sBoughtExpansions = 0;
static u8 sPowerBombCount = UINT8_MAX;

u8 SamusMissiles_GetCapacity() {
    s32 expansions = sBoughtExpansions;
    for (const u8 upgrade : EXPANSION_UPGRADES) {
        expansions += std::max(CUR_UPG_VALUE(upgrade) - 1, 0);
    }
    return static_cast<u8>(SAMUS_MISSILE_BASE_CAPACITY + expansions * SAMUS_MISSILE_EXPANSION);
}

u8 SamusMissiles_GetCount() {
    return std::min(sMissileCount, SamusMissiles_GetCapacity());
}

bool SamusMissiles_IsFull() {
    return sMissileCount >= SamusMissiles_GetCapacity();
}

bool SamusMissiles_Consume(u8 amount) {
    const u8 count = SamusMissiles_GetCount();
    if (count < amount) {
        return false;
    }
    sMissileCount = static_cast<u8>(count - amount);
    return true;
}

void SamusMissiles_Add(u8 amount) {
    sMissileCount = static_cast<u8>(std::min<s32>(SamusMissiles_GetCount() + amount, SamusMissiles_GetCapacity()));
}

u8 SamusPowerBombs_GetCount() {
    return std::min(sPowerBombCount, SAMUS_POWER_BOMB_CAPACITY);
}

bool SamusPowerBombs_IsFull() {
    return sPowerBombCount >= SAMUS_POWER_BOMB_CAPACITY;
}

bool SamusPowerBombs_Consume() {
    const u8 count = SamusPowerBombs_GetCount();
    if (count == 0) {
        return false;
    }
    sPowerBombCount = static_cast<u8>(count - 1);
    return true;
}

void SamusPowerBombs_Add(u8 amount) {
    sPowerBombCount = static_cast<u8>(std::min<s32>(SamusPowerBombs_GetCount() + amount, SAMUS_POWER_BOMB_CAPACITY));
}

// Saves without this section (older or non-Samus files) start with a full supply.
static void InitMissiles(bool isDebug) {
    sMissileCount = UINT8_MAX;
    sBoughtExpansions = 0;
    sPowerBombCount = UINT8_MAX;
}

static void LoadMissiles() {
    SaveManager::Instance->LoadData("missiles", sMissileCount, UINT8_MAX);
    SaveManager::Instance->LoadData("boughtExpansions", sBoughtExpansions, static_cast<u8>(0));
    SaveManager::Instance->LoadData("powerBombs", sPowerBombCount, UINT8_MAX);
}

static void SaveMissiles(const SaveContext& saveContext, int sectionID, bool fullSave) {
    SaveManager::Instance->SaveData("missiles", SamusMissiles_GetCount());
    SaveManager::Instance->SaveData("boughtExpansions", sBoughtExpansions);
    SaveManager::Instance->SaveData("powerBombs", SamusPowerBombs_GetCount());
}

u8 SamusMissiles_GetSuperCount() {
    return SamusMissiles_GetCount() / SAMUS_SUPER_MISSILE_COST;
}

bool SamusMissiles_IsSuperFull() {
    return SamusMissiles_GetSuperCount() >= (SamusMissiles_GetCapacity() / SAMUS_SUPER_MISSILE_COST);
}

u8 SamusMissiles_GetBoughtExpansions() {
    return sBoughtExpansions;
}

void SamusMissiles_BuyExpansion() {
    sBoughtExpansions++;
    sKnownCapacity = SamusMissiles_GetCapacity();
    sMissileCount = sKnownCapacity;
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

static RegisterShipInitFunc saveInitFunc(RegisterMissileSave);

// A capacity upgrade grows the missile supply, refills it, and says so in place of its own text.
static void GrantMissileExpansion(GetItemEntry itemEntry) {
    const u8 capacity = SamusMissiles_GetCapacity();
    if ((capacity <= sKnownCapacity) || (gPlayState == nullptr) ||
        !PlayableSamus_UsesSamusSkeleton(GET_PLAYER(gPlayState)->skelAnime)) {
        sKnownCapacity = capacity;
        return;
    }
    sKnownCapacity = capacity;
    sMissileCount = capacity;
    sExpansionTextId = itemEntry.textId;
}

static void ReplaceExpansionText(uint16_t* textId, bool* loadFromMessageTable) {
    if ((sExpansionTextId == 0) || (*textId != sExpansionTextId)) {
        return;
    }
    sExpansionTextId = 0;
    CustomMessage msg("You got a %gMissile Expansion%w!&Missile capacity is now %r" + std::to_string(sKnownCapacity) +
                      "%w.");
    msg.AutoFormat();
    msg.LoadIntoFont();
    *loadFromMessageTable = false;
}

[[nodiscard]] static bool IsExpansionItem(const GetItemEntry& entry) {
    if (entry.modIndex != MOD_NONE) {
        return false;
    }
    switch (entry.itemId) {
        case ITEM_BOMB_BAG_30:
        case ITEM_BOMB_BAG_40:
        case ITEM_QUIVER_40:
        case ITEM_QUIVER_50:
        case ITEM_BULLET_BAG_40:
        case ITEM_BULLET_BAG_50:
        case ITEM_STICK_UPGRADE_20:
        case ITEM_STICK_UPGRADE_30:
        case ITEM_NUT_UPGRADE_30:
        case ITEM_NUT_UPGRADE_40:
            return true;
        default:
            return false;
    }
}

// A held-up item is judged by what it is, since plain sticks and nuts share the upgrades' models. Elsewhere only the
// draw id is known; the first bags (the Bomb Bag, the Bow's quiver, the Slingshot) have models of their own.
[[nodiscard]] static bool IsExpansionModel(s16 drawId) {
    const Player* player = GET_PLAYER(gPlayState);
    if ((player->stateFlags1 & PLAYER_STATE1_GETTING_ITEM) && (player->getItemEntry.gid == drawId)) {
        return IsExpansionItem(player->getItemEntry);
    }
    switch (drawId) {
        case GID_BOMB_BAG_30:
        case GID_BOMB_BAG_40:
        case GID_QUIVER_40:
        case GID_QUIVER_50:
        case GID_BULLET_BAG:
        case GID_BULLET_BAG_50:
            return true;
        default:
            return false;
    }
}

static void DrawExpansionModel(va_list args, bool* should) {
    const s16 drawId = static_cast<s16>(va_arg(args, int32_t));
    if ((gPlayState == nullptr) || !PlayableSamus_UsesSamusSkeleton(GET_PLAYER(gPlayState)->skelAnime) ||
        !IsExpansionModel(drawId)) {
        return;
    }
    SamusPickup_DrawMissileExpansion(gPlayState);
    *should = false;
}

// The Infinite Ammo cheat keeps missiles and Power Bombs full, as it does vanilla ammo.
static void RefillForInfiniteAmmo() {
    if (!GameInteractor::IsSaveLoaded(true)) {
        return;
    }
    sMissileCount = SamusMissiles_GetCapacity();
    sPowerBombCount = SAMUS_POWER_BOMB_CAPACITY;
}

static void RegisterInfiniteMissiles() {
    COND_HOOK(OnGameFrameUpdate, CVAR_PLAYABLE_SAMUS_VALUE && CVarGetInteger(CVAR_CHEAT("InfiniteAmmo"), 0),
              RefillForInfiniteAmmo);
}

static RegisterShipInitFunc infiniteInitFunc(RegisterInfiniteMissiles,
                                             { CVAR_PLAYABLE_SAMUS_NAME, CVAR_CHEAT("InfiniteAmmo") });

static void RegisterMissileExpansions() {
    sExpansionTextId = 0;
    sKnownCapacity = SamusMissiles_GetCapacity();
    COND_HOOK(OnLoadGame, CVAR_PLAYABLE_SAMUS_VALUE, [](int32_t) { sKnownCapacity = SamusMissiles_GetCapacity(); });
    COND_HOOK(OnItemReceive, CVAR_PLAYABLE_SAMUS_VALUE, GrantMissileExpansion);
    COND_HOOK(OnOpenText, CVAR_PLAYABLE_SAMUS_VALUE, ReplaceExpansionText);
    COND_VB_SHOULD(VB_DRAW_GET_ITEM_MODEL, CVAR_PLAYABLE_SAMUS_VALUE, { DrawExpansionModel(args, should); });
}

static RegisterShipInitFunc expansionInitFunc(RegisterMissileExpansions, { CVAR_PLAYABLE_SAMUS_NAME });
