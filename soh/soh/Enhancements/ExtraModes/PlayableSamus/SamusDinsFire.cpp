#include <algorithm>
#include <array>
#include <utility>

#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/ArmCannon.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/MorphBall.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusDinsFire.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusFirstPerson.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusParry.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ShipInit.hpp"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "variables.h"
#include "objects/gameplay_keep/gameplay_keep.h"
#include "overlays/actors/ovl_Magic_Fire/z_magic_fire.h"
extern PlayState* gPlayState;
void func_80853080(Player* thisx, PlayState* play);
}

static constexpr s16 DINS_FIRE_MAGIC_COST = 12;
static constexpr f32 SLAM_SPEED = 2.0f;
// The frame of the vanilla slam where the fist lands.
static constexpr f32 SLAM_IMPACT_FRAME = 20.0f;
// Marks the bursts Samus casts, which run at double speed.
static constexpr s16 SAMUS_BURST_PARAMS = 1;

static constexpr u32 DINS_BLOCKING_STATE1 =
    PLAYER_STATE1_HOOKSHOT_FALLING | PLAYER_STATE1_INPUT_DISABLED | PLAYER_STATE1_TALKING | PLAYER_STATE1_DEAD |
    PLAYER_STATE1_GETTING_ITEM | PLAYER_STATE1_CARRYING_ACTOR | PLAYER_STATE1_HANGING_OFF_LEDGE |
    PLAYER_STATE1_CLIMBING_LEDGE | PLAYER_STATE1_FIRST_PERSON | PLAYER_STATE1_CLIMBING_LADDER | PLAYER_STATE1_ON_HORSE |
    PLAYER_STATE1_DAMAGED | PLAYER_STATE1_IN_WATER | PLAYER_STATE1_IN_ITEM_CS | PLAYER_STATE1_IN_CUTSCENE;
static constexpr u32 DINS_BLOCKING_STATE2 =
    PLAYER_STATE2_GRABBED_BY_ENEMY | PLAYER_STATE2_FROZEN | PLAYER_STATE2_CRAWLING | PLAYER_STATE2_OCARINA_PLAYING;

static constexpr std::array<std::pair<s32, s32>, 6> PAIRED_LIMBS = { {
    { PLAYER_LIMB_L_THIGH, PLAYER_LIMB_R_THIGH },
    { PLAYER_LIMB_L_SHIN, PLAYER_LIMB_R_SHIN },
    { PLAYER_LIMB_L_FOOT, PLAYER_LIMB_R_FOOT },
    { PLAYER_LIMB_L_SHOULDER, PLAYER_LIMB_R_SHOULDER },
    { PLAYER_LIMB_L_FOREARM, PLAYER_LIMB_R_FOREARM },
    { PLAYER_LIMB_L_HAND, PLAYER_LIMB_R_HAND },
} };
static constexpr std::array<s32, 8> CENTER_LIMBS = {
    PLAYER_LIMB_WAIST, PLAYER_LIMB_LOWER,  PLAYER_LIMB_UPPER,  PLAYER_LIMB_HEAD,
    PLAYER_LIMB_HAT,   PLAYER_LIMB_COLLAR, PLAYER_LIMB_SHEATH, PLAYER_LIMB_TORSO,
};

enum class DinsPhase : u8 { None, Slam, Rise };

static DinsPhase sPhase = DinsPhase::None;
static PlayerActionFunc sActionFunc = nullptr;
static bool sBurstCast = false;
static std::array<Vec3s, PLAYER_LIMB_BUF_COUNT> sMirroredPose;

[[nodiscard]] static LinkAnimationHeader* KeepAnim(const char* anim) {
    return reinterpret_cast<LinkAnimationHeader*>(const_cast<char*>(anim));
}

bool SamusDinsFire_IsActive() {
    return sPhase != DinsPhase::None;
}

[[nodiscard]] static bool CanCast(const Player& player, PlayState* play) {
    return (player.actor.bgCheckFlags & BGCHECKFLAG_GROUND) && !(player.stateFlags1 & DINS_BLOCKING_STATE1) &&
           !(player.stateFlags2 & DINS_BLOCKING_STATE2) && (player.csAction == 0) && (player.unk_6AD == 0) &&
           (player.heldActor == nullptr) && (play->msgCtx.msgMode == MSGMODE_NONE) && !Player_InCsMode(play) &&
           (play->interfaceCtx.restrictions.dinsNayrus == 0) && !MorphBall_IsActive() && !SamusParry_IsActive() &&
           !SamusFirstPerson_IsEngaged() && gSaveContext.isMagicAcquired &&
           (gSaveContext.magic >= DINS_FIRE_MAGIC_COST);
}

[[nodiscard]] static bool MustStop(const Player& player, PlayState* play) {
    return (player.actionFunc != sActionFunc) || (player.stateFlags1 & DINS_BLOCKING_STATE1) ||
           (player.stateFlags2 & DINS_BLOCKING_STATE2) || (player.csAction != 0) || Player_InCsMode(play);
}

