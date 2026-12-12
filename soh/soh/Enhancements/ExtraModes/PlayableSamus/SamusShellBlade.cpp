#include <unordered_map>

#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ShipInit.hpp"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "overlays/actors/ovl_En_Sb/z_en_sb.h"
extern PlayState* gPlayState;
void EnSb_TurnAround(EnSb* shellBlade, PlayState* play);
void EnSb_Lunge(EnSb* shellBlade, PlayState* play);
}

// Each lunge carries it 1.5x as far in the same airtime, and it turns to lunge 1.5x as fast.
static constexpr f32 LUNGE_SPEED_SCALE = 1.5f;
static constexpr s16 VANILLA_TURN_AROUND_STEP = 0x1F40;
// Vanilla bounces three times along the line it first lunged on; each new lunge turns up to this much toward her.
static constexpr s16 RE_AIM_STEP = 0x3000;

static std::unordered_map<const Actor*, EnSbActionFunc> sLastActions;

[[nodiscard]] static bool IsActive() {
    return CVAR_PLAYABLE_SAMUS_VALUE && CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_VALUE;
}

// It lunges hinge first: its shell faces away from the way it flies.
static void StartLunge(EnSb& shellBlade) {
    Actor& actor = shellBlade.actor;
    Math_ScaledStepToS(&actor.world.rot.y, actor.yawTowardsPlayer, RE_AIM_STEP);
    actor.shape.rot.y = actor.world.rot.y + 0x8000;
    shellBlade.attackYaw = actor.world.rot.y;
    actor.speedXZ *= LUNGE_SPEED_SCALE;
}

static void AfterShellBladeUpdate(void* actorPtr) {
    EnSb& shellBlade = *static_cast<EnSb*>(actorPtr);
    if (shellBlade.isDead) {
        return;
    }
    EnSbActionFunc& lastAction = sLastActions[&shellBlade.actor];
    if (shellBlade.actionFunc == EnSb_TurnAround) {
        Math_SmoothStepToS(&shellBlade.actor.shape.rot.y, shellBlade.attackYaw + 0x8000, 1,
                           static_cast<s16>(VANILLA_TURN_AROUND_STEP * (LUNGE_SPEED_SCALE - 1.0f)), 0xA);
    } else if ((shellBlade.actionFunc == EnSb_Lunge) && (lastAction != EnSb_Lunge)) {
        StartLunge(shellBlade);
    }
    lastAction = shellBlade.actionFunc;
}

static void RegisterSamusShellBlade() {
    const bool active = IsActive();
    sLastActions.clear();
    COND_ID_HOOK(OnActorUpdate, ACTOR_EN_SB, active, AfterShellBladeUpdate);
    COND_ID_HOOK(OnActorDestroy, ACTOR_EN_SB, active,
                 [](void* actor) { sLastActions.erase(static_cast<Actor*>(actor)); });
    COND_HOOK(OnSceneInit, active, [](int16_t) { sLastActions.clear(); });
}

static RegisterShipInitFunc initFunc(RegisterSamusShellBlade,
                                     { CVAR_PLAYABLE_SAMUS_NAME, CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_NAME });
