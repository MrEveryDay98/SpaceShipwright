#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusBossGohmaAttacks.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <optional>
#include <unordered_map>
#include <vector>

#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ShipInit.hpp"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "objects/object_goma/object_goma.h"
#include "overlays/actors/ovl_Boss_Goma/z_boss_goma.h"
#include "overlays/actors/ovl_En_Goma/z_en_goma.h"
extern PlayState* gPlayState;
void BossGoma_FloorMain(BossGoma* gohma, PlayState* play);
void BossGoma_FloorIdle(BossGoma* gohma, PlayState* play);
void BossGoma_FloorStunned(BossGoma* gohma, PlayState* play);
void BossGoma_FallJump(BossGoma* gohma, PlayState* play);
void BossGoma_CeilingIdle(BossGoma* gohma, PlayState* play);
void BossGoma_CeilingMoveToCenter(BossGoma* gohma, PlayState* play);
void BossGoma_SetupFloorMain(BossGoma* gohma);
void BossGoma_SetupFloorLand(BossGoma* gohma);
void BossGoma_PlayEffectsAndSfx(BossGoma* gohma, PlayState* play, s16 arg2, s16 amountMinus1);
void EnGoma_Egg(EnGoma* egg, PlayState* play);
void EnGoma_EggFallToGround(EnGoma* egg, PlayState* play);
}

// Queen Gohma's own moves only reach Samus up close. These four punish keeping away: a charging lunge when she stays
// far, a tail sweep when she circles behind, a slam from the ceiling with a shockwave, and eggs dropped onto her.
static constexpr s16 EYE_STATE_OPEN = 2;   // EYESTATE_IRIS_FOLLOW_NO_IFRAMES
static constexpr s16 VISUAL_STATE_RED = 0; // VISUALSTATE_RED
static constexpr size_t BODY_ELEMENTS = 13;
static constexpr s16 ATTACK_GAP_FRAMES = 45;

// Lunge: after a second with Samus out of claw reach, or straight after a stun, half a second of red-eyed wind-up
// aimed at her, then a straight charge.
static constexpr f32 LUNGE_MIN_DISTANCE = 160.0f;
static constexpr s16 LUNGE_FAR_FRAMES = 30;
static constexpr s16 LUNGE_WINDUP_FRAMES = 28;
static constexpr f32 LUNGE_SPEED = 16.0f;
static constexpr f32 LUNGE_ANIM_SPEED = 3.0f;
static constexpr s16 LUNGE_FRAMES = 32;
static constexpr s16 LUNGE_RECOVER_FRAMES = 30;
static constexpr u8 LUNGE_DAMAGE = 16;
static constexpr s16 LUNGE_COOLDOWN = 150;
// Through the lunge her tail curls up off the floor and can't touch Samus, so she can roll under a charge. Each tail
// joint bends whichever way lifts the tip highest, as the skeleton doesn't say which way is up.
static constexpr std::array<s32, 4> TAIL_JOINTS = { BOSSGOMA_LIMB_TAIL_ROOT, BOSSGOMA_LIMB_TAIL1_ROOT,
                                                    BOSSGOMA_LIMB_TAIL2_ROOT, BOSSGOMA_LIMB_TAIL3_ROOT };
static constexpr s16 TAIL_BEND_PER_JOINT = 0x1400;
static constexpr f32 TAIL_BEND_MIN_RISE = 1.0f;
static constexpr size_t TAIL_FIRST_ELEMENT = 1;
static constexpr size_t TAIL_LAST_ELEMENT = 4;

// Sweep: Samus close behind her for a moment, a short wind-up, then a full turn with the tail.
static constexpr f32 SWEEP_RANGE = 220.0f;
static constexpr s16 SWEEP_BEHIND_YAW = 0x5000;
static constexpr s16 SWEEP_BEHIND_FRAMES = 12;
static constexpr s16 SWEEP_WINDUP_FRAMES = 12;
static constexpr s32 SWEEP_TURN_SPEED = 0x1800;
static constexpr f32 SWEEP_REACH = 200.0f;
static constexpr s16 SWEEP_TAIL_ARC = 0x2000;
static constexpr f32 SWEEP_HIT_HEIGHT = 60.0f;
static constexpr u8 SWEEP_DAMAGE = 8;
static constexpr f32 SWEEP_KNOCKBACK_SPEED = 10.0f;
static constexpr f32 SWEEP_KNOCKBACK_Y_VELOCITY = 6.0f;
static constexpr s16 SWEEP_COOLDOWN = 90;

