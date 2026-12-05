#include <libultraship/bridge/consolevariablebridge.h>
#include <ship/Context.h>
#include <ship/resource/ResourceManager.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/resource/type/Skeleton.h"
#include "soh/ShipInit.hpp"

extern "C" {
extern PlayState* gPlayState;
}

bool PlayableSamus_UsesSamusSkeleton(const SkelAnime& skelAnime) {
    const auto samusSkel = std::static_pointer_cast<SOH::Skeleton>(
        Ship::Context::GetRawInstance()->GetResourceManager()->LoadResource(PLAYABLE_SAMUS_ADULT_SKEL_PATH));
    return (samusSkel != nullptr) && (skelAnime.skeleton == samusSkel->skeletonData.skeletonHeader.segment);
}

static void RegisterPlayableSamus() {
    if (GameInteractor::IsSaveLoaded(true) && (gPlayState != nullptr)) {
        SOH::SkeletonPatcher::UpdateCustomSkeletons();
    }
}

static RegisterShipInitFunc initFunc(RegisterPlayableSamus, { CVAR_PLAYABLE_SAMUS_NAME });
