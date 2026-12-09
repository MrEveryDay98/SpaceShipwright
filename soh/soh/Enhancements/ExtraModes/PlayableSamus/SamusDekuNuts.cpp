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

// Samus has no Deku Nuts. Shops and scrubs sell missiles in their place (`SamusShopItems.cpp`). Outside the randomizer,
// nuts placed in the world never appear, chests that held them hold a blue rupee and any she has are taken away. Nut
// capacity upgrades stay missile expansions.
static constexpr s32 CHEST_ITEM_SHIFT = 5;
static constexpr s32 CHEST_ITEM_MASK = 0x7F;

[[nodiscard]] static bool IsSamus() {
    const Player* player = (gPlayState != nullptr) ? GET_PLAYER(gPlayState) : nullptr;
    return (player != nullptr) && PlayableSamus_UsesSamusSkeleton(player->skelAnime);
}

[[nodiscard]] static bool IsNutGetItem(s32 getItemId) {
    return (getItemId == GI_NUTS_5) || (getItemId == GI_NUTS_10) || (getItemId == GI_NUTS_5_2);
}

static void SkipPlacedNuts(void* actorPtr, bool* result) {
    if (((static_cast<Actor*>(actorPtr)->params & 0xFF) == ITEM00_NUTS) && IsSamus()) {
        *result = false;
    }
}

static void SwapNutChest(void* actorPtr, [[maybe_unused]] bool* result) {
    Actor& chest = *static_cast<Actor*>(actorPtr);
    if (!IsNutGetItem((chest.params >> CHEST_ITEM_SHIFT) & CHEST_ITEM_MASK) || !IsSamus()) {
        return;
    }
    chest.params =
        static_cast<s16>((chest.params & ~(CHEST_ITEM_MASK << CHEST_ITEM_SHIFT)) | (GI_RUPEE_BLUE << CHEST_ITEM_SHIFT));
}

static void TakeNuts() {
    if ((INV_CONTENT(ITEM_NUT) == ITEM_NUT) && IsSamus()) {
        Inventory_DeleteItem(ITEM_NUT, SLOT(ITEM_NUT));
        AMMO(ITEM_NUT) = 0;
    }
}

static void RegisterSamusDekuNuts() {
    const bool vanillaSave = CVAR_PLAYABLE_SAMUS_VALUE && !IS_RANDO;
    COND_ID_HOOK(ShouldActorInit, ACTOR_EN_ITEM00, vanillaSave, SkipPlacedNuts);
    COND_ID_HOOK(ShouldActorInit, ACTOR_EN_BOX, vanillaSave, SwapNutChest);
    COND_HOOK(OnPlayerUpdate, vanillaSave, TakeNuts);
}

static RegisterShipInitFunc initFunc(RegisterSamusDekuNuts, { CVAR_PLAYABLE_SAMUS_NAME, "IS_RANDO" });
