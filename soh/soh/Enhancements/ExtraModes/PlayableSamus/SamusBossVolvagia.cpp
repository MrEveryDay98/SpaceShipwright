#include <algorithm>
#include <cmath>
#include <vector>

#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ShipInit.hpp"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "overlays/actors/ovl_Boss_Fd/z_boss_fd.h"
#include "overlays/actors/ovl_Boss_Fd2/z_boss_fd2.h"
#include "overlays/actors/ovl_En_Vb_Ball/z_en_vb_ball.h"
extern PlayState* gPlayState;
void BossFd_SpawnDebris(BossFdEffect* effect, Vec3f* position, Vec3f* velocity, Vec3f* acceleration, f32 scale);
void BossFd_SpawnEmber(BossFdEffect* effect, Vec3f* position, Vec3f* velocity, Vec3f* acceleration, f32 scale);
void BossFd_SpawnFireBreath(BossFdEffect* effect, Vec3f* position, Vec3f* velocity, Vec3f* acceleration, f32 scale,
                            s16 alpha, s16 kbAngle);
void BossFd_Fly(BossFd* volvagia, PlayState* play);
void BossFd_Wait(BossFd* volvagia, PlayState* play);
void BossFd_DrawBody(PlayState* play, BossFd* volvagia);
void BossFd2_Emerge(BossFd2* fd2, PlayState* play);
void BossFd2_Idle(BossFd2* fd2, PlayState* play);
void BossFd2_Burrow(BossFd2* fd2, PlayState* play);
void BossFd2_SetupBurrow(BossFd2* fd2, PlayState* play);
}

// Vanilla drops a rock under him every 16 frames of rock rain; another falls over Samus halfway between.
static constexpr s16 ROCK_INTERVAL = 16;
static constexpr s16 EXTRA_ROCK_PHASE = 8;
static constexpr s16 BIG_ROCK_PARAMS = 100;
static constexpr f32 ROCK_SPAWN_Y = 1000.0f;
static constexpr f32 ROCK_SPREAD = 200.0f;
static constexpr s32 ROCK_DEBRIS = 10;
// His rocks' shadows are drawn fully opaque (vanilla fades them in to 175), so where they'll land reads clearly.
static constexpr s16 FIRST_BONE_PARAMS = 200;
static constexpr f32 ROCK_SHADOW_OPACITY = 255.0f;
// Underground between holes (and the fake-outs) he's twice as quick; the rumble before he surfaces keeps 70%, and his
// pause before attacking from a hole 60%.
static constexpr f32 UNDERGROUND_TIME_SCALE = 0.5f;
static constexpr f32 SURFACING_TIME_SCALE = 0.7f;
static constexpr f32 IDLE_TIME_SCALE = 0.6f;
// BossFd's timers[4] (the hole's glow and rumble) runs this much past the surfacing wait, as in vanilla.
static constexpr s16 HOLE_GLOW_EXTRA = 10;

// His vanilla health is 24; below half he's enraged. A Super Missile knockout takes one more than vanilla's 2, so with
// the Master Sword's beam he goes down in about five.
static constexpr s8 VANILLA_HEALTH = 24;
static constexpr s8 EXTRA_KNOCKOUT_DAMAGE = 1;

// From z_boss_fd.c. He fakes one more hole than vanilla, and each hole he fakes erupts in a pillar of fire once its
// rumble ends.
static constexpr Vec3f HOLES[] = {
    { 0.0f, 90.0f, -243.0f },    { 0.0f, 90.0f, 0.0f },    { 0.0f, 90.0f, 243.0f },
    { -243.0f, 90.0f, -243.0f }, { -243.0f, 90.0f, 0.0f }, { -243.0f, 90.0f, 243.0f },
    { 243.0f, 90.0f, -243.0f },  { 243.0f, 90.0f, 0.0f },  { 243.0f, 90.0f, 243.0f },
};
static constexpr s16 EXTRA_FAKEOUTS = 1;
static constexpr s16 PILLAR_DELAY_AFTER_RUMBLE = 8;
// A pillar burns this long and reaches Samus this far from the hole's centre (his surfacing knocks her back from 120).
static constexpr s16 PILLAR_BURN_FRAMES = 20;
static constexpr s16 PILLAR_FADE_FRAMES = 5;
static constexpr s16 PILLAR_LINGER_FRAMES = 10;
static constexpr f32 PILLAR_RADIUS = 90.0f;
static constexpr f32 PILLAR_HEIGHT = 300.0f;
static constexpr f32 PILLAR_BELOW = 20.0f;
static constexpr f32 PILLAR_SPREAD = 90.0f;
static constexpr s32 PILLAR_FLAMES_PER_FRAME = 2;
static constexpr f32 PILLAR_FLAME_SCALE = 300.0f;
static constexpr u32 PILLAR_DAMAGE = 0x20;
static constexpr f32 PILLAR_KNOCKBACK = 5.0f;
static constexpr f32 PILLAR_LIFT = 8.0f;
// His own fire effects in a pillar would hit her again; near one they're held off with his breath's hit cooldown.
static constexpr f32 PILLAR_GUARD_REACH = 20.0f;
static constexpr s16 BREATH_GUARD_FRAMES = 2;
// Before it erupts, sparks rise from the hole.
static constexpr s32 WARNING_SPARKS_PER_FRAME = 2;
static constexpr f32 WARNING_SPARK_SPREAD = 100.0f;
static constexpr f32 WARNING_SPARK_MIN_RISE = 3.0f;
static constexpr f32 WARNING_SPARK_EXTRA_RISE = 4.0f;
static constexpr f32 WARNING_SPARK_ACCEL = 0.4f;
static constexpr f32 WARNING_SPARK_SCALE = 8.0f;

