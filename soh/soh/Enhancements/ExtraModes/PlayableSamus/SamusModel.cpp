#include <cstring>

#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusFirstPerson.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusParry.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ResourceManagerHelpers.h"
#include "soh/ShipInit.hpp"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "objects/gameplay_keep/gameplay_keep.h"
#include "objects/object_link_boy/object_link_boy.h"
extern PlayState* gPlayState;
}

static Vec3s sRestPoseJoints[PLAYER_LIMB_BUF_COUNT];

static u8 sCannonArmCopyMap[PLAYER_LIMB_MAX] = {
    false, // PLAYER_LIMB_NONE
    false, // PLAYER_LIMB_ROOT
    false, // PLAYER_LIMB_WAIST
    false, // PLAYER_LIMB_LOWER
    false, // PLAYER_LIMB_R_THIGH
    false, // PLAYER_LIMB_R_SHIN
    false, // PLAYER_LIMB_R_FOOT
    false, // PLAYER_LIMB_L_THIGH
    false, // PLAYER_LIMB_L_SHIN
    false, // PLAYER_LIMB_L_FOOT
    false, // PLAYER_LIMB_UPPER
    false, // PLAYER_LIMB_HEAD
    false, // PLAYER_LIMB_HAT
    false, // PLAYER_LIMB_COLLAR
    false, // PLAYER_LIMB_L_SHOULDER
    false, // PLAYER_LIMB_L_FOREARM
    false, // PLAYER_LIMB_L_HAND
    true,  // PLAYER_LIMB_R_SHOULDER
    true,  // PLAYER_LIMB_R_FOREARM
    true,  // PLAYER_LIMB_R_HAND
    false, // PLAYER_LIMB_SHEATH
    false  // PLAYER_LIMB_TORSO
};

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

static bool sLearningSong = false;

[[nodiscard]] static bool HoldsOcarina(const Player& player) {
    return !sLearningSong &&
           ((player.rightHandType == PLAYER_MODELTYPE_RH_OCARINA) ||
            (player.rightHandType == PLAYER_MODELTYPE_RH_OOT) || (player.stateFlags2 & PLAYER_STATE2_OCARINA_PLAYING));
}

[[nodiscard]] static bool InSamusFirstPersonView(PlayState* play) {
    return SamusFirstPerson_IsEngaged() && (Play_GetCamera(play, CAM_ID_MAIN)->mode == CAM_MODE_FIRST_PERSON);
}

// Player_Draw switches to the first-person limb override once the camera is inside her head. Moving while aiming lets
// the camera trail back out of it, so once in, it stays until she stops aiming. Cutscenes (and other non-aiming modes)
// check every frame, as vanilla does, since their cameras cut around her.
static bool sAimDrawLatched = false;

[[nodiscard]] static bool UsesFirstPersonDraw(PlayState* play, const Player& player) {
    if (InSamusFirstPersonView(play)) {
        return true;
    }
    if (player.unk_6AD == 0) {
        sAimDrawLatched = false;
        return false;
    }
    const bool aiming = (player.unk_6AD == 1) || (player.unk_6AD == 2);
    if (!aiming) {
        sAimDrawLatched = false;
    }
    if (!sAimDrawLatched) {
        Vec3f projectedHeadPos;
        SkinMatrix_Vec3fMtxFMultXYZ(&play->viewProjectionMtxF, const_cast<Vec3f*>(&player.actor.focus.pos),
                                    &projectedHeadPos);
        const bool headBehindCamera = projectedHeadPos.z < -4.0f;
        sAimDrawLatched = aiming && headBehindCamera;
        return headBehindCamera;
    }
    return true;
}

// Sword, shield, hookshot, lasso (boomerang), ocarina and empty hands use Samus's own limbs; other held items keep
// their vanilla models. The Mirror Shield is the Prism Lens in her cannon, so no shield model shows.
[[nodiscard]] static bool UsesSamusHand(const Player& player, s32 limbIndex) {
    if (limbIndex == PLAYER_LIMB_L_HAND) {
        switch (player.leftHandType) {
            case PLAYER_MODELTYPE_LH_OPEN:
            case PLAYER_MODELTYPE_LH_CLOSED:
            case PLAYER_MODELTYPE_LH_SWORD:
            case PLAYER_MODELTYPE_LH_SWORD_2:
            case PLAYER_MODELTYPE_LH_BGS:
            case PLAYER_MODELTYPE_LH_BOOMERANG:
                return true;
            default:
                return false;
        }
    }

    if (limbIndex == PLAYER_LIMB_R_HAND) {
        switch (player.rightHandType) {
            case PLAYER_MODELTYPE_RH_SHIELD:
            case PLAYER_MODELTYPE_RH_OPEN:
            case PLAYER_MODELTYPE_RH_CLOSED:
            case PLAYER_MODELTYPE_RH_HOOKSHOT:
            case PLAYER_MODELTYPE_RH_OCARINA:
            case PLAYER_MODELTYPE_RH_OOT:
                return true;
            default:
                return false;
        }
    }

    return true;
}