// Slam: after 2 seconds free on the ceiling, or in place of her plain drop, she stalks over Samus, holds still over
// her shadow, and drops. Landing hurts under her, and a ring of shockwave runs out along the floor.
static constexpr s16 SLAM_WAIT_FRAMES = 120;
static constexpr s16 SLAM_TRACK_FRAMES = 50;
static constexpr f32 SLAM_TRACK_SPEED = 9.0f;
static constexpr f32 SLAM_OVERHEAD_DISTANCE = 25.0f;
static constexpr s16 SLAM_HOLD_FRAMES = 14;
static constexpr f32 SLAM_DROP_VELOCITY = -12.0f;
static constexpr f32 SLAM_GRAVITY = -3.0f;
static constexpr f32 FLOOR_GRAVITY = -2.0f;
static constexpr f32 SLAM_IMPACT_RADIUS = 110.0f;
static constexpr u8 SLAM_IMPACT_DAMAGE = 16;
static constexpr f32 SLAM_KNOCKBACK_SPEED = 10.0f;
static constexpr f32 SLAM_KNOCKBACK_Y_VELOCITY = 8.0f;
static constexpr f32 WAVE_SPEED = 10.0f;
static constexpr f32 WAVE_MAX_RADIUS = 450.0f;
static constexpr f32 WAVE_HALF_WIDTH = 25.0f;
static constexpr f32 WAVE_HIT_HEIGHT = 30.0f;
static constexpr u8 WAVE_DAMAGE = 8;
static constexpr f32 WAVE_KNOCKBACK_SPEED = 8.0f;
static constexpr f32 WAVE_KNOCKBACK_Y_VELOCITY = 8.0f;
static constexpr s32 WAVE_DUST_EVERY = 2;
static constexpr s32 WAVE_DUST_COUNT = 12;

// Egg drops: on the ceiling, an egg every 75 frames over where Samus stands, hanging a moment before it falls.
static constexpr s16 EGG_DROP_INTERVAL = 75;
static constexpr s32 EGG_DROP_MAX_ALIVE = 4;
static constexpr s16 EGG_HANG_FRAMES = 20;
static constexpr s16 CEILING_EGG_PARAMS = 9;
static constexpr f32 CEILING_EGG_Y = -330.0f;

namespace {

enum class Move : u8 {
    None,
    LungeWindup,
    LungeCharge,
    LungeRecover,
    SweepWindup,
    Sweep,
    SlamTrack,
    SlamHold,
    SlamDrop
};

struct TailBend {
    u8 axis = 0;
    s8 sign = 0;
};

struct PendingEgg {
    Actor* egg;
    s16 framesLeft;
};

struct Shockwave {
    Vec3f center;
    f32 radius;
    bool hit;
};

struct AttackState {
    Move move = Move::None;
    s16 moveFrames = 0;
    s16 farFrames = 0;
    s16 behindFrames = 0;
    s16 ceilingFrames = 0;
    s16 eggTimer = 0;
    s16 lungeCooldown = 0;
    s16 sweepCooldown = 0;
    s16 attackGap = 0;
    s16 lockedYaw = 0;
    s16 sweepDirection = 1;
    s32 sweepTurned = 0;
    bool sweepHit = false;
    bool boosted = false;
    std::array<u8, BODY_ELEMENTS> savedDamage{};
    std::array<TailBend, TAIL_JOINTS.size()> tailBends{};
    s16 tailBendApplied = 0;
    bool tailHarmless = false;
    std::array<u8, BODY_ELEMENTS> savedToucherFlags{};
    std::array<u8, BODY_ELEMENTS> savedOcFlags{};
    BossGomaActionFunc previousFunc = nullptr;
    std::optional<Shockwave> wave;
    std::vector<PendingEgg> eggs;
};

} // namespace

static std::unordered_map<const Actor*, AttackState> sStates;

[[nodiscard]] static bool IsActive() {
    return CVAR_PLAYABLE_SAMUS_VALUE && CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_VALUE;
}

[[nodiscard]] static AnimationHeader* Anim(const char* name) {
    return reinterpret_cast<AnimationHeader*>(const_cast<char*>(name));
}

static void PlayAnim(BossGoma& gohma, const char* name, f32 speed, u8 mode, f32 morphFrames) {
    Animation_Change(&gohma.skelanime, Anim(name), speed, 0.0f, Animation_GetLastFrame(Anim(name)), mode, morphFrames);
}

