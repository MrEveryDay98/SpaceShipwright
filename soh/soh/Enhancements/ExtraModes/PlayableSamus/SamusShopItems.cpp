#include <libultraship/bridge/consolevariablebridge.h>

#include <algorithm>
#include <iterator>
#include <string>

#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusAbilities.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusMissiles.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusPickup.h"
#include "soh/Enhancements/custom-message/CustomMessageManager.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ShipInit.hpp"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "variables.h"
#include "overlays/actors/ovl_En_Dns/z_en_dns.h"
#include "overlays/actors/ovl_En_GirlA/z_en_girla.h"
extern PlayState* gPlayState;
}

// Shops sell Samus's own supplies in place of things she can't use: missiles for Deku Nuts and arrows, and large
// energy for Recovery Hearts and Deku Seeds. Missiles show as a bundle of one missile per ten sold. Outside the
// randomizer, the business scrubs that sold nuts, arrows and seeds sell a full missile refill, as many missiles as
// arrows, and large energy.
static constexpr f32 SHOP_MODEL_SCALE = 0.45f;
static constexpr s16 LARGE_ENERGY_HEALTH = 0x30;
static constexpr u8 MISSILES_PER_BUNDLED_MODEL = 10;

enum class Supply { Missiles, Energy };

struct ShopSwap {
    s16 params;
    Supply supply;
    s16 price;
    u8 amount;
    u16 descTextId;
    u16 promptTextId;
};

static constexpr ShopSwap SHOP_SWAPS[] = {
    { SI_DEKU_NUTS_5, Supply::Missiles, 15, 5, 0x00B2, 0x007F },
    { SI_DEKU_NUTS_10, Supply::Missiles, 30, 10, 0x00A2, 0x0087 },
    { SI_ARROWS_10, Supply::Missiles, 20, 10, 0x00A0, 0x008A },
    { SI_ARROWS_30, Supply::Missiles, 60, 30, 0x00C1, 0x009B },
    { SI_ARROWS_50, Supply::Missiles, 90, 50, 0x00B0, 0x007D },
    { SI_RECOVERY_HEART, Supply::Energy, 10, 0, 0x00AC, 0x0095 },
    { SI_DEKU_SEEDS_30, Supply::Energy, 10, 0, 0x00DF, 0x00DE },
};

static constexpr u16 NUT_SCRUB_OFFER_TEXT_ID = 0x10A0;
static constexpr u16 SEED_SCRUB_OFFER_TEXT_ID = 0x10CA;
static constexpr u16 ARROW_SCRUB_OFFER_TEXT_ID = 0x10CD;

static u32 CanBuyScrubMissiles(EnDns* scrub);
static u32 CanBuyScrubEnergy(EnDns* scrub);
static void PayForScrubMissiles(EnDns* scrub);
static void PayForScrubEnergy(EnDns* scrub);
// An amount of 0 fills the missiles up.
static DnsItemEntry sScrubMissileRefill = { 20, 0, GI_NONE, CanBuyScrubMissiles, PayForScrubMissiles };
static DnsItemEntry sScrubMissiles = { 70, 30, GI_NONE, CanBuyScrubMissiles, PayForScrubMissiles };
static DnsItemEntry sScrubEnergy = { 40, 1, GI_NONE, CanBuyScrubEnergy, PayForScrubEnergy };

[[nodiscard]] static bool IsSamus() {
    const Player* player = (gPlayState != nullptr) ? GET_PLAYER(gPlayState) : nullptr;
    return (player != nullptr) && PlayableSamus_UsesSamusSkeleton(player->skelAnime);
}

[[nodiscard]] static bool OwnsMissiles() {
    return SamusAbilities_Owns(SamusAbility::Missiles) || SamusAbilities_Owns(SamusAbility::SuperMissile);
}

[[nodiscard]] static const ShopSwap* FindSwap(s16 params) {
    for (const ShopSwap& swap : SHOP_SWAPS) {
        if (swap.params == params) {
            return &swap;
        }
    }
    return nullptr;
}

