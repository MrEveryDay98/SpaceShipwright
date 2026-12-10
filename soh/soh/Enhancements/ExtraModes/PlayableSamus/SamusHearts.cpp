#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusPickup.h"
#include "soh/Enhancements/custom-message/CustomMessageManager.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ShipInit.hpp"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "variables.h"
extern PlayState* gPlayState;
}

// Recovery Hearts are Samus's large energy pickups, which restore three cells. A heart she gets anywhere (chests,
// randomizer items) shows the large energy model and text and heals the two cells more. Hearts placed in the world are
// large energy pickups instead, except randomizer checks; shop hearts are restocked in `SamusShopItems.cpp`.
static constexpr u16 RECOVERY_HEART_TEXT_ID = 0x0055;
static constexpr s16 EXTRA_ENERGY_HEALTH = 0x20;
static constexpr s32 ITEM00_FLAG_SHIFT = 8;
static constexpr s32 ITEM00_FLAG_MASK = 0x3F;

[[nodiscard]] static bool IsSamus() {
    const Player* player = (gPlayState != nullptr) ? GET_PLAYER(gPlayState) : nullptr;
    return (player != nullptr) && PlayableSamus_UsesSamusSkeleton(player->skelAnime);
}

static void SwapPlacedHeart(void* actorPtr, bool* result) {
    const Actor& heart = *static_cast<Actor*>(actorPtr);
    if (((heart.params & 0xFF) != ITEM00_HEART) || !IsSamus()) {
        return;
    }
    SamusPickup_SpawnPlacedEnergy(gPlayState, heart.world.pos.x, heart.world.pos.y, heart.world.pos.z,
                                  (heart.params >> ITEM00_FLAG_SHIFT) & ITEM00_FLAG_MASK);
    *result = false;
}

// The randomizer turns hearts that are checks into the check's item while they're set up, so the rest are swapped
// after.
static void SwapRandomizerPlacedHeart(void* actorPtr) {
    Actor& heart = *static_cast<Actor*>(actorPtr);
    if ((heart.update == nullptr) || ((heart.params & 0xFF) != ITEM00_HEART) || !IsSamus()) {
        return;
    }
    SamusPickup_SpawnPlacedEnergy(gPlayState, heart.world.pos.x, heart.world.pos.y, heart.world.pos.z,
                                  (heart.params >> ITEM00_FLAG_SHIFT) & ITEM00_FLAG_MASK);
    Actor_Kill(&heart);
}

static void HealExtraForHeart(GetItemEntry entry) {
    if ((entry.modIndex == MOD_NONE) && (entry.itemId == ITEM_HEART) && IsSamus()) {
        Health_ChangeBy(gPlayState, EXTRA_ENERGY_HEALTH);
    }
}

static void ReplaceHeartText(uint16_t* textId, bool* loadFromMessageTable) {
    if (!IsSamus()) {
        return;
    }
    CustomMessage msg("You got %yLarge Energy%w!&Three cells of Samus's energy are restored.");
    msg.AutoFormat();
    msg.LoadIntoFont();
    *loadFromMessageTable = false;
}

static void RegisterSamusHearts() {
    const bool samus = CVAR_PLAYABLE_SAMUS_VALUE;

    COND_ID_HOOK(ShouldActorInit, ACTOR_EN_ITEM00, samus && !IS_RANDO, SwapPlacedHeart);
    COND_ID_HOOK(OnActorInit, ACTOR_EN_ITEM00, samus && IS_RANDO, SwapRandomizerPlacedHeart);
    COND_HOOK(OnItemReceive, samus, HealExtraForHeart);
    COND_ID_HOOK(OnOpenText, RECOVERY_HEART_TEXT_ID, samus, ReplaceHeartText);
    COND_VB_SHOULD(VB_DRAW_GET_ITEM_MODEL, samus, {
        if ((static_cast<s16>(va_arg(args, int32_t)) == GID_HEART) && IsSamus()) {
            SamusPickup_DrawLargeEnergyModel(gPlayState);
            *should = false;
        }
    });
}

static RegisterShipInitFunc initFunc(RegisterSamusHearts, { CVAR_PLAYABLE_SAMUS_NAME, "IS_RANDO" });
