#include <algorithm>
#include <cmath>
#include <unordered_map>

#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusBossTwinrovaAttacks.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusBossTwinrovaSisters.h"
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
static constexpr s16 FIRE_BLAST_PARAMS = 0x64;
static constexpr s16 ICE_BLAST_PARAMS = 0x66;
// Their waits are cut to 1/1.3 of vanilla, and flights, wind-ups, throws and laughs run 1.3x as fast: an extra step of
// the action on 3 frames in 10. The sisters' beams keep vanilla timing, so the Prism Lens has time to aim them.
static constexpr f32 CADENCE_SCALE = 1.3f;
static constexpr u64 EXTRA_STEPS = 3;
// Twinrova's, below half health.
static constexpr u64 SECOND_HALF_EXTRA_STEPS = 5;
static constexpr u64 STEP_PERIOD = 10;
// ArriveAtTarget acts when its timer reads 1 after the decrement, so a wait can't start below 2.
static constexpr s16 MIN_WAIT_FRAMES = 2;
// Vanilla's Twinrova throws the same element three times, then switches, and turns random below 10 health. Here she
// switches after two, all fight long. Three of one still charge the lens: absorb two, dodge the other pair, absorb the
// next.
static constexpr u8 BLASTS_PER_ELEMENT = 2;

static std::unordered_map<const Actor*, BossTwActionFunc> sLastActions;

[[nodiscard]] static bool IsActive() {
    return CVAR_PLAYABLE_SAMUS_VALUE && CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_VALUE;
}

[[nodiscard]] static bool IsSister(const BossTw& tw) {
    return tw.actor.params < TWINROVA_PARAMS;
}

[[nodiscard]] static bool IsExtraStepFrame(const BossTw& tw) {
    const u64 frame = gPlayState->gameplayFrames;
    const bool secondHalf = !IsSister(tw) && SamusBossTwinrovaAttacks_IsSecondHalf(tw);
    const u64 steps = secondHalf ? SECOND_HALF_EXTRA_STEPS : EXTRA_STEPS;
    return ((frame + 1) * steps / STEP_PERIOD) != (frame * steps / STEP_PERIOD);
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

static void BeforeTwinrovaUpdate(void* actorPtr, bool* result) {
    BossTw& tw = *static_cast<BossTw*>(actorPtr);
    if (!*result || (tw.actor.params > TWINROVA_PARAMS)) {
        return;
    }
    if (IsSister(tw)) {
        SamusBossTwinrovaSisters_BeforeUpdate(tw, gPlayState);
    } else {
        SamusBossTwinrovaAttacks_BeforeUpdate(tw, gPlayState);
    }
}

static void DrawTwinrovaEffects(void* actorPtr) {
    BossTw& tw = *static_cast<BossTw*>(actorPtr);
    if (IsSister(tw)) {
        SamusBossTwinrovaSisters_Draw(tw, gPlayState);
    } else if (tw.actor.params == TWINROVA_PARAMS) {
        SamusBossTwinrovaAttacks_Draw(tw, gPlayState);
    }
}

static void UpdateTwinrova(void* actorPtr) {
    BossTw& tw = *static_cast<BossTw*>(actorPtr);
    if (tw.actor.params > TWINROVA_PARAMS) {
        return;
    }
    if (IsHurried(tw) && IsExtraStepFrame(tw)) {
        tw.actionFunc(&tw, gPlayState);
    }
    BossTwActionFunc& lastAction = sLastActions[&tw.actor];
    if (tw.actionFunc != lastAction) {
        lastAction = tw.actionFunc;
        ShortenNewWait(tw);
        if (!IsSister(tw)) {
            SamusBossTwinrovaAttacks_OnNewAction(tw, gPlayState);
        } else if (tw.actionFunc == BossTw_TurnToPlayer) {
            SamusBossTwinrovaSisters_TryStartAttack(tw, gPlayState);
        }
    }
    if (IsSister(tw)) {
        SamusBossTwinrovaSisters_AfterUpdate(tw, gPlayState);
    } else {
        SamusBossTwinrovaAttacks_AfterUpdate(tw, gPlayState);
    }
}

static void OnBlastSpawned(void* actorPtr) {
    const s16 params = static_cast<const Actor*>(actorPtr)->params;
    if ((params == FIRE_BLAST_PARAMS) || (params == ICE_BLAST_PARAMS)) {
        SamusBossTwinrovaAttacks_OnBlastThrown(params == FIRE_BLAST_PARAMS);
    }
}

static void ResetFight() {
    sLastActions.clear();
    SamusBossTwinrovaSisters_Reset();
    SamusBossTwinrovaAttacks_Reset();
}

static void RegisterSamusBossTwinrova() {
    const bool active = IsActive();
    ResetFight();
    COND_ID_HOOK(OnActorInit, ACTOR_BOSS_TW, active, OnBlastSpawned);
    COND_ID_HOOK(ShouldActorUpdate, ACTOR_BOSS_TW, active, BeforeTwinrovaUpdate);
    COND_ID_HOOK(OnActorDraw, ACTOR_BOSS_TW, active, DrawTwinrovaEffects);
    COND_ID_HOOK(OnActorUpdate, ACTOR_BOSS_TW, active, UpdateTwinrova);
    COND_ID_HOOK(OnActorDestroy, ACTOR_BOSS_TW, active,
                 [](void* actor) { sLastActions.erase(static_cast<const Actor*>(actor)); });
    COND_HOOK(OnSceneInit, active, [](int16_t) { ResetFight(); });
    COND_VB_SHOULD(VB_TWINROVA_RANDOMIZE_BLAST_TYPE, active, { *should = false; });
    COND_VB_SHOULD(VB_TWINROVA_SMOKE_ICE_WHILE_STUNNED, active,
                   { *should = SamusBossTwinrovaAttacks_IsStunnedByIce(*should); });
    COND_VB_SHOULD(VB_TWINROVA_TAKE_DAMAGE, active, {
        BossTw* tw = va_arg(args, BossTw*);
        const ColliderInfo* hit = va_arg(args, ColliderInfo*);
        u8* damage = va_arg(args, u8*);
        SamusBossTwinrovaAttacks_AdjustDamage(*tw, hit->toucher.dmgFlags, *damage, gPlayState);
    });
    COND_VB_SHOULD(VB_TWINROVA_SWITCH_BLAST_TYPE, active, {
        va_arg(args, BossTw*);
        const u8 blastsOfElement = *va_arg(args, u8*);
        *should = blastsOfElement > BLASTS_PER_ELEMENT;
    });
}

static RegisterShipInitFunc initFunc(RegisterSamusBossTwinrova,
                                     { CVAR_PLAYABLE_SAMUS_NAME, CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_NAME });
