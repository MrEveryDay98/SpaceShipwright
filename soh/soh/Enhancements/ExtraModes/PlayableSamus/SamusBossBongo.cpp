#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ShipInit.hpp"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "overlays/actors/ovl_Boss_Sst/z_boss_sst.h"
extern PlayState* gPlayState;
void BossSst_HeadVulnerable(BossSst* head, PlayState* play);
void BossSst_HandReadySlam(BossSst* hand, PlayState* play);
void BossSst_HandSlam(BossSst* hand, PlayState* play);
void BossSst_HandReadySweep(BossSst* hand, PlayState* play);
void BossSst_HandSweep(BossSst* hand, PlayState* play);
void BossSst_HandReadyPunch(BossSst* hand, PlayState* play);
void BossSst_HandReadyClap(BossSst* hand, PlayState* play);
void BossSst_HandClap(BossSst* hand, PlayState* play);
void BossSst_HandReadyGrab(BossSst* hand, PlayState* play);
void BossSst_HandGrab(BossSst* hand, PlayState* play);
}

// The hands' attacks run 1.3x as fast: an extra step of their action on 3 frames in 10, the same frames for both hands
// so a clap still meets. Resting after an impact, holding Samus, reeling and shaking keep vanilla time, and so does the
// punch, which stops at the first wall its collision check finds and could skip one with an extra step.
static constexpr u64 EXTRA_STEPS = 3;
static constexpr u64 STEP_PERIOD = 10;
// Stunned, the eye stays open 50 frames, flinches included. Its timer runs twice as fast while the eye sits there
// unhurt, so prompt shots land as many hits as vanilla and slow ones lose the window.
static constexpr s16 EXTRA_VULNERABLE_TICKS = 1;

[[nodiscard]] static bool IsActive() {
    return CVAR_PLAYABLE_SAMUS_VALUE && CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_VALUE;
}

[[nodiscard]] static bool IsExtraStepFrame() {
    const u64 frame = gPlayState->gameplayFrames;
    return ((frame + 1) * EXTRA_STEPS / STEP_PERIOD) != (frame * EXTRA_STEPS / STEP_PERIOD);
}

[[nodiscard]] static bool IsAttacking(const BossSst& hand) {
    const BossSstActionFunc action = hand.actionFunc;
    if ((action == BossSst_HandSlam) || (action == BossSst_HandClap)) {
        return (hand.timer == 0) && !hand.ready;
    }
    return (action == BossSst_HandReadySlam) || (action == BossSst_HandReadySweep) || (action == BossSst_HandSweep) ||
           (action == BossSst_HandReadyPunch) || (action == BossSst_HandReadyClap) ||
           (action == BossSst_HandReadyGrab) || (action == BossSst_HandGrab);
}

static void ShortenEyeWindow(BossSst& head) {
    if ((head.actionFunc == BossSst_HeadVulnerable) && (head.timer > EXTRA_VULNERABLE_TICKS) &&
        !CHECK_FLAG_ALL(head.actor.flags, ACTOR_FLAG_HOOKSHOT_ATTACHED)) {
        head.timer -= EXTRA_VULNERABLE_TICKS;
    }
}

static void UpdateBongo(void* actorPtr) {
    BossSst& part = *static_cast<BossSst*>(actorPtr);
    if (part.actor.params == BONGO_HEAD) {
        ShortenEyeWindow(part);
    } else if (IsAttacking(part) && IsExtraStepFrame()) {
        part.actionFunc(&part, gPlayState);
    }
}

static void RegisterSamusBossBongo() {
    COND_ID_HOOK(OnActorUpdate, ACTOR_BOSS_SST, IsActive(), UpdateBongo);
}

static RegisterShipInitFunc initFunc(RegisterSamusBossBongo,
                                     { CVAR_PLAYABLE_SAMUS_NAME, CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_NAME });