static void BoostDamage(BossGoma& gohma, AttackState& state, u8 damage) {
    const size_t count = std::min<size_t>(gohma.collider.count, BODY_ELEMENTS);
    for (size_t i = 0; i < count; i++) {
        ColliderInfo& info = gohma.collider.elements[i].info;
        if (!state.boosted) {
            state.savedDamage[i] = info.toucher.damage;
        }
        info.toucher.damage = damage;
    }
    state.boosted = true;
}

static void RestoreDamage(BossGoma& gohma, AttackState& state) {
    if (!state.boosted) {
        return;
    }
    const size_t count = std::min<size_t>(gohma.collider.count, BODY_ELEMENTS);
    for (size_t i = 0; i < count; i++) {
        gohma.collider.elements[i].info.toucher.damage = state.savedDamage[i];
    }
    state.boosted = false;
}

[[nodiscard]] static s16& AxisOf(Vec3s& rot, u8 axis) {
    return (axis == 0) ? rot.x : ((axis == 1) ? rot.y : rot.z);
}

// Walks the skeleton as drawing does, for one limb's position relative to her.
[[nodiscard]] static bool FindLimbPos(void** skeleton, u8 limb, Vec3s* joints, s32 target, Vec3f& out) {
    const auto* data = static_cast<StandardLimb*>(SEGMENTED_TO_VIRTUAL(skeleton[limb]));
    const s32 jointIndex = limb + 1;
    const Vec3s& offset = (limb == 0) ? joints[0] : data->jointPos;
    Vec3f pos = { static_cast<f32>(offset.x), static_cast<f32>(offset.y), static_cast<f32>(offset.z) };
    Vec3s rot = joints[jointIndex];
    bool found = false;
    Matrix_Push();
    Matrix_TranslateRotateZYX(&pos, &rot);
    if (jointIndex == target) {
        Vec3f zero = { 0.0f, 0.0f, 0.0f };
        Matrix_MultVec3f(&zero, &out);
        found = true;
    } else if (data->child != LIMB_DONE) {
        found = FindLimbPos(skeleton, data->child, joints, target, out);
    }
    Matrix_Pop();
    if (!found && (data->sibling != LIMB_DONE)) {
        found = FindLimbPos(skeleton, data->sibling, joints, target, out);
    }
    return found;
}

// Only her facing matters for which bend lifts the tip, so her position and scale are left out.
[[nodiscard]] static f32 TailTipHeight(BossGoma& gohma) {
    Vec3f tip = { 0.0f, 0.0f, 0.0f };
    Matrix_Push();
    Matrix_SetTranslateRotateYXZ(0.0f, 0.0f, 0.0f, &gohma.actor.shape.rot);
    (void)FindLimbPos(gohma.skelanime.skeleton, 0, gohma.skelanime.jointTable, BOSSGOMA_LIMB_TAIL4, tip);
    Matrix_Pop();
    return tip.y;
}

static void ChooseTailBends(BossGoma& gohma, AttackState& state) {
    Vec3s* joints = gohma.skelanime.jointTable;
    std::array<Vec3s, TAIL_JOINTS.size()> original{};
    for (size_t i = 0; i < TAIL_JOINTS.size(); i++) {
        original[i] = joints[TAIL_JOINTS[i]];
    }
    for (size_t i = 0; i < TAIL_JOINTS.size(); i++) {
        Vec3s& joint = joints[TAIL_JOINTS[i]];
        const Vec3s unbent = joint;
        TailBend best;
        f32 bestHeight = TailTipHeight(gohma) + TAIL_BEND_MIN_RISE;
        for (u8 axis = 0; axis < 3; axis++) {
            for (const s8 sign : { 1, -1 }) {
                AxisOf(joint, axis) += sign * TAIL_BEND_PER_JOINT;
                const f32 height = TailTipHeight(gohma);
                if (height > bestHeight) {
                    bestHeight = height;
                    best = { axis, sign };
                }
                joint = unbent;
            }
        }
        state.tailBends[i] = best;
        AxisOf(joint, best.axis) += best.sign * TAIL_BEND_PER_JOINT;
    }
    for (size_t i = 0; i < TAIL_JOINTS.size(); i++) {
        joints[TAIL_JOINTS[i]] = original[i];
    }
}

static void ShiftTailBend(BossGoma& gohma, const AttackState& state, s16 amount) {
    for (size_t i = 0; i < TAIL_JOINTS.size(); i++) {
        const TailBend& bend = state.tailBends[i];
        AxisOf(gohma.skelanime.jointTable[TAIL_JOINTS[i]], bend.axis) += bend.sign * amount;
    }
}