// Each time he goes under, 75% of the time the first hole he fakes sends up his tail instead of a pillar, and his head
// stays down until it has swept. It leaps out, falls over pointing away from her, then swings a full circle round the
// hole just above the floor: she jumps it or stays out of reach. It's his own body. The last 11 segments are a chain of
// points with momentum and gravity, kept their length apart and bouncing off the floor, each pulled toward a posed
// shape (firmly at the root, loosely at the tip), so it whips, droops and slaps as it moves. The rest of him runs
// straight down into the hole.
static constexpr f32 TAIL_CHANCE = 0.75f;
static constexpr s16 HELD_UNDERGROUND_FRAMES = 2;
static constexpr s32 BODY_SEGMENTS = 18;
static constexpr s32 TAIL_FIRST_SEGMENT = 7;
// His body is drawn from a 100-frame history of where his head was: segment i from 95 - 5i frames back.
static constexpr s32 BODY_HISTORY = 100;
static constexpr s32 FIRST_SEGMENT_SLOT = 95;
static constexpr s32 SEGMENT_SLOT_STEP = 5;
static constexpr s32 MANE_HISTORY = 30;
// One point per segment out of the hole, 5 frames of his vanilla flight apart.
static constexpr s32 TAIL_NODES = BODY_SEGMENTS - TAIL_FIRST_SEGMENT;
static constexpr f32 TAIL_SPACING = 37.5f;
static constexpr f32 TAIL_LENGTH = TAIL_NODES * TAIL_SPACING;
// The posed shape rises from inside the hole, bends over and runs flat just above the floor.
static constexpr f32 ARENA_FLOOR_Y = 100.0f;
static constexpr f32 TAIL_STEM = 20.0f;
static constexpr f32 TAIL_BEND_RADIUS = 60.0f;
static constexpr f32 TAIL_SWEEP_HEIGHT = 25.0f;
static constexpr f32 TAIL_BASE_Y = ARENA_FLOOR_Y + TAIL_SWEEP_HEIGHT - TAIL_STEM - TAIL_BEND_RADIUS;
static constexpr f32 QUARTER_TURN = M_PI / 2.0f;
static constexpr f32 TAIL_FLAT_LENGTH = TAIL_LENGTH - TAIL_STEM - QUARTER_TURN * TAIL_BEND_RADIUS;
static constexpr f32 TAIL_POSE_STEP = 12.0f;
// The chain.
static constexpr f32 TAIL_ROOT_PULL = 0.5f;
static constexpr f32 TAIL_TIP_PULL = 0.07f;
static constexpr f32 TAIL_MOMENTUM = 0.9f;
static constexpr f32 TAIL_GRAVITY = 1.5f;
static constexpr f32 TAIL_HOLE_RADIUS = 60.0f;
static constexpr f32 TAIL_REST_Y = ARENA_FLOOR_Y + 15.0f;
static constexpr f32 TAIL_FLOOR_BOUNCE = 0.35f;
static constexpr f32 TAIL_FLOOR_GRIP = 0.85f;
// The posed shape slithers: a wave runs along it, growing toward the tip.
static constexpr f32 TAIL_WAVE_SPEED = 0.3f;
static constexpr f32 TAIL_WAVE_LENGTHS = 2.0f * M_PI * 1.5f;
static constexpr f32 TAIL_SWEEP_WAVE = 0.2f;
static constexpr f32 TAIL_REST_WAVE = 0.08f;
static constexpr f32 TAIL_WAVE_EASE = 0.04f;
// It leaps out with a kick that eases off, falls over faster and faster under its own weight, and its swing speeds up
// to full then slows to a stop.
static constexpr f32 TAIL_LEAP_RATE = 0.3f;
static constexpr f32 TAIL_LEAP_MIN_RISE = 0.02f;
static constexpr f32 TAIL_LEAP_KICK = 18.0f;
static constexpr f32 TAIL_LEAP_WOBBLE = 4.0f;
static constexpr f32 TAIL_FALL_ACCEL = 0.05f;
static constexpr f32 TAIL_SWEEP_STEP = 0x0A00;
static constexpr f32 TAIL_SWEEP_STEP_ENRAGED = 0x0C00;
static constexpr f32 TAIL_SWEEP_ACCEL = 0x0180;
static constexpr f32 TAIL_MIN_SWEEP_STEP = 0x0200;
static constexpr s32 FULL_TURN = 0x10000;
static constexpr f32 TAIL_RAISE_RATE = QUARTER_TURN / 6.0f;
static constexpr f32 TAIL_RETRACT_RATE = 1.0f / 8.0f;
// Each tail varies: where it lands (±22.5° of straight away from her), its swing speed (±15%), how far round it goes
// (a full turn plus up to 45°), how much it slithers and how hard it leaps.
static constexpr f32 TAIL_AIM_SPREAD = 0x2000;
static constexpr f32 TAIL_SPEED_SPREAD = 0.3f;
static constexpr f32 TAIL_EXTRA_SWEEP = 0x2000;
static constexpr f32 TAIL_MIN_WAVE_SCALE = 0.7f;
static constexpr f32 TAIL_WAVE_SCALE_SPREAD = 0.6f;
static constexpr f32 TAIL_MIN_KICK_SCALE = 0.7f;
static constexpr f32 TAIL_KICK_SCALE_SPREAD = 0.6f;
// It hits her once a swing, for 2 hearts, flinging her along it, unless she's above it where it crosses her.
static constexpr f32 TAIL_HALF_WIDTH = 30.0f;
static constexpr f32 TAIL_THICKNESS = 25.0f;
static constexpr u32 TAIL_DAMAGE = 0x20;
static constexpr f32 TAIL_KNOCKBACK = 10.0f;
static constexpr f32 TAIL_LIFT = 6.0f;
static constexpr s32 TAIL_TIP_SPARKS = 2;

// Out of claw range, instead of breathing fire he sometimes spits his burning rocks onto where she's heading. They're
// his falling rocks, so they land and split as those do.
static constexpr f32 CLAW_RANGE = 200.0f;
static constexpr f32 SPIT_CHANCE = 0.4f;
static constexpr s16 SPIT_ROCKS = 3;
static constexpr s16 SPIT_ROCKS_ENRAGED = 5;
static constexpr s16 SPIT_WINDUP_FRAMES = 14;
static constexpr s16 SPIT_INTERVAL = 10;
static constexpr s16 SPIT_RECOVER_FRAMES = 12;
static constexpr s16 SPIT_FLIGHT_FRAMES = 28;
static constexpr f32 SPIT_LEAD_FRAMES = 14.0f;
static constexpr f32 SPIT_MAX_LEAD = 150.0f;
static constexpr f32 SPIT_SCATTER = 120.0f;
static constexpr s16 SPIT_ROCK_SIZE = 110;
// EnVbBall's scale is its z rotation / 10000, and its bottom is 1700 scale units below its centre.
static constexpr f32 SPIT_ROCK_RADIUS = SPIT_ROCK_SIZE / 10000.0f * 1700.0f;
static constexpr f32 ROCK_GRAVITY = 1.0f;
static constexpr s32 SPIT_EMBERS_PER_FRAME = 2;
static constexpr f32 SPIT_EMBER_SPEED = 3.0f;

// He flies and turns 1.5x as fast as vanilla, so his turns keep their size. Vanilla eases his speed toward its own by
// 0.1 a frame; this eases it the rest of the way.
static constexpr f32 FLY_SPEED_SCALE = 1.5f;
static constexpr f32 FLY_ACCEL = 0.3f;

// While he chases her he rears up, swoops along where she's heading at almost twice his speed, skims the floor and
// climbs away (twice in a row when enraged). His body hits for 2 hearts while swooping, up from 1.
static constexpr s16 SWOOP_FIRST_DELAY = 60;
static constexpr s16 SWOOP_INTERVAL = 90;
static constexpr s16 SWOOP_REAR_FRAMES = 16;
static constexpr s16 SWOOP_REAR_FRAMES_CHAINED = 10;
static constexpr f32 SWOOP_REAR_AHEAD = 100.0f;
static constexpr f32 SWOOP_REAR_RISE = 200.0f;
static constexpr f32 SWOOP_REAR_SPEED = 3.0f;
static constexpr s16 ROAR_FRAMES = 40;
static constexpr s16 MANE_EMBER_EXTRA_FRAMES = 10;
static constexpr f32 SWOOP_SPEED = 14.0f;
static constexpr f32 SWOOP_CLIMB_SPEED = 11.0f;
static constexpr f32 SWOOP_TURN_RATE = 2500.0f;
static constexpr f32 CHASE_TURN_RATE = 900.0f;
static constexpr f32 SWOOP_LEAD_FRAMES = 10.0f;
static constexpr f32 SWOOP_MAX_LEAD = 150.0f;
static constexpr s16 SWOOP_DIVE_FRAMES = 45;
static constexpr f32 SWOOP_PASS_DISTANCE = 60.0f;
static constexpr s16 SWOOP_CLIMB_FRAMES = 20;
static constexpr f32 SWOOP_CLIMB_AHEAD = 400.0f;
static constexpr f32 SWOOP_CLIMB_RISE = 300.0f;
static constexpr u8 SWOOP_BODY_DAMAGE = 0x20;
static constexpr u8 FLIGHT_BODY_DAMAGE = 0x10;