bool SamusDinsFire_TryStart(Player& player, PlayState* play) {
    if (!CanCast(player, play) || !ArmCannon_SpendMagic(DINS_FIRE_MAGIC_COST)) {
        return false;
    }
    func_80853080(&player, play);
    LinkAnimation_PlayOnceSetSpeed(play, &player.skelAnime, KeepAnim(gPlayerAnim_link_magic_tamashii1), SLAM_SPEED);
    player.linearVelocity = 0.0f;
    sActionFunc = player.actionFunc;
    sPhase = DinsPhase::Slam;
    sBurstCast = false;
    return true;
}

static void Stop() {
    sPhase = DinsPhase::None;
    sActionFunc = nullptr;
}

// The burst skips the vanilla wait before it ignites, since Samus has already charged it.
static void CastBurst(Player& player, PlayState* play) {
    const Vec3f& pos = player.actor.world.pos;
    Actor* burst =
        Actor_Spawn(&play->actorCtx, play, ACTOR_MAGIC_FIRE, pos.x, pos.y, pos.z, 0, 0, 0, SAMUS_BURST_PARAMS);
    if (burst != nullptr) {
        reinterpret_cast<MagicFire*>(burst)->actionTimer = 0;
    }
    sBurstCast = true;
}

static void UpdateDinsFire(va_list args, bool* should) {
    Player& player = *va_arg(args, Player*);
    PlayState* play = gPlayState;

    if (player.actor.id != ACTOR_PLAYER) {
        return;
    }

    if (!SamusDinsFire_IsActive()) {
        return;
    }
    if (MustStop(player, play)) {
        Stop();
        return;
    }
    *should = false;
    player.linearVelocity = 0.0f;
    const bool finished = LinkAnimation_Update(play, &player.skelAnime);

    if (sPhase == DinsPhase::Slam) {
        if (!sBurstCast && (player.skelAnime.curFrame >= SLAM_IMPACT_FRAME)) {
            CastBurst(player, play);
        }
        if (finished) {
            LinkAnimation_PlayOnceSetSpeed(play, &player.skelAnime, KeepAnim(gPlayerAnim_link_magic_tamashii3),
                                           SLAM_SPEED);
            sPhase = DinsPhase::Rise;
        }
    } else if (finished) {
        Stop();
        func_80853080(&player, play);
    }
}

// Link slams his left fist; mirrored, Samus slams the cannon on her right arm.
static void MirrorSlamPose(void* actor, bool* result) {
    if (!SamusDinsFire_IsActive()) {
        return;
    }
    Vec3s* joints = static_cast<Player*>(actor)->skelAnime.jointTable;
    // A frame drawn twice without an update is mirrored already.
    if (std::equal(sMirroredPose.begin(), sMirroredPose.end(), joints,
                   [](const Vec3s& a, const Vec3s& b) { return (a.x == b.x) && (a.y == b.y) && (a.z == b.z); })) {
        return;
    }

    joints[PLAYER_LIMB_NONE].x = -joints[PLAYER_LIMB_NONE].x;
    Vec3s& root = joints[PLAYER_LIMB_ROOT];
    root = { static_cast<s16>(-root.x), static_cast<s16>(0x8000 - root.y), static_cast<s16>(-root.z) };
    for (const s32 limb : CENTER_LIMBS) {
        joints[limb].x = -joints[limb].x;
        joints[limb].y = -joints[limb].y;
    }
    for (const auto& [left, right] : PAIRED_LIMBS) {
        const Vec3s leftRot = joints[left];
        joints[left] = { static_cast<s16>(-joints[right].x), static_cast<s16>(-joints[right].y), joints[right].z };
        joints[right] = { static_cast<s16>(-leftRot.x), static_cast<s16>(-leftRot.y), leftRot.z };
    }
    std::copy(joints, joints + PLAYER_LIMB_BUF_COUNT, sMirroredPose.begin());
}

// Samus's burst grows, holds and fades at twice the vanilla pace.
static void HurryBurst(void* actor) {
    Actor* burst = static_cast<Actor*>(actor);
    if ((burst->params == SAMUS_BURST_PARAMS) && (burst->update != nullptr)) {
        burst->update(burst, gPlayState);
    }
}

static void RegisterSamusDinsFire() {
    Stop();
    COND_VB_SHOULD(VB_EXECUTE_PLAYER_ACTION_FUNC, CVAR_PLAYABLE_SAMUS_VALUE, { UpdateDinsFire(args, should); });
    COND_ID_HOOK(ShouldActorDraw, ACTOR_PLAYER, CVAR_PLAYABLE_SAMUS_VALUE, MirrorSlamPose);
    COND_ID_HOOK(OnActorUpdate, ACTOR_MAGIC_FIRE, CVAR_PLAYABLE_SAMUS_VALUE, HurryBurst);
    COND_ID_HOOK(OnActorInit, ACTOR_PLAYER, CVAR_PLAYABLE_SAMUS_VALUE, [](void*) { Stop(); });
}

static RegisterShipInitFunc initFunc(RegisterSamusDinsFire, { CVAR_PLAYABLE_SAMUS_NAME });
