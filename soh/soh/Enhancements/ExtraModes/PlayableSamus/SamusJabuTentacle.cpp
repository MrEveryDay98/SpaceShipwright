#include <unordered_map>

#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ShipInit.hpp"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "overlays/actors/ovl_En_Ba/z_en_ba.h"
extern PlayState* gPlayState;
void EnBa_Idle(EnBa* tentacle, PlayState* play);
void EnBa_SwingAtPlayer(EnBa* tentacle, PlayState* play);
void EnBa_RecoilFromDamage(EnBa* tentacle, PlayState* play);
}

// The tentacle's rising, swinging and recoiling run 1.3x as fast: an extra step of its action every 1 / 0.3 frames.
// Its hits, death and the switch it sets are left to its own update.
static constexpr f32 EXTRA_STEPS_PER_FRAME = 0.3f;

static std::unordered_map<const Actor*, f32> sStepCredit;

[[nodiscard]] static bool IsActive() {
    return CVAR_PLAYABLE_SAMUS_VALUE && CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_VALUE;
}

[[nodiscard]] static bool IsSpedUp(const EnBa& tentacle) {
    return (tentacle.actor.params < EN_BA_DEAD_BLOB) && (tentacle.actor.colChkInfo.health != 0) &&
           ((tentacle.actionFunc == EnBa_Idle) || (tentacle.actionFunc == EnBa_SwingAtPlayer) ||
            (tentacle.actionFunc == EnBa_RecoilFromDamage));
}

static void HurryTentacle(void* actorPtr) {
    EnBa& tentacle = *static_cast<EnBa*>(actorPtr);
    if (!IsSpedUp(tentacle) || Player_InBlockingCsMode(gPlayState, GET_PLAYER(gPlayState))) {
        return;
    }
    f32& credit = sStepCredit[&tentacle.actor];
    credit += EXTRA_STEPS_PER_FRAME;
    if (credit >= 1.0f) {
        credit -= 1.0f;
        tentacle.actionFunc(&tentacle, gPlayState);
    }
}

static void RegisterSamusJabuTentacle() {
    const bool active = IsActive();
    sStepCredit.clear();
    COND_ID_HOOK(OnActorUpdate, ACTOR_EN_BA, active, HurryTentacle);
    COND_ID_HOOK(OnActorDestroy, ACTOR_EN_BA, active,
                 [](void* actor) { sStepCredit.erase(static_cast<Actor*>(actor)); });
    COND_HOOK(OnSceneInit, active, [](int16_t) { sStepCredit.clear(); });
}

static RegisterShipInitFunc initFunc(RegisterSamusJabuTentacle,
                                     { CVAR_PLAYABLE_SAMUS_NAME, CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_NAME });