// The animation blends from the last pose, so last frame's bend comes off before it updates and goes back on after.
static void UnbendTail(BossGoma& gohma, AttackState& state) {
    ShiftTailBend(gohma, state, static_cast<s16>(-state.tailBendApplied));
    state.tailBendApplied = 0;
}

static void BendTail(BossGoma& gohma, AttackState& state) {
    f32 lift = 0.0f;
    switch (state.move) {
        case Move::LungeWindup:
            lift = std::min(1.0f, static_cast<f32>(state.moveFrames) / LUNGE_WINDUP_FRAMES);
            break;
        case Move::LungeCharge:
            lift = 1.0f;
            break;
        case Move::LungeRecover:
            lift = std::max(0.0f, 1.0f - static_cast<f32>(state.moveFrames) / LUNGE_RECOVER_FRAMES);
            break;
        default:
            break;
    }
    state.tailBendApplied = static_cast<s16>(TAIL_BEND_PER_JOINT * lift);
    ShiftTailBend(gohma, state, state.tailBendApplied);
}

static void SetTailHarmless(BossGoma& gohma, AttackState& state, bool harmless) {
    if (harmless == state.tailHarmless) {
        return;
    }
    const size_t last = std::min<size_t>(gohma.collider.count, TAIL_LAST_ELEMENT + 1);
    for (size_t i = TAIL_FIRST_ELEMENT; i < last; i++) {
        ColliderInfo& info = gohma.collider.elements[i].info;
        if (harmless) {
            state.savedToucherFlags[i] = info.toucherFlags;
            state.savedOcFlags[i] = info.ocElemFlags;
            info.toucherFlags &= ~TOUCH_ON;
            info.ocElemFlags &= ~OCELEM_ON;
        } else {
            info.toucherFlags = state.savedToucherFlags[i];
            info.ocElemFlags = state.savedOcFlags[i];
        }
    }
    state.tailHarmless = harmless;
}

static void AttackAction(BossGoma* gohmaPtr, PlayState* play);

static void BeginMove(BossGoma& gohma, AttackState& state, Move move) {
    gohma.actionFunc = AttackAction;
    state.move = move;
    state.moveFrames = 0;
}

static void NextMove(AttackState& state, Move move) {
    state.move = move;
    state.moveFrames = 0;
}

static void EndMove(BossGoma& gohma, AttackState& state) {
    RestoreDamage(gohma, state);
    SetTailHarmless(gohma, state, false);
    state.tailBendApplied = 0;
    state.move = Move::None;
    state.attackGap = ATTACK_GAP_FRAMES;
}

[[nodiscard]] static bool PlayerGrounded(const Player& player) {
    return (player.actor.bgCheckFlags & BGCHECKFLAG_GROUND) != 0;
}

static void UpdateLungeWindup(BossGoma& gohma, AttackState& state) {
    Math_ApproachZeroF(&gohma.actor.speedXZ, 0.5f, 2.0f);
    Math_ApproachS(&gohma.actor.world.rot.y, gohma.actor.yawTowardsPlayer, 3, 0xBB8);
    if (state.moveFrames < LUNGE_WINDUP_FRAMES) {
        return;
    }
    state.lockedYaw = gohma.actor.yawTowardsPlayer;
    gohma.actor.world.rot.y = state.lockedYaw;
    PlayAnim(gohma, gGohmaWalkAnim, LUNGE_ANIM_SPEED, ANIMMODE_LOOP, -4.0f);
    BoostDamage(gohma, state, LUNGE_DAMAGE);
    Audio_PlayActorSound2(&gohma.actor, NA_SE_EN_GOMA_UNARI);
    NextMove(state, Move::LungeCharge);
}

static void UpdateLungeCharge(BossGoma& gohma, AttackState& state, PlayState* play) {
    gohma.actor.world.rot.y = state.lockedYaw;
    gohma.actor.speedXZ = LUNGE_SPEED;
    if ((state.moveFrames % 4) == 0) {
        BossGoma_PlayEffectsAndSfx(&gohma, play, 3, 3);
    }
    const bool hitWall = (gohma.actor.bgCheckFlags & BGCHECKFLAG_WALL) != 0;
    if (!hitWall && (state.moveFrames < LUNGE_FRAMES)) {
        return;
    }
    if (hitWall) {
        Actor_RequestQuakeAndRumble(&gohma.actor, play, 4, 10);
        Audio_PlayActorSound2(&gohma.actor, NA_SE_EN_GOMA_DOWN);
    }
    RestoreDamage(gohma, state);
    PlayAnim(gohma, gGohmaIdleCrouchedAnim, 1.0f, ANIMMODE_LOOP, -5.0f);
    NextMove(state, Move::LungeRecover);
}

