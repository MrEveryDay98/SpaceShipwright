#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/resource/type/Skeleton.h"
#include "soh/ShipInit.hpp"

extern "C" {
extern PlayState* gPlayState;
}

static void RegisterPlayableSamus() {
    if (GameInteractor::IsSaveLoaded(true) && (gPlayState != nullptr)) {
        SOH::SkeletonPatcher::UpdateCustomSkeletons();
    }
}

static RegisterShipInitFunc initFunc(RegisterPlayableSamus, { CVAR_PLAYABLE_SAMUS_NAME });
