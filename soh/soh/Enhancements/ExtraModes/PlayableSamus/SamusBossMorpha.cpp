#include <algorithm>
#include <array>
#include <cmath>
#include <iterator>
#include <optional>

#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusBossMorpha.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusAbilities.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusAudio.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusDamage.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusDamageRules.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusLightningArc.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusMorphaMaze.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusSuits.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ShipInit.hpp"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "overlays/actors/ovl_Boss_Mo/z_boss_mo.h"
#include "overlays/effects/ovl_Effect_Ss_HitMark/z_eff_ss_hitmark.h"
extern PlayState* gPlayState;
s32 BossMo_NearLand(Vec3f* pos, f32 margin);
void BossMo_SpawnBubble(void* effect, Vec3f* pos, Vec3f* vel, Vec3f* accel, f32 scale, Vec3f* targetPos);
}

namespace {

// Its states, from z_boss_mo.c.
enum MorphaCoreAction : s16 {
    MORPHA_CORE_MOVE = 0,
    MORPHA_CORE_UNDERWATER = 2,
    MORPHA_CORE_STUNNED = 5,
    MORPHA_CORE_ATTACK = 10,
    MORPHA_CORE_RETREAT = 11,
};

enum MorphaTentAction : s16 {
    MORPHA_TENT_READY = 0,
    MORPHA_TENT_SWING = 1,
    MORPHA_TENT_ATTACK = 2,
    MORPHA_TENT_CURL = 3,
    MORPHA_TENT_GRAB = 4,
    MORPHA_TENT_SHAKE = 5,
    MORPHA_TENT_WAIT = 10,
    MORPHA_TENT_SPAWN = 11,
    MORPHA_TENT_RETREAT = 101,
    MORPHA_TENT_DESPAWN = 102,
};

// Pull and pop until the first threshold, then the flooded room's hide and seek, then the tentacle maze.
enum class Phase : u8 {
    Surface,
    Flooding,
    Flooded,
    Draining,
    Maze,
};

enum class HitResult : u8 {
    Lands,
    Pushes,
    Bounces,
};

struct Pull {
    bool open = false;
    s16 frames = 0;
    s32 hits = 0;
};

constexpr s32 LANE_SPOTS = 21;

// Flooded, it swims a path through the lanes from one hiding spot to the next and rests there.
struct Hide {
    s32 target = -1;
    std::array<s32, LANE_SPOTS> path = {};
    s32 pathLength = 0;
    s32 pathIndex = 0;
    bool resting = false;
    s16 rest = 0;
    s16 noticed = 0;
    s16 dart = 0;
    s16 startle = 0;
    Vec3f startledAt = { 0.0f, 0.0f, 0.0f };
    s16 calm = 0;
    s16 travel = 0;
    Vec3f velocity = { 0.0f, 0.0f, 0.0f };
    f32 wave = 0.0f;
    s16 stun = 0;
    s32 stunHits = 0;
};

struct SavedWaterBox {
    bool saved = false;
    s16 xMin = 0;
    s16 zMin = 0;
    s16 xLength = 0;
    s16 zLength = 0;
};

struct Fight {
    Phase phase = Phase::Surface;
    bool flooded = false;
    s16 coreAction = -1;
    s16 rumble = 0;
    s16 sting = 0;
    f32 waterLevel = 0.0f;
    f32 baseWaterLevel = 0.0f;
    Vec3f held = { 0.0f, 0.0f, 0.0f };
    Pull pull;
    Hide hide;
};

struct HidingSpot {
    f32 x;
    f32 z;
};

} // namespace

static constexpr s16 MORPHA_BATTLE = 0;

// Every hit that lands does 2 of its 20 health.
static constexpr s8 FLOOD_HEALTH = 14;
static constexpr s8 MAZE_HEALTH = 8;

// Grappled out of the water, the nucleus takes this many hits until it's back in the water or this many frames pass.
static constexpr s32 HITS_PER_PULL = 2;
static constexpr s16 PULL_WINDOW_FRAMES = 120;
static constexpr s16 PULL_GRACE_FRAMES = 15;
// Uncharged shots only knock it along.
static constexpr s16 PUSH_FRAMES = 8;
static constexpr f32 PUSH_SPEED = 8.0f;
// Vanilla brings the second tentacle after three nucleus hits; here it comes after the first.
static constexpr u8 SECOND_TENTACLE_HITS = 1;
static constexpr u8 VANILLA_SECOND_TENTACLE_HITS = 3;
// The nucleus waits half as long in the open before raising a new tentacle.
static constexpr f32 CORE_MOVE_TIME_SCALE = 0.5f;
// Tentacles swing 1.5x faster and drift toward her twice as fast; their waits, rise and sinking run twice as fast.
static constexpr f32 EXTRA_SWING_RATE = 0.5f;
static constexpr f32 DRIFT_LAND_MARGIN = 40.0f;
static constexpr s16 SPAWN_FADE_FRAMES = 20;
static constexpr f32 DESPAWN_FADE_STEP = 5.0f;

static constexpr f32 POOL_FLOOR_Y = -280.0f;
static constexpr f32 WALKWAY_Y = 0.0f;
static constexpr f32 POOL_HALF_WIDTH = 450.0f;
static constexpr f32 COLUMN_CENTER = 180.0f;
static constexpr f32 COLUMN_HALF_WIDTH = 90.0f;
static constexpr f32 FLOOD_WATER_LEVEL = 160.0f;
static constexpr f32 FLOOD_RISE = 3.5f;
static constexpr f32 DRAIN_FALL = 4.0f;
static constexpr s16 FLOODED_ROOM_HALF = 1200;
static constexpr s16 QUAKE_SPEED = 0x5000;
static constexpr s16 RUMBLE_FRAMES = 10;
static constexpr s16 RUMBLE_INTERVAL = 8;
static constexpr s32 RISING_BUBBLES = 4;
static constexpr f32 BUBBLE_SPREAD = 800.0f;