static void UpdateLungeRecover(BossGoma& gohma, AttackState& state) {
    Math_ApproachZeroF(&gohma.actor.speedXZ, 0.5f, 2.0f);
    if (state.moveFrames >= LUNGE_RECOVER_FRAMES) {
        EndMove(gohma, state);
        state.lungeCooldown = LUNGE_COOLDOWN;
        BossGoma_SetupFloorMain(&gohma);
    }
}

static void UpdateSweepWindup(BossGoma& gohma, AttackState& state) {
    Math_ApproachZeroF(&gohma.actor.speedXZ, 0.5f, 2.0f);
    if (state.moveFrames < SWEEP_WINDUP_FRAMES) {
        return;
    }
    const s16 towardPlayer = static_cast<s16>(gohma.actor.yawTowardsPlayer - gohma.actor.world.rot.y);
    state.sweepDirection = (towardPlayer >= 0) ? 1 : -1;
    state.sweepTurned = 0;
    state.sweepHit = false;
    PlayAnim(gohma, gGohmaWalkAnim, LUNGE_ANIM_SPEED, ANIMMODE_LOOP, -2.0f);
    BoostDamage(gohma, state, SWEEP_DAMAGE);
    Audio_PlayActorSound2(&gohma.actor, NA_SE_EN_GOMA_CRY1);
    NextMove(state, Move::Sweep);
}

// The body colliders do most of the hitting; this catches her just past the tail tip, where they don't reach.
static void UpdateSweep(BossGoma& gohma, AttackState& state, PlayState* play) {
    gohma.actor.speedXZ = 0.0f;
    gohma.actor.world.rot.y += static_cast<s16>(SWEEP_TURN_SPEED * state.sweepDirection);
    state.sweepTurned += SWEEP_TURN_SPEED;
    if ((state.moveFrames % 3) == 0) {
        BossGoma_PlayEffectsAndSfx(&gohma, play, 3, 2);
    }
    const Player& player = *GET_PLAYER(play);
    const s16 tailYaw = static_cast<s16>(gohma.actor.world.rot.y + 0x8000);
    const s16 offTail = static_cast<s16>(gohma.actor.yawTowardsPlayer - tailYaw);
    if (!state.sweepHit && (gohma.actor.xzDistToPlayer < SWEEP_REACH) && (std::abs(offTail) < SWEEP_TAIL_ARC) &&
        (std::fabs(player.actor.world.pos.y - gohma.actor.world.pos.y) < SWEEP_HIT_HEIGHT)) {
        state.sweepHit = true;
        Actor_SetPlayerKnockbackLarge(play, &gohma.actor, SWEEP_KNOCKBACK_SPEED, gohma.actor.yawTowardsPlayer,
                                      SWEEP_KNOCKBACK_Y_VELOCITY, SWEEP_DAMAGE);
    }
    if (state.sweepTurned >= 0x10000) {
        EndMove(gohma, state);
        state.sweepCooldown = SWEEP_COOLDOWN;
        BossGoma_SetupFloorMain(&gohma);
    }
}

// Vanilla moves her across the ceiling facing away from where she goes, at a negative speed.
static void UpdateSlamTrack(BossGoma& gohma, AttackState& state) {
    gohma.actor.gravity = 0.0f;
    gohma.actor.velocity.y = 0.0f;
    Math_ApproachS(&gohma.actor.shape.rot.x, -0x8000, 3, 0x3E8);
    Math_ApproachS(&gohma.actor.world.rot.y, static_cast<s16>(gohma.actor.yawTowardsPlayer + 0x8000), 3, 0x7D0);
    Math_ApproachF(&gohma.actor.speedXZ, -SLAM_TRACK_SPEED, 0.5f, 2.0f);
    if ((gohma.actor.xzDistToPlayer < SLAM_OVERHEAD_DISTANCE) || (gohma.actor.bgCheckFlags & BGCHECKFLAG_WALL) ||
        (state.moveFrames >= SLAM_TRACK_FRAMES)) {
        gohma.actor.speedXZ = 0.0f;
        Audio_PlayActorSound2(&gohma.actor, NA_SE_EN_GOMA_UNARI);
        NextMove(state, Move::SlamHold);
    }
}

