#include <algorithm>
#include <array>
#include <cfloat>
#include <cmath>
#include <optional>
#include <vector>

#include "soh/ActorDB.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/MetroidLarva.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/MorphBall.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusAudio.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusBeam.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusDamage.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusEnemyAi.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusPowerBomb.h"
#include "soh/ResourceManagerHelpers.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ShipInit.hpp"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "variables.h"
#include "overlays/actors/ovl_En_Bom/z_en_bom.h"
extern PlayState* gPlayState;
}

// A Metroid larva: floats about, charges and latches onto Samus on sight and drains her health. Only a morph ball bomb
// knocks it off, and only missiles fired while it's frozen kill it.
static constexpr const char* SKELETON_PATH = "__OTR__objects/object_metroidlarva/metroidArma";
static constexpr const char* IDLE_ANIM_PATH = "__OTR__objects/object_metroidlarva/gMetroidLarvaIdleAnim";
static constexpr const char* ATTACK_ANIM_PATH = "__OTR__objects/object_metroidlarva/gMetroidLarvaAttackAnim";

static constexpr f32 MODEL_SCALE = 0.2f;
// The model's middle, above its origin near the bottom.
static constexpr f32 MODEL_CENTER_HEIGHT = 14.0f;
static constexpr f32 FOCUS_HEIGHT = MODEL_CENTER_HEIGHT;
static constexpr f32 MIN_FLOOR_CLEARANCE = 8.0f;
static constexpr f32 TORSO_ABOVE_WAIST = 10.0f;
// Roughly Samus's torso height above her feet, for floating about before it has seen her.
static constexpr f32 IDLE_HOVER_HEIGHT = 25.0f;
static constexpr f32 SIGHT_RANGE = 1600.0f;
static constexpr f32 LOSE_RANGE = 2400.0f;
static constexpr f32 WANDER_RADIUS = 150.0f;
static constexpr f32 WANDER_ARRIVE_DISTANCE = 20.0f;
static constexpr s16 WANDER_RETARGET_FRAMES = 60;
// Patrol spots over ground more than this below home, like a pit's floor, are passed over.
static constexpr f32 WANDER_MAX_DROP = 100.0f;
static constexpr s32 WANDER_ATTEMPTS = 6;
static constexpr f32 FLOAT_SPEED = 2.0f;
static constexpr f32 APPROACH_SPEED = 4.0f;
static constexpr f32 STEER_RATE = 0.15f;
// Closing in, a larva weaves side to side and up and down about the straight line, the weave narrowing as it nears.
static constexpr f32 WEAVE_WIDTH = 60.0f;
static constexpr f32 WEAVE_RISE = 15.0f;
static constexpr s16 WEAVE_STEP = 0x0500;
static constexpr f32 WEAVE_FULL_DISTANCE = 600.0f;
// Larvae nearer each other than this drift apart, harder the closer they are.
static constexpr f32 SEPARATION_DISTANCE = 50.0f;
static constexpr f32 SEPARATION_PUSH = 1.5f;
// Hovering bob, in model units (scaled by MODEL_SCALE), and side to side sway.
static constexpr f32 BOB_AMPLITUDE = 15.0f;
static constexpr s16 BOB_STEP = 0x0600;
static constexpr s16 SWAY_ANGLE = 0x0600;
static constexpr s16 SWAY_STEP = 0x0380;
// About 30 feet: the charge starts within this distance and never goes further.
static constexpr f32 CHARGE_DISTANCE = 300.0f;
static constexpr f32 CHARGE_SPEED = 22.0f;
static constexpr s16 CHARGE_WINDUP_FRAMES = 6;
static constexpr f32 CHARGE_ANIM_SPEED = 1.5f;
static constexpr s16 CHARGE_RECOVER_FRAMES = 15;
static constexpr f32 RECOVER_DRAG = 0.8f;
static constexpr f32 LATCH_DISTANCE = 30.0f;
static constexpr f32 HEAD_LATCH_HEIGHT = 4.0f;
static constexpr s16 DRAIN_INTERVAL = 20;
static constexpr s16 DRAIN_AMOUNT = 4;
static constexpr f32 ARM_LATCH_OUT = 8.0f;
static constexpr f32 CHEST_LATCH_FORWARD = 10.0f;
static constexpr s16 STUN_FRAMES = 40;
static constexpr s16 RELATCH_GRACE_FRAMES = 20;
static constexpr f32 STUN_JUMP_SPEED = 6.0f;
static constexpr f32 STUN_PUSH_SPEED = 4.0f;
static constexpr f32 STUN_GRAVITY = 0.6f;
static constexpr f32 STUN_DRAG = 0.9f;
static constexpr s16 FREEZE_FRAMES = 100;
static constexpr s16 KILL_HITS = 5;
static constexpr s16 SUPER_MISSILE_HITS = 5;
static constexpr u32 SAME_SHOT_FRAMES = 10;
static constexpr s32 ICE_SHARDS = 6;
// A mild jelly wobble: the body mesh sits in a 2x2x2 lattice whose corners drift on their own slow waves, the top
// corners further than the bottom ones. Frozen, it holds still.
static constexpr s16 WOBBLE_STEP = 0x0280;
static constexpr f32 WOBBLE_AMOUNT = 0.126f;
static constexpr f32 WOBBLE_BOTTOM_SHARE = 0.4f;
static constexpr s32 LATTICE_CORNERS = 8;
static constexpr s32 BODY_LIMB = 1;

enum class MetroidState : u8 {
    Float,
    Approach,
    Charge,
    Recover,
    Latched,
    Stunned,
    Frozen,
};

// Filled in order: the head, then the arms, then the chest.
enum class LatchSlot : s8 {
    None = -1,
    Head,
    RightArm,
    LeftArm,
    Chest,
    Count,
};