// Flooded, it swims the lanes between the columns near the floor, a grid it turns through at the crossings, and only
// crosses over the column tops to get back down into them.
static constexpr HidingSpot HIDING_SPOTS[] = {
    { 0.0f, 0.0f },       { 0.0f, 180.0f },     { 0.0f, -180.0f },    { 180.0f, 0.0f },    { -180.0f, 0.0f },
    { 0.0f, 360.0f },     { 0.0f, -360.0f },    { 360.0f, 0.0f },     { -360.0f, 0.0f },   { 360.0f, 360.0f },
    { 360.0f, -360.0f },  { -360.0f, 360.0f },  { -360.0f, -360.0f }, { 360.0f, 180.0f },  { 360.0f, -180.0f },
    { -360.0f, 180.0f },  { -360.0f, -180.0f }, { 180.0f, 360.0f },   { -180.0f, 360.0f }, { 180.0f, -360.0f },
    { -180.0f, -360.0f },
};
static_assert(std::size(HIDING_SPOTS) == LANE_SPOTS);
static constexpr s32 CENTER_SPOT = 0;
static constexpr f32 LANE_STEP = 180.0f;
static constexpr f32 SWIM_DEPTH_Y = -225.0f;
static constexpr f32 BOB_HEIGHT = 12.0f;
static constexpr f32 BOB_RATE = 0.05f;
static constexpr f32 OVER_COLUMNS_Y = 50.0f;
static constexpr f32 REST_SPEED = 2.0f;
static constexpr f32 REST_CIRCLE = 25.0f;
static constexpr f32 REST_TURN_RATE = 0.03f;
static constexpr f32 SWIM_SPEED = 5.5f;
static constexpr f32 DART_SPEED = 10.0f;
static constexpr f32 TURN_RATE = 0.15f;
static constexpr f32 WIGGLE_SIZE = 0.8f;
static constexpr f32 WIGGLE_RATE = 0.3f;
static constexpr f32 CORNER_CUT = 70.0f;
static constexpr f32 ARRIVE_DISTANCE = 30.0f;
static constexpr f32 SPOOK_DISTANCE = 260.0f;
static constexpr s16 NOTICE_FRAMES = 20;
static constexpr s16 DART_FRAMES = 40;
// Coming upon her ahead of it, it freezes for a moment; that's the time to grapple it. It has to be swimming
// somewhere, not just turning to leave, and she has to be in front of it, in the open.
static constexpr f32 STARTLE_DISTANCE = 220.0f;
static constexpr f32 STARTLE_CONE_COS = 0.82f;
static constexpr f32 STARTLE_MIN_SPEED = 2.0f;
static constexpr s16 STARTLE_FRAMES = 45;
static constexpr s16 STARTLE_SETTLE_FRAMES = 15;
static constexpr s16 CALM_FRAMES = 90;
static constexpr f32 STARTLE_SHAKE = 2.0f;
static constexpr s16 REST_FRAMES = 100;
static constexpr f32 REST_SPREAD = 80.0f;
static constexpr f32 HIDDEN_SCORE = 1000.0f;
static constexpr f32 TOO_CLOSE_DISTANCE = 250.0f;
static constexpr f32 TOO_CLOSE_PENALTY = 800.0f;
static constexpr f32 PASSES_SAMUS_DISTANCE = 150.0f;
static constexpr f32 PASSES_SAMUS_PENALTY = 600.0f;
static constexpr f32 TRAVEL_WEIGHT = 0.5f;
static constexpr f32 EYE_HEIGHT = 50.0f;
static constexpr f32 CORE_RADIUS = 20.0f;
static constexpr s16 UNDERWATER_WAIT_FRAMES = 10;
// The grapple stuns it (the user asked for this exception to the no-stun rule); that many hits end the stun early.
// Before the flood it's charged: a crackling shell around the nucleus and sparks along its tentacles and across its
// pool, which shocks her under the surface, so the first phase is fought from the walkways and column tops. Pulled out
// and open to hits, it loses the charge; the flood brings clean water.
static constexpr Color_RGB8 CHARGE_COLOR = { 255, 250, 160 };
static constexpr f32 CHARGE_MIN_ALPHA = 50.0f;
static constexpr f32 CHARGE_ALPHA_SPREAD = 110.0f;
static constexpr u32 CORE_SPARK_INTERVAL = 1;
static constexpr s32 CORE_SPARKS = 2;
static constexpr f32 CORE_SPARK_SPREAD = 35.0f;
static constexpr s16 CORE_SPARK_SCALE = 14;
static constexpr u32 TENT_SPARK_INTERVAL = 2;
static constexpr s16 TENT_SPARK_SCALE = 12;
static constexpr s32 TENT_FIRST_SPARK_NODE = 4;
static constexpr s32 TENT_LAST_SPARK_NODE = 38;
static constexpr f32 TENT_SPARK_MIN_ALPHA = 50.0f;
static constexpr u32 WATER_SPARK_INTERVAL = 2;
static constexpr f32 WATER_SPARK_REACH = 250.0f;
static constexpr s16 WATER_SPARK_SCALE = 10;
static constexpr s16 SPARK_LIFE = 6;
static constexpr u32 HUM_INTERVAL = 24;
static constexpr f32 SHOCK_ARC_REACH = 80.0f;
static constexpr SamusLightningArcStyle SHOCK_ARC = {
    .segmentLength = 22.0f,
    .jitter = 10.0f,
    .maxSegments = 10,
    .life = 7,
    .endSparks = 3,
    .endSparkScale = 12,
};
static constexpr f32 STING_DEPTH = 20.0f;
static constexpr s16 STING_INTERVAL = 20;
static constexpr s16 STING_DAMAGE = 4;
static constexpr s16 STING_BUBBLE_INTERVAL = 3;
static constexpr s16 STING_SPARK_INTERVAL = 2;
static constexpr f32 STING_SPARK_SPREAD = 25.0f;
static constexpr s16 STING_SPARK_SCALE = 12;
static constexpr f32 STING_BUBBLE_SPREAD = 30.0f;

static constexpr s16 STUN_FRAMES = 100;
static constexpr s32 HITS_PER_STUN = 2;
static constexpr f32 STUN_SINK = 0.4f;
static constexpr f32 MEMBRANE_SHED_STEP = 40.0f;

static Fight sFight;
static SavedWaterBox sWaterBox;

[[nodiscard]] static bool IsActive() {
    return CVAR_PLAYABLE_SAMUS_VALUE && CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_VALUE;
}

bool SamusBossMorpha_LetsBallLayBombs() {
    return IsActive() && MorphaMaze_HoldsBall();
}

[[nodiscard]] static bool IsCore(const BossMo& morpha) {
    return morpha.actor.params != BOSSMO_TENTACLE;
}

[[nodiscard]] static BossMo* FindCore() {
    for (Actor* actor = gPlayState->actorCtx.actorLists[ACTORCAT_BOSS].head; actor != nullptr; actor = actor->next) {
        if ((actor->id == ACTOR_BOSS_MO) && (actor->params != BOSSMO_TENTACLE)) {
            return reinterpret_cast<BossMo*>(actor);
        }
    }
    return nullptr;
}

[[nodiscard]] static f32 WaterLevel() {
    return gPlayState->colCtx.colHeader->waterBoxes[0].ySurface;
}

[[nodiscard]] static bool WearsGravitySuit(const Player& player) {
    return PlayableSamus_UsesSamusSkeleton(player.skelAnime) && (player.currentTunic == PLAYER_TUNIC_ZORA);
}

[[nodiscard]] static bool IsHeld(const Player& player) {
    return player.actor.parent != nullptr;
}

// Without the Gravity Suit or the Grapple Beam the room doesn't flood, and without the Morph Ball the maze doesn't
// grow; pull and pop goes on in their place, so the fight can always be won.
[[nodiscard]] static bool CanFlood(const Player& player) {
    return WearsGravitySuit(player) && SamusAbilities_Owns(SamusAbility::GrappleBeam);
}

[[nodiscard]] static bool CanGrowMaze() {
    return SamusAbilities_Owns(SamusAbility::MorphBall);
}

[[nodiscard]] static bool HidesTentacles() {
    return (sFight.phase == Phase::Flooding) || (sFight.phase == Phase::Flooded) || (sFight.phase == Phase::Draining) ||
           (sFight.phase == Phase::Maze);
}

[[nodiscard]] static Vec3f Eye(const Player& player) {
    return { player.actor.world.pos.x, player.actor.world.pos.y + EYE_HEIGHT, player.actor.world.pos.z };
}

[[nodiscard]] static Vec3f Between(const Vec3f& from, const Vec3f& to) {
    return { to.x - from.x, to.y - from.y, to.z - from.z };
}

[[nodiscard]] static f32 Distance(const Vec3f& a, const Vec3f& b) {
    const Vec3f between = Between(a, b);
    return std::sqrt(between.x * between.x + between.y * between.y + between.z * between.z);
}

