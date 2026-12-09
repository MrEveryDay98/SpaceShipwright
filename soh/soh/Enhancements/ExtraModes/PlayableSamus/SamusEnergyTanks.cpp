#include <string>

#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/custom-message/CustomMessageManager.h"
#include "soh/Enhancements/custom-message/CustomMessageTypes.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ResourceManagerHelpers.h"
#include "soh/ShipInit.hpp"
#include "soh/frame_interpolation.h"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "variables.h"
extern PlayState* gPlayState;
void EnItem00_Draw(Actor* thisx, PlayState* play);
void ItemBHeart_Draw(Actor* thisx, PlayState* play);
}

// Pieces of Heart are Energy Tank Parts and Heart Containers are Energy Tanks. The vanilla piece texts (four in a row,
// for the treasure chest game too) are picked by the pieces held before this one, as is the replacement.
static constexpr u16 TEXT_HEART_PIECE_WIN = 0x00FA;
static constexpr s32 PARTS_PER_TANK = 4;
// Sized like the get-item models; a part is the tank at half size with pink materials.
static constexpr f32 TANK_MODEL_SCALE = 0.8f;
static constexpr f32 PART_MODEL_SCALE = TANK_MODEL_SCALE * 0.5f;
// The scale En_Item00 draws get-item models at for 3D drops.
static constexpr f32 ITEM00_GET_ITEM_SCALE = 21.0f;

[[nodiscard]] static bool IsSamus() {
    return PlayableSamus_UsesSamusSkeleton(GET_PLAYER(gPlayState)->skelAnime);
}

[[nodiscard]] static s32 PartsHeld() {
    return static_cast<s32>((gSaveContext.inventory.questItems & 0xF0000000) >> 0x1C);
}

static void ReplaceTankPartText(uint16_t* textId, bool* loadFromMessageTable) {
    if (!IsSamus()) {
        return;
    }
    const bool won = *textId >= TEXT_HEART_PIECE_WIN;
    const s32 remaining = PARTS_PER_TANK - 1 - PartsHeld();
    std::string text = won ? "You won an %rEnergy Tank Part%w!&" : "You got an %rEnergy Tank Part%w!&";
    if (remaining <= 0) {
        text += "That makes four: Samus's suit assembled a new %rEnergy Tank%w!";
    } else {
        text += "Collect %r" + std::to_string(remaining) + "%w more to assemble an %rEnergy Tank%w.";
    }
    CustomMessage msg(text, TEXTBOX_TYPE_BLUE);
    msg.AutoFormat(ITEM_HEART_PIECE);
    msg.LoadIntoFont();
    *loadFromMessageTable = false;
}

static void ReplaceTankText([[maybe_unused]] uint16_t* textId, bool* loadFromMessageTable) {
    if (!IsSamus()) {
        return;
    }
    CustomMessage msg("You got an %rEnergy Tank%w!&Samus's maximum energy rose by one tank.");
    msg.AutoFormat(ITEM_HEART_CONTAINER);
    msg.LoadIntoFont();
    *loadFromMessageTable = false;
}

// Drawn at the current matrix, like a get-item model.
static void DrawTankModel(PlayState* play, bool part) {
    Gfx* dList =
        ResourceMgr_LoadGfxByName(part ? PLAYABLE_SAMUS_ENERGY_TANK_PART_DL_PATH : PLAYABLE_SAMUS_ENERGY_TANK_DL_PATH);
    if (dList == nullptr) {
        return;
    }
    const f32 scale = part ? PART_MODEL_SCALE : TANK_MODEL_SCALE;

    OPEN_DISPS(play->state.gfxCtx);
    Gfx_SetupDL_25Opa(play->state.gfxCtx);
    Matrix_Push();
    Matrix_Scale(scale, scale, scale, MTXMODE_APPLY);
    gSPMatrix(POLY_OPA_DISP++, MATRIX_NEWMTX(play->state.gfxCtx), G_MTX_NOPUSH | G_MTX_LOAD | G_MTX_MODELVIEW);
    gSPDisplayList(POLY_OPA_DISP++, dList);
    Matrix_Pop();
    CLOSE_DISPS(play->state.gfxCtx);
}

