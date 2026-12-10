#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ShipInit.hpp"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "overlays/actors/ovl_En_St/z_en_st.h"
extern PlayState* gPlayState;
}

// The shell faces the player under the same test EnSt_SetLegsCylinderAC uses to pick the shell over the belly.
static constexpr s16 SHELL_FACING_ANGLE = 0x3FFC;

// A Skulltula's body takes arrows from every side, and Samus's beams carry the arrow flags, so they went through its
// shell. While the shell faces Samus the body drops them; her missiles still hurt it from any side, as bombs do.
static void BlockBeamsWithShell(void* actorPtr) {
    EnSt& skulltula = *static_cast<EnSt*>(actorPtr);
    u32& bodyFlags = skulltula.colCylinder[0].info.bumper.dmgFlags;
    const s16 angleToPlayer = ABS(static_cast<s16>(skulltula.actor.yawTowardsPlayer - skulltula.actor.shape.rot.y));
    const bool shellFacesSamus = (gPlayState != nullptr) &&
                                 PlayableSamus_UsesSamusSkeleton(GET_PLAYER(gPlayState)->skelAnime) &&
                                 (angleToPlayer < SHELL_FACING_ANGLE);
    if (shellFacesSamus) {
        bodyFlags &= ~DMG_ARROW;
    } else {
        bodyFlags |= DMG_ARROW;
    }
}

static void RegisterSamusSkulltulaShell() {
    COND_ID_HOOK(OnActorUpdate, ACTOR_EN_ST, CVAR_PLAYABLE_SAMUS_VALUE, BlockBeamsWithShell);
}

static RegisterShipInitFunc initFunc(RegisterSamusSkulltulaShell, { CVAR_PLAYABLE_SAMUS_NAME });