[[nodiscard]] static f32 DistanceXZ(const Vec3f& a, const Vec3f& b) {
    return std::hypot(b.x - a.x, b.z - a.z);
}

[[nodiscard]] static f32 DistanceToPathXZ(const Vec3f& from, const Vec3f& to, const Vec3f& point) {
    const f32 dx = to.x - from.x;
    const f32 dz = to.z - from.z;
    const f32 lengthSq = dx * dx + dz * dz;
    const f32 along = (lengthSq > 0.0f) ? ((point.x - from.x) * dx + (point.z - from.z) * dz) / lengthSq : 0.0f;
    const f32 t = std::clamp(along, 0.0f, 1.0f);
    return std::hypot(from.x + dx * t - point.x, from.z + dz * t - point.z);
}

[[nodiscard]] static bool IsOpenWater(PlayState* play, Vec3f from, Vec3f to) {
    Vec3f hit;
    CollisionPoly* poly = nullptr;
    s32 bgId = BGCHECK_SCENE;
    return !BgCheck_EntityLineTest1(&play->colCtx, &from, &to, &hit, &poly, true, true, false, true, &bgId);
}

static void ClosePull() {
    sFight.pull = {};
}

static void ExpandWaterBox() {
    CollisionHeader& header = *gPlayState->colCtx.colHeader;
    if ((header.numWaterBoxes == 0) || sWaterBox.saved) {
        return;
    }
    WaterBox& box = header.waterBoxes[0];
    sWaterBox = { true, box.xMin, box.zMin, box.xLength, box.zLength };
    box.xMin = -FLOODED_ROOM_HALF;
    box.zMin = -FLOODED_ROOM_HALF;
    box.xLength = 2 * FLOODED_ROOM_HALF;
    box.zLength = 2 * FLOODED_ROOM_HALF;
}

static void RestoreWaterBox() {
    CollisionHeader& header = *gPlayState->colCtx.colHeader;
    if (sWaterBox.saved && (header.numWaterBoxes != 0)) {
        WaterBox& box = header.waterBoxes[0];
        box.xMin = sWaterBox.xMin;
        box.zMin = sWaterBox.zMin;
        box.xLength = sWaterBox.xLength;
        box.zLength = sWaterBox.zLength;
    }
    sWaterBox = {};
}

[[nodiscard]] static Vec3f HitPos(const BossMo& core) {
    const Vec3s& at = core.coreCollider.info.bumper.hitPos;
    return { static_cast<f32>(at.x), static_cast<f32>(at.y), static_cast<f32>(at.z) };
}

static void Deflect(BossMo& core) {
    ColliderInfo& info = core.coreCollider.info;
    Vec3f hitPos = HitPos(core);
    core.coreCollider.base.acFlags &= ~AC_HIT;
    info.bumperFlags &= ~BUMP_HIT;
    EffectSsHitMark_SpawnFixedScale(gPlayState, EFFECT_HITMARK_METAL, &hitPos);
    if (!SamusAudio_Play(SamusSfx::DudShot)) {
        Audio_PlayActorSound2(&core.actor, NA_SE_IT_SHIELD_REFLECT_SW);
    }
}

// Vanilla's stunned state slides the stranded nucleus along.
static void PushAway(BossMo& core) {
    s16& action = core.work[MO_TENT_ACTION_STATE];
    if (((action != MORPHA_CORE_MOVE) && (action != MORPHA_CORE_STUNNED)) || (core.actor.world.pos.y < WaterLevel())) {
        return;
    }
    action = MORPHA_CORE_STUNNED;
    core.timers[0] = std::max(core.timers[0], PUSH_FRAMES);
    core.actor.speedXZ = std::max(core.actor.speedXZ, PUSH_SPEED);
    core.actor.world.rot.y = static_cast<s16>(core.actor.yawTowardsPlayer + 0x8000);
}

// Vanilla takes the hit as a Master Sword slash: 2 damage, its flash and cry, its knockback, and its death on the last.
static void LandHit(BossMo& core) {
    static ColliderInfo slash = [] {
        ColliderInfo info{};
        info.toucher.dmgFlags = DMG_SLASH_MASTER;
        return info;
    }();
    Vec3f hitPos = HitPos(core);
    core.coreCollider.info.acHitInfo = &slash;
    EffectSsHitMark_SpawnFixedScale(gPlayState, EFFECT_HITMARK_RED, &hitPos);
}

// Vanilla only lets hits land outside the water and off the tentacle; its invincibility counts down once more first.
[[nodiscard]] static bool VanillaTakesHit(const BossMo& core) {
    const s16 action = core.work[MO_TENT_ACTION_STATE];
    return (action != MORPHA_CORE_UNDERWATER) && (action < MORPHA_CORE_ATTACK) &&
           (core.work[MO_TENT_INVINC_TIMER] <= 1);
}

[[nodiscard]] static bool IsBomb(std::optional<SamusWeapon> weapon) {
    return (weapon == SamusWeapon::Bomb) || (weapon == SamusWeapon::PowerBomb);
}

// Without the Grapple Beam, any time out of the water counts, so the randomizer's no-Hookshot trick still works.
[[nodiscard]] static bool IsPulledOut(const BossMo& core) {
    return sFight.pull.open ||
           (!SamusAbilities_Owns(SamusAbility::GrappleBeam) && (core.actor.world.pos.y > WaterLevel()));
}

[[nodiscard]] static HitResult JudgeHit(const BossMo& core, std::optional<SamusWeapon> weapon) {
    switch (sFight.phase) {
        case Phase::Surface:
            if (weapon.has_value() && IsPulledOut(core) && VanillaTakesHit(core)) {
                return HitResult::Lands;
            }
            return (weapon == SamusWeapon::Beam) ? HitResult::Pushes : HitResult::Bounces;
        case Phase::Flooded:
            return (weapon.has_value() && (sFight.hide.stun > 0) && (sFight.hide.stunHits < HITS_PER_STUN) &&
                    VanillaTakesHit(core))
                       ? HitResult::Lands
                       : HitResult::Bounces;
        case Phase::Maze:
            return (IsBomb(weapon) && MorphaMaze_NucleusInTubes() && VanillaTakesHit(core)) ? HitResult::Lands
                                                                                            : HitResult::Bounces;
        default:
            return HitResult::Bounces;
    }
}

static void CountHit(BossMo& core) {
    switch (sFight.phase) {
        case Phase::Surface:
            if (sFight.pull.open && (++sFight.pull.hits >= HITS_PER_PULL)) {
                ClosePull();
            }
            break;
        case Phase::Flooded:
            sFight.hide.stunHits++;
            break;
        case Phase::Maze:
            MorphaMaze_OnNucleusHit();
            break;
        default:
            break;
    }
}

static void OnGrappled(BossMo& core) {
    switch (sFight.phase) {
        case Phase::Surface:
            sFight.pull = { .open = true };
            return;
        case Phase::Flooded:
            if (sFight.hide.stun == 0) {
                sFight.hide.stun = STUN_FRAMES;
                sFight.hide.stunHits = 0;
                Audio_PlayActorSound2(&core.actor, NA_SE_EN_MOFER_CORE_LAND);
            }
            break;
        default:
            break;
    }
    core.coreCollider.base.acFlags &= ~AC_HIT;
}

[[nodiscard]] static bool CanBeHit() {
    return ((sFight.phase == Phase::Flooded) && (sFight.hide.stun > 0)) ||
           ((sFight.phase == Phase::Maze) && MorphaMaze_NucleusInTubes());
}