// Enraged, while he flies the hole nearest her rumbles and erupts every few seconds.
static constexpr s16 ERUPTION_FIRST_DELAY = 60;
static constexpr s16 ERUPTION_INTERVAL = 90;
static constexpr s16 ERUPTION_WARNING_FRAMES = 30;
static constexpr s16 QUAKE_SPEED = 0x5000;
static constexpr s16 ERUPTION_QUAKE_FRAMES = 10;

namespace {

struct Pillar {
    Vec3f base;
    s16 delay;
    s16 frames = 0;
    bool hit = false;
};

enum class TailPhase : u8 {
    Waiting,
    Rising,
    Lowering,
    Sweeping,
    Raising,
    Retracting,
};

struct Tail {
    bool active = false;
    TailPhase phase = TailPhase::Waiting;
    Vec3f base = { 0.0f, 0.0f, 0.0f };
    s16 timer = 0;
    f32 rise = 0.0f;
    f32 bend = 0.0f;
    f32 bendSpeed = 0.0f;
    s16 yaw = 0;
    s16 direction = 1;
    s32 sweepLeft = 0;
    f32 sweepSpeed = 0.0f;
    bool hit = false;
    bool bodyLaidOut = false;
    f32 speedScale = 1.0f;
    f32 waveScale = 1.0f;
    f32 wave = 0.0f;
    f32 wavePhase = 0.0f;
    Vec3f node[TAIL_NODES] = {};
    Vec3f prevNode[TAIL_NODES] = {};
    Vec3f lastNode[TAIL_NODES] = {};
};

// What his body history held before the tail took it over, put back once the tail is in.
struct SavedBody {
    Vec3f segmentRot[BODY_HISTORY];
    Vec3f segmentPos[BODY_HISTORY];
    Vec3f centerMane[MANE_HISTORY];
    Vec3f rightMane[MANE_HISTORY];
    Vec3f leftMane[MANE_HISTORY];
};

struct Spit {
    bool active = false;
    s16 rocks = 0;
    s16 rocksLeft = 0;
    s16 timer = 0;
};

enum class SwoopStep : u8 {
    None,
    Rearing,
    Diving,
    Climbing,
};

struct Swoop {
    SwoopStep step = SwoopStep::None;
    s16 timer = 0;
    s16 cooldown = SWOOP_FIRST_DELAY;
    s16 left = 0;
    Vec3f target = { 0.0f, 0.0f, 0.0f };
};

struct FightState {
    BossFd2ActionFunc holeAction = nullptr;
    s16 holeActionState = -1;
    bool exposed = false;
    Spit spit;
    Swoop swoop;
    s16 eruptionTimer = ERUPTION_FIRST_DELAY;
    std::vector<Pillar> pillars;
    Tail tail;
    bool tailThisTime = false;
};

} // namespace

static FightState sFight;

[[nodiscard]] static bool IsActive() {
    return CVAR_PLAYABLE_SAMUS_VALUE && CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_VALUE;
}

[[nodiscard]] static bool IsFighting(const BossFd& volvagia) {
    return (volvagia.introState == BFD_CS_NONE) && (volvagia.work[BFD_ACTION_STATE] < BOSSFD_DEATH_START) &&
           ((s8)volvagia.actor.colChkInfo.health > 0);
}

[[nodiscard]] static bool IsEnraged(const BossFd& volvagia) {
    return (s8)volvagia.actor.colChkInfo.health <= VANILLA_HEALTH / 2;
}

[[nodiscard]] static f32 XZDistance(const Vec3f& a, const Vec3f& b) {
    return std::sqrt(SQ(a.x - b.x) + SQ(a.z - b.z));
}

[[nodiscard]] static Vec3f Ahead(const Actor& actor, f32 distance, f32 rise) {
    return { actor.world.pos.x + Math_SinS(actor.world.rot.y) * distance, actor.world.pos.y + rise,
             actor.world.pos.z + Math_CosS(actor.world.rot.y) * distance };
}

// Where she'll be after this many frames at her current speed, no further than the cap.
[[nodiscard]] static Vec3f LeadSamus(f32 frames, f32 maxLead) {
    const Player& player = *GET_PLAYER(gPlayState);
    const f32 lead = std::min(player.actor.speedXZ * frames, maxLead);
    return Ahead(player.actor, lead, 0.0f);
}

static void DropRockOverSamus(BossFd& volvagia) {
    const Player& player = *GET_PLAYER(gPlayState);
    const f32 x = player.actor.world.pos.x + Rand_CenteredFloat(ROCK_SPREAD);
    const f32 z = player.actor.world.pos.z + Rand_CenteredFloat(ROCK_SPREAD);
    Actor* rock =
        Actor_SpawnAsChild(&gPlayState->actorCtx, &volvagia.actor, gPlayState, ACTOR_EN_VB_BALL, x, ROCK_SPAWN_Y, z, 0,
                           0, static_cast<s16>(Rand_ZeroFloat(50.0f) + 130), BIG_ROCK_PARAMS);
    if (rock == nullptr) {
        return;
    }
    for (s32 i = 0; i < ROCK_DEBRIS; i++) {
        Vec3f velocity = { 0.0f, 0.0f, 0.0f };
        Vec3f accel = { 0.0f, -1.0f, 0.0f };
        Vec3f pos = { rock->world.pos.x + Rand_CenteredFloat(300.0f), rock->world.pos.y + Rand_CenteredFloat(300.0f),
                      rock->world.pos.z + Rand_CenteredFloat(300.0f) };
        BossFd_SpawnDebris(volvagia.effects, &pos, &velocity, &accel, static_cast<s16>(Rand_ZeroFloat(15.0f) + 20));
    }
}

static void UpdateKnockoutDamage(BossFd& volvagia) {
    const bool exposed = volvagia.faceExposed;
    if (exposed && !sFight.exposed && ((s8)volvagia.actor.colChkInfo.health > 2)) {
        volvagia.actor.colChkInfo.health -= EXTRA_KNOCKOUT_DAMAGE;
    }
    sFight.exposed = exposed;
}

static void SparkFromHole(BossFd& volvagia, const Vec3f& base) {
    for (s32 i = 0; i < WARNING_SPARKS_PER_FRAME; i++) {
        Vec3f pos = { base.x + Rand_CenteredFloat(WARNING_SPARK_SPREAD), base.y,
                      base.z + Rand_CenteredFloat(WARNING_SPARK_SPREAD) };
        Vec3f velocity = { 0.0f, WARNING_SPARK_MIN_RISE + Rand_ZeroFloat(WARNING_SPARK_EXTRA_RISE), 0.0f };
        Vec3f accel = { 0.0f, WARNING_SPARK_ACCEL, 0.0f };
        BossFd_SpawnEmber(volvagia.effects, &pos, &velocity, &accel, WARNING_SPARK_SCALE + Rand_ZeroFloat(2.0f));
    }
}

static void SetSamusBurning(Player& player) {
    if (player.bodyIsBurning) {
        return;
    }
    for (s32 i = 0; i < ARRAY_COUNT(player.bodyFlameTimers); i++) {
        player.bodyFlameTimers[i] = static_cast<u8>(Rand_S16Offset(0, 200));
    }
    player.bodyIsBurning = true;
}