[[nodiscard]] static const ShopSwap* FindSwapByText(u16 textId) {
    for (const ShopSwap& swap : SHOP_SWAPS) {
        if ((swap.descTextId == textId) || (swap.promptTextId == textId)) {
            return &swap;
        }
    }
    return nullptr;
}

[[nodiscard]] static bool CanUse(Supply supply) {
    switch (supply) {
        case Supply::Missiles:
            return OwnsMissiles() && !SamusMissiles_IsFull();
        case Supply::Energy:
            return gSaveContext.health < gSaveContext.healthCapacity;
    }
    return false;
}

static s32 CanBuyShopSupply(PlayState* play, EnGirlA* item) {
    const ShopSwap* swap = FindSwap(item->actor.params);
    if ((swap == nullptr) || !CanUse(swap->supply)) {
        return CANBUY_RESULT_CANT_GET_NOW;
    }
    if (gSaveContext.rupees < item->basePrice) {
        return CANBUY_RESULT_NEED_RUPEES;
    }
    return CANBUY_RESULT_SUCCESS;
}

static void GiveShopSupply(PlayState* play, EnGirlA* item) {
    const ShopSwap* swap = FindSwap(item->actor.params);
    if (swap == nullptr) {
        return;
    }
    if (swap->supply == Supply::Energy) {
        Health_ChangeBy(play, LARGE_ENERGY_HEALTH);
    } else {
        SamusMissiles_Add(swap->amount);
    }
    Rupees_ChangeBy(-item->basePrice);
}

static void NoBuyEvent(PlayState* play, EnGirlA* item) {
}

// Patched once the shop has set the item up, which waits for its object to load.
static void StockShopSupply(void* actorPtr) {
    EnGirlA& item = *static_cast<EnGirlA*>(actorPtr);
    if (!item.isInitialized || (item.canBuyFunc == CanBuyShopSupply) || !IsSamus()) {
        return;
    }
    const ShopSwap* swap = FindSwap(item.actor.params);
    if (swap == nullptr) {
        return;
    }
    item.canBuyFunc = CanBuyShopSupply;
    item.itemGiveFunc = GiveShopSupply;
    item.buyEventFunc = NoBuyEvent;
    item.basePrice = swap->price;
}

static void DrawShopSupply(void* actorPtr, bool* result) {
    EnGirlA& item = *static_cast<EnGirlA*>(actorPtr);
    const ShopSwap* swap = FindSwap(item.actor.params);
    if (!item.isInitialized || (item.canBuyFunc != CanBuyShopSupply) || (swap == nullptr)) {
        return;
    }
    Matrix_RotateY(static_cast<f32>(BINANG_TO_RAD(item.yRotation)), MTXMODE_APPLY);
    Matrix_Scale(SHOP_MODEL_SCALE, SHOP_MODEL_SCALE, SHOP_MODEL_SCALE, MTXMODE_APPLY);
    if (swap->supply == Supply::Energy) {
        SamusPickup_DrawLargeEnergyModel(gPlayState);
    } else {
        SamusPickup_DrawMissileModel(gPlayState, std::max(swap->amount / MISSILES_PER_BUNDLED_MODEL, 1));
    }
    *result = false;
}

static void LoadText(const std::string& text, bool* loadFromMessageTable) {
    CustomMessage msg(text);
    msg.AutoFormat();
    msg.LoadIntoFont();
    *loadFromMessageTable = false;
}

[[nodiscard]] static std::string SupplyName(const ShopSwap& swap) {
    switch (swap.supply) {
        case Supply::Missiles:
            return std::to_string(swap.amount) + " Missiles";
        case Supply::Energy:
            return "Large Energy";
    }
    return "";
}