// Vanilla's underwater state keeps it from acting and from taking hits; its stunned state, held there, lets vanilla's
// own damage check take them.
static void SetVanillaState(BossMo& core) {
    if (!HidesTentacles()) {
        return;
    }
    core.work[MO_TENT_ACTION_STATE] = CanBeHit() ? MORPHA_CORE_STUNNED : MORPHA_CORE_UNDERWATER;
    core.work[MO_CORE_WAIT_IN_WATER] = true;
    core.timers[0] = UNDERWATER_WAIT_FRAMES;
}

static void BeforeCoreUpdate(BossMo& core) {
    sFight.held = core.actor.world.pos;
    if (core.csState != MORPHA_BATTLE) {
        return;
    }
    SetVanillaState(core);
    ColliderCylinder& collider = core.coreCollider;
    if (!(collider.base.acFlags & AC_HIT) || (collider.info.acHitInfo == nullptr)) {
        return;
    }
    if (collider.info.acHitInfo->toucher.dmgFlags & DMG_HOOKSHOT) {
        OnGrappled(core);
        return;
    }
    switch (JudgeHit(core, SamusDamageRules_GetWeapon(collider.info.acHit))) {
        case HitResult::Lands:
            CountHit(core);
            LandHit(core);
            break;
        case HitResult::Pushes:
            Deflect(core);
            PushAway(core);
            break;
        case HitResult::Bounces:
            Deflect(core);
            break;
    }
}

[[nodiscard]] static bool HoldsSamus(const BossMo& tentacle) {
    const s16 action = tentacle.work[MO_TENT_ACTION_STATE];
    return (action == MORPHA_TENT_GRAB) || (action == MORPHA_TENT_SHAKE);
}

static void ResetSwing(BossMo& tentacle) {
    tentacle.tentMaxAngle = 0.001f;
    tentacle.tentSpeed = 0.0f;
    tentacle.fwork[MO_TENT_SWING_RATE_X] = 0.0f;
    tentacle.fwork[MO_TENT_SWING_RATE_Z] = 0.0f;
    tentacle.fwork[MO_TENT_SWING_SIZE_X] = 0.0f;
    tentacle.fwork[MO_TENT_SWING_SIZE_Z] = 0.0f;
}

static void HideTentacle(BossMo& tentacle, bool* result) {
    tentacle.work[MO_TENT_ACTION_STATE] = MORPHA_TENT_WAIT;
    tentacle.actor.shape.rot.x = 0;
    std::fill(std::begin(tentacle.tentRot), std::end(tentacle.tentRot), Vec3s{ 0, 0, 0 });
    std::fill(std::begin(tentacle.tentStretch), std::end(tentacle.tentStretch), Vec3f{ 0.0f, 0.0f, 0.0f });
    tentacle.cutIndex = 0;
    tentacle.meltIndex = 0;
    tentacle.cutScale = 1.0f;
    tentacle.baseAlpha = 0.0f;
    tentacle.waterLevelMod = 0.0f;
    tentacle.drawActor = false;
    ResetSwing(tentacle);
    *result = false;
}

// No tentacle shows while the room is flooded or the maze stands; vanilla brings the second one later, as it retreats.
static void PutTentacleUnder(BossMo& tentacle, bool* result) {
    if (!HoldsSamus(tentacle)) {
        HideTentacle(tentacle, result);
    }
}

static void BeforeTentacleUpdate(BossMo& tentacle, bool* result) {
    if (MorphaMaze_IsTube(&tentacle.actor)) {
        *result = false;
        return;
    }
    const BossMo* core = FindCore();
    if ((core == nullptr) || (core->csState != MORPHA_BATTLE)) {
        return;
    }
    if (HidesTentacles()) {
        PutTentacleUnder(tentacle, result);
    }
}

static void BeforeMorphaUpdate(void* actorPtr, bool* result) {
    BossMo& morpha = *static_cast<BossMo*>(actorPtr);
    if (!*result) {
        return;
    }
    if (IsCore(morpha)) {
        BeforeCoreUpdate(morpha);
    } else {
        BeforeTentacleUpdate(morpha, result);
    }
}

[[nodiscard]] static s16 Scaled(s16 frames, f32 scale) {
    return std::max<s16>(1, static_cast<s16>(std::ceil(frames * scale)));
}

static void Rumble(BossMo& core, PlayState* play) {
    if (--sFight.rumble > 0) {
        return;
    }
    sFight.rumble = RUMBLE_INTERVAL;
    Actor_RequestQuakeWithSpeed(play, 1, RUMBLE_FRAMES, QUAKE_SPEED);
    for (s32 i = 0; i < RISING_BUBBLES; i++) {
        Vec3f pos = { Rand_CenteredFloat(BUBBLE_SPREAD), POOL_FLOOR_Y + Rand_ZeroFloat(40.0f),
                      Rand_CenteredFloat(BUBBLE_SPREAD) };
        Vec3f velocity = { 0.0f, 0.0f, 0.0f };
        Vec3f accel = { 0.0f, 0.2f, 0.0f };
        BossMo_SpawnBubble(play->specialEffects, &pos, &velocity, &accel, Rand_ZeroFloat(0.1f) + 0.2f, nullptr);
    }
    Audio_PlayActorSound2(&core.actor, NA_SE_EN_MOFER_CORE_ROLL);
}

static void StartFlood(BossMo& core) {
    sFight.phase = Phase::Flooding;
    sFight.flooded = true;
    sFight.rumble = 0;
    sFight.hide = {};
    sFight.baseWaterLevel = core.waterLevel;
    sFight.waterLevel = core.waterLevel;
    ClosePull();
    ExpandWaterBox();
    SamusSuits_StartWaterWalking();
    core.hitCount = std::max(core.hitCount, VANILLA_SECOND_TENTACLE_HITS);
    Audio_PlayActorSound2(&core.actor, NA_SE_EN_MOFER_ATTACK);
}

static void StartDrain() {
    sFight.phase = Phase::Draining;
    sFight.rumble = 0;
    sFight.hide.stun = 0;
    sFight.hide.dart = 0;
    Sfx_PlaySfxCentered(NA_SE_EV_WATER_LEVEL_DOWN);
}

// Vanilla takes the nucleus back from wherever it was.
static void ReturnToVanilla(BossMo& core) {
    core.work[MO_TENT_ACTION_STATE] = MORPHA_CORE_MOVE;
    core.timers[0] = UNDERWATER_WAIT_FRAMES;
    core.actor.speedXZ = 0.0f;
    core.actor.velocity = { 0.0f, 0.0f, 0.0f };
}

static void StartMaze(BossMo& core, PlayState* play) {
    sFight.phase = Phase::Maze;
    sFight.rumble = 0;
    ClosePull();
    MorphaMaze_Start(play, core);
    Audio_PlayActorSound2(&core.actor, NA_SE_EN_MOFER_LASTVOICE);
}

