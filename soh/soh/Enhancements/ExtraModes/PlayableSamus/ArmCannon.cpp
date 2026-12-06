#include <algorithm>
#include <optional>

#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/ArmCannon.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/MorphBall.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusAbilities.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusAudio.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusBeam.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusChargeOrb.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusMissiles.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusMoves.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ShipInit.hpp"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "variables.h"
#include "objects/gameplay_keep/gameplay_keep.h"
extern PlayState* gPlayState;
}

static constexpr u8 BEAM_COOLDOWN_FRAMES = 8;
static constexpr u8 MISSILE_COOLDOWN_FRAMES = 20;
static constexpr u8 BEAM_POSE_FRAMES = 12;
static constexpr u8 CHARGE_ORB_DELAY_FRAMES = 8;
static constexpr u8 CHARGE_FULL_FRAMES = 40;
static constexpr f32 CANNON_TIP_OFFSET = 12.0f;
static constexpr u32 BEAM_BLOCKING_STATE1 = PLAYER_STATE1_TALKING | PLAYER_STATE1_DEAD | PLAYER_STATE1_GETTING_ITEM |
                                            PLAYER_STATE1_CARRYING_ACTOR | PLAYER_STATE1_HANGING_OFF_LEDGE |
                                            PLAYER_STATE1_CLIMBING_LEDGE | PLAYER_STATE1_CLIMBING_LADDER |
                                            PLAYER_STATE1_IN_CUTSCENE;

static u8 sBeamCooldown = 0;
static u8 sBeamPoseTimer = 0;
static u8 sChargeFrames = 0;
static bool sMissileMode = false;
static std::optional<SamusShotType> sPendingShot;
static Vec3s sBeamPoseJoints[PLAYER_LIMB_BUF_COUNT];