// Her closed left hand is a separate model shared by every suit. Vanilla closes the hand for some hand types and while
// running, so whatever it picked other than the open hand becomes her fist.
[[nodiscard]] static bool ClosesLeftHand(const Player& player, const Gfx* vanillaHand) {
    return !HoldsOcarina(player) && (vanillaHand != nullptr) &&
           (vanillaHand != ResourceMgr_LoadGfxByName(gLinkAdultLeftHandNearDL)) &&
           (vanillaHand != ResourceMgr_LoadGfxByName(gLinkAdultLeftHandFarDL));
}

// While she holds the ocarina at her helmet, only her left hand's model is turned about its length so the palm faces
// her; the joints are left alone.
static constexpr s16 OCARINA_PALM_TURN = -0x4000;

[[nodiscard]] static Gfx* TurnPalmToHelmet(PlayState* play, Gfx* hand) {
    if (hand == nullptr) {
        return nullptr;
    }
    MtxF palmTurn;
    SkinMatrix_SetRotateAxis(&palmTurn, OCARINA_PALM_TURN, 0.0f, 1.0f, 0.0f);
    Mtx* turn = static_cast<Mtx*>(Graph_Alloc(play->state.gfxCtx, sizeof(Mtx)));
    Matrix_MtxFToMtx(&palmTurn, turn);
    Gfx* dl = static_cast<Gfx*>(Graph_Alloc(play->state.gfxCtx, 4 * sizeof(Gfx)));
    Gfx* cmd = dl;
    gSPMatrix(cmd++, turn, G_MTX_MODELVIEW | G_MTX_MUL | G_MTX_PUSH);
    gSPDisplayList(cmd++, hand);
    gSPPopMatrix(cmd++, G_MTX_MODELVIEW);
    gSPEndDisplayList(cmd++);
    return dl;
}

// In first person only the cannon arm shows, without the shoulder.
static void OverrideFirstPersonLimb(const Player& player, s32 limbIndex, Gfx** dList) {
    const bool aiming = (player.unk_6AD == 1) || (player.unk_6AD == 2) || SamusFirstPerson_IsEngaged();
    const bool cannonArm = (limbIndex == PLAYER_LIMB_R_FOREARM) || (limbIndex == PLAYER_LIMB_R_HAND);
    *dList = (aiming && cannonArm) ? GetSamusLimbDL(player.skelAnime, limbIndex) : nullptr;
}

static bool sHeadDrawn = false;

bool PlayableSamus_IsHeadDrawn() {
    return sHeadDrawn;
}