static void UpdatePhase(BossMo& core, PlayState* play) {
    const Player& player = *GET_PLAYER(play);
    const s8 health = core.actor.colChkInfo.health;
    switch (sFight.phase) {
        case Phase::Surface:
            if (health <= MAZE_HEALTH) {
                if (CanGrowMaze() && !IsHeld(player)) {
                    StartMaze(core, play);
                }
            } else if ((health <= FLOOD_HEALTH) && !sFight.flooded && CanFlood(player) && !IsHeld(player)) {
                StartFlood(core);
            }
            return;
        case Phase::Flooding:
            Rumble(core, play);
            sFight.waterLevel = std::min(FLOOD_WATER_LEVEL, sFight.waterLevel + FLOOD_RISE);
            if (sFight.waterLevel >= FLOOD_WATER_LEVEL) {
                sFight.phase = Phase::Flooded;
            }
            break;
        case Phase::Flooded:
            if (health <= MAZE_HEALTH) {
                StartDrain();
            }
            break;
        case Phase::Draining:
            Rumble(core, play);
            sFight.waterLevel = std::max(sFight.baseWaterLevel, sFight.waterLevel - DRAIN_FALL);
            if (sFight.waterLevel <= sFight.baseWaterLevel) {
                core.waterLevel = sFight.baseWaterLevel;
                RestoreWaterBox();
                ReturnToVanilla(core);
                if (CanGrowMaze()) {
                    StartMaze(core, play);
                } else {
                    sFight.phase = Phase::Surface;
                }
                return;
            }
            break;
        case Phase::Maze:
            return;
    }
    core.waterLevel = sFight.waterLevel;
}

// The pool's sides and its four columns, as vanilla lays them out, for when it's already inside one.
static void PushOutOfLand(Vec3f& pos, f32 clearance) {
    if (pos.y >= WALKWAY_Y) {
        return;
    }
    const f32 poolLimit = POOL_HALF_WIDTH - clearance;
    pos.x = std::clamp(pos.x, -poolLimit, poolLimit);
    pos.z = std::clamp(pos.z, -poolLimit, poolLimit);
    const f32 fromColumnX = pos.x - std::copysign(COLUMN_CENTER, pos.x);
    const f32 fromColumnZ = pos.z - std::copysign(COLUMN_CENTER, pos.z);
    if ((std::abs(fromColumnX) >= COLUMN_HALF_WIDTH) || (std::abs(fromColumnZ) >= COLUMN_HALF_WIDTH)) {
        return;
    }
    const f32 outside = COLUMN_HALF_WIDTH + clearance;
    if (std::abs(fromColumnX) > std::abs(fromColumnZ)) {
        pos.x += std::copysign(outside, fromColumnX) - fromColumnX;
    } else {
        pos.z += std::copysign(outside, fromColumnZ) - fromColumnZ;
    }
}

// Where a move through the water ends once the room's walls, columns and floors have stopped it.
[[nodiscard]] static Vec3f KeepInRoom(BossMo& core, PlayState* play, const Vec3f& from, const Vec3f& to,
                                      f32 clearance) {
    const f32 lowest = POOL_FLOOR_Y + clearance;
    const f32 highest = std::max(WaterLevel() - clearance, from.y);
    CollisionContext& colCtx = play->colCtx;
    Vec3f start = { from.x, std::max(from.y, lowest), from.z };
    Vec3f end = { to.x, std::clamp(to.y, lowest, std::max(lowest, highest)), to.z };
    Vec3f kept = end;
    Vec3f hit;
    CollisionPoly* poly = nullptr;
    s32 bgId = BGCHECK_SCENE;
    BgCheck_EntitySphVsWall3(&colCtx, &kept, &end, &start, clearance, &poly, &bgId, &core.actor, 0.0f);
    if (BgCheck_EntityLineTest1(&colCtx, &start, &kept, &hit, &poly, true, false, false, true, &bgId)) {
        kept.x = start.x;
        kept.z = start.z;
    }
    PushOutOfLand(kept, clearance);
    Vec3f above = { kept.x, std::max(start.y, kept.y) + clearance, kept.z };
    const f32 floorY = BgCheck_EntityRaycastFloor3(&colCtx, &poly, &bgId, &above);
    kept.y = std::max(kept.y, std::max(lowest, floorY + clearance));
    return kept;
}

static void SpawnTrail(PlayState* play, const Vec3f& pos) {
    Vec3f velocity = { 0.0f, 0.0f, 0.0f };
    Vec3f accel = { 0.0f, 0.1f, 0.0f };
    Vec3f at = { pos.x + Rand_CenteredFloat(CORE_RADIUS), pos.y + Rand_CenteredFloat(CORE_RADIUS),
                 pos.z + Rand_CenteredFloat(CORE_RADIUS) };
    BossMo_SpawnBubble(play->specialEffects, &at, &velocity, &accel, Rand_ZeroFloat(0.05f) + 0.15f, nullptr);
}

[[nodiscard]] static Vec3f SpotPos(s32 spot) {
    return { HIDING_SPOTS[spot].x, SWIM_DEPTH_Y, HIDING_SPOTS[spot].z };
}

[[nodiscard]] static s32 NearestSpot(const Vec3f& pos) {
    s32 nearest = 0;
    for (s32 spot = 1; spot < LANE_SPOTS; spot++) {
        if (DistanceXZ(SpotPos(spot), pos) < DistanceXZ(SpotPos(nearest), pos)) {
            nearest = spot;
        }
    }
    return nearest;
}

[[nodiscard]] static bool AreLaneNeighbors(s32 a, s32 b) {
    const f32 apart = std::abs(HIDING_SPOTS[a].x - HIDING_SPOTS[b].x) + std::abs(HIDING_SPOTS[a].z - HIDING_SPOTS[b].z);
    return std::abs(apart - LANE_STEP) < 1.0f;
}

// The fewest lane crossings from one spot to another.
static void PlanPath(s32 from, s32 to) {
    Hide& hide = sFight.hide;
    std::array<s32, LANE_SPOTS> previous;
    previous.fill(-1);
    std::array<s32, LANE_SPOTS> queue = {};
    s32 head = 0;
    s32 tail = 0;
    queue[tail++] = from;
    previous[from] = from;
    while ((head < tail) && (queue[head] != to)) {
        const s32 spot = queue[head++];
        for (s32 next = 0; next < LANE_SPOTS; next++) {
            if ((previous[next] < 0) && AreLaneNeighbors(spot, next)) {
                previous[next] = spot;
                queue[tail++] = next;
            }
        }
    }
    std::array<s32, LANE_SPOTS> reversed = {};
    s32 count = 0;
    for (s32 spot = to; (previous[spot] >= 0) && (count < LANE_SPOTS); spot = previous[spot]) {
        reversed[count++] = spot;
        if (spot == from) {
            break;
        }
    }
    for (s32 i = 0; i < count; i++) {
        hide.path[i] = reversed[count - 1 - i];
    }
    hide.pathLength = count;
    hide.pathIndex = 0;
    hide.target = to;
    hide.resting = false;
    hide.noticed = 0;
    hide.travel = 0;
}

// Out of her sight and far from her, without swimming past her on the way.
[[nodiscard]] static s32 PickHidingSpot(PlayState* play, const Player& player, const Vec3f& from, s32 avoid) {
    const Vec3f eye = Eye(player);
    s32 best = (avoid >= 0) ? avoid : NearestSpot(from);
    f32 bestScore = -1.0e9f;
    for (s32 spot = 0; spot < LANE_SPOTS; spot++) {
        if (spot == avoid) {
            continue;
        }
        const Vec3f at = SpotPos(spot);
        const f32 fromSamus = DistanceXZ(at, player.actor.world.pos);
        f32 score = fromSamus - TRAVEL_WEIGHT * DistanceXZ(from, at);
        if (!IsOpenWater(play, eye, at)) {
            score += HIDDEN_SCORE;
        }
        if (fromSamus < TOO_CLOSE_DISTANCE) {
            score -= TOO_CLOSE_PENALTY;
        }
        if (DistanceToPathXZ(from, at, player.actor.world.pos) < PASSES_SAMUS_DISTANCE) {
            score -= PASSES_SAMUS_PENALTY;
        }
        if (score > bestScore) {
            bestScore = score;
            best = spot;
        }
    }
    return best;
}