static void BurnPillar(BossFd& volvagia, Pillar& pillar, PlayState* play) {
    const s16 alpha = std::min<s16>(255, (PILLAR_BURN_FRAMES - pillar.frames) * (255 / PILLAR_FADE_FRAMES));
    for (s32 i = 0; i < PILLAR_FLAMES_PER_FRAME; i++) {
        Vec3f pos = { pillar.base.x + Rand_CenteredFloat(PILLAR_SPREAD), pillar.base.y,
                      pillar.base.z + Rand_CenteredFloat(PILLAR_SPREAD) };
        Vec3f velocity = { 0.0f, 0.0f, 0.0f };
        Vec3f accel = { 0.0f, 0.0f, 0.0f };
        BossFd_SpawnFireBreath(volvagia.effects, &pos, &velocity, &accel, PILLAR_FLAME_SCALE, alpha, 0);
    }

    Player& player = *GET_PLAYER(play);
    const Vec3f& samus = player.actor.world.pos;
    if (pillar.hit || (XZDistance(samus, pillar.base) >= PILLAR_RADIUS) || (samus.y < pillar.base.y - PILLAR_BELOW) ||
        (samus.y > pillar.base.y + PILLAR_HEIGHT)) {
        return;
    }
    pillar.hit = true;
    Vec3f base = pillar.base;
    Vec3f samusPos = samus;
    Actor_SetPlayerKnockbackLarge(play, nullptr, PILLAR_KNOCKBACK, Math_Vec3f_Yaw(&base, &samusPos), PILLAR_LIFT,
                                  PILLAR_DAMAGE);
    SetSamusBurning(player);
}

static void UpdatePillars(BossFd& volvagia, PlayState* play) {
    const Vec3f& samus = GET_PLAYER(play)->actor.world.pos;
    std::erase_if(sFight.pillars, [&](Pillar& pillar) {
        if (pillar.delay > 0) {
            SparkFromHole(volvagia, pillar.base);
            if (--pillar.delay == 0) {
                SoundSource_PlaySfxAtFixedWorldPos(play, &pillar.base, PILLAR_BURN_FRAMES, NA_SE_EN_VALVAISA_FIRE);
                Actor_RequestQuakeWithSpeed(play, 1, ERUPTION_QUAKE_FRAMES, QUAKE_SPEED);
            }
            return false;
        }
        if (pillar.frames < PILLAR_BURN_FRAMES) {
            BurnPillar(volvagia, pillar, play);
        }
        if (XZDistance(samus, pillar.base) < PILLAR_RADIUS + PILLAR_GUARD_REACH) {
            volvagia.timers[3] = std::max(volvagia.timers[3], BREATH_GUARD_FRAMES);
        }
        return ++pillar.frames >= PILLAR_BURN_FRAMES + PILLAR_LINGER_FRAMES;
    });
}

[[nodiscard]] static Vec3f HoleNearestSamus() {
    const Vec3f& samus = GET_PLAYER(gPlayState)->actor.world.pos;
    return *std::min_element(std::begin(HOLES), std::end(HOLES), [&](const Vec3f& a, const Vec3f& b) {
        return XZDistance(a, samus) < XZDistance(b, samus);
    });
}

static void UpdateEruptions(BossFd& volvagia, PlayState* play) {
    const s16 state = volvagia.work[BFD_ACTION_STATE];
    const bool flying =
        (volvagia.actionFunc == BossFd_Fly) && ((state == BOSSFD_FLY_MAIN) || (state == BOSSFD_FLY_CHASE) ||
                                                (state == BOSSFD_FLY_CEILING) || (state == BOSSFD_DROP_ROCKS));
    if (!flying || !IsEnraged(volvagia)) {
        sFight.eruptionTimer = ERUPTION_FIRST_DELAY;
        return;
    }
    if (--sFight.eruptionTimer > 0) {
        return;
    }
    sFight.eruptionTimer = ERUPTION_INTERVAL;
    Pillar pillar = { HoleNearestSamus(), ERUPTION_WARNING_FRAMES };
    Actor_RequestQuakeWithSpeed(play, 1, ERUPTION_WARNING_FRAMES, QUAKE_SPEED);
    SoundSource_PlaySfxAtFixedWorldPos(play, &pillar.base, ERUPTION_WARNING_FRAMES, NA_SE_EN_VALVAISA_APPEAR);
    sFight.pillars.push_back(pillar);
}

static void SpeedUpFlight(BossFd& volvagia) {
    const s16 state = volvagia.work[BFD_ACTION_STATE];
    const bool flying = (volvagia.actionFunc == BossFd_Fly) &&
                        ((state == BOSSFD_FLY_MAIN) || (state == BOSSFD_FLY_HOLE) || (state == BOSSFD_FLY_CHASE) ||
                         (state == BOSSFD_FLY_CEILING) || (state == BOSSFD_DROP_ROCKS));
    if (!flying) {
        return;
    }
    Math_ApproachF(&volvagia.actor.speedXZ, volvagia.fwork[BFD_FLY_SPEED] * FLY_SPEED_SCALE, 1.0f, FLY_ACCEL);
    volvagia.fwork[BFD_TURN_RATE] = volvagia.fwork[BFD_TURN_RATE_MAX] * FLY_SPEED_SCALE;
}

static void SetBodyDamage(BossFd& volvagia, u8 damage) {
    for (s32 i = 0; i < volvagia.collider.count; i++) {
        volvagia.collider.elements[i].info.toucher.damage = damage;
    }
}

static void Rear(BossFd& volvagia, s16 frames) {
    Swoop& swoop = sFight.swoop;
    swoop.step = SwoopStep::Rearing;
    swoop.timer = frames;
    swoop.target = Ahead(volvagia.actor, SWOOP_REAR_AHEAD, SWOOP_REAR_RISE);
    volvagia.work[BFD_ROAR_TIMER] = ROAR_FRAMES;
    volvagia.work[BFD_MANE_EMBERS_TIMER] = frames + MANE_EMBER_EXTRA_FRAMES;
}

static void Dive(BossFd& volvagia) {
    Swoop& swoop = sFight.swoop;
    swoop.step = SwoopStep::Diving;
    swoop.timer = SWOOP_DIVE_FRAMES;
    swoop.target = LeadSamus(SWOOP_LEAD_FRAMES, SWOOP_MAX_LEAD);
    volvagia.fwork[BFD_TURN_RATE_MAX] = SWOOP_TURN_RATE;
    SetBodyDamage(volvagia, SWOOP_BODY_DAMAGE);
}

static void Climb(BossFd& volvagia) {
    Swoop& swoop = sFight.swoop;
    swoop.step = SwoopStep::Climbing;
    swoop.timer = SWOOP_CLIMB_FRAMES;
    swoop.target = Ahead(volvagia.actor, SWOOP_CLIMB_AHEAD, SWOOP_CLIMB_RISE);
}

static void EndSwoop(BossFd& volvagia, bool stillChasing) {
    sFight.swoop.step = SwoopStep::None;
    SetBodyDamage(volvagia, FLIGHT_BODY_DAMAGE);
    volvagia.actor.speedXZ = std::min(volvagia.actor.speedXZ, volvagia.fwork[BFD_FLY_SPEED] * FLY_SPEED_SCALE);
    if (stillChasing) {
        volvagia.fwork[BFD_TURN_RATE_MAX] = CHASE_TURN_RATE;
    }
}

