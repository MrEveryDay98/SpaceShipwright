#include <algorithm>
#include <cmath>
#include <unordered_map>

#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ShipInit.hpp"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "overlays/actors/ovl_Boss_Tw/z_boss_tw.h"
extern PlayState* gPlayState;
void BossTw_FlyTo(BossTw* tw, PlayState* play);
void BossTw_TurnToPlayer(BossTw* tw, PlayState* play);
void BossTw_FinishBeamShoot(BossTw* tw, PlayState* play);
void BossTw_Laugh(BossTw* tw, PlayState* play);
void BossTw_TwinrovaFly(BossTw* tw, PlayState* play);
void BossTw_TwinrovaArriveAtTarget(BossTw* tw, PlayState* play);
void BossTw_TwinrovaChargeBlast(BossTw* tw, PlayState* play);
void BossTw_TwinrovaShootBlast(BossTw* tw, PlayState* play);
void BossTw_TwinrovaDoneBlastShoot(BossTw* tw, PlayState* play);
void BossTw_TwinrovaLaugh(BossTw* tw, PlayState* play);
}

// Koume, Kotake and Twinrova herself; higher params are their blasts.
static constexpr s16 TWINROVA_PARAMS = 2;
// Their waits are cut to 1/1.3 of vanilla, and flights, wind-ups, throws and laughs run 1.3x as fast: an extra step of
// the action on 3 frames in 10. The sisters' beams keep vanilla timing, so the Prism Lens has time to aim them.
static constexpr f32 CADENCE_SCALE = 1.3f;
static constexpr u64 EXTRA_STEPS = 3;
static constexpr u64 STEP_PERIOD = 10;
// ArriveAtTarget acts when its timer reads 1 after the decrement, so a wait can't start below 2.
static constexpr s16 MIN_WAIT_FRAMES = 2;
// Above 10 health, Twinrova throws the same element three times, then switches; she switches after two instead. Three
// in a row still charges the lens: absorb two, dodge the other pair, absorb the next.
static constexpr u8 BLASTS_PER_ELEMENT = 2;

static std::unordered_map<const Actor*, BossTwActionFunc> sLastActions;

[[nodiscard]] static bool IsActive() {
    return CVAR_PLAYABLE_SAMUS_VALUE && CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_VALUE;
}

[[nodiscard]] static bool IsExtraStepFrame() {
    const u64 frame = gPlayState->gameplayFrames;
    return ((frame + 1) * EXTRA_STEPS / STEP_PERIOD) != (frame * EXTRA_STEPS / STEP_PERIOD);
}

[[nodiscard]] static bool IsHurried(const BossTw& tw) {
    const BossTwActionFunc action = tw.actionFunc;
    return (action == BossTw_FlyTo) || (action == BossTw_FinishBeamShoot) || (action == BossTw_Laugh) ||
           (action == BossTw_TwinrovaFly) || (action == BossTw_TwinrovaChargeBlast) ||
           (action == BossTw_TwinrovaShootBlast) || (action == BossTw_TwinrovaLaugh);
}

static void ShortenWait(s16& timer) {
    timer = std::max<s16>(MIN_WAIT_FRAMES, static_cast<s16>(std::lround(timer / CADENCE_SCALE)));
}

// Runs once a new action has set its timer.
static void ShortenNewWait(BossTw& tw) {
    const BossTwActionFunc action = tw.actionFunc;
    if ((action == BossTw_FlyTo) || (action == BossTw_TurnToPlayer)) {
        ShortenWait(tw.timers[0]);
    } else if ((action == BossTw_TwinrovaArriveAtTarget) || (action == BossTw_TwinrovaDoneBlastShoot)) {
        ShortenWait(tw.timers[1]);
    }
}

static void UpdateTwinrova(void* actorPtr) {
    BossTw& tw = *static_cast<BossTw*>(actorPtr);
    if (tw.actor.params > TWINROVA_PARAMS) {
        return;
    }
    if (IsHurried(tw) && IsExtraStepFrame()) {
        tw.actionFunc(&tw, gPlayState);
    }
    BossTwActionFunc& lastAction = sLastActions[&tw.actor];
    if (tw.actionFunc != lastAction) {
        lastAction = tw.actionFunc;
        ShortenNewWait(tw);
    }
}

static void RegisterSamusBossTwinrova() {
    const bool active = IsActive();
    sLastActions.clear();
    COND_ID_HOOK(OnActorUpdate, ACTOR_BOSS_TW, active, UpdateTwinrova);
    COND_ID_HOOK(OnActorDestroy, ACTOR_BOSS_TW, active,
                 [](void* actor) { sLastActions.erase(static_cast<const Actor*>(actor)); });
    COND_HOOK(OnSceneInit, active, [](int16_t) { sLastActions.clear(); });
    COND_VB_SHOULD(VB_TWINROVA_SWITCH_BLAST_TYPE, active, {
        va_arg(args, BossTw*);
        const u8 blastsOfElement = *va_arg(args, u8*);
        *should = blastsOfElement > BLASTS_PER_ELEMENT;
    });
}

static RegisterShipInitFunc initFunc(RegisterSamusBossTwinrova,
                                     { CVAR_PLAYABLE_SAMUS_NAME, CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_NAME });