// The next spot on its path, cutting the corners. Up in the shallows or over a column top it crosses over the tops
// and drops into a lane first.
[[nodiscard]] static Vec3f NextWaypoint(PlayState* play, const Vec3f& pos) {
    Hide& hide = sFight.hide;
    while ((hide.pathIndex < hide.pathLength - 1) &&
           (DistanceXZ(pos, SpotPos(hide.path[hide.pathIndex])) < CORNER_CUT)) {
        hide.pathIndex++;
    }
    const Vec3f spot = SpotPos(hide.path[hide.pathIndex]);
    if ((pos.y > WALKWAY_Y - CORE_RADIUS) && !IsOpenWater(play, pos, spot)) {
        const f32 overY = std::min(OVER_COLUMNS_Y, WaterLevel() - CORE_RADIUS);
        return (pos.y < overY - ARRIVE_DISTANCE) ? Vec3f{ pos.x, overY, pos.z } : Vec3f{ spot.x, overY, spot.z };
    }
    return spot;
}

// It eases into turns and wiggles as it swims, so it curves through the lanes instead of sliding between points.
static void Steer(BossMo& core, PlayState* play, Vec3f& pos, Vec3f waypoint, f32 speed) {
    Hide& hide = sFight.hide;
    if (waypoint.y < WALKWAY_Y - CORE_RADIUS) {
        waypoint.y += std::sin(play->gameplayFrames * BOB_RATE) * BOB_HEIGHT;
    }
    const f32 distance = std::max(Distance(pos, waypoint), 0.01f);
    const Vec3f toward = Between(pos, waypoint);
    const f32 pace = std::min(speed, distance);
    const Vec3f desired = { toward.x * pace / distance, toward.y * pace / distance, toward.z * pace / distance };
    hide.velocity.x += (desired.x - hide.velocity.x) * TURN_RATE;
    hide.velocity.y += (desired.y - hide.velocity.y) * TURN_RATE;
    hide.velocity.z += (desired.z - hide.velocity.z) * TURN_RATE;
    Vec3f next = { pos.x + hide.velocity.x, pos.y + hide.velocity.y, pos.z + hide.velocity.z };
    const f32 flat = std::hypot(hide.velocity.x, hide.velocity.z);
    hide.wave += WIGGLE_RATE;
    if (flat > 0.1f) {
        const f32 sway = std::sin(hide.wave) * WIGGLE_SIZE * std::min(1.0f, flat / SWIM_SPEED);
        next.x += hide.velocity.z / flat * sway;
        next.z -= hide.velocity.x / flat * sway;
    }
    const Vec3f kept = KeepInRoom(core, play, pos, next, CORE_RADIUS);
    if (Distance(kept, next) > 1.0f) {
        hide.velocity = Between(pos, kept);
    }
    pos = kept;
    if (flat > SWIM_SPEED + 0.5f) {
        SpawnTrail(play, pos);
    }
}

[[nodiscard]] static f32 SwimSpeed() {
    const Hide& hide = sFight.hide;
    if (hide.dart > 0) {
        return DART_SPEED;
    }
    return hide.resting ? REST_SPEED : SWIM_SPEED;
}

[[nodiscard]] static bool MeetsSamusAhead(PlayState* play, const Player& player, const Vec3f& pos) {
    const Hide& hide = sFight.hide;
    const f32 speed = std::hypot(hide.velocity.x, hide.velocity.z);
    if (hide.resting || (hide.calm > 0) || (hide.travel < STARTLE_SETTLE_FRAMES) || (speed < STARTLE_MIN_SPEED)) {
        return false;
    }
    const f32 dx = player.actor.world.pos.x - pos.x;
    const f32 dz = player.actor.world.pos.z - pos.z;
    const f32 distance = std::hypot(dx, dz);
    if ((distance > STARTLE_DISTANCE) || (distance < 1.0f)) {
        return false;
    }
    const f32 ahead = (dx * hide.velocity.x + dz * hide.velocity.z) / (distance * speed);
    return (ahead >= STARTLE_CONE_COS) && IsOpenWater(play, pos, Eye(player));
}

static void Startle(BossMo& core, const Vec3f& pos) {
    Hide& hide = sFight.hide;
    hide.startle = STARTLE_FRAMES;
    hide.startledAt = pos;
    hide.velocity = { 0.0f, 0.0f, 0.0f };
    hide.dart = 0;
    Audio_PlayActorSound2(&core.actor, NA_SE_EN_MOFER_CORE_JUMP);
}

// Startled, it trembles in place, then darts off the other way.
static void UpdateStartled(PlayState* play, const Player& player, Vec3f& pos) {
    Hide& hide = sFight.hide;
    if (--hide.startle > 0) {
        pos = { hide.startledAt.x + Rand_CenteredFloat(STARTLE_SHAKE), hide.startledAt.y,
                hide.startledAt.z + Rand_CenteredFloat(STARTLE_SHAKE) };
        return;
    }
    pos = hide.startledAt;
    hide.calm = CALM_FRAMES;
    PlanPath(NearestSpot(pos), PickHidingSpot(play, player, pos, hide.target));
    hide.dart = DART_FRAMES;
}

// It rests at a hiding spot until she comes close, keeps it in sight for a while, or it grows restless. Close by, it
// darts off, then tires and slows for a while; seen, it just swims away.
static void UpdateHiding(BossMo& core, PlayState* play, Vec3f& pos) {
    Hide& hide = sFight.hide;
    const Player& player = *GET_PLAYER(play);
    if (core.actor.flags & ACTOR_FLAG_HOOKSHOT_ATTACHED) {
        hide.velocity = { 0.0f, 0.0f, 0.0f };
        return;
    }
    if (hide.stun > 0) {
        if ((--hide.stun > 0) && (hide.stunHits < HITS_PER_STUN)) {
            // The grapple may have dragged it onto a walkway or a column top, so it settles there instead.
            pos = KeepInRoom(core, play, pos, { pos.x, pos.y - STUN_SINK, pos.z }, CORE_RADIUS);
            hide.velocity = { 0.0f, 0.0f, 0.0f };
            return;
        }
        hide.stun = 0;
        hide.startle = 0;
        hide.calm = CALM_FRAMES;
        PlanPath(NearestSpot(pos), PickHidingSpot(play, player, pos, hide.target));
        hide.dart = DART_FRAMES;
    }
    if (sFight.phase == Phase::Draining) {
        if (hide.target != CENTER_SPOT) {
            PlanPath(NearestSpot(pos), CENTER_SPOT);
        }
        Steer(core, play, pos, NextWaypoint(play, pos), SWIM_SPEED);
        return;
    }

    if (hide.startle > 0) {
        UpdateStartled(play, player, pos);
        return;
    }
    DECR(hide.dart);
    DECR(hide.calm);
    hide.travel++;
    if (MeetsSamusAhead(play, player, pos)) {
        Startle(core, pos);
        return;
    }
    const bool near = Distance(pos, player.actor.world.pos) < SPOOK_DISTANCE;
    const bool spooked = near && (hide.dart == 0);
    hide.noticed = IsOpenWater(play, Eye(player), pos) ? static_cast<s16>(hide.noticed + 1) : 0;
    if ((hide.target >= 0) && !hide.resting && (hide.pathIndex >= hide.pathLength - 1) &&
        (DistanceXZ(pos, SpotPos(hide.target)) < ARRIVE_DISTANCE)) {
        hide.resting = true;
        hide.rest = static_cast<s16>(REST_FRAMES + Rand_ZeroFloat(REST_SPREAD));
    }
    const bool restless = hide.resting && (--hide.rest <= 0);
    if ((hide.target < 0) || spooked || (hide.noticed >= NOTICE_FRAMES) || restless) {
        PlanPath(NearestSpot(pos), PickHidingSpot(play, player, pos, hide.target));
        if (spooked) {
            hide.dart = DART_FRAMES;
        }
    }

    Vec3f waypoint = NextWaypoint(play, pos);
    if (hide.resting) {
        const f32 angle = play->gameplayFrames * REST_TURN_RATE;
        waypoint.x += std::sin(angle) * REST_CIRCLE;
        waypoint.z += std::cos(angle) * REST_CIRCLE;
    }
    Steer(core, play, pos, waypoint, SwimSpeed());
}