// Each latched Metroid faces the body part it holds, tipped back so its mouth is on it and its top points away.
static constexpr std::array<s16, static_cast<size_t>(LatchSlot::Count)> LATCH_FACING = { 0, 0x4000, -0x4000, -0x8000 };
static constexpr std::array<s16, static_cast<size_t>(LatchSlot::Count)> LATCH_TILT = { 0, -0x4000, -0x4000, -0x4000 };

typedef struct MetroidLarva {
    Actor actor;
    SkelAnime skelAnime;
    ColliderCylinder collider;
    MetroidState state;
    LatchSlot latchSlot;
    s16 timer;
    s16 drainTimer;
    s16 latchCooldown;
    s16 hits;
    s16 bobPhase;
    s16 weavePhase;
    s32 wobbleClock;
    f32 chargeLeft;
    Vec3f wanderTarget;
    Actor* lastShot;
    u32 lastShotFrame;
} MetroidLarva;

static ColliderCylinderInit sColliderInit = {
    {
        COLTYPE_NONE,
        AT_NONE,
        AC_ON | AC_TYPE_PLAYER,
        OC1_ON | OC1_TYPE_ALL,
        OC2_TYPE_1,
        COLSHAPE_CYLINDER,
    },
    {
        ELEMTYPE_UNK0,
        { 0x00000000, 0x00, 0x00 },
        { 0xFFCFFFFF, 0x00, 0x00 },
        TOUCH_NONE,
        BUMP_ON,
        OCELEM_ON,
    },
    { 24, 40, -6, { 0, 0, 0 } },
};

[[nodiscard]] static bool IsSamus(const Player& player) {
    return PlayableSamus_UsesSamusSkeleton(player.skelAnime);
}

static s16 MetroidLarva_GetActorId();

template <typename Fn> static void ForEachLatchedMetroid(PlayState* play, Fn&& fn) {
    const s16 id = MetroidLarva_GetActorId();
    for (Actor* actor = play->actorCtx.actorLists[ACTORCAT_ENEMY].head; actor != nullptr; actor = actor->next) {
        const MetroidLarva& metroid = *reinterpret_cast<MetroidLarva*>(actor);
        if ((actor->id == id) && (actor->update != nullptr) && (metroid.state == MetroidState::Latched)) {
            fn(metroid);
        }
    }
}

int MetroidLarva_LatchedCount(PlayState* play) {
    int count = 0;
    if (play != nullptr) {
        ForEachLatchedMetroid(play, [&count](const MetroidLarva&) { count++; });
    }
    return count;
}

[[nodiscard]] static LatchSlot FreeLatchSlot(PlayState* play) {
    u32 taken = 0;
    ForEachLatchedMetroid(play,
                          [&taken](const MetroidLarva& other) { taken |= 1u << static_cast<u32>(other.latchSlot); });
    for (s8 slot = 0; slot < static_cast<s8>(LatchSlot::Count); slot++) {
        if (!(taken & (1u << slot))) {
            return static_cast<LatchSlot>(slot);
        }
    }
    return LatchSlot::None;
}

// The Metroid on the first taken slot drains for all of them.
[[nodiscard]] static bool LeadsDrain(PlayState* play, const MetroidLarva& metroid) {
    bool leads = true;
    ForEachLatchedMetroid(play, [&](const MetroidLarva& other) {
        if (other.latchSlot < metroid.latchSlot) {
            leads = false;
        }
    });
    return leads;
}