static void UpdateSwoop(BossFd& volvagia) {
    Swoop& swoop = sFight.swoop;
    const bool chasing = (volvagia.actionFunc == BossFd_Fly) && (volvagia.work[BFD_ACTION_STATE] == BOSSFD_FLY_CHASE);
    if (!chasing) {
        if (swoop.step != SwoopStep::None) {
            EndSwoop(volvagia, false);
        }
        swoop.cooldown = SWOOP_FIRST_DELAY;
        return;
    }

    switch (swoop.step) {
        case SwoopStep::None:
            if (--swoop.cooldown <= 0) {
                swoop.left = IsEnraged(volvagia) ? 2 : 1;
                Rear(volvagia, SWOOP_REAR_FRAMES);
            }
            return;
        case SwoopStep::Rearing:
            volvagia.actor.speedXZ = std::min(volvagia.actor.speedXZ, SWOOP_REAR_SPEED);
            if (--swoop.timer <= 0) {
                Dive(volvagia);
            }
            break;
        case SwoopStep::Diving:
            volvagia.actor.speedXZ = SWOOP_SPEED;
            if ((--swoop.timer <= 0) || (XZDistance(volvagia.actor.world.pos, swoop.target) < SWOOP_PASS_DISTANCE)) {
                Climb(volvagia);
            }
            break;
        case SwoopStep::Climbing:
            volvagia.actor.speedXZ = SWOOP_CLIMB_SPEED;
            if (--swoop.timer <= 0) {
                if (--swoop.left > 0) {
                    Rear(volvagia, SWOOP_REAR_FRAMES_CHAINED);
                } else {
                    EndSwoop(volvagia, true);
                    swoop.cooldown = SWOOP_INTERVAL;
                    return;
                }
            }
            break;
    }
    volvagia.targetPosition = swoop.target;
}

namespace {

struct TailPoint {
    Vec3f pos;
    f32 yaw;
    f32 pitch;
};

} // namespace

[[nodiscard]] static TailPoint Facing(const Vec3f& pos, const Vec3f& toward, f32 fallbackYaw) {
    const f32 length = std::sqrt(SQ(toward.x) + SQ(toward.y) + SQ(toward.z));
    if (length < 0.001f) {
        return { pos, fallbackYaw, -QUARTER_TURN };
    }
    const f32 flat = std::sqrt(SQ(toward.x) + SQ(toward.z));
    const f32 yaw = (flat > 0.01f * length) ? std::atan2(toward.x, toward.z) : fallbackYaw;
    return { pos, yaw, std::asin(std::clamp(toward.y / length, -1.0f, 1.0f)) };
}

[[nodiscard]] static f32 TailYaw(const Tail& tail) {
    return tail.yaw * (M_PI / 0x8000);
}

// The point this far along the posed tail from the root, facing back down it as his segments face toward his head.
[[nodiscard]] static TailPoint TailPoseAt(const Tail& tail, f32 along) {
    const f32 yaw = TailYaw(tail);
    const Vec3f out = { std::sin(yaw), 0.0f, std::cos(yaw) };
    Vec3f pos = { tail.base.x, tail.base.y - (1.0f - tail.rise) * TAIL_LENGTH, tail.base.z };
    Vec3f dir = { 0.0f, 1.0f, 0.0f };
    if (along < TAIL_STEM) {
        pos.y += along;
    } else {
        const f32 angle = std::min(along - TAIL_STEM, tail.bend * TAIL_BEND_RADIUS) / TAIL_BEND_RADIUS;
        const f32 outward = TAIL_BEND_RADIUS * (1.0f - std::cos(angle));
        pos = { pos.x + out.x * outward, pos.y + TAIL_STEM + TAIL_BEND_RADIUS * std::sin(angle),
                pos.z + out.z * outward };
        dir = { out.x * std::sin(angle), std::cos(angle), out.z * std::sin(angle) };
        const f32 rest = along - TAIL_STEM - angle * TAIL_BEND_RADIUS;
        const f32 lift = QUARTER_TURN - angle;
        for (f32 done = 0.0f; done < rest;) {
            const f32 step = std::min(TAIL_POSE_STEP, rest - done);
            const f32 x = std::min((done + step * 0.5f) / TAIL_FLAT_LENGTH, 1.0f);
            const f32 heading = yaw + tail.wave * x * std::sin(tail.wavePhase - x * TAIL_WAVE_LENGTHS);
            dir = { std::cos(lift) * std::sin(heading), std::sin(lift), std::cos(lift) * std::cos(heading) };
            pos = { pos.x + dir.x * step, pos.y + dir.y * step, pos.z + dir.z * step };
            done += step;
        }
    }
    return Facing(pos, { -dir.x, -dir.y, -dir.z }, static_cast<f32>(yaw + M_PI));
}

[[nodiscard]] static bool TailHoldsHeadDown() {
    const Tail& tail = sFight.tail;
    return tail.active && (tail.phase != TailPhase::Raising) && (tail.phase != TailPhase::Retracting);
}

static SavedBody sSavedBody;

static void SaveBody(const BossFd& volvagia) {
    std::copy(std::begin(volvagia.bodySegsRot), std::end(volvagia.bodySegsRot), sSavedBody.segmentRot);
    std::copy(std::begin(volvagia.bodySegsPos), std::end(volvagia.bodySegsPos), sSavedBody.segmentPos);
    std::copy(std::begin(volvagia.centerMane.pos), std::end(volvagia.centerMane.pos), sSavedBody.centerMane);
    std::copy(std::begin(volvagia.rightMane.pos), std::end(volvagia.rightMane.pos), sSavedBody.rightMane);
    std::copy(std::begin(volvagia.leftMane.pos), std::end(volvagia.leftMane.pos), sSavedBody.leftMane);
}

static void RestoreBody(BossFd& volvagia) {
    std::copy(std::begin(sSavedBody.segmentRot), std::end(sSavedBody.segmentRot), volvagia.bodySegsRot);
    std::copy(std::begin(sSavedBody.segmentPos), std::end(sSavedBody.segmentPos), volvagia.bodySegsPos);
    std::copy(std::begin(sSavedBody.centerMane), std::end(sSavedBody.centerMane), volvagia.centerMane.pos);
    std::copy(std::begin(sSavedBody.rightMane), std::end(sSavedBody.rightMane), volvagia.rightMane.pos);
    std::copy(std::begin(sSavedBody.leftMane), std::end(sSavedBody.leftMane), volvagia.leftMane.pos);
}

// Lays his body history along the chain, so his own body code draws it there. Segments ahead of the chain, his head
// and his mane go straight down into the hole.
static void LayBodyAlongTail(BossFd& volvagia) {
    const Tail& tail = sFight.tail;
    const s32 lead = volvagia.work[BFD_LEAD_BODY_SEG];
    for (s32 i = -1; i < BODY_SEGMENTS; i++) {
        const s32 slot = (i < 0) ? lead : (lead + FIRST_SEGMENT_SLOT - i * SEGMENT_SLOT_STEP) % BODY_HISTORY;
        const s32 node = i - TAIL_FIRST_SEGMENT;
        TailPoint point;
        if (node > 0) {
            const Vec3f& pos = tail.node[node];
            const Vec3f& before = tail.node[node - 1];
            point = Facing(pos, { before.x - pos.x, before.y - pos.y, before.z - pos.z },
                           static_cast<f32>(TailYaw(tail) + M_PI));
        } else {
            point = TailPoseAt(tail, node * TAIL_SPACING);
        }
        volvagia.bodySegsPos[slot] = point.pos;
        volvagia.bodySegsRot[slot] = { point.pitch, point.yaw, 0.0f };
    }
    const Vec3f head = volvagia.bodySegsPos[lead];
    std::fill(std::begin(volvagia.centerMane.pos), std::end(volvagia.centerMane.pos), head);
    std::fill(std::begin(volvagia.rightMane.pos), std::end(volvagia.rightMane.pos), head);
    std::fill(std::begin(volvagia.leftMane.pos), std::end(volvagia.leftMane.pos), head);
}