static u8 sBeamPoseCopyMap[PLAYER_LIMB_MAX] = {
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
    true,  // PLAYER_LIMB_UPPER
    true,  // PLAYER_LIMB_HEAD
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

bool ArmCannon_IsCharging() {
    return sChargeFrames >= CHARGE_ORB_DELAY_FRAMES;
}

f32 ArmCannon_GetChargeProgress() {
    if (!ArmCannon_IsCharging()) {
        return 0.0f;
    }
    return static_cast<f32>(sChargeFrames - CHARGE_ORB_DELAY_FRAMES) /
           static_cast<f32>(CHARGE_FULL_FRAMES - CHARGE_ORB_DELAY_FRAMES);
}

Vec3f ArmCannon_GetCannonTip(const Player& player) {
    const Vec3f& hand = player.bodyPartsPos[PLAYER_BODYPART_R_HAND];
    const Vec3f& forearm = player.bodyPartsPos[PLAYER_BODYPART_R_FOREARM];
    const Vec3f dir = { hand.x - forearm.x, hand.y - forearm.y, hand.z - forearm.z };
    const f32 length = sqrtf(SQ(dir.x) + SQ(dir.y) + SQ(dir.z));

    if (length < 1.0f) {
        return hand;
    }

    const f32 scale = CANNON_TIP_OFFSET / length;
    return { hand.x + dir.x * scale, hand.y + dir.y * scale, hand.z + dir.z * scale };
}

[[nodiscard]] static bool IsSwordOnB() {
    switch (gSaveContext.equips.buttonItems[0]) {
        case ITEM_NONE:
        case ITEM_SWORD_KOKIRI:
        case ITEM_SWORD_MASTER:
        case ITEM_SWORD_BGS:
        case ITEM_SWORD_KNIFE:
            return true;
        default:
            return false;
    }
}

[[nodiscard]] static bool UsesArmCannonOnB(const Player& player) {
    return IsSwordOnB() && PlayableSamus_UsesSamusSkeleton(player.skelAnime);
}

[[nodiscard]] static bool CanFireBeam(Player* player) {
    return !(player->stateFlags1 & BEAM_BLOCKING_STATE1) && !(player->stateFlags2 & PLAYER_STATE2_CRAWLING) &&
           (player->unk_6AD != 2) && !Player_InBlockingCsMode(gPlayState, player) && !MorphBall_IsActive();
}

[[nodiscard]] static bool CanUseArmCannon(Player* player) {
    return (gSaveContext.buttonStatus[0] != BTN_DISABLED) && UsesArmCannonOnB(*player) && CanFireBeam(player);
}

static void FireShot(Player* player, SamusShotType type) {
    Vec3f origin = ArmCannon_GetCannonTip(*player);
    s16 pitch = 0;
    s16 yaw = player->actor.shape.rot.y;

    if (player->unk_6AD == 1) {
        origin = player->actor.focus.pos;
        pitch = player->actor.focus.rot.x;
        yaw = player->actor.focus.rot.y;
    } else if ((player->focusActor != nullptr) &&
               (player->stateFlags1 & (PLAYER_STATE1_HOSTILE_LOCK_ON | PLAYER_STATE1_FRIENDLY_ACTOR_FOCUS))) {
        pitch = Math_Vec3f_Pitch(&origin, &player->focusActor->focus.pos);
        yaw = Math_Vec3f_Yaw(&origin, &player->focusActor->focus.pos);
    }

    if (Actor_Spawn(&gPlayState->actorCtx, gPlayState, SamusBeam_GetActorId(), origin.x, origin.y, origin.z, pitch, yaw,
                    0, type) == nullptr) {
        return;
    }

    switch (type) {
        case SAMUS_SHOT_CHARGED_BEAM:
            if (!SamusAudio_Play(SamusSfx::ChargedShot)) {
                Audio_PlayActorSound2(&player->actor, NA_SE_IT_MAGIC_ARROW_SHOT);
            }
            break;
        case SAMUS_SHOT_MISSILE:
            if (!SamusAudio_Play(SamusSfx::MissileShot)) {
                Audio_PlayActorSound2(&player->actor, NA_SE_IT_SLING_SHOT);
            }
            break;
        default:
            if (!SamusAudio_Play(SamusSfx::BeamShot)) {
                Audio_PlayActorSound2(&player->actor, NA_SE_IT_ARROW_SHOT);
            }
            break;
    }

    sBeamPoseTimer = BEAM_POSE_FRAMES;
}

// A lowered arm is raised this frame and drawn in the aiming pose before the shot leaves the cannon tip.
static void RequestShot(Player* player, SamusShotType type, bool armRaised) {
    sBeamCooldown = (type == SAMUS_SHOT_MISSILE) ? MISSILE_COOLDOWN_FRAMES : BEAM_COOLDOWN_FRAMES;
    sBeamPoseTimer = BEAM_POSE_FRAMES;
    SamusJump_OnShot(*player);

    if (armRaised || (player->unk_6AD == 1)) {
        FireShot(player, type);
    } else {
        sPendingShot = type;
    }
}

static void PressFire(Player* player, bool armRaised) {
    if (!sMissileMode) {
        RequestShot(player, SAMUS_SHOT_POWER_BEAM, armRaised);
        return;
    }

    if (!SamusMissiles_Consume()) {
        sBeamCooldown = MISSILE_COOLDOWN_FRAMES;
        Sfx_PlaySfxCentered(NA_SE_SY_ERROR);
        return;
    }
    RequestShot(player, SAMUS_SHOT_MISSILE, armRaised);
}

static void ResetCharge(Player* player) {
    if (sChargeFrames != 0) {
        func_800F4254(&player->actor.projectedPos, 0);
        SamusAudio_StopLoop(SamusLoop::Charge);
    }
    sChargeFrames = 0;
}

static void UpdateCharge(Player* player, const Input& input, bool armRaised) {
    if (sMissileMode || !SamusAbilities_IsOn(SamusAbility::ChargeBeam) || !CHECK_BTN_ALL(input.cur.button, BTN_B)) {
        if (sChargeFrames >= CHARGE_FULL_FRAMES) {
            RequestShot(player, SAMUS_SHOT_CHARGED_BEAM, armRaised);
        }
        ResetCharge(player);
        return;
    }

    sChargeFrames = std::min<u8>(sChargeFrames + 1, CHARGE_FULL_FRAMES);
    if (!ArmCannon_IsCharging()) {
        return;
    }

    if ((sChargeFrames == CHARGE_ORB_DELAY_FRAMES) &&
        (Actor_Find(&gPlayState->actorCtx, SamusChargeOrb_GetActorId(), ACTORCAT_ITEMACTION) == nullptr)) {
        const Vec3f tip = ArmCannon_GetCannonTip(*player);
        Actor_Spawn(&gPlayState->actorCtx, gPlayState, SamusChargeOrb_GetActorId(), tip.x, tip.y, tip.z, 0, 0, 0, 0);
    }

    if (!SamusAudio_SustainLoop(SamusLoop::Charge, SamusSfx::ChargeStart, SamusSfx::ChargeLoop)) {
        func_800F4254(&player->actor.projectedPos, (sChargeFrames >= CHARGE_FULL_FRAMES) ? 2 : 1);
    }
    sBeamPoseTimer = BEAM_POSE_FRAMES;
}

static void UpdateMissileToggle(Player* player, const Input& input) {
    if (!SamusAbilities_IsOn(SamusAbility::Missiles)) {
        sMissileMode = false;
    }
    if (!SamusAbilities_IsOn(SamusAbility::Missiles) || !CHECK_BTN_ALL(input.press.button, BTN_CLEFT) ||
        (gSaveContext.buttonStatus[1] == BTN_DISABLED) || (gPlayState->msgCtx.msgMode != MSGMODE_NONE)) {
        return;
    }

    sMissileMode = !sMissileMode;
    ResetCharge(player);
    if (!SamusAudio_Play(SamusSfx::MissileSelect)) {
        Audio_PlaySfxGeneral(sMissileMode ? NA_SE_SY_CAMERA_ZOOM_UP : NA_SE_SY_CAMERA_ZOOM_DOWN, &gSfxDefaultPos, 4,
                             &gSfxDefaultFreqAndVolScale, &gSfxDefaultFreqAndVolScale, &gSfxDefaultReverb);
    }
}

static void ApplyBeamPose(Player* player) {
    AnimationContext_SetLoadFrame(gPlayState, (LinkAnimationHeader*)gPlayerAnim_link_hook_wait, 0,
                                  player->skelAnime.limbCount, sBeamPoseJoints);
    AnimationContext_SetCopyTrue(gPlayState, player->skelAnime.limbCount, player->skelAnime.jointTable, sBeamPoseJoints,
                                 sBeamPoseCopyMap);
}

static void UpdateArmCannon() {
    Player* player = GET_PLAYER(gPlayState);
    const Input& input = gPlayState->state.input[0];

    DECR(sBeamCooldown);

    if (!CanUseArmCannon(player)) {
        ResetCharge(player);
        sBeamPoseTimer = 0;
        if (sPendingShot == SAMUS_SHOT_MISSILE) {
            SamusMissiles_Add(1);
        }
        sPendingShot.reset();
        return;
    }

    if (sPendingShot.has_value()) {
        FireShot(player, *sPendingShot);
        sPendingShot.reset();
    }

    const bool armRaised = sBeamPoseTimer != 0;

    UpdateMissileToggle(player, input);

    if ((sBeamCooldown == 0) && CHECK_BTN_ALL(input.press.button, BTN_B)) {
        PressFire(player, armRaised);
    }

    UpdateCharge(player, input, armRaised);

    if (DECR(sBeamPoseTimer) != 0) {
        ApplyBeamPose(player);
    }
}

static void SuppressArmCannonButtons(va_list args) {
    const Player* player = static_cast<Player*>(va_arg(args, void*));
    Input* input = static_cast<Input*>(va_arg(args, void*));
    u16 suppressed = 0;

    if (PlayableSamus_UsesSamusSkeleton(player->skelAnime)) {
        suppressed |= BTN_CLEFT;
    }
    if (UsesArmCannonOnB(*player)) {
        suppressed |= BTN_B;
    }

    input->cur.button &= static_cast<u16>(~suppressed);
    input->press.button &= static_cast<u16>(~suppressed);
}

static void RegisterArmCannon() {
    sBeamCooldown = 0;
    sBeamPoseTimer = 0;
    sChargeFrames = 0;
    sMissileMode = false;
    sPendingShot.reset();
    SamusAudio_StopAll();
    COND_HOOK(OnPlayerUpdate, CVAR_PLAYABLE_SAMUS_VALUE, UpdateArmCannon);
    COND_VB_SHOULD(VB_EXECUTE_PLAYER_ACTION_FUNC, CVAR_PLAYABLE_SAMUS_VALUE, { SuppressArmCannonButtons(args); });
}

static RegisterShipInitFunc initFunc(RegisterArmCannon, { CVAR_PLAYABLE_SAMUS_NAME });
