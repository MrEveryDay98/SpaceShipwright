#include <algorithm>
#include <unordered_map>

#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusEnemyAi.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ShipInit.hpp"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "overlays/actors/ovl_En_Okuta/z_en_okuta.h"
extern PlayState* gPlayState;
void EnOkuta_SetupHide(EnOkuta* octorok);
void EnOkuta_WaitToAppear(EnOkuta* octorok, PlayState* play);
void EnOkuta_Appear(EnOkuta* octorok, PlayState* play);
void EnOkuta_WaitToShoot(EnOkuta* octorok, PlayState* play);
void EnOkuta_Shoot(EnOkuta* octorok, PlayState* play);
}

static constexpr s16 OCTOROK_PARAMS = 0;
// Beyond this it fires three rocks in a row, its shoot animation sped up so they come at an even rhythm.
static constexpr f32 BURST_DISTANCE = 400.0f;
static constexpr s16 BURST_SHOTS = 3;
static constexpr f32 BURST_PLAY_SPEED = 1.5f;
// It dives while she charges aimed at it within this range, and stays down until this long after she stops.
static constexpr f32 CHARGE_DIVE_RANGE = 600.0f;
static constexpr s16 RESURFACE_DELAY_FRAMES = 20;
// Its appear animation has it at full size from this frame, so the hide animation shrinks it smoothly.
static constexpr f32 APPEAR_FULL_SIZE_FRAME = 5.0f;

struct OctorokState {
    bool wasShooting = false;
    bool bursting = false;
    s16 submergedFrames = 0;
};

static std::unordered_map<const Actor*, OctorokState> sStates;

[[nodiscard]] static bool IsActive() {
    return CVAR_PLAYABLE_SAMUS_VALUE && CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_VALUE;
}

[[nodiscard]] static bool CanDive(const EnOkuta& octorok) {
    if ((octorok.actionFunc == EnOkuta_WaitToShoot) || (octorok.actionFunc == EnOkuta_Shoot)) {
        return true;
    }
    return (octorok.actionFunc == EnOkuta_Appear) && (octorok.skelAnime.curFrame >= APPEAR_FULL_SIZE_FRAME);
}

static void BeforeOctorokUpdate(void* actorPtr, bool* result) {
    EnOkuta& octorok = *static_cast<EnOkuta*>(actorPtr);
    if (!*result || (octorok.actor.params != OCTOROK_PARAMS) || (octorok.actor.colChkInfo.health == 0)) {
        return;
    }
    OctorokState& state = sStates[&octorok.actor];
    state.wasShooting = octorok.actionFunc == EnOkuta_Shoot;
    if (SamusEnemyAi_SeesChargeAimed(octorok.actor, *GET_PLAYER(gPlayState), CHARGE_DIVE_RANGE)) {
        state.submergedFrames = RESURFACE_DELAY_FRAMES;
        if (CanDive(octorok)) {
            EnOkuta_SetupHide(&octorok);
        }
    } else if (state.submergedFrames > 0) {
        state.submergedFrames--;
    }
    if ((state.submergedFrames > 0) && (octorok.actionFunc == EnOkuta_WaitToAppear)) {
        *result = false;
    }
}

static void UpdateOctorok(void* actorPtr) {
    EnOkuta& octorok = *static_cast<EnOkuta*>(actorPtr);
    if (octorok.actor.params != OCTOROK_PARAMS) {
        return;
    }
    OctorokState& state = sStates[&octorok.actor];
    if (octorok.actionFunc != EnOkuta_Shoot) {
        state.bursting = false;
        return;
    }
    if (!state.wasShooting && (octorok.actor.xzDistToPlayer > BURST_DISTANCE)) {
        state.bursting = true;
        octorok.timer = std::max(octorok.timer, BURST_SHOTS);
    }
    if (state.bursting) {
        octorok.skelAnime.playSpeed = BURST_PLAY_SPEED;
    }
}

static void RegisterSamusOctorok() {
    const bool active = IsActive();
    sStates.clear();
    COND_ID_HOOK(ShouldActorUpdate, ACTOR_EN_OKUTA, active, BeforeOctorokUpdate);
    COND_ID_HOOK(OnActorUpdate, ACTOR_EN_OKUTA, active, UpdateOctorok);
    COND_ID_HOOK(OnActorDestroy, ACTOR_EN_OKUTA, active,
                 [](void* actor) { sStates.erase(static_cast<const Actor*>(actor)); });
    COND_HOOK(OnSceneInit, active, [](int16_t) { sStates.clear(); });
}

static RegisterShipInitFunc initFunc(RegisterSamusOctorok,
                                     { CVAR_PLAYABLE_SAMUS_NAME, CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_NAME });
