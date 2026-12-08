#include <algorithm>
#include <array>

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

// Indexed by PLAYER_TUNIC_*.
static constexpr std::array<const char*, 3> sAdultSkeletonPaths = {
    PLAYABLE_SAMUS_ADULT_SKEL_PATH,
    PLAYABLE_SAMUS_ADULT_GORON_SKEL_PATH,
    PLAYABLE_SAMUS_ADULT_ZORA_SKEL_PATH,
};

[[nodiscard]] static std::shared_ptr<SOH::Skeleton> LoadSamusSkeleton(const char* path) {
    return std::static_pointer_cast<SOH::Skeleton>(
        Ship::Context::GetRawInstance()->GetResourceManager()->LoadResource(path));
}

bool PlayableSamus_IsSamusSkeleton(const void* skeleton) {
    return std::any_of(sAdultSkeletonPaths.begin(), sAdultSkeletonPaths.end(), [skeleton](const char* path) {
        const auto samusSkel = LoadSamusSkeleton(path);
        return (samusSkel != nullptr) && (skeleton == samusSkel->skeletonData.skeletonHeader.segment);
    });
}

bool PlayableSamus_UsesSamusSkeleton(const SkelAnime& skelAnime) {
    return PlayableSamus_IsSamusSkeleton(skelAnime.skeleton);
}

const char* PlayableSamus_GetAdultSkeletonPath(int tunic) {
    if ((tunic > 0) && (tunic < static_cast<int>(sAdultSkeletonPaths.size())) &&
        (LoadSamusSkeleton(sAdultSkeletonPaths[tunic]) != nullptr)) {
        return sAdultSkeletonPaths[tunic];
    }
    return PLAYABLE_SAMUS_ADULT_SKEL_PATH;
}

// Camera settings the mode turns on unless the user has already set them.
static constexpr std::array<const char*, 6> sDefaultOnSettings = {
    CVAR_SETTING("FreeLook.Enabled"),   CVAR_SETTING("Controls.RightStickAim"),
    CVAR_SETTING("A11yDisableIdleCam"), CVAR_SETTING("DisableFirstPersonAutoCenterView"),
    CVAR_SETTING("MoveInFirstPerson"),  CVAR_ENHANCEMENT("DpadEquips"),
};

static void ApplyDefaultSettings() {
    for (const char* setting : sDefaultOnSettings) {
        if (CVarGet(setting) == nullptr) {
            CVarSetInteger(setting, 1);
            ShipInit::Init(setting);
        }
    }
}

static void RegisterPlayableSamus() {
    if (CVAR_PLAYABLE_SAMUS_VALUE) {
        ApplyDefaultSettings();
    }

    if (GameInteractor::IsSaveLoaded(true) && (gPlayState != nullptr)) {
        SOH::SkeletonPatcher::UpdateCustomSkeletons();
    }
}

static RegisterShipInitFunc initFunc(RegisterPlayableSamus, { CVAR_PLAYABLE_SAMUS_NAME });