static void EndTail(BossFd& volvagia) {
    if (sFight.tail.bodyLaidOut) {
        RestoreBody(volvagia);
    }
    sFight.tail = {};
}

static void StartTail(const Vec3f& hole, s16 delay) {
    Tail& tail = sFight.tail;
    tail = {};
    tail.active = true;
    tail.base = { hole.x, TAIL_BASE_Y, hole.z };
    tail.timer = delay;
}

static void PullTailIn(Tail& tail) {
    switch (tail.phase) {
        case TailPhase::Waiting:
            tail = {};
            break;
        case TailPhase::Rising:
            tail.phase = TailPhase::Retracting;
            break;
        case TailPhase::Lowering:
        case TailPhase::Sweeping:
            tail.phase = TailPhase::Raising;
            break;
        default:
            break;
    }
}

static void Leap(BossFd& volvagia, Tail& tail, PlayState* play) {
    tail.phase = TailPhase::Rising;
    SaveBody(volvagia);
    tail.bodyLaidOut = true;
    Vec3f samus = GET_PLAYER(play)->actor.world.pos;
    tail.yaw = static_cast<s16>(Math_Vec3f_Yaw(&tail.base, &samus) + 0x8000 +
                                static_cast<s32>(Rand_CenteredFloat(TAIL_AIM_SPREAD)));
    tail.direction = static_cast<s16>((Rand_ZeroOne() < 0.5f) ? 1 : -1);
    tail.speedScale = 1.0f + Rand_CenteredFloat(TAIL_SPEED_SPREAD);
    tail.waveScale = TAIL_MIN_WAVE_SCALE + Rand_ZeroFloat(TAIL_WAVE_SCALE_SPREAD);
    tail.wavePhase = Rand_ZeroFloat(2.0f * M_PI);
    const f32 kick = TAIL_LEAP_KICK * (TAIL_MIN_KICK_SCALE + Rand_ZeroFloat(TAIL_KICK_SCALE_SPREAD));
    const Vec3f wobble = { Rand_CenteredFloat(TAIL_LEAP_WOBBLE), 0.0f, Rand_CenteredFloat(TAIL_LEAP_WOBBLE) };
    for (s32 i = 0; i < TAIL_NODES; i++) {
        const Vec3f pos = TailPoseAt(tail, i * TAIL_SPACING).pos;
        const f32 share = static_cast<f32>(i) / (TAIL_NODES - 1);
        tail.node[i] = pos;
        tail.lastNode[i] = pos;
        tail.prevNode[i] = { pos.x - wobble.x * share, pos.y - kick, pos.z - wobble.z * share };
    }
    Audio_PlaySfxGeneral(NA_SE_EN_VALVAISA_ROAR, &volvagia.actor.projectedPos, 4, &gSfxDefaultFreqAndVolScale,
                         &gSfxDefaultFreqAndVolScale, &gSfxDefaultReverb);
}

// Each point carries on with most of its motion, falls, is pulled toward its place in the posed shape, is kept its
// length from the point before it, and bounces off the floor outside the hole.
static void SimulateTail(Tail& tail) {
    tail.node[0] = tail.prevNode[0] = TailPoseAt(tail, 0.0f).pos;
    for (s32 i = 1; i < TAIL_NODES; i++) {
        Vec3f& pos = tail.node[i];
        Vec3f& prev = tail.prevNode[i];
        const Vec3f target = TailPoseAt(tail, i * TAIL_SPACING).pos;
        const f32 pull = TAIL_ROOT_PULL + (TAIL_TIP_PULL - TAIL_ROOT_PULL) * (i - 1) / (TAIL_NODES - 2);
        const Vec3f velocity = { (pos.x - prev.x) * TAIL_MOMENTUM, (pos.y - prev.y) * TAIL_MOMENTUM,
                                 (pos.z - prev.z) * TAIL_MOMENTUM };
        prev = pos;
        pos = { pos.x + velocity.x + (target.x - pos.x) * pull,
                pos.y + velocity.y + (target.y - pos.y) * pull - TAIL_GRAVITY,
                pos.z + velocity.z + (target.z - pos.z) * pull };

        const Vec3f& before = tail.node[i - 1];
        const Vec3f link = { pos.x - before.x, pos.y - before.y, pos.z - before.z };
        const f32 length = std::sqrt(SQ(link.x) + SQ(link.y) + SQ(link.z));
        if (length > 0.001f) {
            const f32 scale = TAIL_SPACING / length;
            pos = { before.x + link.x * scale, before.y + link.y * scale, before.z + link.z * scale };
        }

        if ((pos.y < TAIL_REST_Y) && (XZDistance(pos, tail.base) > TAIL_HOLE_RADIUS)) {
            const f32 fall = pos.y - prev.y;
            pos.y = TAIL_REST_Y;
            prev.y = pos.y + fall * TAIL_FLOOR_BOUNCE;
            prev.x = pos.x - (pos.x - prev.x) * TAIL_FLOOR_GRIP;
            prev.z = pos.z - (pos.z - prev.z) * TAIL_FLOOR_GRIP;
        }
    }
}

// Where the chain crosses this distance from the hole, if it reaches it (or its tip comes within half its width).
[[nodiscard]] static bool TailCrossing(const Vec3f* nodes, const Vec3f& base, f32 distance, Vec3f& crossing) {
    s32 farthest = 0;
    for (s32 i = 1; i < TAIL_NODES; i++) {
        const f32 from = XZDistance(nodes[i - 1], base);
        const f32 to = XZDistance(nodes[i], base);
        if (to > XZDistance(nodes[farthest], base)) {
            farthest = i;
        }
        if ((distance - from) * (distance - to) > 0.0f) {
            continue;
        }
        const f32 t = (std::fabs(to - from) > 0.001f) ? (distance - from) / (to - from) : 0.0f;
        crossing = { nodes[i - 1].x + (nodes[i].x - nodes[i - 1].x) * t,
                     nodes[i - 1].y + (nodes[i].y - nodes[i - 1].y) * t,
                     nodes[i - 1].z + (nodes[i].z - nodes[i - 1].z) * t };
        return true;
    }
    crossing = nodes[farthest];
    return distance < XZDistance(crossing, base) + TAIL_HALF_WIDTH;
}

