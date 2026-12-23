#include <string>

#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusMissiles.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusVanillaPlacements.h"
#include "soh/Enhancements/custom-message/CustomMessageManager.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/OTRGlobals.h"
#include "soh/ShipInit.hpp"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "variables.h"
#include "overlays/actors/ovl_En_GirlA/z_en_girla.h"
void EnItem00_Draw(Actor* thisx, PlayState* play);
extern PlayState* gPlayState;
}

// Outside the randomizer, the Gravity Suit (Zora Tunic) is found where the Iron Boots were, in the Ice Cavern. King
// Zora gives nothing, and the Zora Shop sells a missile expansion in the tunic's place.
static constexpr u16 ZORA_TUNIC_DESC_TEXT_ID = 0x00AB;
static constexpr u16 ZORA_TUNIC_PROMPT_TEXT_ID = 0x0094;
static constexpr s16 SHOP_EXPANSION_PRICE = 300;
static constexpr f32 SHOP_EXPANSION_SCALE = 0.45f;
static constexpr s32 CHEST_ITEM_SHIFT = 5;
static constexpr s32 CHEST_ITEM_MASK = 0x7F;
// The Great Fairy's Double Defense becomes the Screw Attack. Her greeting comes from the cutscene, so it's recognized
// as the first text before the upgrade; Double Defense's own text is replaced with the absorb texts.
static constexpr s16 DOUBLE_DEFENSE_FOUNTAIN_SPAWN = 2;
static constexpr u16 GREAT_FAIRY_GREETING_TEXT_ID = 0x00DB;
static constexpr u16 GREAT_FAIRY_FAREWELL_TEXT_ID = 0x00DA;
static constexpr u16 DOUBLE_DEFENSE_TEXT_ID = 0x00E9;
// The Ice Arrows (the Ice Beam) trade places with the Ice Cavern's Piece of Heart, so Samus finds the beam mid-game
// instead of at the end of the Gerudo Training Ground. Shown at a randomizer freestanding item's size.
static constexpr f32 ICE_BEAM_PICKUP_SCALE = 15.0f;
static bool sHadDoubleDefense = false;
static bool sFairyGreetingReplaced = false;

[[nodiscard]] static bool IsSamus() {
    if (gPlayState == nullptr) {
        return false;
    }
    const Player* player = GET_PLAYER(gPlayState);
    return (player != nullptr) && PlayableSamus_UsesSamusSkeleton(player->skelAnime);
}

[[nodiscard]] static bool OwnsGravitySuit() {
    return CHECK_OWNED_EQUIP(EQUIP_TYPE_TUNIC, EQUIP_INV_TUNIC_ZORA);
}

static void SetChestItem(Actor& actor, s32 getItemId) {
    actor.params =
        static_cast<s16>((actor.params & ~(CHEST_ITEM_MASK << CHEST_ITEM_SHIFT)) | (getItemId << CHEST_ITEM_SHIFT));
}

static void PutGravitySuitInIronBootsChest(void* actorPtr, [[maybe_unused]] bool* result) {
    Actor& actor = *static_cast<Actor*>(actorPtr);
    if ((actor.id != ACTOR_EN_BOX) || (gPlayState->sceneNum != SCENE_ICE_CAVERN) ||
        (((actor.params >> CHEST_ITEM_SHIFT) & CHEST_ITEM_MASK) != GI_BOOTS_IRON) || !IsSamus()) {
        return;
    }
    SetChestItem(actor, GI_TUNIC_ZORA);
}

static void PutHeartPieceInIceArrowsChest(void* actorPtr, [[maybe_unused]] bool* result) {
    Actor& actor = *static_cast<Actor*>(actorPtr);
    if ((actor.id != ACTOR_EN_BOX) || (gPlayState->sceneNum != SCENE_GERUDO_TRAINING_GROUND) ||
        (((actor.params >> CHEST_ITEM_SHIFT) & CHEST_ITEM_MASK) != GI_ARROW_ICE) || !IsSamus()) {
        return;
    }
    SetChestItem(actor, GI_HEART_PIECE);
}

bool SamusVanillaPlacements_IsIceBeamPickup(const Actor& actor) {
    return (gPlayState != nullptr) && (gPlayState->sceneNum == SCENE_ICE_CAVERN) && (actor.id == ACTOR_EN_ITEM00) &&
           (actor.params == ITEM00_HEART_PIECE) && CVAR_PLAYABLE_SAMUS_VALUE && !IS_RANDO && IsSamus();
}