[[nodiscard]] static bool IsTankModelInstalled() {
    return ResourceMgr_FileExists("__OTR__" PLAYABLE_SAMUS_ENERGY_TANK_DL_PATH) != 0;
}

static void DrawTankGetItemModel(va_list args, bool* should) {
    const s16 drawId = static_cast<s16>(va_arg(args, int32_t));
    if (((drawId != GID_HEART_CONTAINER) && (drawId != GID_HEART_PIECE)) || (gPlayState == nullptr) || !IsSamus() ||
        !IsTankModelInstalled()) {
        return;
    }
    DrawTankModel(gPlayState, drawId == GID_HEART_PIECE);
    *should = false;
}

static void DrawPlacedTank(Actor& actor, bool part, bool* result) {
    if (!IsSamus() || !IsTankModelInstalled()) {
        return;
    }
    func_8002EBCC(&actor, gPlayState, 0);
    DrawTankModel(gPlayState, part);
    *result = false;
}

static void DrawPlacedTankPart(void* actorPtr, bool* result) {
    Actor& actor = *static_cast<Actor*>(actorPtr);
    if ((actor.draw != EnItem00_Draw) ||
        ((actor.params != ITEM00_HEART_PIECE) && (actor.params != ITEM00_HEART_CONTAINER))) {
        return;
    }
    Matrix_Scale(ITEM00_GET_ITEM_SCALE, ITEM00_GET_ITEM_SCALE, ITEM00_GET_ITEM_SCALE, MTXMODE_APPLY);
    DrawPlacedTank(actor, actor.params == ITEM00_HEART_PIECE, result);
}

static void DrawBossTank(void* actorPtr, bool* result) {
    Actor& actor = *static_cast<Actor*>(actorPtr);
    if (actor.draw == ItemBHeart_Draw) {
        DrawPlacedTank(actor, false, result);
    }
}

static void RegisterSamusEnergyTanks() {
    const bool samus = CVAR_PLAYABLE_SAMUS_VALUE;
    const bool vanillaSave = samus && !IS_RANDO;

    COND_ID_HOOK(OnOpenText, TEXT_HEART_PIECE, CVAR_PLAYABLE_SAMUS_VALUE, ReplaceTankPartText);
    COND_ID_HOOK(OnOpenText, TEXT_HEART_PIECE + 1, CVAR_PLAYABLE_SAMUS_VALUE, ReplaceTankPartText);
    COND_ID_HOOK(OnOpenText, TEXT_HEART_PIECE + 2, CVAR_PLAYABLE_SAMUS_VALUE, ReplaceTankPartText);
    COND_ID_HOOK(OnOpenText, TEXT_HEART_PIECE + 3, CVAR_PLAYABLE_SAMUS_VALUE, ReplaceTankPartText);
    COND_ID_HOOK(OnOpenText, TEXT_HEART_PIECE_WIN, CVAR_PLAYABLE_SAMUS_VALUE, ReplaceTankPartText);
    COND_ID_HOOK(OnOpenText, TEXT_HEART_PIECE_WIN + 1, CVAR_PLAYABLE_SAMUS_VALUE, ReplaceTankPartText);
    COND_ID_HOOK(OnOpenText, TEXT_HEART_PIECE_WIN + 2, CVAR_PLAYABLE_SAMUS_VALUE, ReplaceTankPartText);
    COND_ID_HOOK(OnOpenText, TEXT_HEART_PIECE_WIN + 3, CVAR_PLAYABLE_SAMUS_VALUE, ReplaceTankPartText);
    COND_ID_HOOK(OnOpenText, TEXT_HEART_CONTAINER, CVAR_PLAYABLE_SAMUS_VALUE, ReplaceTankText);
    COND_VB_SHOULD(VB_DRAW_GET_ITEM_MODEL, samus, { DrawTankGetItemModel(args, should); });
    // Randomized pieces and containers draw their own item, so only vanilla saves swap the placed models.
    COND_ID_HOOK(ShouldActorDraw, ACTOR_EN_ITEM00, vanillaSave, DrawPlacedTankPart);
    COND_ID_HOOK(ShouldActorDraw, ACTOR_ITEM_B_HEART, vanillaSave, DrawBossTank);
}

static RegisterShipInitFunc initFunc(RegisterSamusEnergyTanks, { CVAR_PLAYABLE_SAMUS_NAME, "IS_RANDO" });
