#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ResourceManagerHelpers.h"
#include "soh/ShipInit.hpp"

extern "C" {
#include "z64.h"
#include "macros.h"
}

[[nodiscard]] static Gfx* GetSamusLimbDL(const SkelAnime& skelAnime, s32 limbIndex) {
    const LodLimb* limb = static_cast<LodLimb*>(skelAnime.skeleton[limbIndex - 1]);
    if (limb->dLists[0] == nullptr) {
        return nullptr;
    }
    return ResourceMgr_LoadGfxByName(reinterpret_cast<const char*>(limb->dLists[0]));
}

// Vanilla only tracks body part positions for limbs with a DL at the current LOD, and the importer leaves LOD 1 empty.
static void MirrorNearLodToFar(const SkelAnime& skelAnime) {
    for (s32 i = 0; i < skelAnime.limbCount - 1; i++) {
        LodLimb* limb = static_cast<LodLimb*>(skelAnime.skeleton[i]);
        limb->dLists[1] = limb->dLists[0];
    }
}

[[nodiscard]] static bool IsFirstPersonView(const Player& player) {
    return (player.unk_6AD == 1) || (player.unk_6AD == 2);
}

// Sword, shield, hookshot and empty hands use Samus's own limbs; other held items keep their vanilla models.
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
            case PLAYER_MODELTYPE_RH_HOOKSHOT:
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

    if (!PlayableSamus_UsesSamusSkeleton(player->skelAnime)) {
        return;
    }

    if (limbIndex == PLAYER_LIMB_ROOT) {
        MirrorNearLodToFar(player->skelAnime);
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

    if (PlayableSamus_UsesSamusSkeleton(pauseSkelAnime)) {
        *dList = GetSamusLimbDL(pauseSkelAnime, limbIndex);
    }
}

static void RegisterSamusModel() {
    COND_VB_SHOULD(VB_PLAYER_OVERRIDE_LIMB_DRAW, CVAR_PLAYABLE_SAMUS_VALUE, { OverrideGameplayLimb(args); });
    COND_VB_SHOULD(VB_PLAYER_OVERRIDE_LIMB_DRAW_PAUSE, CVAR_PLAYABLE_SAMUS_VALUE, { OverridePauseLimb(args); });
}

static RegisterShipInitFunc initFunc(RegisterSamusModel, { CVAR_PLAYABLE_SAMUS_NAME });