// Picked up as the Piece of Heart is, held up as the Ice Arrows, which Samus absorbs as the Ice Beam.
static void GiveIceBeamFromHeartPiece(va_list args, bool* should) {
    EnItem00& item = *va_arg(args, EnItem00*);
    if (!SamusVanillaPlacements_IsIceBeamPickup(item.actor)) {
        return;
    }
    *should = false;
    if (Actor_HasParent(&item.actor, gPlayState)) {
        Flags_SetCollectible(gPlayState, item.collectibleFlag);
        Actor_Kill(&item.actor);
        return;
    }
    Actor_OfferGetItemNearby(&item.actor, gPlayState, GI_ARROW_ICE);
}

static void DrawIceBeamPickup(void* actorPtr, bool* result) {
    Actor& actor = *static_cast<Actor*>(actorPtr);
    if ((actor.draw != EnItem00_Draw) || !SamusVanillaPlacements_IsIceBeamPickup(actor)) {
        return;
    }
    Matrix_Scale(ICE_BEAM_PICKUP_SCALE, ICE_BEAM_PICKUP_SCALE, ICE_BEAM_PICKUP_SCALE, MTXMODE_APPLY);
    GetItem_Draw(gPlayState, GID_ARROW_ICE);
    *result = false;
}

// The Zora Shop's Zora Tunic is a Missile Expansion for Samus. Randomizer logic can count on buying the tunic there, so
// in the randomizer it turns into the expansion only once she owns the Gravity Suit. Shopsanity's slots are left alone.
[[nodiscard]] static bool ShopStocksExpansion() {
    return (gPlayState->sceneNum == SCENE_ZORA_SHOP) && IsSamus() && (!IS_RANDO || OwnsGravitySuit());
}

[[nodiscard]] static bool IsShopExpansion(const Actor& actor) {
    return (actor.id == ACTOR_EN_GIRLA) && (actor.params == SI_ZORA_TUNIC) && ShopStocksExpansion();
}

static s32 CanBuyExpansion(PlayState* play, EnGirlA* item) {
    if (SamusMissiles_GetBoughtExpansions() > 0) {
        return CANBUY_RESULT_CANT_GET_NOW;
    }
    if (gSaveContext.rupees < item->basePrice) {
        return CANBUY_RESULT_NEED_RUPEES;
    }
    return CANBUY_RESULT_SUCCESS;
}

static void GiveExpansion(PlayState* play, EnGirlA* item) {
    SamusMissiles_BuyExpansion();
    Rupees_ChangeBy(-item->basePrice);
}

static void NoBuyEvent(PlayState* play, EnGirlA* item) {
}

// Patched once the shop has set the item up, which waits for its object to load.
static void StockExpansionInZoraShop(void* actorPtr) {
    EnGirlA& item = *static_cast<EnGirlA*>(actorPtr);
    if (!item.isInitialized || (item.canBuyFunc == CanBuyExpansion) || !IsShopExpansion(item.actor)) {
        return;
    }
    item.canBuyFunc = CanBuyExpansion;
    item.itemGiveFunc = GiveExpansion;
    item.buyEventFunc = NoBuyEvent;
    item.basePrice = SHOP_EXPANSION_PRICE;
    // Drawn as a missile expansion, like the capacity upgrades.
    item.giDrawId = GID_BOMB_BAG_30;
}

// The expansion model is sized for Samus holding it up, so it's shrunk to sit among the other shop items.
static void ShrinkShopExpansion(void* actorPtr, [[maybe_unused]] bool* result) {
    const EnGirlA& item = *static_cast<EnGirlA*>(actorPtr);
    if (item.isInitialized && (item.canBuyFunc == CanBuyExpansion)) {
        Matrix_Scale(SHOP_EXPANSION_SCALE, SHOP_EXPANSION_SCALE, SHOP_EXPANSION_SCALE, MTXMODE_APPLY);
    }
}

static void DescribeShopExpansion(uint16_t* textId, bool* loadFromMessageTable) {
    if (!ShopStocksExpansion()) {
        return;
    }
    CustomMessage msg("\x08%rMissile Expansion  300 Rupees&%wRaises Samus's missile capacity by " +
                      std::to_string(SAMUS_MISSILE_EXPANSION) + " and refills her missiles.\x09\x0A");
    msg.AutoFormat();
    msg.LoadIntoFont();
    *loadFromMessageTable = false;
}

