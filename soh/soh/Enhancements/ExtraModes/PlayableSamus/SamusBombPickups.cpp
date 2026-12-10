#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ShipInit.hpp"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "variables.h"
extern PlayState* gPlayState;
}

// Samus's morph ball bombs are infinite, so every bomb refill she finds is a blue rupee instead: pickups placed in the
// world or dropped (bombchu drops still turn them into bombchus), chests, and the randomizer's bomb items.
static constexpr s32 CHEST_ITEM_SHIFT = 5;
static constexpr s32 CHEST_ITEM_MASK = 0x7F;

[[nodiscard]] static bool IsSamus() {
    const Player* player = (gPlayState != nullptr) ? GET_PLAYER(gPlayState) : nullptr;
    return (player != nullptr) && PlayableSamus_UsesSamusSkeleton(player->skelAnime);
}

[[nodiscard]] static bool IsBombPickup(s16 params) {
    const s16 item = params & 0xFF;
    return (item == ITEM00_BOMBS_A) || (item == ITEM00_BOMBS_B) || (item == ITEM00_BOMBS_SPECIAL);
}

[[nodiscard]] static bool IsBombGetItem(s32 getItemId) {
    return (getItemId == GI_BOMBS_1) || (getItemId == GI_BOMBS_5) || (getItemId == GI_BOMBS_10) ||
           (getItemId == GI_BOMBS_20) || (getItemId == GI_BOMBS_30);
}

static void SwapBombPickup(void* actorPtr, [[maybe_unused]] bool* result) {
    Actor& pickup = *static_cast<Actor*>(actorPtr);
    if (IsBombPickup(pickup.params) && IsSamus()) {
        pickup.params = static_cast<s16>((pickup.params & ~0xFF) | ITEM00_RUPEE_BLUE);
    }
}

static void SwapBombChest(void* actorPtr, [[maybe_unused]] bool* result) {
    Actor& chest = *static_cast<Actor*>(actorPtr);
    if (!IsBombGetItem((chest.params >> CHEST_ITEM_SHIFT) & CHEST_ITEM_MASK) || !IsSamus()) {
        return;
    }
    chest.params =
        static_cast<s16>((chest.params & ~(CHEST_ITEM_MASK << CHEST_ITEM_SHIFT)) | (GI_RUPEE_BLUE << CHEST_ITEM_SHIFT));
}

static void RegisterSamusBombPickups() {
    const bool samus = CVAR_PLAYABLE_SAMUS_VALUE;

    COND_ID_HOOK(ShouldActorInit, ACTOR_EN_ITEM00, samus, SwapBombPickup);
    COND_ID_HOOK(ShouldActorInit, ACTOR_EN_BOX, samus && !IS_RANDO, SwapBombChest);
    COND_VB_SHOULD(VB_BE_ABLE_TO_OBTAIN_RANDOMIZER_BOMBS, samus, {
        if (IsSamus()) {
            *should = false;
        }
    });
}

static RegisterShipInitFunc initFunc(RegisterSamusBombPickups, { CVAR_PLAYABLE_SAMUS_NAME, "IS_RANDO" });