static void OverrideGameplayLimb(va_list args) {
    const s32 limbIndex = va_arg(args, s32);
    Gfx** dList = va_arg(args, Gfx**);
    const Player* player = static_cast<Player*>(va_arg(args, void*));
    PlayState* play = va_arg(args, PlayState*);

    if (!PlayableSamus_UsesSamusSkeleton(player->skelAnime)) {
        return;
    }

    if (limbIndex == PLAYER_LIMB_ROOT) {
        MirrorNearLodToFar(player->skelAnime);
    }

    if (UsesFirstPersonDraw(play, *player)) {
        OverrideFirstPersonLimb(*player, limbIndex, dList);
    } else if (UsesSamusHand(*player, limbIndex) ||
               (HoldsOcarina(*player) && ((limbIndex == PLAYER_LIMB_L_HAND) || (limbIndex == PLAYER_LIMB_R_HAND)))) {
        const bool closesLeftHand = (limbIndex == PLAYER_LIMB_L_HAND) && ClosesLeftHand(*player, *dList);
        *dList = closesLeftHand ? ResourceMgr_LoadGfxByName(PLAYABLE_SAMUS_LEFT_FIST_DL_PATH)
                                : GetSamusLimbDL(player->skelAnime, limbIndex);
        if ((limbIndex == PLAYER_LIMB_L_HAND) && HoldsOcarina(*player)) {
            *dList = TurnPalmToHelmet(play, *dList);
        }
    }
    if (limbIndex == PLAYER_LIMB_HEAD) {
        sHeadDrawn = *dList != nullptr;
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

// Each source file has its own copy of an animation's path, so paths are compared by their text.
[[nodiscard]] static bool PlaysAnim(const SkelAnime& skelAnime, const char* anim) {
    return ResourceMgr_OTRSigCheck(static_cast<char*>(skelAnime.animation)) &&
           (strcmp(static_cast<const char*>(skelAnime.animation), anim) == 0);
}

static void ChangeAnim(Player& player, const char* path, u8 mode) {
    LinkAnimationHeader* anim = reinterpret_cast<LinkAnimationHeader*>(const_cast<char*>(path));
    LinkAnimation_Change(gPlayState, &player.skelAnime, anim, 2.0f / 3.0f, 0.0f, Animation_GetLastFrame(anim), mode,
                         -8.0f);
}

// Most songs are taught in a cutscene that cues the ocarina; Malon and the windmill man teach theirs in person.
[[nodiscard]] static bool IsBeingTaughtSong(PlayState* play) {
    const CutsceneContext& csCtx = play->csCtx;
    if ((csCtx.state != CS_STATE_IDLE) && (csCtx.linkAction != nullptr) &&
        (csCtx.linkAction->action == PLAYER_CUEID_17)) {
        return true;
    }
    return (play->msgCtx.msgMode != MSGMODE_NONE) && (play->msgCtx.ocarinaAction >= OCARINA_ACTION_TEACH_MINUET) &&
           (play->msgCtx.ocarinaAction <= OCARINA_ACTION_PLAYBACK_STORMS);
}

// Samus looks around while she learns a song instead of playing along at her helmet.
static void LookAroundWhileLearningSong() {
    Player& player = *GET_PLAYER(gPlayState);
    const bool wasLearning = sLearningSong;
    sLearningSong = false;
    if (!PlayableSamus_UsesSamusSkeleton(player.skelAnime)) {
        return;
    }
    if (PlaysAnim(player.skelAnime, gPlayerAnim_link_normal_okarina_start) ||
        PlaysAnim(player.skelAnime, gPlayerAnim_link_normal_okarina_swing)) {
        if (IsBeingTaughtSong(gPlayState)) {
            sLearningSong = true;
            ChangeAnim(player, gPlayerAnim_link_normal_waitF_typeA_20f, ANIMMODE_LOOP);
        }
    } else if (wasLearning) {
        if (PlaysAnim(player.skelAnime, gPlayerAnim_link_normal_okarina_end)) {
            ChangeAnim(player, gPlayerAnim_link_normal_wait_free, ANIMMODE_ONCE);
        }
        // Her hands stay out of the ocarina pose until she's done easing back into her idle.
        sLearningSong = PlaysAnim(player.skelAnime, gPlayerAnim_link_normal_waitF_typeA_20f) ||
                        PlaysAnim(player.skelAnime, gPlayerAnim_link_normal_wait_free);
    }
}

// Samus plays the ocarina with her left hand on her helmet, keeping the cannon arm at her side in the empty-handed
// idle pose.
static void LowerCannonArmForOcarina() {
    Player* player = GET_PLAYER(gPlayState);
    if (!HoldsOcarina(*player) || !PlayableSamus_UsesSamusSkeleton(player->skelAnime)) {
        return;
    }
    AnimationContext_SetLoadFrame(gPlayState, (LinkAnimationHeader*)gPlayerAnim_link_normal_wait_free, 0,
                                  player->skelAnime.limbCount, sRestPoseJoints);
    AnimationContext_SetCopyTrue(gPlayState, player->skelAnime.limbCount, player->skelAnime.jointTable, sRestPoseJoints,
                                 sCannonArmCopyMap);
}

static void RegisterSamusModel() {
    sAimDrawLatched = false;
    sLearningSong = false;
    COND_HOOK(OnPlayerUpdate, CVAR_PLAYABLE_SAMUS_VALUE, []() {
        LookAroundWhileLearningSong();
        LowerCannonArmForOcarina();
    });
    COND_VB_SHOULD(VB_PLAYER_OVERRIDE_LIMB_DRAW, CVAR_PLAYABLE_SAMUS_VALUE, { OverrideGameplayLimb(args); });
    COND_VB_SHOULD(VB_PLAYER_OVERRIDE_LIMB_DRAW_PAUSE, CVAR_PLAYABLE_SAMUS_VALUE, { OverridePauseLimb(args); });
    COND_VB_SHOULD(VB_DRAW_GAUNTLETS, CVAR_PLAYABLE_SAMUS_VALUE, {
        if (PlayableSamus_IsSamusSkeleton(va_arg(args, void**))) {
            *should = false;
        }
    });
}

static RegisterShipInitFunc initFunc(RegisterSamusModel, { CVAR_PLAYABLE_SAMUS_NAME });