static void SwipeSamus(Tail& tail, PlayState* play) {
    Player& player = *GET_PLAYER(play);
    Vec3f samus = player.actor.world.pos;
    const f32 distance = XZDistance(samus, tail.base);
    Vec3f now;
    Vec3f before;
    if (tail.hit || !TailCrossing(tail.node, tail.base, distance, now) ||
        !TailCrossing(tail.lastNode, tail.base, distance, before) || (samus.y > now.y + TAIL_THICKNESS)) {
        return;
    }
    const s16 toSamus = Math_Vec3f_Yaw(&tail.base, &samus);
    const s16 from = Math_Vec3f_Yaw(&tail.base, &before);
    const s16 swept = static_cast<s16>((Math_Vec3f_Yaw(&tail.base, &now) - from) * tail.direction);
    const s16 toward = static_cast<s16>((toSamus - from) * tail.direction);
    const s16 tolerance =
        static_cast<s16>(std::atan2(TAIL_HALF_WIDTH, std::max(distance, TAIL_HALF_WIDTH)) * (0x8000 / M_PI));
    if ((toward < std::min<s16>(0, swept) - tolerance) || (toward > std::max<s16>(0, swept) + tolerance)) {
        return;
    }
    tail.hit = true;
    Actor_SetPlayerKnockbackLarge(play, nullptr, TAIL_KNOCKBACK, static_cast<s16>(toSamus + tail.direction * 0x4000),
                                  TAIL_LIFT, TAIL_DAMAGE);
}

static void SparkAtTip(BossFd& volvagia, const Tail& tail) {
    const Vec3f& tip = tail.node[TAIL_NODES - 1];
    for (s32 i = 0; i < TAIL_TIP_SPARKS; i++) {
        Vec3f pos = { tip.x, ARENA_FLOOR_Y, tip.z };
        Vec3f velocity = { Rand_CenteredFloat(WARNING_SPARK_EXTRA_RISE), WARNING_SPARK_MIN_RISE,
                           Rand_CenteredFloat(WARNING_SPARK_EXTRA_RISE) };
        Vec3f accel = { 0.0f, WARNING_SPARK_ACCEL, 0.0f };
        BossFd_SpawnEmber(volvagia.effects, &pos, &velocity, &accel, WARNING_SPARK_SCALE);
    }
}

static void UpdateTail(BossFd& volvagia, PlayState* play) {
    Tail& tail = sFight.tail;
    if (!tail.active) {
        return;
    }
    if (volvagia.actionFunc != BossFd_Wait) {
        EndTail(volvagia);
        return;
    }
    if (volvagia.faceExposed) {
        PullTailIn(tail);
        if (!tail.active) {
            return;
        }
    }

    bool swinging = false;
    switch (tail.phase) {
        case TailPhase::Waiting:
            SparkFromHole(volvagia, tail.base);
            if (--tail.timer > 0) {
                return;
            }
            Leap(volvagia, tail, play);
            break;
        case TailPhase::Rising:
            tail.rise = std::min(1.0f, tail.rise + (1.0f - tail.rise) * TAIL_LEAP_RATE + TAIL_LEAP_MIN_RISE);
            if (tail.rise >= 1.0f) {
                tail.phase = TailPhase::Lowering;
                tail.bendSpeed = 0.0f;
            }
            break;
        case TailPhase::Lowering:
            tail.bendSpeed += TAIL_FALL_ACCEL;
            tail.bend = std::min(QUARTER_TURN, tail.bend + tail.bendSpeed);
            if (tail.bend >= QUARTER_TURN) {
                tail.phase = TailPhase::Sweeping;
                tail.sweepLeft = FULL_TURN + static_cast<s32>(Rand_ZeroFloat(TAIL_EXTRA_SWEEP));
                tail.sweepSpeed = TAIL_MIN_SWEEP_STEP;
                Actor_RequestQuakeWithSpeed(play, 1, ERUPTION_QUAKE_FRAMES, QUAKE_SPEED);
                Audio_PlaySfxGeneral(NA_SE_EN_VALVAISA_SW_NAIL, &volvagia.actor.projectedPos, 4,
                                     &gSfxDefaultFreqAndVolScale, &gSfxDefaultFreqAndVolScale, &gSfxDefaultReverb);
            }
            break;
        case TailPhase::Sweeping: {
            const f32 top = (IsEnraged(volvagia) ? TAIL_SWEEP_STEP_ENRAGED : TAIL_SWEEP_STEP) * tail.speedScale;
            const f32 braking = SQ(tail.sweepSpeed) / (2.0f * TAIL_SWEEP_ACCEL);
            tail.sweepSpeed = (tail.sweepLeft <= braking)
                                  ? std::max(TAIL_MIN_SWEEP_STEP, tail.sweepSpeed - TAIL_SWEEP_ACCEL)
                                  : std::min(top, tail.sweepSpeed + TAIL_SWEEP_ACCEL);
            const s16 step = static_cast<s16>(tail.sweepSpeed);
            tail.yaw = static_cast<s16>(tail.yaw + tail.direction * step);
            tail.sweepLeft -= step;
            swinging = true;
            if (tail.sweepLeft <= 0) {
                tail.phase = TailPhase::Raising;
            }
            break;
        }
        case TailPhase::Raising:
            tail.bend = std::max(0.0f, tail.bend - TAIL_RAISE_RATE);
            if (tail.bend <= 0.0f) {
                tail.phase = TailPhase::Retracting;
            }
            break;
        case TailPhase::Retracting:
            tail.bend = std::max(0.0f, tail.bend - TAIL_RAISE_RATE);
            tail.rise = std::max(0.0f, tail.rise - TAIL_RETRACT_RATE);
            if (tail.rise <= 0.0f) {
                EndTail(volvagia);
                return;
            }
            break;
    }

    tail.wavePhase += TAIL_WAVE_SPEED;
    Math_ApproachF(&tail.wave, (swinging ? TAIL_SWEEP_WAVE : TAIL_REST_WAVE) * tail.waveScale, 1.0f, TAIL_WAVE_EASE);
    std::copy(std::begin(tail.node), std::end(tail.node), tail.lastNode);
    SimulateTail(tail);
    if (swinging) {
        SwipeSamus(tail, play);
        SparkAtTip(volvagia, tail);
    }
    LayBodyAlongTail(volvagia);
}

// While he waits underground his own draw skips his body, so it's drawn here, laid out along the tail.
static void DrawTail(void* actorPtr) {
    BossFd& volvagia = *static_cast<BossFd*>(actorPtr);
    if (!sFight.tail.bodyLaidOut || (volvagia.actionFunc != BossFd_Wait)) {
        return;
    }
    Gfx_SetupDL_25Opa(gPlayState->state.gfxCtx);
    BossFd_DrawBody(gPlayState, &volvagia);
}

static void UpdateVolvagia(void* actorPtr) {
    BossFd& volvagia = *static_cast<BossFd*>(actorPtr);
    if (!IsFighting(volvagia)) {
        if (sFight.swoop.step != SwoopStep::None) {
            EndSwoop(volvagia, false);
        }
        sFight.pillars.clear();
        EndTail(volvagia);
        return;
    }
    const s16 rockTimer = volvagia.work[BFD_ROCK_TIMER];
    if ((rockTimer != 0) && ((rockTimer % ROCK_INTERVAL) == EXTRA_ROCK_PHASE)) {
        DropRockOverSamus(volvagia);
    }
    UpdateKnockoutDamage(volvagia);
    SpeedUpFlight(volvagia);
    UpdateSwoop(volvagia);
    UpdateEruptions(volvagia, gPlayState);
    UpdatePillars(volvagia, gPlayState);
    UpdateTail(volvagia, gPlayState);
}

[[nodiscard]] static s16 Scaled(s16 frames, f32 scale) {
    return std::max<s16>(1, static_cast<s16>(std::ceil(frames * scale)));
}

static void ScaleTimer(s16& timer, f32 scale) {
    if (timer > 1) {
        timer = Scaled(timer, scale);
    }
}