[[nodiscard]] static std::string SupplyDescription(const ShopSwap& swap) {
    switch (swap.supply) {
        case Supply::Missiles:
            return "Refills " + std::to_string(swap.amount) + " of Samus's missiles.";
        case Supply::Energy:
            return "Restores three cells of Samus's energy.";
    }
    return "";
}

static void DescribeShopSupply(uint16_t* textId, bool* loadFromMessageTable) {
    const ShopSwap* swap = FindSwapByText(*textId);
    if ((swap == nullptr) || !IsSamus()) {
        return;
    }
    const std::string heading = SupplyName(*swap) + "  " + std::to_string(swap->price) + " Rupees";
    if (*textId == swap->descTextId) {
        LoadText("\x08%r" + heading + "&%w" + SupplyDescription(*swap) + "\x09\x0A", loadFromMessageTable);
    } else {
        LoadText("\x08" + heading + "\x09&&\x1B%gBuy&Don't buy%w", loadFromMessageTable);
    }
}

static u32 CanBuyScrubMissiles(EnDns* scrub) {
    if (!OwnsMissiles()) {
        return DNS_CANBUY_RESULT_CANT_GET_NOW;
    }
    if (SamusMissiles_IsFull()) {
        return DNS_CANBUY_RESULT_CAPACITY_FULL;
    }
    if (gSaveContext.rupees < scrub->dnsItemEntry->itemPrice) {
        return DNS_CANBUY_RESULT_NEED_RUPEES;
    }
    return DNS_CANBUY_RESULT_SUCCESS;
}

static u32 CanBuyScrubEnergy(EnDns* scrub) {
    if (gSaveContext.health >= gSaveContext.healthCapacity) {
        return DNS_CANBUY_RESULT_CAPACITY_FULL;
    }
    if (gSaveContext.rupees < scrub->dnsItemEntry->itemPrice) {
        return DNS_CANBUY_RESULT_NEED_RUPEES;
    }
    return DNS_CANBUY_RESULT_SUCCESS;
}

static void PayForScrubMissiles(EnDns* scrub) {
    const u16 amount = scrub->dnsItemEntry->itemAmount;
    Rupees_ChangeBy(-scrub->dnsItemEntry->itemPrice);
    SamusMissiles_Add((amount == 0) ? SamusMissiles_GetCapacity() : static_cast<u8>(amount));
    Sfx_PlaySfxCentered(NA_SE_SY_GET_ITEM);
}

static void PayForScrubEnergy(EnDns* scrub) {
    Rupees_ChangeBy(-scrub->dnsItemEntry->itemPrice);
    Health_ChangeBy(gPlayState, LARGE_ENERGY_HEALTH);
}

[[nodiscard]] static bool IsScrubSupply(const EnDns& scrub) {
    return (scrub.dnsItemEntry == &sScrubMissileRefill) || (scrub.dnsItemEntry == &sScrubMissiles) ||
           (scrub.dnsItemEntry == &sScrubEnergy);
}

// A child arrow scrub has already turned into a seed scrub by now.
static void StockScrubSupply(void* actorPtr) {
    EnDns& scrub = *static_cast<EnDns*>(actorPtr);
    if (!IsSamus()) {
        return;
    }
    switch (scrub.actor.params) {
        case DNS_TYPE_DEKU_NUTS_5:
            scrub.dnsItemEntry = &sScrubMissileRefill;
            break;
        case DNS_TYPE_ARROWS_30:
            scrub.dnsItemEntry = &sScrubMissiles;
            break;
        case DNS_TYPE_DEKU_SEEDS_30:
            scrub.dnsItemEntry = &sScrubEnergy;
            break;
        default:
            break;
    }
}

static void OfferScrubMissileRefill(uint16_t* textId, bool* loadFromMessageTable) {
    if (IsSamus()) {
        LoadText("I'll fill up all your %rmissiles%w for %r20 Rupees%w!&\x1B%gOK&No way%w", loadFromMessageTable);
    }
}