static void UpdateSlamHold(BossGoma& gohma, AttackState& state) {
    gohma.actor.speedXZ = 0.0f;
    if (state.moveFrames < SLAM_HOLD_FRAMES) {
        return;
    }
    Animation_Change(&gohma.skelanime, Anim(gGohmaLandAnim), 1.0f, 0.0f, 0.0f, ANIMMODE_ONCE, -5.0f);
    gohma.actor.gravity = SLAM_GRAVITY;
    gohma.actor.velocity.y = SLAM_DROP_VELOCITY;
    Audio_PlayActorSound2(&gohma.actor, NA_SE_EN_GOMA_CRY1);
    NextMove(state, Move::SlamDrop);
}

static void UpdateSlamDrop(BossGoma& gohma, AttackState& state, PlayState* play) {
    Math_ApproachS(&gohma.actor.shape.rot.x, 0, 2, 0xBB8);
    if (!(gohma.actor.bgCheckFlags & BGCHECKFLAG_GROUND)) {
        return;
    }
    gohma.actor.velocity.y = 0.0f;
    gohma.actor.gravity = FLOOR_GRAVITY;
    BossGoma_PlayEffectsAndSfx(&gohma, play, 0, 8);
    Actor_RequestQuakeAndRumble(&gohma.actor, play, 10, 15);
    if (gohma.actor.xzDistToPlayer < SLAM_IMPACT_RADIUS) {
        Actor_SetPlayerKnockbackLarge(play, &gohma.actor, SLAM_KNOCKBACK_SPEED, gohma.actor.yawTowardsPlayer,
                                      SLAM_KNOCKBACK_Y_VELOCITY, SLAM_IMPACT_DAMAGE);
    }
    state.wave = Shockwave{ gohma.actor.world.pos, 0.0f, false };
    EndMove(gohma, state);
    BossGoma_SetupFloorLand(&gohma);
}

static void AttackAction(BossGoma* gohmaPtr, PlayState* play) {
    BossGoma& gohma = *gohmaPtr;
    AttackState& state = sStates[&gohma.actor];
    UnbendTail(gohma, state);
    SkelAnime_Update(&gohma.skelanime);
    state.moveFrames++;
    gohma.eyeState = EYE_STATE_OPEN;
    gohma.visualState = VISUAL_STATE_RED;
    switch (state.move) {
        case Move::LungeWindup:
            UpdateLungeWindup(gohma, state);
            break;
        case Move::LungeCharge:
            UpdateLungeCharge(gohma, state, play);
            break;
        case Move::LungeRecover:
            UpdateLungeRecover(gohma, state);
            break;
        case Move::SweepWindup:
            UpdateSweepWindup(gohma, state);
            break;
        case Move::Sweep:
            UpdateSweep(gohma, state, play);
            break;
        case Move::SlamTrack:
            UpdateSlamTrack(gohma, state);
            break;
        case Move::SlamHold:
            UpdateSlamHold(gohma, state);
            break;
        case Move::SlamDrop:
            UpdateSlamDrop(gohma, state, play);
            break;
        case Move::None:
            BossGoma_SetupFloorMain(&gohma);
            break;
    }
    if ((gohma.actionFunc == AttackAction) && (gohma.actor.bgCheckFlags & BGCHECKFLAG_GROUND) &&
        (state.move != Move::SlamDrop)) {
        gohma.actor.velocity.y = 0.0f;
    }
    if (gohma.actionFunc == AttackAction) {
        BendTail(gohma, state);
    }
}

static void StartLunge(BossGoma& gohma, AttackState& state) {
    PlayAnim(gohma, gGohmaPrepareAttackAnim, 1.0f, ANIMMODE_ONCE, -10.0f);
    gohma.actor.speedXZ = 0.0f;
    Audio_PlayActorSound2(&gohma.actor, NA_SE_EN_GOMA_CRY1);
    ChooseTailBends(gohma, state);
    SetTailHarmless(gohma, state, true);
    BeginMove(gohma, state, Move::LungeWindup);
}

static void StartSweep(BossGoma& gohma, AttackState& state) {
    PlayAnim(gohma, gGohmaIdleCrouchedAnim, 1.0f, ANIMMODE_LOOP, -4.0f);
    gohma.actor.speedXZ = 0.0f;
    Audio_PlayActorSound2(&gohma.actor, NA_SE_EN_GOMA_UNARI2);
    BeginMove(gohma, state, Move::SweepWindup);
}