[[nodiscard]] static Vec3f Midpoint(const Vec3f& a, const Vec3f& b) {
    return { (a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f, (a.z + b.z) * 0.5f };
}

// Where the mouth of a Metroid on the slot sits: on top of the head, or on the outside of the arms and chest (or the
// morph ball).
[[nodiscard]] static Vec3f LatchPoint(const Player& player, LatchSlot slot) {
    const s16 yaw = player.actor.shape.rot.y;
    const Vec3f forward = { Math_SinS(yaw), 0.0f, Math_CosS(yaw) };
    const Vec3f left = { forward.z, 0.0f, -forward.x };
    const bool ball = IsSamus(player) && MorphBall_IsActive();
    const f32 sideReach = ball ? MORPH_BALL_RADIUS : ARM_LATCH_OUT;

    Vec3f point;
    f32 side = 0.0f;
    f32 ahead = 0.0f;
    switch (slot) {
        case LatchSlot::RightArm:
            point = ball ? MorphBall_GetView().center
                         : Midpoint(player.bodyPartsPos[PLAYER_BODYPART_R_FOREARM],
                                    player.bodyPartsPos[PLAYER_BODYPART_R_HAND]);
            side = -sideReach;
            break;
        case LatchSlot::LeftArm:
            point = ball ? MorphBall_GetView().center
                         : Midpoint(player.bodyPartsPos[PLAYER_BODYPART_L_FOREARM],
                                    player.bodyPartsPos[PLAYER_BODYPART_L_HAND]);
            side = sideReach;
            break;
        case LatchSlot::Chest:
            point = ball ? MorphBall_GetView().center
                         : Midpoint(player.bodyPartsPos[PLAYER_BODYPART_WAIST],
                                    player.bodyPartsPos[PLAYER_BODYPART_COLLAR]);
            ahead = ball ? MORPH_BALL_RADIUS : CHEST_LATCH_FORWARD;
            break;
        default:
            if (ball) {
                point = MorphBall_GetView().center;
                point.y += MORPH_BALL_RADIUS + HEAD_LATCH_HEIGHT;
            } else {
                point = player.bodyPartsPos[PLAYER_BODYPART_HEAD];
                point.y += HEAD_LATCH_HEIGHT;
            }
            return point;
    }
    point.x += left.x * side + forward.x * ahead;
    point.z += left.z * side + forward.z * ahead;
    return point;
}

// Where it hovers once it has seen the player: level with the torso.
[[nodiscard]] static Vec3f TorsoHoverPoint(const Player& player) {
    Vec3f point = player.bodyPartsPos[PLAYER_BODYPART_WAIST];
    point.y += TORSO_ABOVE_WAIST - MODEL_CENTER_HEIGHT;
    return point;
}

[[nodiscard]] static bool HasFloor(const Actor& actor) {
    return actor.floorHeight > BGCHECK_Y_MIN;
}

[[nodiscard]] static bool CanSeePlayer(MetroidLarva& metroid, PlayState* play, Player& player) {
    if (player.stateFlags1 & PLAYER_STATE1_DEAD) {
        return false;
    }
    Vec3f eye = metroid.actor.focus.pos;
    Vec3f target = player.actor.focus.pos;
    if (Math_Vec3f_DistXYZ(&eye, &target) > SIGHT_RANGE) {
        return false;
    }
    Vec3f hit;
    CollisionPoly* poly = nullptr;
    s32 bgId = 0;
    return !BgCheck_EntityLineTest1(&play->colCtx, &eye, &target, &hit, &poly, true, true, true, true, &bgId);
}

static void SteerToward(MetroidLarva& metroid, Vec3f target, f32 speed) {
    Vec3f diff;
    const f32 distance = Math_Vec3f_DistXYZAndStoreDiff(&metroid.actor.world.pos, &target, &diff);
    const f32 scale = (distance > 1.0f) ? speed / distance : 0.0f;
    Vec3f& velocity = metroid.actor.velocity;
    velocity.x += (diff.x * scale - velocity.x) * STEER_RATE;
    velocity.y += (diff.y * scale - velocity.y) * STEER_RATE;
    velocity.z += (diff.z * scale - velocity.z) * STEER_RATE;
    Math_SmoothStepToS(&metroid.actor.shape.rot.y, Math_Vec3f_Yaw(&metroid.actor.world.pos, &target), 4, 0x1000, 0x100);
}

// A spot near home over ground no lower than home allows, so a patrol never drifts out over a pit; home if none.
static void PickWanderTarget(MetroidLarva& metroid) {
    // Params, when set, give a wider patrol in tens of units.
    const f32 range = (metroid.actor.params > 0) ? (metroid.actor.params * 10.0f) : WANDER_RADIUS;
    const Vec3f& home = metroid.actor.home.pos;
    metroid.wanderTarget = { home.x, home.y + IDLE_HOVER_HEIGHT, home.z };
    for (s32 attempt = 0; attempt < WANDER_ATTEMPTS; attempt++) {
        const s16 angle = static_cast<s16>(static_cast<s32>(Rand_ZeroOne() * 0x10000));
        const f32 radius = Rand_ZeroOne() * range;
        Vec3f probe = { home.x + Math_SinS(angle) * radius, home.y + IDLE_HOVER_HEIGHT,
                        home.z + Math_CosS(angle) * radius };
        CollisionPoly* poly = nullptr;
        if (BgCheck_EntityRaycastFloor1(&gPlayState->colCtx, &poly, &probe) >= (home.y - WANDER_MAX_DROP)) {
            metroid.wanderTarget = probe;
            break;
        }
    }
    metroid.timer = WANDER_RETARGET_FRAMES;
}

static void PlaySound(MetroidLarva& metroid, SamusSfx sfx, u16 fallback) {
    if (!SamusAudio_Play(sfx)) {
        Audio_PlayActorSound2(&metroid.actor, fallback);
    }
}

static void SpawnIceShards(MetroidLarva& metroid, PlayState* play) {
    for (s32 i = 0; i < ICE_SHARDS; i++) {
        Vec3f pos = { metroid.actor.focus.pos.x + Rand_CenteredFloat(40.0f),
                      metroid.actor.focus.pos.y + Rand_CenteredFloat(32.0f),
                      metroid.actor.focus.pos.z + Rand_CenteredFloat(40.0f) };
        EffectSsEnIce_SpawnFlyingVec3f(play, &metroid.actor, &pos, 150, 150, 150, 250, 235, 245, 255, 2.0f);
    }
}

static void PlayIdleLoop(MetroidLarva& metroid) {
    Animation_MorphToLoop(&metroid.skelAnime, reinterpret_cast<AnimationHeader*>(const_cast<char*>(IDLE_ANIM_PATH)),
                          -4.0f);
}

static void StartFloat(MetroidLarva& metroid) {
    metroid.state = MetroidState::Float;
    PlayIdleLoop(metroid);
    PickWanderTarget(metroid);
}

static void StartApproach(MetroidLarva& metroid, bool screech) {
    metroid.state = MetroidState::Approach;
    PlayIdleLoop(metroid);
    if (screech) {
        PlaySound(metroid, SamusSfx::MetroidCry, NA_SE_EN_GOMA_JR_CRY);
    }
}

// The attack animation plays once and holds its last frame until the charge is over.
static void StartCharge(MetroidLarva& metroid) {
    AnimationHeader* attack = reinterpret_cast<AnimationHeader*>(const_cast<char*>(ATTACK_ANIM_PATH));
    metroid.state = MetroidState::Charge;
    metroid.timer = CHARGE_WINDUP_FRAMES;
    metroid.chargeLeft = CHARGE_DISTANCE;
    Animation_Change(&metroid.skelAnime, attack, CHARGE_ANIM_SPEED, 0.0f, Animation_GetLastFrame(attack), ANIMMODE_ONCE,
                     -2.0f);
    PlaySound(metroid, SamusSfx::MetroidCry, NA_SE_EN_GOMA_JR_CRY);
}

static void StartRecover(MetroidLarva& metroid) {
    metroid.state = MetroidState::Recover;
    metroid.timer = CHARGE_RECOVER_FRAMES;
}

static void StartLatch(MetroidLarva& metroid, LatchSlot slot) {
    metroid.state = MetroidState::Latched;
    metroid.latchSlot = slot;
    metroid.drainTimer = DRAIN_INTERVAL;
    metroid.actor.velocity = { 0.0f, 0.0f, 0.0f };
    PlayIdleLoop(metroid);
    PlaySound(metroid, SamusSfx::MetroidDrain, NA_SE_EN_BUBLE_BITE);
}

static void StartStun(MetroidLarva& metroid, Player& player) {
    const s16 away = Math_Vec3f_Yaw(&player.actor.world.pos, &metroid.actor.world.pos);
    metroid.state = MetroidState::Stunned;
    metroid.actor.shape.rot.x = 0;
    metroid.timer = STUN_FRAMES;
    metroid.latchCooldown = STUN_FRAMES + RELATCH_GRACE_FRAMES;
    metroid.actor.velocity = { Math_SinS(away) * STUN_PUSH_SPEED, STUN_JUMP_SPEED, Math_CosS(away) * STUN_PUSH_SPEED };
    PlayIdleLoop(metroid);
    Actor_SetColorFilter(&metroid.actor, 0x4000, 200, 0, 10);
    PlaySound(metroid, SamusSfx::MetroidHurt, NA_SE_EN_GOMA_JR_DAM1);
}

static void StartFreeze(MetroidLarva& metroid, PlayState* play) {
    if (metroid.state != MetroidState::Frozen) {
        PlaySound(metroid, SamusSfx::EnemyFrozen, NA_SE_EN_GOMA_JR_FREEZE);
        SpawnIceShards(metroid, play);
    }
    metroid.state = MetroidState::Frozen;
    metroid.timer = FREEZE_FRAMES;
    metroid.actor.velocity = { 0.0f, 0.0f, 0.0f };
    metroid.actor.shape.rot.z = 0;
}

static void Die(MetroidLarva& metroid, PlayState* play) {
    Vec3f zero = { 0.0f, 0.0f, 0.0f };
    SpawnIceShards(metroid, play);
    EffectSsDeadDb_Spawn(play, &metroid.actor.focus.pos, &zero, &zero, 120, 7, 255, 255, 255, 255, 0, 255, 120, 1, 9,
                         1);
    PlaySound(metroid, SamusSfx::EnemyKilled, NA_SE_EN_GOMA_JR_DEAD);
    Actor_Kill(&metroid.actor);
}

[[nodiscard]] static bool IsMissileShot(const Actor& shot) {
    return (shot.id == SamusBeam_GetActorId()) &&
           ((shot.params == SAMUS_SHOT_MISSILE) || (shot.params == SAMUS_SHOT_SUPER_MISSILE));
}

// A missile can hit with its body and then its blast, which counts once.
[[nodiscard]] static bool IsRepeatShot(MetroidLarva& metroid, PlayState* play, Actor* shot) {
    const bool repeat = (shot == metroid.lastShot) && (play->gameplayFrames - metroid.lastShotFrame < SAME_SHOT_FRAMES);
    metroid.lastShot = shot;
    metroid.lastShotFrame = play->gameplayFrames;
    return repeat;
}

static void HandleHit(MetroidLarva& metroid, PlayState* play, Player& player) {
    if (!(metroid.collider.base.acFlags & AC_HIT)) {
        return;
    }
    metroid.collider.base.acFlags &= ~AC_HIT;

    Actor* attacker = metroid.collider.base.ac;
    const u32 dmgFlags =
        (metroid.collider.info.acHitInfo != nullptr) ? metroid.collider.info.acHitInfo->toucher.dmgFlags : 0;

    if ((attacker != nullptr) && ((attacker->id == ACTOR_EN_BOM) || SamusPowerBomb_IsPowerBomb(*attacker))) {
        // Samus has to bomb herself in the morph ball to shake it off; Link can't morph, so any bomb does.
        if (metroid.state == MetroidState::Latched) {
            if (MorphBall_IsActive() || !IsSamus(player)) {
                StartStun(metroid, player);
            }
        } else if (metroid.state != MetroidState::Frozen) {
            StartStun(metroid, player);
        }
        return;
    }

    if ((attacker != nullptr) && IsMissileShot(*attacker)) {
        if (IsRepeatShot(metroid, play, attacker)) {
            return;
        }
        if (metroid.state == MetroidState::Frozen) {
            metroid.hits += (attacker->params == SAMUS_SHOT_SUPER_MISSILE) ? SUPER_MISSILE_HITS : 1;
            if (metroid.hits >= KILL_HITS) {
                Die(metroid, play);
                return;
            }
            Actor_SetColorFilter(&metroid.actor, 0x4000, 255, 0, 8);
            PlaySound(metroid, SamusSfx::MetroidHurt, NA_SE_EN_GOMA_JR_DAM2);
            return;
        }
    }

    if ((dmgFlags & DMG_ARROW_ICE) && (metroid.state != MetroidState::Latched)) {
        StartFreeze(metroid, play);
        return;
    }

    if (metroid.state != MetroidState::Latched) {
        PlaySound(metroid, SamusSfx::DudShot, NA_SE_IT_SHIELD_REFLECT_SW);
    }
}

static void UpdateFloat(MetroidLarva& metroid, PlayState* play, Player& player) {
    if (CanSeePlayer(metroid, play, player)) {
        StartApproach(metroid, true);
        return;
    }
    if ((DECR(metroid.timer) == 0) ||
        (Math_Vec3f_DistXZ(&metroid.actor.world.pos, &metroid.wanderTarget) < WANDER_ARRIVE_DISTANCE)) {
        PickWanderTarget(metroid);
    }
    if (HasFloor(metroid.actor)) {
        metroid.wanderTarget.y =
            std::max(metroid.actor.floorHeight, metroid.actor.home.pos.y - WANDER_MAX_DROP) + IDLE_HOVER_HEIGHT;
    }
    SteerToward(metroid, metroid.wanderTarget, FLOAT_SPEED);
}

// Closes in at torso height until the player is within charging distance.
static void UpdateApproach(MetroidLarva& metroid, PlayState* play, Player& player) {
    Vec3f latch = LatchPoint(player, LatchSlot::Head);
    const f32 distance = Math_Vec3f_DistXYZ(&metroid.actor.world.pos, &latch);

    if ((player.stateFlags1 & PLAYER_STATE1_DEAD) || (distance > LOSE_RANGE)) {
        StartFloat(metroid);
        return;
    }
    if ((distance <= CHARGE_DISTANCE) && (metroid.latchCooldown == 0) && (FreeLatchSlot(play) != LatchSlot::None) &&
        CanSeePlayer(metroid, play, player)) {
        StartCharge(metroid);
        return;
    }
    Vec3f target = TorsoHoverPoint(player);
    const s16 toward = Math_Vec3f_Yaw(&metroid.actor.world.pos, &target);
    const f32 narrowing = std::min(1.0f, distance / WEAVE_FULL_DISTANCE);
    const f32 side = Math_SinS(metroid.weavePhase) * WEAVE_WIDTH * narrowing;
    metroid.weavePhase += WEAVE_STEP;
    target.x += Math_CosS(toward) * side;
    target.z -= Math_SinS(toward) * side;
    target.y += Math_SinS(static_cast<s16>(metroid.weavePhase * 2)) * WEAVE_RISE * narrowing;
    SteerToward(metroid, target, APPROACH_SPEED);
}

// A short windup facing the player, then a straight dash at where the player was, at most CHARGE_DISTANCE long.
static void UpdateCharge(MetroidLarva& metroid, PlayState* play, Player& player) {
    const LatchSlot slot = FreeLatchSlot(play);
    Vec3f latch = LatchPoint(player, (slot != LatchSlot::None) ? slot : LatchSlot::Head);

    if (metroid.timer > 0) {
        metroid.actor.velocity = { 0.0f, 0.0f, 0.0f };
        Math_SmoothStepToS(&metroid.actor.shape.rot.y, Math_Vec3f_Yaw(&metroid.actor.world.pos, &latch), 2, 0x2000,
                           0x200);
        if (--metroid.timer == 0) {
            Vec3f diff;
            const f32 distance = Math_Vec3f_DistXYZAndStoreDiff(&metroid.actor.world.pos, &latch, &diff);
            const f32 scale = (distance > 1.0f) ? CHARGE_SPEED / distance : 0.0f;
            metroid.actor.velocity = { diff.x * scale, diff.y * scale, diff.z * scale };
            metroid.actor.shape.rot.y = Math_Vec3f_Yaw(&metroid.actor.world.pos, &latch);
        }
        return;
    }

    if (Math_Vec3f_DistXYZ(&metroid.actor.world.pos, &latch) < LATCH_DISTANCE) {
        if ((slot == LatchSlot::None) || (player.stateFlags1 & PLAYER_STATE1_DEAD)) {
            StartRecover(metroid);
        } else {
            StartLatch(metroid, slot);
        }
        return;
    }
    metroid.chargeLeft -= CHARGE_SPEED;
    if ((metroid.chargeLeft <= 0.0f) || (metroid.actor.bgCheckFlags & BGCHECKFLAG_WALL)) {
        StartRecover(metroid);
    }
}

static void UpdateRecover(MetroidLarva& metroid) {
    metroid.actor.velocity.x *= RECOVER_DRAG;
    metroid.actor.velocity.y *= RECOVER_DRAG;
    metroid.actor.velocity.z *= RECOVER_DRAG;
    if (DECR(metroid.timer) == 0) {
        StartApproach(metroid, false);
    }
}

[[nodiscard]] static bool DrainPaused(const Player& player) {
    return player.stateFlags1 &
           (PLAYER_STATE1_DEAD | PLAYER_STATE1_TALKING | PLAYER_STATE1_GETTING_ITEM | PLAYER_STATE1_IN_CUTSCENE);
}

// Checked directly rather than through the colliders, which often missed the Metroid perched on top of the ball.
[[nodiscard]] static bool CaughtInBlast(PlayState* play, const Player& player) {
    if (IsSamus(player) && !MorphBall_IsActive()) {
        return false;
    }
    return SamusEnemyAi_BlastReaches(IsSamus(player) ? MorphBall_GetView().center : player.actor.world.pos);
}

static void UpdateLatched(MetroidLarva& metroid, PlayState* play, Player& player) {
    if (CaughtInBlast(play, player)) {
        StartStun(metroid, player);
        return;
    }
    metroid.actor.world.pos = LatchPoint(player, metroid.latchSlot);
    metroid.actor.shape.rot.y =
        static_cast<s16>(player.actor.shape.rot.y + LATCH_FACING[static_cast<size_t>(metroid.latchSlot)]);
    metroid.actor.shape.rot.x = LATCH_TILT[static_cast<size_t>(metroid.latchSlot)];

    if (!LeadsDrain(play, metroid) || DrainPaused(player) || (DECR(metroid.drainTimer) != 0)) {
        return;
    }
    metroid.drainTimer = DRAIN_INTERVAL;
    SamusDamage_ChangeHealthExactly(play, static_cast<s16>(-DRAIN_AMOUNT * MetroidLarva_LatchedCount(play)));
    Actor_SetColorFilter(&player.actor, 0x4000, 255, 0, 6);
    if (!SamusAudio_PlayUnlessPlaying(SamusSfx::MetroidDrain)) {
        Audio_PlayActorSound2(&metroid.actor, NA_SE_EN_BUBLE_BITE);
    }
}

static void UpdateStunned(MetroidLarva& metroid) {
    Vec3f& velocity = metroid.actor.velocity;
    velocity.y -= STUN_GRAVITY;
    velocity.x *= STUN_DRAG;
    velocity.y *= STUN_DRAG;
    velocity.z *= STUN_DRAG;
    metroid.actor.shape.rot.z = static_cast<s16>(Math_SinS(static_cast<s16>(metroid.timer * 0x1800)) * 0x1000);

    if (DECR(metroid.timer) == 0) {
        metroid.actor.shape.rot.z = 0;
        StartFloat(metroid);
    }
}

static void UpdateFrozen(MetroidLarva& metroid, PlayState* play) {
    Actor_SetColorFilter(&metroid.actor, 0, 120, 0, 2);
    if (DECR(metroid.timer) == 0) {
        SpawnIceShards(metroid, play);
        StartFloat(metroid);
    }
}

static void UpdateHoverPose(MetroidLarva& metroid, PlayState* play) {
    switch (metroid.state) {
        case MetroidState::Float:
        case MetroidState::Approach:
        case MetroidState::Recover: {
            const s32 phase = static_cast<s32>(play->gameplayFrames) + metroid.bobPhase;
            metroid.actor.shape.yOffset = Math_SinS(static_cast<s16>(phase * BOB_STEP)) * BOB_AMPLITUDE;
            metroid.actor.shape.rot.z = static_cast<s16>(Math_SinS(static_cast<s16>(phase * SWAY_STEP)) * SWAY_ANGLE);
            break;
        }
        case MetroidState::Charge:
        case MetroidState::Latched:
            metroid.actor.shape.yOffset = 0.0f;
            metroid.actor.shape.rot.z = 0;
            break;
        default:
            break;
    }
}

static void KeepAboveFloor(Actor& actor) {
    if (HasFloor(actor) && (actor.world.pos.y < actor.floorHeight + MIN_FLOOR_CLEARANCE)) {
        actor.world.pos.y = actor.floorHeight + MIN_FLOOR_CLEARANCE;
        actor.velocity.y = MAX(actor.velocity.y, 0.0f);
    }
}

static void MetroidLarva_Init(Actor* thisx, PlayState* play) {
    MetroidLarva& metroid = *reinterpret_cast<MetroidLarva*>(thisx);

    if (!ResourceMgr_FileExists(SKELETON_PATH) || !ResourceMgr_FileExists(IDLE_ANIM_PATH) ||
        !ResourceMgr_FileExists(ATTACK_ANIM_PATH)) {
        Actor_Kill(thisx);
        return;
    }

    Actor_SetScale(thisx, MODEL_SCALE);
    SkelAnime_InitFlex(play, &metroid.skelAnime,
                       reinterpret_cast<FlexSkeletonHeader*>(const_cast<char*>(SKELETON_PATH)),
                       reinterpret_cast<AnimationHeader*>(const_cast<char*>(IDLE_ANIM_PATH)), nullptr, nullptr, 0);
    Collider_InitCylinder(play, &metroid.collider);
    Collider_SetCylinder(play, &metroid.collider, thisx, &sColliderInit);
    metroid.actor.colChkInfo.mass = MASS_IMMOVABLE;
    metroid.actor.gravity = 0.0f;
    metroid.hits = 0;
    metroid.latchSlot = LatchSlot::None;
    metroid.latchCooldown = 0;
    metroid.lastShot = nullptr;
    metroid.lastShotFrame = 0;
    metroid.bobPhase = static_cast<s16>(Rand_ZeroOne() * 64.0f);
    metroid.weavePhase = static_cast<s16>(Rand_ZeroOne() * 0x10000);
    metroid.wobbleClock = static_cast<s32>(Rand_ZeroOne() * 0x10000);
    StartFloat(metroid);
}

static void MetroidLarva_Destroy(Actor* thisx, PlayState* play) {
    MetroidLarva& metroid = *reinterpret_cast<MetroidLarva*>(thisx);

    if (metroid.skelAnime.skeleton == nullptr) {
        return;
    }
    SkelAnime_Free(&metroid.skelAnime, play);
    Collider_DestroyCylinder(play, &metroid.collider);
}

// Pushes a free-floating larva away from any other it overlaps.
static void KeepApart(MetroidLarva& metroid, PlayState* play) {
    for (Actor* other = play->actorCtx.actorLists[ACTORCAT_ENEMY].head; other != nullptr; other = other->next) {
        if ((other == &metroid.actor) || (other->id != metroid.actor.id)) {
            continue;
        }
        Vec3f away;
        f32 distance = Math_Vec3f_DistXYZAndStoreDiff(&other->world.pos, &metroid.actor.world.pos, &away);
        if (distance >= SEPARATION_DISTANCE) {
            continue;
        }
        if (distance < 1.0f) {
            const s16 angle = static_cast<s16>(Rand_ZeroOne() * 0x10000);
            away = { Math_SinS(angle), 0.0f, Math_CosS(angle) };
            distance = 1.0f;
        }
        const f32 push = SEPARATION_PUSH * (1.0f - (distance / SEPARATION_DISTANCE)) / distance;
        metroid.actor.velocity.x += away.x * push;
        metroid.actor.velocity.y += away.y * push;
        metroid.actor.velocity.z += away.z * push;
    }
}

static void MetroidLarva_Update(Actor* thisx, PlayState* play) {
    MetroidLarva& metroid = *reinterpret_cast<MetroidLarva*>(thisx);
    Player& player = *GET_PLAYER(play);

    HandleHit(metroid, play, player);
    if (metroid.actor.update == nullptr) {
        return;
    }
    DECR(metroid.latchCooldown);

    switch (metroid.state) {
        case MetroidState::Float:
            UpdateFloat(metroid, play, player);
            break;
        case MetroidState::Approach:
            UpdateApproach(metroid, play, player);
            break;
        case MetroidState::Charge:
            UpdateCharge(metroid, play, player);
            break;
        case MetroidState::Recover:
            UpdateRecover(metroid);
            break;
        case MetroidState::Latched:
            UpdateLatched(metroid, play, player);
            break;
        case MetroidState::Stunned:
            UpdateStunned(metroid);
            break;
        case MetroidState::Frozen:
            UpdateFrozen(metroid, play);
            break;
    }
    if ((metroid.state == MetroidState::Float) || (metroid.state == MetroidState::Approach) ||
        (metroid.state == MetroidState::Recover) || (metroid.state == MetroidState::Stunned)) {
        KeepApart(metroid, play);
    }

    if (metroid.state != MetroidState::Frozen) {
        SkelAnime_Update(&metroid.skelAnime);
        metroid.wobbleClock += WOBBLE_STEP;
    }
    UpdateHoverPose(metroid, play);
    if (metroid.state != MetroidState::Latched) {
        Actor_UpdatePos(&metroid.actor);
        Actor_UpdateBgCheckInfo(play, &metroid.actor, 20.0f, 24.0f, 40.0f, 7);
        KeepAboveFloor(metroid.actor);
    }

    const Vec3s& rot = metroid.actor.shape.rot;
    const f32 lean = Math_SinS(rot.x) * FOCUS_HEIGHT;
    metroid.actor.focus.pos = metroid.actor.world.pos;
    metroid.actor.focus.pos.x += Math_SinS(rot.y) * lean;
    metroid.actor.focus.pos.y += Math_CosS(rot.x) * FOCUS_HEIGHT;
    metroid.actor.focus.pos.z += Math_CosS(rot.y) * lean;
    Collider_UpdateCylinder(&metroid.actor, &metroid.collider);
    CollisionCheck_SetAC(play, &play->colChkCtx, &metroid.collider.base);
    if (metroid.state != MetroidState::Latched) {
        CollisionCheck_SetOC(play, &play->colChkCtx, &metroid.collider.base);
    }
}

struct BodyVertexLoad {
    size_t index;
    const Vtx* source;
    u32 count;
    u32 bufferIndex;
};

// The body's display list, kept so each larva can draw it with its own bent copy of the vertices.
static struct {
    const Gfx* source = nullptr;
    std::vector<Gfx> commands;
    std::vector<BodyVertexLoad> loads;
    u32 vertexCount = 0;
    Vec3f min;
    Vec3f max;
} sBody;

static std::array<Vec3f, LATTICE_CORNERS> sCornerOffsets;

static u8 Opcode(const Gfx& gfx) {
    return static_cast<u8>((gfx.words.w0 >> 24) & 0xFF);
}

static bool ReadBody(const Gfx* dl) {
    sBody.source = dl;
    sBody.commands.clear();
    sBody.loads.clear();
    sBody.vertexCount = 0;
    sBody.min = { FLT_MAX, FLT_MAX, FLT_MAX };
    sBody.max = { -FLT_MAX, -FLT_MAX, -FLT_MAX };
    for (size_t i = 0;; i++) {
        sBody.commands.push_back(dl[i]);
        if (Opcode(dl[i]) == G_ENDDL) {
            break;
        }
        if (Opcode(dl[i]) != G_VTX_OTR_FILEPATH) {
            continue;
        }
        const Gfx& counts = dl[i + 1];
        const Vtx* vertices = ResourceMgr_LoadVtxByName(reinterpret_cast<char*>(dl[i].words.w1));
        if (vertices == nullptr) {
            sBody.loads.clear();
            return false;
        }
        const BodyVertexLoad load = { i, vertices + (counts.words.w1 & 0xFFFF), static_cast<u32>(counts.words.w0),
                                      static_cast<u32>(counts.words.w1 >> 16) };
        for (u32 v = 0; v < load.count; v++) {
            const s16* ob = load.source[v].v.ob;
            sBody.min = { std::min(sBody.min.x, static_cast<f32>(ob[0])),
                          std::min(sBody.min.y, static_cast<f32>(ob[1])),
                          std::min(sBody.min.z, static_cast<f32>(ob[2])) };
            sBody.max = { std::max(sBody.max.x, static_cast<f32>(ob[0])),
                          std::max(sBody.max.y, static_cast<f32>(ob[1])),
                          std::max(sBody.max.z, static_cast<f32>(ob[2])) };
        }
        sBody.loads.push_back(load);
        sBody.vertexCount += load.count;
        sBody.commands.push_back(counts);
        i++;
    }
    return !sBody.loads.empty();
}

static void SetCornerOffsets(s32 clock) {
    const Vec3f half = { (sBody.max.x - sBody.min.x) * 0.5f, (sBody.max.y - sBody.min.y) * 0.5f,
                         (sBody.max.z - sBody.min.z) * 0.5f };
    for (s32 corner = 0; corner < LATTICE_CORNERS; corner++) {
        const f32 share = ((corner & 2) != 0) ? WOBBLE_AMOUNT : WOBBLE_AMOUNT * WOBBLE_BOTTOM_SHARE;
        // Each corner and axis gets its own phase and a slightly different pace, so the wobble never quite repeats.
        auto wave = [&](s32 axis) {
            const s32 pace = 3 + ((corner + axis) % 3);
            return Math_SinS(static_cast<s16>(clock * pace / 4 + corner * 0x2D00 + axis * 0x5300)) * share;
        };
        sCornerOffsets[corner] = { wave(0) * half.x, wave(1) * half.y, wave(2) * half.z };
    }
}

static Vec3f LatticeOffset(f32 x, f32 y, f32 z) {
    auto along = [](f32 value, f32 low, f32 high) {
        return (high > low) ? std::clamp((value - low) / (high - low), 0.0f, 1.0f) : 0.5f;
    };
    const f32 u = along(x, sBody.min.x, sBody.max.x);
    const f32 v = along(y, sBody.min.y, sBody.max.y);
    const f32 w = along(z, sBody.min.z, sBody.max.z);
    Vec3f offset = { 0.0f, 0.0f, 0.0f };
    for (s32 corner = 0; corner < LATTICE_CORNERS; corner++) {
        const f32 weight = (((corner & 1) != 0) ? u : 1.0f - u) * (((corner & 2) != 0) ? v : 1.0f - v) *
                           (((corner & 4) != 0) ? w : 1.0f - w);
        offset.x += sCornerOffsets[corner].x * weight;
        offset.y += sCornerOffsets[corner].y * weight;
        offset.z += sCornerOffsets[corner].z * weight;
    }
    return offset;
}

static Gfx* WobbledBody(PlayState* play, const Gfx* dl) {
    if ((dl != sBody.source) && !ReadBody(dl)) {
        return nullptr;
    }
    if (sBody.loads.empty()) {
        return nullptr;
    }
    Gfx* commands = static_cast<Gfx*>(Graph_Alloc(play->state.gfxCtx, sizeof(Gfx) * sBody.commands.size()));
    Vtx* vertices = static_cast<Vtx*>(Graph_Alloc(play->state.gfxCtx, sizeof(Vtx) * sBody.vertexCount));
    std::copy(sBody.commands.begin(), sBody.commands.end(), commands);
    Vtx* out = vertices;
    for (const BodyVertexLoad& load : sBody.loads) {
        for (u32 v = 0; v < load.count; v++) {
            out[v] = load.source[v];
            s16* ob = out[v].v.ob;
            const Vec3f offset = LatticeOffset(ob[0], ob[1], ob[2]);
            ob[0] = static_cast<s16>(ob[0] + lroundf(offset.x));
            ob[1] = static_cast<s16>(ob[1] + lroundf(offset.y));
            ob[2] = static_cast<s16>(ob[2] + lroundf(offset.z));
        }
        gSPVertex(&commands[load.index], reinterpret_cast<uintptr_t>(out), static_cast<s32>(load.count),
                  static_cast<s32>(load.bufferIndex));
        gDPNoOp(&commands[load.index + 1]);
        out += load.count;
    }
    return commands;
}

// The body is drawn bent by the lattice, and the fangs, set on the body, move with the spot they're set on.
static s32 WobbleLimb(PlayState* play, s32 limbIndex, Gfx** dList, Vec3f* pos, Vec3s* rot, void* thisx) {
    if (limbIndex != BODY_LIMB) {
        if (sBody.loads.empty()) {
            return false;
        }
        const Vec3f offset = LatticeOffset(pos->x, pos->y, pos->z);
        pos->x += offset.x;
        pos->y += offset.y;
        pos->z += offset.z;
        return false;
    }
    if (*dList == nullptr) {
        return false;
    }
    Gfx* wobbled = WobbledBody(play, ResourceMgr_LoadGfxByName(reinterpret_cast<const char*>(*dList)));
    if (wobbled != nullptr) {
        *dList = wobbled;
    }
    return false;
}

static void MetroidLarva_Draw(Actor* thisx, PlayState* play) {
    MetroidLarva& metroid = *reinterpret_cast<MetroidLarva*>(thisx);

    SetCornerOffsets(metroid.wobbleClock);
    Gfx_SetupDL_25Opa(play->state.gfxCtx);
    SkelAnime_DrawFlexOpa(play, metroid.skelAnime.skeleton, metroid.skelAnime.jointTable, metroid.skelAnime.dListCount,
                          WobbleLimb, nullptr, thisx);
}

static s16 MetroidLarva_GetActorId() {
    static std::optional<s16> sActorId;

    if (!sActorId.has_value()) {
        ActorDBInit init;
        init.name = "En_Metroid_Larva";
        init.desc = "Metroid Larva";
        init.category = ACTORCAT_ENEMY;
        init.flags = ACTOR_FLAG_ATTENTION_ENABLED | ACTOR_FLAG_HOSTILE | ACTOR_FLAG_UPDATE_CULLING_DISABLED |
                     ACTOR_FLAG_DRAW_CULLING_DISABLED;
        init.objectId = OBJECT_GAMEPLAY_KEEP;
        init.instanceSize = sizeof(MetroidLarva);
        init.init = MetroidLarva_Init;
        init.destroy = MetroidLarva_Destroy;
        init.update = MetroidLarva_Update;
        init.draw = MetroidLarva_Draw;
        sActorId = static_cast<s16>(ActorDB::Instance->AddEntry(init).entry.id);
    }

    return *sActorId;
}

Actor* MetroidLarva_Spawn(PlayState* play, const Vec3f& pos, f32 patrolRadius) {
    return Actor_Spawn(&play->actorCtx, play, MetroidLarva_GetActorId(), pos.x, pos.y, pos.z, 0,
                       static_cast<s16>(Rand_ZeroOne() * 0x10000), 0, static_cast<s16>(patrolRadius / 10.0f));
}

// Registered at boot so the Actor Viewer can spawn it.
// The game clears a room when its last enemy goes and no enemy is left at all, which a living larva would prevent. So
// when the other enemies run out while larvae remain, the room is cleared as it would have been without them.
static struct {
    s8 room = -1;
    bool hadRoomEnemy = false;
} sRoomClear;

static void ClearRoomDespiteLarvae() {
    PlayState* play = gPlayState;
    if (play == nullptr) {
        return;
    }
    const s8 room = play->roomCtx.curRoom.num;
    if (room != sRoomClear.room) {
        sRoomClear = { room, false };
    }
    bool larvae = false;
    bool others = false;
    bool roomEnemy = false;
    for (Actor* actor = play->actorCtx.actorLists[ACTORCAT_ENEMY].head; actor != nullptr; actor = actor->next) {
        if (actor->id == MetroidLarva_GetActorId()) {
            larvae = true;
            continue;
        }
        others = true;
        roomEnemy = roomEnemy || (actor->room == room);
    }
    if (!others && larvae && sRoomClear.hadRoomEnemy && !Flags_GetTempClear(play, room)) {
        Flags_SetTempClear(play, room);
    }
    sRoomClear.hadRoomEnemy = roomEnemy;
}

static void RegisterMetroidLarva() {
    static_cast<void>(MetroidLarva_GetActorId());
    COND_HOOK(OnPlayerUpdate, true, ClearRoomDespiteLarvae);
}

static RegisterShipInitFunc initFunc(RegisterMetroidLarva);