static void HoldCore(BossMo& core, const Vec3f& pos) {
    core.actor.world.pos = pos;
    core.actor.focus.pos = pos;
    core.actor.velocity = { 0.0f, 0.0f, 0.0f };
    core.actor.speedXZ = 0.0f;
    if (MorphaMaze_HoldsBall()) {
        core.actor.flags &= ~ACTOR_FLAG_ATTENTION_ENABLED;
    } else {
        core.actor.flags |= ACTOR_FLAG_ATTENTION_ENABLED;
    }
    Collider_UpdateCylinder(&core.actor, &core.coreCollider);
}

// The membrane falls away while it can be hurt.
static void ShedMembrane(BossMo& core) {
    if (((sFight.phase == Phase::Surface) && sFight.pull.open) || CanBeHit()) {
        Math_ApproachZeroF(&core.baseAlpha, 1.0f, MEMBRANE_SHED_STEP);
    }
}

static void UpdatePull(const BossMo& core) {
    Pull& pull = sFight.pull;
    if (!pull.open) {
        return;
    }
    pull.frames++;
    const bool backInWater = (pull.frames > PULL_GRACE_FRAMES) && (core.actor.world.pos.y < WaterLevel());
    if (backInWater || (pull.frames >= PULL_WINDOW_FRAMES)) {
        ClosePull();
    }
}

static void EndFight(BossMo& core) {
    MorphaMaze_End();
    sFight.hide.stun = 0;
    ClosePull();
    if (sFight.phase != Phase::Surface) {
        core.coreCollider.base.atFlags |= AT_ON;
    }
    RestoreWaterBox();
}

[[nodiscard]] static bool IsCharged(const BossMo& core) {
    return (sFight.phase == Phase::Surface) && !IsPulledOut(core) && (core.csState == MORPHA_BATTLE);
}

static void Spark(PlayState* play, const Vec3f& pos, s16 scale) {
    SamusLightningArc_Spark(play, pos, SamusLightningArc_RandomYaw(), scale, SPARK_LIFE, 1);
}

static void SparkAlongTentacles(PlayState* play) {
    for (Actor* actor = play->actorCtx.actorLists[ACTORCAT_BOSS].head; actor != nullptr; actor = actor->next) {
        if ((actor->id != ACTOR_BOSS_MO) || (actor->params != BOSSMO_TENTACLE) || MorphaMaze_IsTube(actor)) {
            continue;
        }
        const BossMo& tentacle = *reinterpret_cast<BossMo*>(actor);
        if (tentacle.drawActor && (tentacle.baseAlpha > TENT_SPARK_MIN_ALPHA)) {
            const s32 node =
                TENT_FIRST_SPARK_NODE + static_cast<s32>(Rand_ZeroFloat(TENT_LAST_SPARK_NODE - TENT_FIRST_SPARK_NODE));
            Spark(play, tentacle.tentPos[node], TENT_SPARK_SCALE);
        }
    }
}

static void SparkOnWater(PlayState* play, const BossMo& core) {
    const s16 yaw = SamusLightningArc_RandomYaw();
    const f32 reach = Rand_ZeroFloat(WATER_SPARK_REACH);
    Vec3f pos = { core.actor.world.pos.x + Math_SinS(yaw) * reach, WaterLevel() + 2.0f,
                  core.actor.world.pos.z + Math_CosS(yaw) * reach };
    if (!BossMo_NearLand(&pos, CORE_RADIUS)) {
        Spark(play, pos, WATER_SPARK_SCALE);
    }
}

static void Crackle(BossMo& core, PlayState* play) {
    const u32 frame = play->gameplayFrames;
    if ((frame % CORE_SPARK_INTERVAL) == 0) {
        const Vec3f& at = core.actor.world.pos;
        for (s32 i = 0; i < CORE_SPARKS; i++) {
            Spark(play,
                  { at.x + Rand_CenteredFloat(CORE_SPARK_SPREAD), at.y + Rand_CenteredFloat(CORE_SPARK_SPREAD),
                    at.z + Rand_CenteredFloat(CORE_SPARK_SPREAD) },
                  CORE_SPARK_SCALE);
        }
    }
    if ((frame % TENT_SPARK_INTERVAL) == 0) {
        SparkAlongTentacles(play);
    }
    if ((frame % WATER_SPARK_INTERVAL) == 0) {
        SparkOnWater(play, core);
    }
    if ((frame % HUM_INTERVAL) == 0) {
        Audio_PlayActorSound2(&core.actor, NA_SE_EN_BIRI_SPARK);
    }
}

static void Shock(PlayState* play, Player& player) {
    const Vec3f& pos = player.actor.world.pos;
    const s16 yaw = SamusLightningArc_RandomYaw();
    const Vec3f chest = { pos.x, pos.y + EYE_HEIGHT * 0.6f, pos.z };
    const Vec3f from = { pos.x + Math_SinS(yaw) * SHOCK_ARC_REACH, chest.y + Rand_CenteredFloat(EYE_HEIGHT),
                         pos.z + Math_CosS(yaw) * SHOCK_ARC_REACH };
    SamusLightningArc_Draw(play, from, chest, SHOCK_ARC);
    Audio_PlayActorSound2(&player.actor, NA_SE_EN_BALINADE_THUNDER);
}

static void StingInPool(PlayState* play) {
    Player& player = *GET_PLAYER(play);
    const Vec3f& pos = player.actor.world.pos;
    const bool inPool = (std::abs(pos.x) < POOL_HALF_WIDTH) && (std::abs(pos.z) < POOL_HALF_WIDTH) &&
                        ((pos.y < WaterLevel() - STING_DEPTH) || (player.stateFlags1 & PLAYER_STATE1_IN_WATER));
    if (!inPool || IsHeld(player) || (gSaveContext.health <= 0)) {
        sFight.sting = 0;
        return;
    }
    sFight.sting++;
    if ((sFight.sting % STING_SPARK_INTERVAL) == 0) {
        Spark(play,
              { pos.x + Rand_CenteredFloat(STING_SPARK_SPREAD), pos.y + Rand_ZeroFloat(EYE_HEIGHT),
                pos.z + Rand_CenteredFloat(STING_SPARK_SPREAD) },
              STING_SPARK_SCALE);
    }
    if ((sFight.sting % STING_BUBBLE_INTERVAL) == 0) {
        Vec3f at = { pos.x + Rand_CenteredFloat(STING_BUBBLE_SPREAD), pos.y + Rand_ZeroFloat(EYE_HEIGHT),
                     pos.z + Rand_CenteredFloat(STING_BUBBLE_SPREAD) };
        Vec3f velocity = { 0.0f, 1.0f, 0.0f };
        Vec3f accel = { 0.0f, 0.1f, 0.0f };
        BossMo_SpawnBubble(play->specialEffects, &at, &velocity, &accel, Rand_ZeroFloat(0.05f) + 0.15f, nullptr);
    }
    if ((sFight.sting % STING_INTERVAL) != 0) {
        return;
    }
    SamusDamage_ChangeHealthExactly(play, -STING_DAMAGE);
    Shock(play, player);
    if (!SamusAudio_Play(SamusSfx::Damage)) {
        Player_PlaySfx(&player.actor, NA_SE_VO_LI_DAMAGE_S);
    }
}