static void StartSlam(BossGoma& gohma, AttackState& state) {
    PlayAnim(gohma, gGohmaWalkAnim, 1.0f, ANIMMODE_LOOP, -5.0f);
    gohma.actor.speedXZ = 0.0f;
    gohma.actor.gravity = 0.0f;
    gohma.actor.velocity.y = 0.0f;
    Audio_PlayActorSound2(&gohma.actor, NA_SE_EN_GOMA_CRY1);
    BeginMove(gohma, state, Move::SlamTrack);
}

[[nodiscard]] static bool OnFloorFree(const BossGoma& gohma) {
    return (gohma.actionFunc == BossGoma_FloorMain) || (gohma.actionFunc == BossGoma_FloorIdle);
}

[[nodiscard]] static bool OnCeilingFree(const BossGoma& gohma) {
    return (gohma.actionFunc == BossGoma_CeilingMoveToCenter) || (gohma.actionFunc == BossGoma_CeilingIdle);
}

[[nodiscard]] static bool SamusBehind(const BossGoma& gohma) {
    const s16 offFacing = static_cast<s16>(gohma.actor.yawTowardsPlayer - gohma.actor.shape.rot.y);
    return (gohma.actor.xzDistToPlayer < SWEEP_RANGE) && (std::abs(offFacing) > SWEEP_BEHIND_YAW);
}

static void ChooseMove(BossGoma& gohma, AttackState& state) {
    if ((gohma.actionFunc == BossGoma_FallJump) && (state.previousFunc == BossGoma_CeilingIdle)) {
        StartSlam(gohma, state);
        return;
    }
    // Back on her feet after a stun, she charges at once.
    if ((state.previousFunc == BossGoma_FloorStunned) && (gohma.actionFunc == BossGoma_FloorMain)) {
        StartLunge(gohma, state);
        return;
    }

    state.behindFrames = (OnFloorFree(gohma) && SamusBehind(gohma)) ? state.behindFrames + 1 : 0;
    state.farFrames = ((gohma.actionFunc == BossGoma_FloorMain) && (gohma.patienceTimer != 0) && (gohma.timer == 0) &&
                       (gohma.actor.xzDistToPlayer > LUNGE_MIN_DISTANCE))
                          ? state.farFrames + 1
                          : 0;
    state.ceilingFrames = OnCeilingFree(gohma) ? state.ceilingFrames + 1 : 0;
    if (state.attackGap != 0) {
        return;
    }

    if ((state.behindFrames >= SWEEP_BEHIND_FRAMES) && (state.sweepCooldown == 0)) {
        state.behindFrames = 0;
        StartSweep(gohma, state);
    } else if ((state.farFrames >= LUNGE_FAR_FRAMES) && (state.lungeCooldown == 0)) {
        state.farFrames = 0;
        StartLunge(gohma, state);
    } else if (state.ceilingFrames >= SLAM_WAIT_FRAMES) {
        state.ceilingFrames = 0;
        StartSlam(gohma, state);
    }
}

static void UpdateShockwave(BossGoma& gohma, AttackState& state, PlayState* play) {
    if (!state.wave.has_value()) {
        return;
    }
    Shockwave& wave = *state.wave;
    wave.radius += WAVE_SPEED;
    if (wave.radius > WAVE_MAX_RADIUS) {
        state.wave.reset();
        return;
    }
    if ((play->gameplayFrames % WAVE_DUST_EVERY) == 0) {
        Actor_SpawnFloorDustRing(play, &gohma.actor, &wave.center, wave.radius, WAVE_DUST_COUNT - 1, 4.0f, 300, 10,
                                 true);
    }
    Player& player = *GET_PLAYER(play);
    Vec3f center = wave.center;
    Vec3f playerPos = player.actor.world.pos;
    const f32 distance = Math_Vec3f_DistXZ(&center, &playerPos);
    if (!wave.hit && PlayerGrounded(player) && (std::fabs(distance - wave.radius) < WAVE_HALF_WIDTH) &&
        (std::fabs(playerPos.y - center.y) < WAVE_HIT_HEIGHT)) {
        wave.hit = true;
        Actor_SetPlayerKnockbackLarge(play, &gohma.actor, WAVE_KNOCKBACK_SPEED, Math_Vec3f_Yaw(&center, &playerPos),
                                      WAVE_KNOCKBACK_Y_VELOCITY, WAVE_DAMAGE);
    }
}