static void OfferScrubMissiles(uint16_t* textId, bool* loadFromMessageTable) {
    if (IsSamus()) {
        LoadText("I'll sell you %r30 missiles%w for %r70 Rupees%w!&\x1B%gOK&No way%w", loadFromMessageTable);
    }
}

static void OfferScrubEnergy(uint16_t* textId, bool* loadFromMessageTable) {
    if (IsSamus()) {
        LoadText("I'll sell you %yLarge Energy%w for %r40 Rupees%w!&\x1B%gOK&No way%w", loadFromMessageTable);
    }
}

static void RegisterSamusShopItems() {
    const bool samus = CVAR_PLAYABLE_SAMUS_VALUE;
    const bool vanillaSave = samus && !IS_RANDO;

    COND_ID_HOOK(OnActorUpdate, ACTOR_EN_GIRLA, samus, StockShopSupply);
    COND_ID_HOOK(ShouldActorDraw, ACTOR_EN_GIRLA, samus, DrawShopSupply);
    static_assert(std::size(SHOP_SWAPS) == 7, "Every swap needs its two text hooks");
    COND_ID_HOOK(OnOpenText, SHOP_SWAPS[0].descTextId, samus, DescribeShopSupply);
    COND_ID_HOOK(OnOpenText, SHOP_SWAPS[0].promptTextId, samus, DescribeShopSupply);
    COND_ID_HOOK(OnOpenText, SHOP_SWAPS[1].descTextId, samus, DescribeShopSupply);
    COND_ID_HOOK(OnOpenText, SHOP_SWAPS[1].promptTextId, samus, DescribeShopSupply);
    COND_ID_HOOK(OnOpenText, SHOP_SWAPS[2].descTextId, samus, DescribeShopSupply);
    COND_ID_HOOK(OnOpenText, SHOP_SWAPS[2].promptTextId, samus, DescribeShopSupply);
    COND_ID_HOOK(OnOpenText, SHOP_SWAPS[3].descTextId, samus, DescribeShopSupply);
    COND_ID_HOOK(OnOpenText, SHOP_SWAPS[3].promptTextId, samus, DescribeShopSupply);
    COND_ID_HOOK(OnOpenText, SHOP_SWAPS[4].descTextId, samus, DescribeShopSupply);
    COND_ID_HOOK(OnOpenText, SHOP_SWAPS[4].promptTextId, samus, DescribeShopSupply);
    COND_ID_HOOK(OnOpenText, SHOP_SWAPS[5].descTextId, samus, DescribeShopSupply);
    COND_ID_HOOK(OnOpenText, SHOP_SWAPS[5].promptTextId, samus, DescribeShopSupply);
    COND_ID_HOOK(OnOpenText, SHOP_SWAPS[6].descTextId, samus, DescribeShopSupply);
    COND_ID_HOOK(OnOpenText, SHOP_SWAPS[6].promptTextId, samus, DescribeShopSupply);

    COND_ID_HOOK(OnActorInit, ACTOR_EN_DNS, vanillaSave, StockScrubSupply);
    COND_ID_HOOK(OnOpenText, NUT_SCRUB_OFFER_TEXT_ID, vanillaSave, OfferScrubMissileRefill);
    COND_ID_HOOK(OnOpenText, ARROW_SCRUB_OFFER_TEXT_ID, vanillaSave, OfferScrubMissiles);
    COND_ID_HOOK(OnOpenText, SEED_SCRUB_OFFER_TEXT_ID, vanillaSave, OfferScrubEnergy);
    // The scrub hands its supply over as it's paid, not as a held-up item.
    COND_VB_SHOULD(VB_GIVE_ITEM_FROM_BUSINESS_SCRUB, vanillaSave, {
        if (IsScrubSupply(*va_arg(args, EnDns*))) {
            *should = false;
        }
    });
}

static RegisterShipInitFunc initFunc(RegisterSamusShopItems, { CVAR_PLAYABLE_SAMUS_NAME, "IS_RANDO" });
