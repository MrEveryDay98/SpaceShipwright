#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ShipInit.hpp"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "overlays/actors/ovl_En_Ny/z_en_ny.h"
extern PlayState* gPlayState;
void EnNy_Move(EnNy* spike, PlayState* play);
}

// It rolls 1.5x as fast (its spin with it) and turns toward her 1.5x as fast. Each roll frame vanilla sets its speed
// after moving, so scaling it after the update moves it faster the next frame.
static constexpr f32 ROLL_SPEED_SCALE = 1.5f;

[[nodiscard]] static bool IsActive() {
    return CVAR_PLAYABLE_SAMUS_VALUE && CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_VALUE;
}

static void RollFaster(void* actorPtr) {
    EnNy& spike = *static_cast<EnNy*>(actorPtr);
    if ((spike.actionFunc != EnNy_Move) || (spike.actor.colChkInfo.health == 0) || spike.hitPlayer) {
        return;
    }
    Actor& actor = spike.actor;
    Math_SmoothStepToS(&actor.shape.rot.y, actor.yawTowardsPlayer, 0xA,
                       static_cast<s16>(spike.unk_1F4 * (ROLL_SPEED_SCALE - 1.0f)), 0);
    actor.world.rot.y = actor.shape.rot.y;
    actor.speedXZ *= ROLL_SPEED_SCALE;
    spike.unk_1E8 *= ROLL_SPEED_SCALE;
    spike.unk_1EC *= ROLL_SPEED_SCALE;
}

static void RegisterSamusSpike() {
    COND_ID_HOOK(OnActorUpdate, ACTOR_EN_NY, IsActive(), RollFaster);
}

static RegisterShipInitFunc initFunc(RegisterSamusSpike,
                                     { CVAR_PLAYABLE_SAMUS_NAME, CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_NAME });