static void OnHoleActionEntered(BossFd2& fd2, BossFd& volvagia, bool newAction) {
    if (fd2.actionFunc == BossFd2_Emerge) {
        if (fd2.work[FD2_ACTION_STATE] == 0) {
            if (newAction) {
                fd2.work[FD2_FAKEOUT_COUNT] += EXTRA_FAKEOUTS;
                sFight.tailThisTime = Rand_ZeroOne() < TAIL_CHANCE;
            }
            ScaleTimer(fd2.timers[0], UNDERGROUND_TIME_SCALE);
        } else if (fd2.work[FD2_ACTION_STATE] == 1) {
            ScaleTimer(fd2.timers[0], SURFACING_TIME_SCALE);
            volvagia.timers[4] = fd2.timers[0] + HOLE_GLOW_EXTRA;
            if (fd2.work[FD2_FAKEOUT_COUNT] != 0) {
                const Vec3f base = { fd2.actor.world.pos.x, HOLES[0].y, fd2.actor.world.pos.z };
                const s16 delay = static_cast<s16>(fd2.timers[0] + PILLAR_DELAY_AFTER_RUMBLE);
                if (sFight.tailThisTime && !sFight.tail.active) {
                    sFight.tailThisTime = false;
                    StartTail(base, delay);
                } else {
                    sFight.pillars.push_back({ base, delay });
                }
            }
        }
    } else if ((fd2.actionFunc == BossFd2_Burrow) && (fd2.work[FD2_ACTION_STATE] == 1)) {
        ScaleTimer(fd2.timers[0], UNDERGROUND_TIME_SCALE);
    } else if ((fd2.actionFunc == BossFd2_Idle) && newAction) {
        ScaleTimer(fd2.timers[0], IDLE_TIME_SCALE);
    }
}

static void SpitRock(BossFd2& fd2, BossFd& volvagia, PlayState* play, bool aimed) {
    Vec3f target = LeadSamus(SPIT_LEAD_FRAMES, SPIT_MAX_LEAD);
    target.y = GET_PLAYER(play)->actor.floorHeight + SPIT_ROCK_RADIUS;
    if (!aimed) {
        target.x += Rand_CenteredFloat(SPIT_SCATTER);
        target.z += Rand_CenteredFloat(SPIT_SCATTER);
    }
    const Vec3f start = fd2.headPos;
    Actor* rock = Actor_SpawnAsChild(&play->actorCtx, &volvagia.actor, play, ACTOR_EN_VB_BALL, start.x, start.y,
                                     start.z, 0, 0, SPIT_ROCK_SIZE, BIG_ROCK_PARAMS);
    if (rock == nullptr) {
        return;
    }
    // EnVbBall falls 1 faster each frame before it moves, so this lands it on the target after the flight.
    constexpr f32 frames = SPIT_FLIGHT_FRAMES;
    rock->velocity = { (target.x - start.x) / frames,
                       (target.y - start.y) / frames + ROCK_GRAVITY * (frames + 1.0f) / 2.0f,
                       (target.z - start.z) / frames };
    Audio_PlayActorSound2(&fd2.actor, NA_SE_EN_VALVAISA_ROCK);
}

static void GlowMouth(BossFd2& fd2, BossFd& volvagia) {
    for (s32 i = 0; i < SPIT_EMBERS_PER_FRAME; i++) {
        Vec3f velocity = { Rand_CenteredFloat(SPIT_EMBER_SPEED), Rand_ZeroFloat(SPIT_EMBER_SPEED),
                           Rand_CenteredFloat(SPIT_EMBER_SPEED) };
        Vec3f accel = { 0.0f, WARNING_SPARK_ACCEL, 0.0f };
        BossFd_SpawnEmber(volvagia.effects, &fd2.headPos, &velocity, &accel,
                          WARNING_SPARK_SCALE + Rand_ZeroFloat(2.0f));
    }
}

static void UpdateSpit(BossFd2& fd2, BossFd& volvagia, PlayState* play) {
    Spit& spit = sFight.spit;
    if (fd2.actionFunc != BossFd2_Idle) {
        spit = {};
        return;
    }
    if (!spit.active) {
        if ((fd2.timers[0] != 0) || (fd2.actor.xzDistToPlayer < CLAW_RANGE) || (Rand_ZeroOne() >= SPIT_CHANCE)) {
            return;
        }
        const s16 rocks = IsEnraged(volvagia) ? SPIT_ROCKS_ENRAGED : SPIT_ROCKS;
        spit = { true, rocks, rocks, SPIT_WINDUP_FRAMES };
        Audio_PlayActorSound2(&fd2.actor, NA_SE_EN_VALVAISA_ROAR);
    }

    // Held in his idle so he keeps turning to her instead of attacking.
    fd2.timers[0] = 1;
    if (spit.rocksLeft > 0) {
        fd2.work[FD2_SCREAM_TIMER] = 2;
        GlowMouth(fd2, volvagia);
    }
    if (--spit.timer > 0) {
        return;
    }
    if (spit.rocksLeft == 0) {
        spit = {};
        BossFd2_SetupBurrow(&fd2, play);
        return;
    }
    SpitRock(fd2, volvagia, play, spit.rocksLeft == spit.rocks);
    spit.rocksLeft--;
    spit.timer = (spit.rocksLeft > 0) ? SPIT_INTERVAL : SPIT_RECOVER_FRAMES;
}

static void UpdateHoleVolvagia(void* actorPtr) {
    BossFd2& fd2 = *static_cast<BossFd2*>(actorPtr);
    const bool newAction = fd2.actionFunc != sFight.holeAction;
    const bool entered = newAction || (fd2.work[FD2_ACTION_STATE] != sFight.holeActionState);
    sFight.holeAction = fd2.actionFunc;
    sFight.holeActionState = fd2.work[FD2_ACTION_STATE];
    BossFd* volvagia = reinterpret_cast<BossFd*>(fd2.actor.parent);
    if ((volvagia == nullptr) || !IsFighting(*volvagia)) {
        sFight.spit = {};
        return;
    }
    if (entered) {
        OnHoleActionEntered(fd2, *volvagia, newAction);
    }
    if ((fd2.actionFunc == BossFd2_Emerge) && (fd2.work[FD2_ACTION_STATE] == 0) && TailHoldsHeadDown()) {
        fd2.timers[0] = std::max(fd2.timers[0], HELD_UNDERGROUND_FRAMES);
    }
    UpdateSpit(fd2, *volvagia, gPlayState);
}

static void DarkenRockShadow(void* actorPtr) {
    EnVbBall& rock = *static_cast<EnVbBall*>(actorPtr);
    if (rock.actor.params < FIRST_BONE_PARAMS) {
        rock.shadowOpacity = ROCK_SHADOW_OPACITY;
    }
}

static void RegisterSamusBossVolvagia() {
    const bool active = IsActive();
    sFight = {};
    COND_ID_HOOK(OnActorUpdate, ACTOR_BOSS_FD, active, UpdateVolvagia);
    COND_ID_HOOK(OnActorUpdate, ACTOR_BOSS_FD2, active, UpdateHoleVolvagia);
    COND_ID_HOOK(OnActorDraw, ACTOR_BOSS_FD, active, DrawTail);
    COND_ID_HOOK(OnActorUpdate, ACTOR_EN_VB_BALL, active, DarkenRockShadow);
    COND_HOOK(OnSceneInit, active, [](int16_t) { sFight = {}; });
}

static RegisterShipInitFunc initFunc(RegisterSamusBossVolvagia,
                                     { CVAR_PLAYABLE_SAMUS_NAME, CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_NAME });