[[nodiscard]] static bool IsCeilingEgg(const Actor& actor) {
    return (actor.id == ACTOR_EN_GOMA) && (actor.params == CEILING_EGG_PARAMS);
}

[[nodiscard]] static bool IsAlive(const Actor* target, PlayState* play) {
    for (Actor* actor = play->actorCtx.actorLists[ACTORCAT_ENEMY].head; actor != nullptr; actor = actor->next) {
        if (actor == target) {
            return true;
        }
    }
    return false;
}

[[nodiscard]] static s32 CountCeilingEggs(PlayState* play) {
    s32 count = 0;
    for (Actor* actor = play->actorCtx.actorLists[ACTORCAT_ENEMY].head; actor != nullptr; actor = actor->next) {
        if (IsCeilingEgg(*actor)) {
            count++;
        }
    }
    return count;
}

static void UpdateEggDrops(BossGoma& gohma, AttackState& state, PlayState* play) {
    std::erase_if(state.eggs, [play](PendingEgg& pending) {
        if (--pending.framesLeft > 0) {
            return false;
        }
        if (IsAlive(pending.egg, play) && IsCeilingEgg(*pending.egg)) {
            EnGoma& egg = *reinterpret_cast<EnGoma*>(pending.egg);
            if (egg.actionFunc == EnGoma_Egg) {
                egg.actionFunc = EnGoma_EggFallToGround;
            }
        }
        return true;
    });

    if (!OnCeilingFree(gohma)) {
        state.eggTimer = 0;
        return;
    }
    if ((++state.eggTimer < EGG_DROP_INTERVAL) || (CountCeilingEggs(play) >= EGG_DROP_MAX_ALIVE)) {
        return;
    }
    state.eggTimer = 0;
    const Player& player = *GET_PLAYER(play);
    Actor* egg =
        Actor_Spawn(&play->actorCtx, play, ACTOR_EN_GOMA, player.actor.world.pos.x, CEILING_EGG_Y,
                    player.actor.world.pos.z, 0, static_cast<s16>(Rand_ZeroOne() * 0x10000), 0, CEILING_EGG_PARAMS);
    if (egg != nullptr) {
        state.eggs.push_back({ egg, EGG_HANG_FRAMES });
    }
}

static void CountDown(s16& timer) {
    if (timer > 0) {
        timer--;
    }
}

static void UpdateAttacks(void* actorPtr) {
    BossGoma& gohma = *static_cast<BossGoma*>(actorPtr);
    AttackState& state = sStates[&gohma.actor];
    if (gohma.disableGameplayLogic) {
        RestoreDamage(gohma, state);
        SetTailHarmless(gohma, state, false);
        state.tailBendApplied = 0;
        state.move = Move::None;
        state.wave.reset();
        state.previousFunc = gohma.actionFunc;
        return;
    }
    // A stun or a knock-down ends the move early.
    if ((state.move != Move::None) && (gohma.actionFunc != AttackAction)) {
        EndMove(gohma, state);
    }
    UpdateShockwave(gohma, state, gPlayState);
    UpdateEggDrops(gohma, state, gPlayState);
    CountDown(state.lungeCooldown);
    CountDown(state.sweepCooldown);
    CountDown(state.attackGap);
    if (state.move == Move::None) {
        ChooseMove(gohma, state);
    }
    state.previousFunc = gohma.actionFunc;
}

bool SamusBossGohmaAttacks_IsStalkingOnCeiling(const BossGoma& gohma) {
    const auto found = sStates.find(&gohma.actor);
    return (gohma.actionFunc == AttackAction) && (found != sStates.end()) &&
           ((found->second.move == Move::SlamTrack) || (found->second.move == Move::SlamHold));
}

static void RegisterSamusBossGohmaAttacks() {
    const bool active = IsActive();
    sStates.clear();
    COND_ID_HOOK(OnActorUpdate, ACTOR_BOSS_GOMA, active, UpdateAttacks);
    COND_ID_HOOK(OnActorDestroy, ACTOR_BOSS_GOMA, active,
                 [](void* actor) { sStates.erase(static_cast<const Actor*>(actor)); });
    COND_HOOK(OnSceneInit, active, [](int16_t) { sStates.clear(); });
}

static RegisterShipInitFunc initFunc(RegisterSamusBossGohmaAttacks,
                                     { CVAR_PLAYABLE_SAMUS_NAME, CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_NAME });