static void PromptShopExpansion(uint16_t* textId, bool* loadFromMessageTable) {
    if (!ShopStocksExpansion()) {
        return;
    }
    CustomMessage msg("\x08Missile Expansion  300 Rupees\x09&&\x1B%gBuy&Don't buy%w");
    msg.AutoFormat();
    msg.LoadIntoFont();
    *loadFromMessageTable = false;
}

static void ReplaceText(const char* text, bool* loadFromMessageTable) {
    CustomMessage msg(text);
    msg.AutoFormat();
    msg.LoadIntoFont();
    *loadFromMessageTable = false;
}

static void ReadyGreatFairyTexts(int16_t) {
    sHadDoubleDefense = gSaveContext.isDoubleDefenseAcquired != 0;
    sFairyGreetingReplaced = false;
}

static void GreetSamusAtDoubleDefenseFountain(uint16_t* textId, bool* loadFromMessageTable) {
    if ((gPlayState->sceneNum != SCENE_GREAT_FAIRYS_FOUNTAIN_MAGIC) ||
        (gPlayState->curSpawn != DOUBLE_DEFENSE_FOUNTAIN_SPAWN) || sHadDoubleDefense || sFairyGreetingReplaced ||
        gSaveContext.isDoubleDefenseAcquired || (gPlayState->csCtx.state == CS_STATE_IDLE) ||
        (*textId == GREAT_FAIRY_GREETING_TEXT_ID) || (*textId == GREAT_FAIRY_FAREWELL_TEXT_ID) ||
        (*textId == DOUBLE_DEFENSE_TEXT_ID) || !IsSamus()) {
        return;
    }

    sFairyGreetingReplaced = true;
    ReplaceText("Welcome, Samus! Your suit has served you well, but it can do more. Receive my power, and let it "
                "spin with the strength of a storm!",
                loadFromMessageTable);
}

static void RegisterSamusVanillaPlacements() {
    const bool active = CVAR_PLAYABLE_SAMUS_VALUE && !IS_RANDO;

    COND_HOOK(ShouldActorInit, active, PutGravitySuitInIronBootsChest);
    COND_HOOK(ShouldActorInit, active, PutHeartPieceInIceArrowsChest);
    COND_VB_SHOULD(VB_GIVE_ITEM_FROM_ITEM_00, active, { GiveIceBeamFromHeartPiece(args, should); });
    COND_ID_HOOK(ShouldActorDraw, ACTOR_EN_ITEM00, active, DrawIceBeamPickup);
    const bool samus = CVAR_PLAYABLE_SAMUS_VALUE;
    COND_ID_HOOK(OnActorUpdate, ACTOR_EN_GIRLA, samus, StockExpansionInZoraShop);
    COND_ID_HOOK(ShouldActorDraw, ACTOR_EN_GIRLA, samus, ShrinkShopExpansion);
    COND_ID_HOOK(OnOpenText, ZORA_TUNIC_DESC_TEXT_ID, samus, DescribeShopExpansion);
    COND_ID_HOOK(OnOpenText, ZORA_TUNIC_PROMPT_TEXT_ID, samus, PromptShopExpansion);
    COND_HOOK(OnSceneInit, active, ReadyGreatFairyTexts);
    COND_HOOK(OnOpenText, active, GreetSamusAtDoubleDefenseFountain);
    // Owning the suit already, King Zora only thanks Samus.
    COND_VB_SHOULD(VB_KING_ZORA_TUNIC_CHECK, active, {
        if (IsSamus()) {
            *should = true;
        }
    });
    // Sheik waits for the Gravity Suit instead of the Iron Boots before teaching the Serenade of Water.
    COND_VB_SHOULD(VB_SHIEK_PREPARE_TO_GIVE_SERENADE_OF_WATER, active, {
        if (IsSamus()) {
            *should =
                !OwnsGravitySuit() && !Flags_GetEventChkInf(EVENTCHKINF_LEARNED_SERENADE_OF_WATER) && LINK_IS_ADULT;
        }
    });
    COND_VB_SHOULD(VB_BE_ELIGIBLE_FOR_SERENADE_OF_WATER, active, {
        if (IsSamus()) {
            *should = OwnsGravitySuit() && !Flags_GetEventChkInf(EVENTCHKINF_LEARNED_SERENADE_OF_WATER);
        }
    });
}

static RegisterShipInitFunc initFunc(RegisterSamusVanillaPlacements, { CVAR_PLAYABLE_SAMUS_NAME, "IS_RANDO" });
