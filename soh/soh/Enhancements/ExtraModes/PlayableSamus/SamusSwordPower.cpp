#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/MorphBall.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusAbilities.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusAbsorb.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusSwordPower.h"
#include "soh/Enhancements/custom-message/CustomMessageManager.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/SaveManager.h"
#include "soh/ShipInit.hpp"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "variables.h"
extern PlayState* gPlayState;
}

// A sword given during play has its power absorbed once Samus has been free for a moment, after its cutscenes and
// text. The Giant's Knife wears out from her beam hits as it would from Link's swings.
static constexpr s16 FREE_FRAMES_BEFORE_ABSORB = 30;
// Any message id: the break text replaces it.
static constexpr u16 KNIFE_BROKE_TEXT_ID = 0x000C;

enum class BreakTextStep : u8 {
    None,
    Pending,
    Showing,
};

static s16 sFreeFrames = 0;
static BreakTextStep sBreakText = BreakTextStep::None;
static bool sOpeningBreakText = false;

[[nodiscard]] static bool IsFree(const Player& player, PlayState* play) {
    return (play->csCtx.state == CS_STATE_IDLE) && !Player_InCsMode(play) && (play->msgCtx.msgMode == MSGMODE_NONE) &&
           (play->transitionTrigger == TRANS_TRIGGER_OFF) && (player.actor.bgCheckFlags & BGCHECKFLAG_GROUND) &&
           !MorphBall_IsActive() &&
           !(player.stateFlags1 & (PLAYER_STATE1_DEAD | PLAYER_STATE1_TALKING | PLAYER_STATE1_GETTING_ITEM |
                                   PLAYER_STATE1_IN_CUTSCENE | PLAYER_STATE1_IN_WATER));
}

[[nodiscard]] static s32 SwordItem(SamusSwordPower power) {
    if (power == SamusSwordPower::MasterSword) {
        return ITEM_SWORD_MASTER;
    }
    return (gSaveContext.bgsFlag != 0) ? ITEM_SWORD_BGS : ITEM_SWORD_KNIFE;
}

void SamusSwordPower_OnBeamHit() {
    if ((SamusAbilities_GetSwordPower() != SamusSwordPower::BigSword) || (gSaveContext.bgsFlag != 0) ||
        (gSaveContext.swordHealth <= 0)) {
        return;
    }
    if (--gSaveContext.swordHealth > 0) {
        return;
    }
    func_800849EC(gPlayState);
    Player_PlaySfx(&GET_PLAYER(gPlayState)->actor, NA_SE_IT_MAJIN_SWORD_BROKEN);
    SamusAbilities_SetSwordPower(SamusAbilities_GetOwnedSwordPower());
    sBreakText = BreakTextStep::Pending;
}

static void ReplaceBreakText(uint16_t* textId, bool* loadFromMessageTable) {
    if (!sOpeningBreakText) {
        return;
    }
    sOpeningBreakText = false;
    CustomMessage msg("Your gun suddenly feels weaker.&You feel like the %rGiant's Knife%w wasn't very well made...");
    msg.AutoFormat();
    msg.LoadIntoFont();
    *loadFromMessageTable = false;
}

// Samus holds still for the text, as she does for an absorb.
static void UpdateBreakText(const Player& player) {
    if ((sBreakText == BreakTextStep::Pending) && IsFree(player, gPlayState)) {
        Player_SetCsActionWithHaltedActors(gPlayState, nullptr, PLAYER_CSACTION_1);
        sOpeningBreakText = true;
        Message_StartTextbox(gPlayState, KNIFE_BROKE_TEXT_ID, nullptr);
        sOpeningBreakText = false;
        sBreakText = BreakTextStep::Showing;
    } else if ((sBreakText == BreakTextStep::Showing) && (Message_GetState(&gPlayState->msgCtx) == TEXT_STATE_NONE)) {
        Player_SetCsAction(gPlayState, nullptr, PLAYER_CSACTION_7);
        sBreakText = BreakTextStep::None;
    }
}

static void AbsorbNewSwordPower() {
    Player& player = *GET_PLAYER(gPlayState);
    UpdateBreakText(player);

    // A sword taken away (the save editor, or anything else) takes its power with it at once.
    const SamusSwordPower owned = SamusAbilities_GetOwnedSwordPower();
    if (owned < SamusAbilities_GetSwordPower()) {
        SamusAbilities_SetSwordPower(owned);
    }

    const SamusSwordPower current = SamusAbilities_GetSwordPower();
    if (!PlayableSamus_UsesSamusSkeleton(player.skelAnime) || (sBreakText != BreakTextStep::None) ||
        (owned <= current) || !IsFree(player, gPlayState)) {
        sFreeFrames = 0;
        return;
    }
    if (++sFreeFrames < FREE_FRAMES_BEFORE_ABSORB) {
        return;
    }

    // One tier at a time, so finding both swords plays both scenes.
    const auto next = static_cast<SamusSwordPower>(static_cast<u8>(current) + 1);
    if (SamusAbsorb_Start(SwordItem(next))) {
        SamusAbilities_SetSwordPower(next);
    }
    sFreeFrames = 0;
}

// Swords a file already has when it's loaded (or when the mode is turned on) give their power without a scene.
static void TakeOwnedSwordPower() {
    SamusAbilities_SetSwordPower(SamusAbilities_GetOwnedSwordPower());
    sFreeFrames = 0;
    sBreakText = BreakTextStep::None;
}

static void RegisterSwordPower() {
    if ((gPlayState != nullptr) && CVAR_PLAYABLE_SAMUS_VALUE) {
        TakeOwnedSwordPower();
    }
    COND_HOOK(OnLoadGame, CVAR_PLAYABLE_SAMUS_VALUE, [](int32_t) { TakeOwnedSwordPower(); });
    COND_HOOK(OnPlayerUpdate, CVAR_PLAYABLE_SAMUS_VALUE, AbsorbNewSwordPower);
    COND_HOOK(OnOpenText, CVAR_PLAYABLE_SAMUS_VALUE, ReplaceBreakText);
    COND_HOOK(OnSceneInit, CVAR_PLAYABLE_SAMUS_VALUE, [](int16_t) {
        if (sBreakText == BreakTextStep::Showing) {
            sBreakText = BreakTextStep::None;
        }
    });
}

static RegisterShipInitFunc initFunc(RegisterSwordPower, { CVAR_PLAYABLE_SAMUS_NAME });

// The debug save owns the big sword without the Biggoron's Sword flag, which reads as a Giant's Knife; Samus takes it
// as the Biggoron's Sword, so it never breaks.
static void GiveDebugSaveBiggoronsSword(bool isDebug) {
    if (isDebug && CVAR_PLAYABLE_SAMUS_VALUE && CHECK_OWNED_EQUIP(EQUIP_TYPE_SWORD, EQUIP_INV_SWORD_BIGGORON)) {
        gSaveContext.bgsFlag = 1;
    }
}

static void RegisterDebugSaveSword() {
    static bool sRegistered = false;
    if (sRegistered) {
        return;
    }
    sRegistered = true;
    SaveManager::Instance->AddInitFunction(GiveDebugSaveBiggoronsSword);
}

static RegisterShipInitFunc debugSaveInitFunc(RegisterDebugSaveSword);