static void UpdateCore(BossMo& core, PlayState* play) {
    const s16 action = core.work[MO_TENT_ACTION_STATE];
    const bool entered = action != sFight.coreAction;
    sFight.coreAction = action;
    if (core.csState != MORPHA_BATTLE) {
        EndFight(core);
        return;
    }

    UpdatePull(core);
    if (IsCharged(core)) {
        Crackle(core, play);
        StingInPool(play);
    } else {
        sFight.sting = 0;
    }
    if (!HidesTentacles()) {
        if ((core.hitCount >= SECOND_TENTACLE_HITS) && (core.hitCount < VANILLA_SECOND_TENTACLE_HITS)) {
            core.hitCount = VANILLA_SECOND_TENTACLE_HITS;
        }
        if (entered && (action == MORPHA_CORE_MOVE) && (core.timers[0] > 1)) {
            core.timers[0] = Scaled(core.timers[0], CORE_MOVE_TIME_SCALE);
        }
    }
    UpdatePhase(core, play);
    // Vanilla's update may have sent it toward a tentacle; it stays out of them until the room is back to normal.
    SetVanillaState(core);
    if (sFight.phase == Phase::Maze) {
        if (MorphaMaze_IsGrowing()) {
            Rumble(core, play);
        }
        Vec3f pos = sFight.held;
        MorphaMaze_Update(play, core, pos);
        HoldCore(core, pos);
    } else if (HidesTentacles()) {
        Vec3f pos = sFight.held;
        UpdateHiding(core, play, pos);
        HoldCore(core, pos);
    }
    if (CanBeHit() || (sFight.phase == Phase::Maze)) {
        core.coreCollider.base.atFlags &= ~AT_ON;
    } else {
        core.coreCollider.base.atFlags |= AT_ON;
    }
    if (sFight.phase == Phase::Maze) {
        core.coreCollider.info.bumperFlags &= ~BUMP_HOOKABLE;
    } else {
        core.coreCollider.info.bumperFlags |= BUMP_HOOKABLE;
    }
    ShedMembrane(core);
}

static void HurryTimer(BossMo& tentacle) {
    if (tentacle.timers[0] > 1) {
        tentacle.timers[0]--;
    }
}

static void DriftTowardSamus(BossMo& tentacle) {
    Vec3f next = tentacle.actor.world.pos;
    next.x += Math_SinS(tentacle.actor.world.rot.y) * tentacle.actor.speedXZ;
    next.z += Math_CosS(tentacle.actor.world.rot.y) * tentacle.actor.speedXZ;
    if (!BossMo_NearLand(&next, DRIFT_LAND_MARGIN)) {
        tentacle.actor.world.pos.x = next.x;
        tentacle.actor.world.pos.z = next.z;
    }
}

static void UpdateTentacle(BossMo& tentacle) {
    BossMo* core = FindCore();
    if ((core == nullptr) || (core->csState != MORPHA_BATTLE) || !tentacle.drawActor) {
        return;
    }
    switch (tentacle.work[MO_TENT_ACTION_STATE]) {
        case MORPHA_TENT_SPAWN:
            if (tentacle.timers[0] > SPAWN_FADE_FRAMES) {
                tentacle.timers[0]--;
            }
            break;
        case MORPHA_TENT_READY:
        case MORPHA_TENT_SWING:
            HurryTimer(tentacle);
            tentacle.xSwing += static_cast<s16>(tentacle.fwork[MO_TENT_SWING_RATE_X] * EXTRA_SWING_RATE);
            tentacle.zSwing += static_cast<s16>(tentacle.fwork[MO_TENT_SWING_RATE_Z] * EXTRA_SWING_RATE);
            DriftTowardSamus(tentacle);
            break;
        case MORPHA_TENT_RETREAT:
            // A tentacle that threw her keeps vanilla's timing, since its retreat hands the camera back.
            if (tentacle.csCamera == 0) {
                HurryTimer(tentacle);
            }
            break;
        case MORPHA_TENT_DESPAWN:
            HurryTimer(tentacle);
            Math_ApproachF(&tentacle.baseAlpha, 0.0f, 1.0f, DESPAWN_FADE_STEP);
            break;
        default:
            break;
    }
}

static void UpdateMorpha(void* actorPtr) {
    BossMo& morpha = *static_cast<BossMo*>(actorPtr);
    if (morpha.actor.update == nullptr) {
        return;
    }
    if (IsCore(morpha)) {
        UpdateCore(morpha, gPlayState);
    } else {
        UpdateTentacle(morpha);
    }
}

static void ResetFight() {
    sFight = {};
    sWaterBox = {};
    MorphaMaze_Reset();
}

static void DrawMorpha(void* actorPtr) {
    const BossMo& morpha = *static_cast<BossMo*>(actorPtr);
    if (!IsCore(morpha)) {
        return;
    }
    if (IsCharged(morpha) && morpha.drawActor) {
        MorphaMaze_DrawShell(gPlayState, morpha, CHARGE_COLOR,
                             static_cast<u8>(CHARGE_MIN_ALPHA + Rand_ZeroFloat(CHARGE_ALPHA_SPREAD)));
    }
    MorphaMaze_Draw(gPlayState, morpha);
}

static void ForgetMorpha(void* actorPtr) {
    MorphaMaze_Forget(static_cast<Actor*>(actorPtr));
}

// A game over mid-flood reloads the room, whose collision is cached, so its water box goes back first.
static void OnMorphaSceneInit(int16_t sceneNum) {
    if ((sceneNum == SCENE_WATER_TEMPLE_BOSS) && (gPlayState != nullptr)) {
        RestoreWaterBox();
    }
    ResetFight();
}

static void RegisterSamusBossMorpha() {
    const bool active = IsActive();
    ResetFight();
    COND_ID_HOOK(ShouldActorUpdate, ACTOR_BOSS_MO, active, BeforeMorphaUpdate);
    COND_ID_HOOK(OnActorUpdate, ACTOR_BOSS_MO, active, UpdateMorpha);
    COND_ID_HOOK(OnActorDraw, ACTOR_BOSS_MO, active, DrawMorpha);
    COND_ID_HOOK(OnActorDestroy, ACTOR_BOSS_MO, active, ForgetMorpha);
    COND_HOOK(OnSceneInit, active, OnMorphaSceneInit);
}

static RegisterShipInitFunc initFunc(RegisterSamusBossMorpha,
                                     { CVAR_PLAYABLE_SAMUS_NAME, CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_NAME });
