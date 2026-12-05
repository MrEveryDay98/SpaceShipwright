#include <libultraship/bridge/consolevariablebridge.h>
#include <ship/Context.h>
#include <ship/resource/ResourceManager.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ResourceManagerHelpers.h"
#include "soh/resource/type/Skeleton.h"
#include "soh/ShipInit.hpp"

extern "C" {
#include "z64.h"
#include "macros.h"
}

[[nodiscard]] static bool IsSamusSkeleton(const SkelAnime& skelAnime) {
    const auto samusSkel = std::static_pointer_cast<SOH::Skeleton>(
        Ship::Context::GetRawInstance()->GetResourceManager()->LoadResource(PLAYABLE_SAMUS_ADULT_SKEL_PATH));
    return (samusSkel != nullptr) && (skelAnime.skeleton == samusSkel->skeletonData.skeletonHeader.segment);
}

[[nodiscard]] static Gfx* GetSamusLimbDL(const SkelAnime& skelAnime, s32 limbIndex) {
    const LodLimb* limb = static_cast<LodLimb*>(skelAnime.skeleton[limbIndex - 1]);
    if (limb->dLists[0] == nullptr) {
        return nullptr;
    }
    return ResourceMgr_LoadGfxByName(reinterpret_cast<const char*>(limb->dLists[0]));
}

[[nodiscard]] static bool IsFirstPersonView(const Player& player) {
    return (player.unk_6AD == 1) || (player.unk_6AD == 2);
}

// Sword, shield and empty hands use Samus's own limbs; other held items keep their vanilla models.
[[nodiscard]] static bool UsesSamusHand(const Player& player, s32 limbIndex) {
    if (limbIndex == PLAYER_LIMB_L_HAND) {
        switch (player.leftHandType) {
            case PLAYER_MODELTYPE_LH_OPEN:
            case PLAYER_MODELTYPE_LH_CLOSED:
            case PLAYER_MODELTYPE_LH_SWORD:
            case PLAYER_MODELTYPE_LH_SWORD_2:
            case PLAYER_MODELTYPE_LH_BGS:
                return true;
            default:
                return false;
        }
    }

    if (limbIndex == PLAYER_LIMB_R_HAND) {
        switch (player.rightHandType) {
            case PLAYER_MODELTYPE_RH_OPEN:
            case PLAYER_MODELTYPE_RH_CLOSED:
            case PLAYER_MODELTYPE_RH_SHIELD:
                return true;
            default:
                return false;
        }
    }

    return true;
}

static void OverrideGameplayLimb(va_list args) {
    const s32 limbIndex = va_arg(args, s32);
    Gfx** dList = va_arg(args, Gfx**);
    const Player* player = static_cast<Player*>(va_arg(args, void*));

    if (!IsSamusSkeleton(player->skelAnime)) {
        return;
    }

    if (IsFirstPersonView(*player)) {
        if (*dList != nullptr) {
            *dList = GetSamusLimbDL(player->skelAnime, limbIndex);
        }
    } else if (UsesSamusHand(*player, limbIndex)) {
        *dList = GetSamusLimbDL(player->skelAnime, limbIndex);
    }
}

static void OverridePauseLimb(va_list args) {
    const s32 limbIndex = va_arg(args, s32);
    Gfx** dList = va_arg(args, Gfx**);
    [[maybe_unused]] void* player = va_arg(args, void*);
    PlayState* play = va_arg(args, PlayState*);
    const SkelAnime& pauseSkelAnime = play->pauseCtx.playerSkelAnime;

    if (IsSamusSkeleton(pauseSkelAnime)) {
        *dList = GetSamusLimbDL(pauseSkelAnime, limbIndex);
    }
}

static void RegisterSamusModel() {
    COND_VB_SHOULD(VB_PLAYER_OVERRIDE_LIMB_DRAW, CVAR_PLAYABLE_SAMUS_VALUE, { OverrideGameplayLimb(args); });
    COND_VB_SHOULD(VB_PLAYER_OVERRIDE_LIMB_DRAW_PAUSE, CVAR_PLAYABLE_SAMUS_VALUE, { OverridePauseLimb(args); });
}

static RegisterShipInitFunc initFunc(RegisterSamusModel, { CVAR_PLAYABLE_SAMUS_NAME });
