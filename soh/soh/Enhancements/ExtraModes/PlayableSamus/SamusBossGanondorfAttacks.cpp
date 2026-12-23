#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <vector>

#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusAbilities.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusAura.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusBeam.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusBossGanondorfAttacks.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusBossTwinrovaHazards.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusDamageRules.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusLightningArc.h"
#include "soh/frame_interpolation.h"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "objects/object_ganon_anime1/object_ganon_anime1.h"
#include "overlays/actors/ovl_Bg_Ganon_Otyuka/z_bg_ganon_otyuka.h"
#include "overlays/actors/ovl_Boss_Ganon/z_boss_ganon.h"
#include "overlays/ovl_Boss_Ganon/ovl_Boss_Ganon.h"
void BossGanon_Wait(BossGanon* dorf, PlayState* play);
void BossGanon_PoundFloor(BossGanon* dorf, PlayState* play);
void BossGanon_ChargeBigMagic(BossGanon* dorf, PlayState* play);
void BossGanon_Block(BossGanon* dorf, PlayState* play);
void BossGanon_HitByLightBall(BossGanon* dorf, PlayState* play);
void BossGanon_Vulnerable(BossGanon* dorf, PlayState* play);
void BossGanon_Damaged(BossGanon* dorf, PlayState* play);
void BossGanon_SetupWait(BossGanon* dorf, PlayState* play);
void BossGanon_SetupBlock(BossGanon* dorf, PlayState* play);
void BossGanon_SetupChargeLightBall(BossGanon* dorf, PlayState* play);
void BossGanon_SetupPoundFloor(BossGanon* dorf, PlayState* play);
void BossGanon_SetupChargeBigMagic(BossGanon* dorf, PlayState* play);
void BossGanon_SetupHitByLightBall(BossGanon* dorf, PlayState* play);
void BossGanonEff_SpawnSparkle(PlayState* play, Vec3f* pos, Vec3f* velocity, Vec3f* accel, f32 scale, s16 arg6);
}

namespace {

enum class Attack { None, Ball, Punch, Pound, Sweep, Spears, Bolts };
enum class PunchPhase { WindUp, Swoop, Strike, Recover };
enum class SweepPhase { Move, Aim, Sweep };

struct AttackChance {
    Attack attack;
    f32 weight;
};

struct Spear {
    Vec3f pos;
    f32 floorY;
    s16 age;
    s16 landedAge;
    s32 id;
};

struct FloorWave {
    Vec3f center;
    f32 radius;
    s16 age;
    bool hit;
};

struct FightState {
    BossGanonActionFunc lastAction = nullptr;
    Attack lastAttack = Attack::None;
    s32 attacksSinceBall = 0;
    bool chained = false;

    Vec3f waypoint = {};
    bool high = false;
    s16 attackTimer = 0;
    f32 speed = 0.0f;

    s16 frame = 0;
    PunchPhase punchPhase = PunchPhase::WindUp;
    s16 punchYaw = 0;
    bool punchLanded = false;
    f32 fist = 0.0f;

    SweepPhase sweepPhase = SweepPhase::Move;
    Vec3f station = {};
    s16 sweepYaw = 0;
    s16 sweepSign = 1;
    f32 beamY = 0.0f;
    f32 beam = 0.0f;

    bool holdingSpears = false;
    std::vector<Spear> spears;
    s32 nextSpearId = 0;

    std::optional<FloorWave> wave;
    s16 lastImpactTimer = 0;

    f32 recoil = 0.0f;
    s16 recoilYaw = 0;
    bool screwed = false;
    bool down = false;
    s32 knockdownDamage = 0;
    bool powerBombed = false;
    std::optional<Vec3f> landing;
};

} // namespace

static constexpr f32 FULL_HEALTH = 40.0f;
static constexpr s32 SWEEP_HEALTH = 30;
static constexpr s32 SPEARS_AND_BOLTS_HEALTH = 20;
static constexpr s32 CHAIN_HEALTH = 10;
// A light ball at least every third attack, so there's always an opening to play for.
static constexpr s32 MAX_ATTACKS_WITHOUT_BALL = 2;
static constexpr f32 ARENA_BOUNDS = 440.0f;
static constexpr f32 CHEST_HEIGHT = 40.0f;
static constexpr u32 TOUCH_FLAGS = 0xFFCFFFFF;

static constexpr f32 ROAM_LOW = 100.0f;
static constexpr f32 ROAM_HIGH = 200.0f;
static constexpr f32 ROAM_BOUNDS = 340.0f;
static constexpr f32 ROAM_MIN_DISTANCE = 260.0f;
static constexpr f32 ROAM_DISTANCE_SPREAD = 120.0f;
static constexpr f32 ROAM_TOO_CLOSE = 180.0f;
static constexpr f32 ROAM_YAW_SPREAD = 36000.0f;
static constexpr f32 ROAM_ARRIVAL = 25.0f;
static constexpr f32 ROAM_SPEED = 9.0f;
static constexpr f32 ROAM_WEAK_SPEED_BONUS = 5.0f;
static constexpr f32 ROAM_BOB = 10.0f;
static constexpr f32 ATTACK_INTERVAL = 18.0f;
static constexpr f32 ATTACK_HEALTHY_INTERVAL = 28.0f;
static constexpr f32 ATTACK_INTERVAL_SPREAD = 14.0f;
// Vanilla's light ball wind-up drifts on at whatever speed he had.
static constexpr f32 MAX_ATTACK_DRIFT = 4.0f;
static constexpr f32 CENTER_RADIUS = 110.0f;

static constexpr s16 PUNCH_WINDUP_FRAMES = 20;
static constexpr s16 PUNCH_CHAINED_WINDUP_FRAMES = 14;
static constexpr f32 PUNCH_WINDUP_BACK_SPEED = 5.0f;
static constexpr s16 PUNCH_AIM_FRAMES = 5;
static constexpr f32 PUNCH_LEAD_FRAMES = 8.0f;
static constexpr f32 PUNCH_MAX_LEAD = 90.0f;
static constexpr s16 PUNCH_TURN_STEP = 0x180;
static constexpr f32 PUNCH_ACCEL = 7.0f;
static constexpr f32 PUNCH_SPEED = 32.0f;
static constexpr f32 PUNCH_Y = 60.0f;
static constexpr f32 PUNCH_STRIKE_DISTANCE = 120.0f;
static constexpr s16 PUNCH_MAX_SWOOP_FRAMES = 36;
static constexpr f32 PUNCH_LUNGE_SPEED = 22.0f;
static constexpr s16 PUNCH_ACTIVE_FRAMES = 9;
static constexpr s16 PUNCH_STRIKE_FRAMES = 14;
static constexpr s16 PUNCH_RECOVER_FRAMES = 18;
// The throw, from just before his arm comes forward.
static constexpr f32 PUNCH_ANIM_START = 5.0f;
static constexpr f32 PUNCH_ANIM_SPEED = 1.5f;
static constexpr f32 PUNCH_BODY_RADIUS = 42.0f;
static constexpr f32 PUNCH_FIST_RADIUS = 38.0f;
static constexpr u32 PUNCH_DAMAGE = 0x30;
static constexpr f32 PUNCH_KNOCKBACK = 10.0f;
static constexpr f32 PUNCH_KNOCKBACK_LIFT = 6.0f;
static constexpr f32 PARRY_RECOIL = 22.0f;
static constexpr f32 FIST_FIRE_RADIUS = 30.0f;

static constexpr u32 ATTACK_DAMAGE = 0x20;
static constexpr f32 KNOCKBACK_SPEED = 6.0f;
static constexpr f32 KNOCKBACK_LIFT = 5.0f;

static constexpr f32 STATION_DISTANCE = 390.0f;
static constexpr f32 STATION_SPEED = 24.0f;
static constexpr f32 STATION_CROSSING_Y = 170.0f;
static constexpr f32 STATION_DESCENT_DISTANCE = 120.0f;
static constexpr s16 STATION_MAX_FRAMES = 50;
static constexpr f32 SWEEP_LOW = 20.0f;
// Over the Morph Ball, under her head.
static constexpr f32 SWEEP_HIGH = 45.0f;
static constexpr s16 SWEEP_AIM_FRAMES = 26;
static constexpr s16 SWEEP_FRAMES = 38;
static constexpr s32 SWEEP_HALF_ANGLE = 0x3900;
static constexpr f32 SWEEP_LENGTH = 1100.0f;
// The ray fades to nothing at its far end, so it's drawn on past the walls, which hide the rest.
static constexpr f32 SWEEP_DRAWN_LENGTH = 2600.0f;
static constexpr f32 SWEEP_HALF_WIDTH = 12.0f;
static constexpr f32 SWEEP_ORIGIN_AHEAD = 60.0f;
static constexpr f32 SWEEP_HOLD_FRAME = 12.0f;
static constexpr f32 SWEEP_ANIM_SPEED = 0.6f;
static constexpr f32 SAMUS_FEET = 6.0f;

static constexpr f32 SPEARS_Y = 240.0f;
static constexpr s16 SPEARS_WINDUP_FRAMES = 22;
static constexpr s16 SPEARS_RAIN_FRAMES = 90;
static constexpr s16 SPEARS_END_FRAMES = 14;
static constexpr s16 SPEAR_INTERVAL = 4;
static constexpr s16 SPEAR_WEAK_INTERVAL = 3;
static constexpr f32 SPEAR_HEIGHT = 330.0f;
static constexpr s16 SPEAR_FORM_FRAMES = 7;
static constexpr f32 SPEAR_FALL_SPEED = 55.0f;
static constexpr f32 SPEAR_LENGTH = 120.0f;
static constexpr f32 SPEAR_RADIUS = 11.0f;
static constexpr f32 SPEAR_HIT_RADIUS = 28.0f;
static constexpr s16 SPEAR_LANDED_FRAMES = 12;
static constexpr f32 SPEAR_PIT_DEPTH = 200.0f;

static constexpr s16 BOLTS_CHARGE_FRAMES = 70;
static constexpr s16 BOLTS_CHARGING_STATE = 2;

// Vanilla's shockwave grows this much a frame, but fades out a third of the way across the room.
static constexpr f32 WAVE_SPEED = 26.0f;
static constexpr f32 WAVE_MAX_RADIUS = 900.0f;
static constexpr f32 WAVE_FADE_RADIUS = 250.0f;
static constexpr f32 WAVE_MODEL_RADIUS = 1500.0f;
static constexpr f32 WAVE_MODEL_HEIGHT = 0.08f;
static constexpr f32 WAVE_HALF_WIDTH = 24.0f;
static constexpr f32 WAVE_HIT_HEIGHT = 10.0f;
static constexpr s32 WAVE_FADE_IN = 30;

static constexpr s32 KNOCKDOWN_MAX_DAMAGE = 10;
static constexpr u8 SUPER_MISSILE_DAMAGE = 4;
static constexpr u8 POWER_BOMB_DAMAGE = 8;
static constexpr s32 SCREW_ATTACK_DAMAGE = 4;
static constexpr f32 SCREW_ATTACK_RECOIL = 16.0f;
static constexpr s16 HURT_FLASH_FRAMES = 15;
// His states in vanilla's actions: shocked and recovering in HitByLightBall, on the floor in Vulnerable.
static constexpr s16 SHOCKED_STATE = 1;
static constexpr s16 RECOVERING_STATE = 2;
static constexpr s16 ON_FLOOR_STATE = 3;
static constexpr f32 SHOCKED_SINK_SPEED = 6.0f;
static constexpr f32 LANDING_MAX_STEP = 14.0f;
static constexpr f32 FLOOR_DEPTH = -20.0f;

static constexpr Color_RGB8 DARK_CORE = { 240, 205, 255 };
static constexpr Color_RGB8 DARK_GLOW = { 130, 20, 255 };
static constexpr s32 NOISE_SCROLL_RATE = 20;

static FightState sFight;

static void GanondorfPunch(BossGanon* dorf, PlayState* play);
static void GanondorfSweep(BossGanon* dorf, PlayState* play);
static void GanondorfSpears(BossGanon* dorf, PlayState* play);

[[nodiscard]] static bool IsActive() {
    return CVAR_PLAYABLE_SAMUS_VALUE && CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_VALUE;
}

[[nodiscard]] static AnimationHeader* Anim(const char* name) {
    return reinterpret_cast<AnimationHeader*>(const_cast<char*>(name));
}

[[nodiscard]] static s32 Health(const BossGanon& dorf) {
    return static_cast<s8>(dorf.actor.colChkInfo.health);
}

[[nodiscard]] static f32 HealthShare(const BossGanon& dorf) {
    return std::clamp(Health(dorf) / FULL_HEALTH, 0.0f, 1.0f);
}

[[nodiscard]] static bool IsOnFloor(const Player& player) {
    return (player.actor.world.pos.y >= 0.0f) && !(player.stateFlags1 & PLAYER_STATE1_HANGING_OFF_LEDGE);
}

[[nodiscard]] static bool CanAttack(PlayState* play) {
    const Player& player = *GET_PLAYER(play);
    return IsOnFloor(player) && SamusTwinrova_CanBeHit(player) && !Player_InCsMode(play) &&
           !(player.stateFlags1 & PLAYER_STATE1_DEAD);
}

[[nodiscard]] static f32 FloorBelow(PlayState* play, const Vec3f& pos) {
    CollisionPoly* poly = nullptr;
    Vec3f from = { pos.x, 50.0f, pos.z };
    return BgCheck_EntityRaycastFloor1(&play->colCtx, &poly, &from);
}

static void KeepInArena(Vec3f& pos) {
    pos.x = std::clamp(pos.x, -ARENA_BOUNDS, ARENA_BOUNDS);
    pos.z = std::clamp(pos.z, -ARENA_BOUNDS, ARENA_BOUNDS);
}

static void Advance(BossGanon& dorf) {
    Vec3f& pos = dorf.actor.world.pos;
    pos.x += dorf.actor.velocity.x;
    pos.y += dorf.actor.velocity.y;
    pos.z += dorf.actor.velocity.z;
    KeepInArena(pos);
}

static void FlyToward(BossGanon& dorf, const Vec3f& target, f32 maxSpeed) {
    const Vec3f& pos = dorf.actor.world.pos;
    const Vec3f way = { target.x - pos.x, target.y - pos.y, target.z - pos.z };
    const f32 distance = std::max(sqrtf(SQ(way.x) + SQ(way.y) + SQ(way.z)), 0.1f);
    sFight.speed = std::min({ sFight.speed + maxSpeed / 12.0f, maxSpeed, distance * 0.25f });
    const f32 share = sFight.speed / distance;
    dorf.actor.velocity = { way.x * share, way.y * share, way.z * share };
    Advance(dorf);
}

static void DarkSparks(PlayState* play, const Vec3f& center, s32 count, f32 spread, f32 speed) {
    Color_RGBA8 prim = { 235, 190, 255, 255 };
    Color_RGBA8 env = { 110, 0, 220, 255 };
    Vec3f accel = { 0.0f, 0.1f, 0.0f };
    for (s32 i = 0; i < count; i++) {
        Vec3f pos = { center.x + Rand_CenteredFloat(spread), center.y + Rand_CenteredFloat(spread),
                      center.z + Rand_CenteredFloat(spread) };
        Vec3f velocity = { Rand_CenteredFloat(speed), Rand_CenteredFloat(speed), Rand_CenteredFloat(speed) };
        EffectSsKiraKira_SpawnDispersed(play, &pos, &velocity, &accel, &prim, &env, 2200, 14);
    }
}

static void DarkSmoke(PlayState* play, const Vec3f& center, s32 count, f32 speed) {
    Color_RGBA8 prim = { 170, 70, 255, 255 };
    Color_RGBA8 env = { 40, 0, 90, 255 };
    Vec3f accel = { 0.0f, 0.2f, 0.0f };
    for (s32 i = 0; i < count; i++) {
        Vec3f pos = center;
        Vec3f velocity = { Rand_CenteredFloat(speed), Rand_ZeroFloat(speed * 0.5f), Rand_CenteredFloat(speed) };
        func_8002836C(play, &pos, &velocity, &accel, &prim, &env, 200, 12, 12);
    }
}

static void HitSamus(BossGanon& dorf, PlayState* play, s16 yaw, u32 damage, f32 speed, f32 lift) {
    Vec3f chest = GET_PLAYER(play)->actor.world.pos;
    chest.y += CHEST_HEIGHT;
    Actor_SetPlayerKnockbackLarge(play, &dorf.actor, speed, yaw, lift, damage);
    DarkSparks(play, chest, 14, 30.0f, 14.0f);
    SoundSource_PlaySfxAtFixedWorldPos(play, &chest, 40, NA_SE_EN_GANON_HIT_THUNDER);
}

static void PickWaypoint(const BossGanon& dorf, PlayState* play) {
    Vec3f samus = GET_PLAYER(play)->actor.world.pos;
    Vec3f pos = dorf.actor.world.pos;
    const s16 yaw = static_cast<s16>(Math_Vec3f_Yaw(&samus, &pos) + Rand_CenteredFloat(ROAM_YAW_SPREAD));
    const f32 distance = ROAM_MIN_DISTANCE + Rand_ZeroFloat(ROAM_DISTANCE_SPREAD);
    const auto spotAt = [&](s16 direction) -> Vec3f {
        return { std::clamp(samus.x + Math_SinS(direction) * distance, -ROAM_BOUNDS, ROAM_BOUNDS), 0.0f,
                 std::clamp(samus.z + Math_CosS(direction) * distance, -ROAM_BOUNDS, ROAM_BOUNDS) };
    };
    sFight.waypoint = spotAt(yaw);
    if (Math_Vec3f_DistXZ(&samus, &sFight.waypoint) < ROAM_TOO_CLOSE) {
        sFight.waypoint = spotAt(static_cast<s16>(yaw + 0x8000));
    }
    sFight.high = !sFight.high;
    sFight.waypoint.y = sFight.high ? ROAM_HIGH : ROAM_LOW;
}

[[nodiscard]] static Attack ChooseAttack(const BossGanon& dorf, PlayState* play) {
    if (sFight.attacksSinceBall >= MAX_ATTACKS_WITHOUT_BALL) {
        return Attack::Ball;
    }
    const s32 health = Health(dorf);
    const Vec3f& samus = GET_PLAYER(play)->actor.world.pos;
    const bool inCenter = (std::abs(samus.x) < CENTER_RADIUS) && (std::abs(samus.z) < CENTER_RADIUS);
    std::array<AttackChance, 6> chances = { {
        { Attack::Ball, 3.0f },
        { Attack::Punch, 3.0f },
        { Attack::Pound, inCenter ? 4.0f : 1.5f },
        { Attack::Sweep, (health <= SWEEP_HEALTH) ? 2.5f : 0.0f },
        { Attack::Spears, (health <= SPEARS_AND_BOLTS_HEALTH) ? 2.5f : 0.0f },
        { Attack::Bolts, (health <= SPEARS_AND_BOLTS_HEALTH) ? 2.5f : 0.0f },
    } };
    f32 total = 0.0f;
    for (AttackChance& chance : chances) {
        if ((chance.attack == sFight.lastAttack) && (chance.attack != Attack::Ball)) {
            chance.weight = 0.0f;
        }
        total += chance.weight;
    }
    f32 roll = Rand_ZeroFloat(total);
    for (const AttackChance& chance : chances) {
        roll -= chance.weight;
        if ((roll < 0.0f) && (chance.weight > 0.0f)) {
            return chance.attack;
        }
    }
    return Attack::Ball;
}

static void StartPunch(BossGanon& dorf) {
    dorf.actionFunc = GanondorfPunch;
    sFight.punchPhase = PunchPhase::WindUp;
    sFight.punchLanded = false;
    Animation_MorphToPlayOnce(&dorf.skelAnime, Anim(gGanondorfChargeLightBallAnim), -4.0f);
    Audio_PlayActorSound2(&dorf.actor, NA_SE_EN_GANON_SPARK);
}

static void StartSweep(BossGanon& dorf, PlayState* play) {
    // Across the room from her, so the whole sweep is in view.
    const Vec3f& samus = GET_PLAYER(play)->actor.world.pos;
    const bool alongX = std::abs(samus.x) > std::abs(samus.z);
    sFight.station = { alongX ? -std::copysign(STATION_DISTANCE, samus.x) : 0.0f, PUNCH_Y,
                       alongX ? 0.0f : -std::copysign(STATION_DISTANCE, samus.z) };
    const bool high = SamusAbilities_IsOn(SamusAbility::MorphBall) && (Rand_ZeroOne() < 0.5f);
    sFight.beamY = high ? SWEEP_HIGH : SWEEP_LOW;
    sFight.sweepPhase = SweepPhase::Move;
    dorf.actionFunc = GanondorfSweep;
}

static void StartSpears(BossGanon& dorf) {
    dorf.actionFunc = GanondorfSpears;
    sFight.holdingSpears = false;
    Animation_MorphToPlayOnce(&dorf.skelAnime, Anim(gGanondorfBigMagicChargeStartAnim), -5.0f);
    Audio_PlayActorSound2(&dorf.actor, NA_SE_EN_GANON_LAUGH);
}

static void StartAttack(BossGanon& dorf, Attack attack, PlayState* play) {
    sFight.lastAttack = attack;
    sFight.attacksSinceBall = (attack == Attack::Ball) ? 0 : sFight.attacksSinceBall + 1;
    sFight.frame = 0;
    sFight.speed = 0.0f;
    dorf.unk_1C2 = 0;
    Vec3f& velocity = dorf.actor.velocity;
    velocity.x = std::clamp(velocity.x, -MAX_ATTACK_DRIFT, MAX_ATTACK_DRIFT);
    velocity.z = std::clamp(velocity.z, -MAX_ATTACK_DRIFT, MAX_ATTACK_DRIFT);
    switch (attack) {
        case Attack::Punch:
            StartPunch(dorf);
            break;
        case Attack::Pound:
            BossGanon_SetupPoundFloor(&dorf, play);
            break;
        case Attack::Sweep:
            StartSweep(dorf, play);
            break;
        case Attack::Spears:
            StartSpears(dorf);
            break;
        case Attack::Bolts:
            BossGanon_SetupChargeBigMagic(&dorf, play);
            break;
        default:
            BossGanon_SetupChargeLightBall(&dorf, play);
            break;
    }
}

// Counts on behind his cape too, so steady fire can't hold him off.
[[nodiscard]] static bool TryAttack(BossGanon& dorf, PlayState* play) {
    if (sFight.attackTimer > 0) {
        sFight.attackTimer--;
        return false;
    }
    if (!CanAttack(play)) {
        return false;
    }
    StartAttack(dorf, ChooseAttack(dorf, play), play);
    return true;
}

static void GanondorfRoam(BossGanon* dorf, PlayState* play) {
    if (!IsActive()) {
        BossGanon_SetupWait(dorf, play);
        return;
    }
    // Vanilla's wait sways his cape and turns him to her; it picks no attack outside its first state.
    const Vec3f before = dorf->actor.world.pos;
    dorf->unk_1C2 = 1;
    BossGanon_Wait(dorf, play);
    dorf->actor.world.pos = before;

    Vec3f target = sFight.waypoint;
    if (Math_Vec3f_DistXYZ(&dorf->actor.world.pos, &target) < ROAM_ARRIVAL) {
        PickWaypoint(*dorf, play);
        target = sFight.waypoint;
    }
    target.y += Math_SinS(static_cast<s16>(dorf->unk_1A2 * 1500)) * ROAM_BOB;
    FlyToward(*dorf, target, ROAM_SPEED + ROAM_WEAK_SPEED_BONUS * (1.0f - HealthShare(*dorf)));

    if (!TryAttack(*dorf, play) && (GET_PLAYER(play)->unk_A73 != 0)) {
        dorf->unk_1C2 = 0;
        BossGanon_SetupBlock(dorf, play);
    }
}

// Near death, he follows most attacks with a second one straight away.
[[nodiscard]] static std::optional<Attack> FollowUp(const BossGanon& dorf) {
    if (sFight.chained || (Health(dorf) > CHAIN_HEALTH)) {
        return std::nullopt;
    }
    const BossGanonActionFunc finished = sFight.lastAction;
    if (finished == GanondorfPunch) {
        return Attack::Pound;
    }
    if ((finished == GanondorfSweep) || (finished == GanondorfSpears) || (finished == BossGanon_PoundFloor)) {
        return Attack::Punch;
    }
    return std::nullopt;
}

static void StartRoaming(BossGanon& dorf, PlayState* play) {
    dorf.actionFunc = GanondorfRoam;
    sFight.speed = 0.0f;
    if (sFight.lastAction == BossGanon_Block) {
        return;
    }
    const std::optional<Attack> followUp = FollowUp(dorf);
    sFight.attackTimer = static_cast<s16>(ATTACK_INTERVAL + ATTACK_HEALTHY_INTERVAL * HealthShare(dorf) +
                                          Rand_ZeroFloat(ATTACK_INTERVAL_SPREAD));
    PickWaypoint(dorf, play);
    sFight.chained = followUp.has_value() && CanAttack(play);
    if (sFight.chained) {
        StartAttack(dorf, *followUp, play);
    }
}

// Level with her chest, so only how close he is counts.
[[nodiscard]] static Vec3f PunchBody(const BossGanon& dorf, const Player& player) {
    const Vec3f& pos = dorf.actor.world.pos;
    return { pos.x, player.actor.world.pos.y + CHEST_HEIGHT, pos.z };
}

[[nodiscard]] static bool IsPunching() {
    return (sFight.punchPhase == PunchPhase::Swoop) ||
           ((sFight.punchPhase == PunchPhase::Strike) && (sFight.frame <= PUNCH_ACTIVE_FRAMES));
}

static void LandPunch(BossGanon& dorf, PlayState* play) {
    const Player& player = *GET_PLAYER(play);
    if (sFight.punchLanded || !SamusTwinrova_CanBeHit(player)) {
        return;
    }
    Vec3f samus = player.actor.world.pos;
    const f32 head = SamusTwinrova_HeadHeight();
    Vec3f pos = dorf.actor.world.pos;
    Vec3f fist = dorf.unk_260;
    Vec3f nearest = { samus.x, std::clamp(fist.y, samus.y, samus.y + head), samus.z };
    const bool body = (Math_Vec3f_DistXZ(&pos, &samus) < PUNCH_BODY_RADIUS) && (samus.y < pos.y + 40.0f) &&
                      (samus.y + head > pos.y - 60.0f);
    if (body || (Math_Vec3f_DistXYZ(&fist, &nearest) < PUNCH_FIST_RADIUS)) {
        sFight.punchLanded = true;
        HitSamus(dorf, play, sFight.punchYaw, PUNCH_DAMAGE, PUNCH_KNOCKBACK, PUNCH_KNOCKBACK_LIFT);
    }
}

static void SetPunchPhase(PunchPhase phase) {
    sFight.punchPhase = phase;
    sFight.frame = 0;
}

static void StepPunchWindUp(BossGanon& dorf) {
    const s16 frames = sFight.chained ? PUNCH_CHAINED_WINDUP_FRAMES : PUNCH_WINDUP_FRAMES;
    const s16 yaw = dorf.actor.yawTowardsPlayer;
    Math_ApproachS(&dorf.actor.shape.rot.y, yaw, 3, 0x1800);
    const f32 back = PUNCH_WINDUP_BACK_SPEED * (1.0f - static_cast<f32>(sFight.frame) / frames);
    dorf.actor.velocity = { -Math_SinS(yaw) * back, 0.0f, -Math_CosS(yaw) * back };
    Audio_PlayActorSound2(&dorf.actor, NA_SE_EN_GANON_CHARGE_MASIC - SFX_FLAG);
    if (sFight.frame >= frames) {
        sFight.punchYaw = yaw;
        SetPunchPhase(PunchPhase::Swoop);
        Audio_PlayActorSound2(&dorf.actor, NA_SE_EN_GANON_THROW);
        Audio_PlayActorSound2(&dorf.actor, NA_SE_EV_GANON_MANTLE);
    }
}

static void StepPunchSwoop(BossGanon& dorf, PlayState* play) {
    const Player& player = *GET_PLAYER(play);
    const Vec3f target = SamusTwinrova_LeadSamus(player, PUNCH_LEAD_FRAMES, PUNCH_MAX_LEAD);
    const s16 yaw = SamusTwinrova_AimAt(dorf.actor.world.pos, target).yaw;
    if (sFight.frame <= PUNCH_AIM_FRAMES) {
        sFight.punchYaw = yaw;
    } else {
        Math_ApproachS(&sFight.punchYaw, yaw, 1, PUNCH_TURN_STEP);
    }
    sFight.speed = std::min(sFight.speed + PUNCH_ACCEL, PUNCH_SPEED);
    const f32 drop = std::clamp((PUNCH_Y - dorf.actor.world.pos.y) * 0.3f, -24.0f, 24.0f);
    dorf.actor.velocity = { Math_SinS(sFight.punchYaw) * sFight.speed, drop,
                            Math_CosS(sFight.punchYaw) * sFight.speed };
    dorf.actor.shape.rot.y = sFight.punchYaw;
    const s16 offCourse = static_cast<s16>(dorf.actor.yawTowardsPlayer - sFight.punchYaw);
    const bool passed = (sFight.frame > PUNCH_AIM_FRAMES) && (std::abs(offCourse) > 0x4000);
    if ((dorf.actor.xzDistToPlayer < PUNCH_STRIKE_DISTANCE) || passed || (sFight.frame >= PUNCH_MAX_SWOOP_FRAMES)) {
        SetPunchPhase(PunchPhase::Strike);
        AnimationHeader* swing = Anim(gGanondorfThrowAnim);
        Animation_Change(&dorf.skelAnime, swing, PUNCH_ANIM_SPEED, PUNCH_ANIM_START, Animation_GetLastFrame(swing),
                         ANIMMODE_ONCE, -2.0f);
        Audio_PlayActorSound2(&dorf.actor, NA_SE_EN_GANON_THROW_MASIC);
    }
}

static void StepPunchStrike(BossGanon& dorf) {
    const f32 target = (sFight.frame <= PUNCH_ACTIVE_FRAMES) ? PUNCH_LUNGE_SPEED : 0.0f;
    Math_ApproachF(&sFight.speed, target, 0.4f, 8.0f);
    dorf.actor.velocity = { Math_SinS(sFight.punchYaw) * sFight.speed, (PUNCH_Y - dorf.actor.world.pos.y) * 0.3f,
                            Math_CosS(sFight.punchYaw) * sFight.speed };
    if (sFight.frame >= PUNCH_STRIKE_FRAMES) {
        SetPunchPhase(PunchPhase::Recover);
        Animation_MorphToLoop(&dorf.skelAnime, Anim(gGanondorfFloatAnim), -8.0f);
    }
}

static void GanondorfPunch(BossGanon* dorf, PlayState* play) {
    SkelAnime_Update(&dorf->skelAnime);
    dorf->legSwayEnabled = true;
    sFight.frame++;
    switch (sFight.punchPhase) {
        case PunchPhase::WindUp:
            StepPunchWindUp(*dorf);
            break;
        case PunchPhase::Swoop:
            StepPunchSwoop(*dorf, play);
            break;
        case PunchPhase::Strike:
            StepPunchStrike(*dorf);
            break;
        case PunchPhase::Recover:
            dorf->actor.velocity = { 0.0f, 1.5f, 0.0f };
            if (sFight.frame >= PUNCH_RECOVER_FRAMES) {
                BossGanon_SetupWait(dorf, play);
                return;
            }
            break;
    }
    Advance(*dorf);
    if (sFight.punchPhase != PunchPhase::Recover) {
        DarkSparks(play, dorf->unk_260, 2, 25.0f, 3.0f);
    }
    if (IsPunching()) {
        DarkSmoke(play, dorf->unk_260, 1, 3.0f);
        LandPunch(*dorf, play);
    }
}

[[nodiscard]] static Vec3f SweepOrigin(const BossGanon& dorf) {
    const Vec3f& pos = dorf.actor.world.pos;
    return { pos.x + Math_SinS(sFight.sweepYaw) * SWEEP_ORIGIN_AHEAD, sFight.beamY,
             pos.z + Math_CosS(sFight.sweepYaw) * SWEEP_ORIGIN_AHEAD };
}

[[nodiscard]] static Vec3f SweepPoint(const Vec3f& origin, f32 distance) {
    return { origin.x + Math_SinS(sFight.sweepYaw) * distance, origin.y,
             origin.z + Math_CosS(sFight.sweepYaw) * distance };
}

static void StepSweepMove(BossGanon& dorf, PlayState* play) {
    Vec3f pos = dorf.actor.world.pos;
    Vec3f station = sFight.station;
    const f32 distance = Math_Vec3f_DistXZ(&pos, &station);
    if (distance > STATION_DESCENT_DISTANCE) {
        station.y = STATION_CROSSING_Y;
    }
    FlyToward(dorf, station, STATION_SPEED);
    Vec3f center = { 0.0f, 0.0f, 0.0f };
    const s16 inward = Math_Vec3f_Yaw(&station, &center);
    Math_ApproachS(&dorf.actor.shape.rot.y, inward, 3, 0x1000);
    const bool arrived = (distance < 15.0f) && (std::abs(pos.y - sFight.station.y) < 15.0f);
    if (!arrived && (sFight.frame < STATION_MAX_FRAMES)) {
        return;
    }
    // Starts on the side away from her, so she sees it coming.
    Vec3f samus = GET_PLAYER(play)->actor.world.pos;
    sFight.sweepSign = (static_cast<s16>(Math_Vec3f_Yaw(&pos, &samus) - inward) >= 0) ? 1 : -1;
    sFight.sweepYaw = static_cast<s16>(inward - sFight.sweepSign * SWEEP_HALF_ANGLE);
    sFight.sweepPhase = SweepPhase::Aim;
    sFight.frame = 0;
    dorf.actor.velocity = { 0.0f, 0.0f, 0.0f };
    Animation_Change(&dorf.skelAnime, Anim(gGanondorfThrowAnim), SWEEP_ANIM_SPEED, 0.0f, SWEEP_HOLD_FRAME,
                     ANIMMODE_ONCE, -5.0f);
    Audio_PlayActorSound2(&dorf.actor, NA_SE_EN_GANON_SPARK);
}

static void HitWithSweep(BossGanon& dorf, s16 lastYaw, PlayState* play) {
    const Player& player = *GET_PLAYER(play);
    Vec3f from = dorf.actor.world.pos;
    Vec3f samus = player.actor.world.pos;
    const f32 distance = std::max(Math_Vec3f_DistXZ(&from, &samus), SWEEP_HALF_WIDTH);
    if (!SamusTwinrova_CanBeHit(player) || (samus.y + SAMUS_FEET >= sFight.beamY) ||
        (samus.y + SamusTwinrova_HeadHeight() <= sFight.beamY) || (distance > SWEEP_LENGTH)) {
        return;
    }
    // Everything between last frame's beam and this one's counts, since the far end moves faster than its width.
    const s16 yawToHer = Math_Vec3f_Yaw(&from, &samus);
    const s32 before = static_cast<s16>(yawToHer - lastYaw) * sFight.sweepSign;
    const s32 after = static_cast<s16>(yawToHer - sFight.sweepYaw) * sFight.sweepSign;
    const s32 margin = static_cast<s32>(Math_FAtan2F(SWEEP_HALF_WIDTH, distance) * (0x8000 / M_PI));
    if ((before >= -margin) && (after <= margin)) {
        HitSamus(dorf, play, yawToHer, ATTACK_DAMAGE, KNOCKBACK_SPEED, KNOCKBACK_LIFT);
    }
}

static void StepSweepAim(BossGanon& dorf, PlayState* play) {
    Math_ApproachS(&dorf.actor.shape.rot.y, sFight.sweepYaw, 2, 0x1800);
    Audio_PlayActorSound2(&dorf.actor, NA_SE_EN_GANON_CHARGE_MASIC - SFX_FLAG);
    DarkSparks(play, dorf.unk_260, 2, 40.0f, 3.0f);
    if (sFight.frame >= SWEEP_AIM_FRAMES) {
        sFight.sweepPhase = SweepPhase::Sweep;
        sFight.frame = 0;
        Audio_PlayActorSound2(&dorf.actor, NA_SE_EN_GANON_DARKWAVE);
        Audio_PlayActorSound2(&dorf.actor, NA_SE_EN_GANON_THROW_BIG);
    }
}

static void StepSweep(BossGanon& dorf, PlayState* play) {
    const s16 lastYaw = sFight.sweepYaw;
    sFight.sweepYaw = static_cast<s16>(lastYaw + sFight.sweepSign * (SWEEP_HALF_ANGLE * 2 / SWEEP_FRAMES));
    dorf.actor.shape.rot.y = sFight.sweepYaw;
    Audio_PlayActorSound2(&dorf.actor, NA_SE_EN_GANON_FIRE - SFX_FLAG);
    HitWithSweep(dorf, lastYaw, play);
    const Vec3f origin = SweepOrigin(dorf);
    SamusLightningArc_Spark(play, SweepPoint(origin, Rand_ZeroFloat(ARENA_BOUNDS * 2.0f)),
                            SamusLightningArc_RandomYaw(), 60, 4, 1);
    DarkSparks(play, SweepPoint(origin, Rand_ZeroFloat(ARENA_BOUNDS * 2.0f)), 2, 15.0f, 5.0f);
    if (sFight.frame >= SWEEP_FRAMES) {
        BossGanon_SetupWait(&dorf, play);
    }
}

static void GanondorfSweep(BossGanon* dorf, PlayState* play) {
    SkelAnime_Update(&dorf->skelAnime);
    dorf->legSwayEnabled = true;
    dorf->envLightMode = 1;
    sFight.frame++;
    switch (sFight.sweepPhase) {
        case SweepPhase::Move:
            StepSweepMove(*dorf, play);
            break;
        case SweepPhase::Aim:
            StepSweepAim(*dorf, play);
            break;
        case SweepPhase::Sweep:
            StepSweep(*dorf, play);
            break;
    }
}

// Aimed at where she is as it forms, so it lands behind her while she keeps running.
static void AddSpear(PlayState* play) {
    const Vec3f& samus = GET_PLAYER(play)->actor.world.pos;
    const f32 floorY = FloorBelow(play, samus);
    const f32 end = (floorY > FLOOR_DEPTH) ? floorY : -SPEAR_PIT_DEPTH;
    sFight.spears.push_back({ { samus.x, SPEAR_HEIGHT, samus.z }, end, 0, 0, sFight.nextSpearId++ });
}

static void GanondorfSpears(BossGanon* dorf, PlayState* play) {
    const bool animationDone = SkelAnime_Update(&dorf->skelAnime) != 0;
    if (animationDone && !sFight.holdingSpears) {
        sFight.holdingSpears = true;
        Animation_MorphToLoop(&dorf->skelAnime, Anim(gGanondorfBigMagicChargeHoldAnim), 0.0f);
    }
    dorf->legSwayEnabled = true;
    dorf->envLightMode = 1;
    sFight.frame++;
    const Vec3f& pos = dorf->actor.world.pos;
    FlyToward(*dorf, { pos.x, SPEARS_Y, pos.z }, ROAM_SPEED);
    Math_ApproachS(&dorf->actor.shape.rot.y, dorf->actor.yawTowardsPlayer, 5, 0x3E8);
    Audio_PlayActorSound2(&dorf->actor, NA_SE_EN_GANON_CHARGE_MASIC - SFX_FLAG);
    DarkSparks(play, { pos.x, pos.y + 110.0f, pos.z }, 2, 70.0f, 4.0f);

    const s16 raining = static_cast<s16>(sFight.frame - SPEARS_WINDUP_FRAMES);
    const s16 interval = (Health(*dorf) <= CHAIN_HEALTH) ? SPEAR_WEAK_INTERVAL : SPEAR_INTERVAL;
    if ((raining >= 0) && (raining < SPEARS_RAIN_FRAMES) && ((raining % interval) == 0) &&
        IsOnFloor(*GET_PLAYER(play)) && !Player_InCsMode(play)) {
        AddSpear(play);
    }
    if (raining >= SPEARS_RAIN_FRAMES + SPEARS_END_FRAMES) {
        BossGanon_SetupWait(dorf, play);
    }
}

static void DropSpear(BossGanon& dorf, Spear& spear, PlayState* play) {
    if (spear.landedAge > 0) {
        spear.landedAge++;
        return;
    }
    if (++spear.age <= SPEAR_FORM_FRAMES) {
        return;
    }
    const f32 lastTip = spear.pos.y - SPEAR_LENGTH * 0.5f;
    const f32 tip = std::max(lastTip - SPEAR_FALL_SPEED, spear.floorY);
    spear.pos.y = tip + SPEAR_LENGTH * 0.5f;

    const Player& player = *GET_PLAYER(play);
    Vec3f samus = player.actor.world.pos;
    if (SamusTwinrova_CanBeHit(player) && (Math_Vec3f_DistXZ(&spear.pos, &samus) < SPEAR_HIT_RADIUS) &&
        (tip <= samus.y + SamusTwinrova_HeadHeight()) && (lastTip + SPEAR_LENGTH > samus.y)) {
        HitSamus(dorf, play, player.actor.shape.rot.y, ATTACK_DAMAGE, KNOCKBACK_SPEED, KNOCKBACK_LIFT);
    }
    if (tip <= spear.floorY) {
        spear.landedAge = 1;
        if (spear.floorY > FLOOR_DEPTH) {
            Vec3f foot = { spear.pos.x, spear.floorY + 5.0f, spear.pos.z };
            DarkSmoke(play, foot, 3, 6.0f);
            DarkSparks(play, foot, 4, 10.0f, 9.0f);
            SoundSource_PlaySfxAtFixedWorldPos(play, &foot, 10, NA_SE_EN_FANTOM_THUNDER_GND);
        }
    }
}

static void UpdateSpears(BossGanon& dorf, PlayState* play) {
    for (Spear& spear : sFight.spears) {
        DropSpear(dorf, spear, play);
    }
    std::erase_if(sFight.spears, [](const Spear& spear) { return spear.landedAge > SPEAR_LANDED_FRAMES; });
}

// Vanilla's shockwave stops short of the walls; this one carries on from it.
static void UpdateWave(BossGanon& dorf, PlayState* play) {
    if ((dorf.actionFunc == BossGanon_PoundFloor) && (dorf.unk_19C > sFight.lastImpactTimer)) {
        sFight.wave = FloorWave{ { dorf.actor.world.pos.x, 0.0f, dorf.actor.world.pos.z }, 0.0f, 0, false };
    }
    sFight.lastImpactTimer = dorf.unk_19C;
    if (!sFight.wave.has_value()) {
        return;
    }
    FloorWave& wave = *sFight.wave;
    wave.age++;
    wave.radius += WAVE_SPEED;
    const Player& player = *GET_PLAYER(play);
    Vec3f samus = player.actor.world.pos;
    const f32 distance = Math_Vec3f_DistXZ(&wave.center, &samus);
    if (!wave.hit && SamusTwinrova_CanBeHit(player) && (std::abs(samus.y) < WAVE_HIT_HEIGHT) &&
        (std::abs(distance - wave.radius) < WAVE_HALF_WIDTH)) {
        wave.hit = true;
        HitSamus(dorf, play, Math_Vec3f_Yaw(&wave.center, &samus), ATTACK_DAMAGE, KNOCKBACK_SPEED, KNOCKBACK_LIFT);
    }
    if (wave.radius >= WAVE_MAX_RADIUS) {
        sFight.wave.reset();
    }
}

static void StartRecoil(const BossGanon& dorf, PlayState* play, f32 speed) {
    Vec3f samus = GET_PLAYER(play)->actor.world.pos;
    Vec3f pos = dorf.actor.world.pos;
    sFight.recoil = speed;
    sFight.recoilYaw = Math_Vec3f_Yaw(&samus, &pos);
}

static void CheckPunchParry(BossGanon& dorf, PlayState* play) {
    const Player& player = *GET_PLAYER(play);
    const Vec3f& velocity = dorf.actor.velocity;
    if ((dorf.actionFunc != GanondorfPunch) || !IsPunching() || sFight.punchLanded ||
        (!SamusTwinrova_IsParried(player, PunchBody(dorf, player), { velocity.x, 0.0f, velocity.z }) &&
         !SamusTwinrova_IsParried(player, dorf.unk_260, velocity))) {
        return;
    }
    BossGanon_SetupHitByLightBall(&dorf, play);
    StartRecoil(dorf, play, PARRY_RECOIL);
    Audio_PlayActorSound2(&dorf.actor, NA_SE_IT_SHIELD_REFLECT_SW);
    Audio_PlayActorSound2(&dorf.actor, NA_SE_EN_GANON_DAMAGE1);
    Audio_PlayActorSound2(&dorf.actor, NA_SE_EN_GANON_HIT_THUNDER);
    DarkSmoke(play, dorf.unk_260, 8, 10.0f);
    DarkSparks(play, dorf.unk_260, 20, 30.0f, 18.0f);
}

// Spinning into him while he's shocked hurts him at no magic cost, but shakes him out of it. The last blow still has to
// come while he's down.
static void CheckScrewAttack(BossGanon& dorf, PlayState* play) {
    if ((dorf.actionFunc != BossGanon_HitByLightBall) || (dorf.unk_1C2 > SHOCKED_STATE) ||
        !(dorf.collider.base.acFlags & AC_HIT) || (SamusAura_GetMode() != SamusAuraMode::ScrewAttack) ||
        (SamusDamageRules_GetWeapon(dorf.collider.info.acHit) != SamusWeapon::Body)) {
        return;
    }
    dorf.collider.base.acFlags &= ~AC_HIT;
    dorf.actor.colChkInfo.health -= static_cast<u8>(std::clamp(Health(dorf) - 1, 0, SCREW_ATTACK_DAMAGE));
    dorf.unk_1C2 = SHOCKED_STATE;
    dorf.timers[0] = 0;
    dorf.unk_1A6 = HURT_FLASH_FRAMES;
    sFight.screwed = true;
    StartRecoil(dorf, play, SCREW_ATTACK_RECOIL);
    Audio_PlayActorSound2(&dorf.actor, NA_SE_EN_GANON_DAMAGE2);
    Audio_PlayActorSound2(&dorf.actor, NA_SE_EN_GANON_CUTBODY);
    Vec3f zero = { 0.0f, 0.0f, 0.0f };
    for (s32 i = 0; i < 30; i++) {
        Vec3f velocity = { Rand_CenteredFloat(20.0f), Rand_CenteredFloat(20.0f), Rand_CenteredFloat(20.0f) };
        BossGanonEff_SpawnSparkle(play, &dorf.unk_1FC, &velocity, &zero, Rand_ZeroFloat(200.0f) + 500.0f, 0x1E);
    }
}

[[nodiscard]] static bool IsDown(const BossGanon& dorf) {
    return (dorf.actionFunc == BossGanon_Vulnerable) || (dorf.actionFunc == BossGanon_Damaged);
}

void SamusBossGanondorfAttacks_BeforeUpdate(BossGanon& dorf, PlayState* play) {
    if (dorf.csState != 0) {
        return;
    }
    CheckPunchParry(dorf, play);
    CheckScrewAttack(dorf, play);
    // Once a knockdown has taken all it can, he gets up through her shots.
    if (IsDown(dorf) && (sFight.knockdownDamage >= KNOCKDOWN_MAX_DAMAGE)) {
        dorf.collider.base.acFlags &= ~AC_HIT;
    }
}

bool SamusBossGanondorfAttacks_TakeDamage(BossGanon& dorf, u8& damage, bool lands) {
    const std::optional<SamusWeapon> weapon = SamusDamageRules_GetWeapon(dorf.collider.info.acHit);
    if (weapon == SamusWeapon::ChargedBeam) {
        damage = static_cast<u8>(damage + (damage + 1) / 2);
    } else if (weapon == SamusWeapon::SuperMissile) {
        damage = std::max(damage, SUPER_MISSILE_DAMAGE);
    } else if (weapon == SamusWeapon::PowerBomb) {
        // Its growing blast reaches him more than once.
        if (sFight.powerBombed) {
            return false;
        }
        sFight.powerBombed = true;
        damage = POWER_BOMB_DAMAGE;
    }
    if (!lands && !weapon.has_value()) {
        return false;
    }
    damage = static_cast<u8>(std::clamp<s32>(KNOCKDOWN_MAX_DAMAGE - sFight.knockdownDamage, 0, damage));
    sFight.knockdownDamage += damage;
    if (sFight.knockdownDamage >= KNOCKDOWN_MAX_DAMAGE) {
        dorf.timers[0] = 0;
    }
    return true;
}

// The nearest floor tile still standing, if he was knocked down over a gap.
[[nodiscard]] static std::optional<Vec3f> FindLanding(const BossGanon& dorf, PlayState* play) {
    Vec3f pos = dorf.actor.world.pos;
    if (FloorBelow(play, pos) > FLOOR_DEPTH) {
        return std::nullopt;
    }
    std::optional<Vec3f> nearest;
    f32 nearestDistance = 0.0f;
    for (Actor* prop = play->actorCtx.actorLists[ACTORCAT_PROP].head; prop != nullptr; prop = prop->next) {
        if ((prop->id != ACTOR_BG_GANON_OTYUKA) || reinterpret_cast<const BgGanonOtyuka*>(prop)->isFalling ||
            (std::abs(prop->world.pos.y) > -FLOOR_DEPTH)) {
            continue;
        }
        const f32 distance = Math_Vec3f_DistXZ(&pos, &prop->world.pos);
        if (!nearest.has_value() || (distance < nearestDistance)) {
            nearest = prop->world.pos;
            nearestDistance = distance;
        }
    }
    return nearest;
}

static void UpdateKnockdown(BossGanon& dorf, PlayState* play) {
    const bool down = IsDown(dorf);
    if (down && !sFight.down) {
        sFight.knockdownDamage = 0;
        sFight.powerBombed = false;
        sFight.landing = FindLanding(dorf, play);
    }
    sFight.down = down;
    if (down && (dorf.unk_1C2 < ON_FLOOR_STATE) && sFight.landing.has_value()) {
        Math_ApproachF(&dorf.actor.world.pos.x, sFight.landing->x, 0.15f, LANDING_MAX_STEP);
        Math_ApproachF(&dorf.actor.world.pos.z, sFight.landing->z, 0.15f, LANDING_MAX_STEP);
    }
}

static void UpdateShocked(BossGanon& dorf) {
    if (dorf.actionFunc != BossGanon_HitByLightBall) {
        sFight.recoil = 0.0f;
        sFight.screwed = false;
        return;
    }
    if (sFight.screwed && (dorf.unk_1C2 == RECOVERING_STATE)) {
        // Vanilla has him laugh off a shock that wasn't followed up.
        dorf.timers[2] = 0;
    }
    // Within reach of a plain jump.
    Vec3f& pos = dorf.actor.world.pos;
    Math_ApproachF(&pos.y, ROAM_LOW, 0.2f, SHOCKED_SINK_SPEED);
    if (sFight.recoil > 1.0f) {
        pos.x += Math_SinS(sFight.recoilYaw) * sFight.recoil;
        pos.z += Math_CosS(sFight.recoilYaw) * sFight.recoil;
        KeepInArena(pos);
        sFight.recoil *= 0.85f;
    }
}

static void StopAttacks() {
    sFight.spears.clear();
    sFight.wave.reset();
    sFight.fist = 0.0f;
    sFight.beam = 0.0f;
}

void SamusBossGanondorfAttacks_AfterUpdate(BossGanon& dorf, PlayState* play) {
    if ((dorf.csState != 0) || (Health(dorf) <= 0)) {
        StopAttacks();
        sFight.lastAction = dorf.actionFunc;
        return;
    }
    UpdateKnockdown(dorf, play);
    UpdateShocked(dorf);
    if ((dorf.actionFunc == BossGanon_ChargeBigMagic) && (dorf.unk_1C2 == BOLTS_CHARGING_STATE)) {
        dorf.timers[0] = std::min(dorf.timers[0], BOLTS_CHARGE_FRAMES);
    }
    UpdateWave(dorf, play);
    UpdateSpears(dorf, play);
    if (dorf.actionFunc == BossGanon_Wait) {
        StartRoaming(dorf, play);
    } else if (dorf.actionFunc == BossGanon_Block) {
        static_cast<void>(TryAttack(dorf, play));
    }
    sFight.lastAction = dorf.actionFunc;

    // The punch does its own hitting, so brushing against him first can't spoil the parry.
    const bool punching = dorf.actionFunc == GanondorfPunch;
    dorf.collider.info.toucher.dmgFlags = punching ? 0 : TOUCH_FLAGS;
    const bool burning = punching && (sFight.punchPhase != PunchPhase::Recover);
    Math_ApproachF(&sFight.fist, burning ? 1.0f : 0.0f, 1.0f, burning ? 0.07f : 0.12f);
    const bool sweeping = (dorf.actionFunc == GanondorfSweep) && (sFight.sweepPhase == SweepPhase::Sweep);
    Math_ApproachF(&sFight.beam, sweeping ? 1.0f : 0.0f, 1.0f, 0.34f);
}

static void DrawWave(PlayState* play) {
    if (!sFight.wave.has_value()) {
        return;
    }
    const FloorWave& wave = *sFight.wave;
    const f32 left = std::min(1.0f, (WAVE_MAX_RADIUS - wave.radius) / WAVE_FADE_RADIUS);
    const u8 alpha = static_cast<u8>(std::min(255, wave.age * WAVE_FADE_IN) * left);
    const f32 scale = wave.radius / WAVE_MODEL_RADIUS;
    const u32 scroll = play->gameplayFrames * 100;
    FrameInterpolation_RecordOpenChild(&sFight.wave, 0);
    OPEN_DISPS(play->state.gfxCtx);
    Gfx_SetupDL_25Xlu(play->state.gfxCtx);
    gDPSetPrimColor(POLY_XLU_DISP++, 0, 0, 255, 255, 170, alpha);
    gDPSetEnvColor(POLY_XLU_DISP++, 150, 255, 0, 128);
    gSPSegment(POLY_XLU_DISP++, 0x08,
               reinterpret_cast<uintptr_t>(
                   Gfx_TwoTexScrollEx(play->state.gfxCtx, 0, scroll, 0, 64, 32, 1, scroll, 0, 64, 32, 100, 0, 100, 0)));
    Matrix_Translate(wave.center.x, wave.center.y, wave.center.z, MTXMODE_NEW);
    Matrix_Scale(scale, WAVE_MODEL_HEIGHT, scale, MTXMODE_APPLY);
    gSPMatrix(POLY_XLU_DISP++, MATRIX_NEWMTX(play->state.gfxCtx), G_MTX_NOPUSH | G_MTX_LOAD | G_MTX_MODELVIEW);
    gSPDisplayList(POLY_XLU_DISP++, reinterpret_cast<Gfx*>(const_cast<char*>(gGanondorfShockwaveDL)));
    CLOSE_DISPS(play->state.gfxCtx);
    FrameInterpolation_RecordCloseChild();
}

static void DrawFist(const BossGanon& dorf, PlayState* play) {
    if (sFight.fist <= 0.01f) {
        return;
    }
    const f32 flicker = 0.9f + 0.1f * sinf(play->gameplayFrames * 1.9f);
    const f32 radius = FIST_FIRE_RADIUS * sFight.fist * flicker;
    const s16 spin = static_cast<s16>(play->gameplayFrames * 0x900);
    FrameInterpolation_RecordOpenChild(&sFight.fist, 0);
    SamusTwinrova_BeginNoise(play, DARK_GLOW, NOISE_SCROLL_RATE, true);
    SamusTwinrova_DrawMesh(play, TwinrovaMesh::Sphere, { dorf.unk_260, spin, 0, radius, radius, DARK_CORE, 170 });
    SamusTwinrova_BeginNoise(play, DARK_GLOW, NOISE_SCROLL_RATE, false);
    SamusTwinrova_DrawMesh(play, TwinrovaMesh::Sphere,
                           { dorf.unk_260, static_cast<s16>(-spin), 0, radius * 1.6f, radius * 1.6f, DARK_GLOW, 220 });
    FrameInterpolation_RecordCloseChild();
}

static void DrawSpears(PlayState* play) {
    if (sFight.spears.empty()) {
        return;
    }
    SamusTwinrova_BeginNoise(play, DARK_GLOW, NOISE_SCROLL_RATE, true);
    for (const Spear& spear : sFight.spears) {
        const f32 formed = std::min(1.0f, static_cast<f32>(spear.age + 1) / SPEAR_FORM_FRAMES);
        const f32 left = 1.0f - static_cast<f32>(spear.landedAge) / (SPEAR_LANDED_FRAMES + 1);
        FrameInterpolation_RecordOpenChild(&sFight.nextSpearId, spear.id);
        SamusTwinrova_DrawMesh(play, TwinrovaMesh::Lance,
                               { spear.pos, 0, -0x4000, SPEAR_RADIUS * formed * left, SPEAR_LENGTH * formed, DARK_CORE,
                                 static_cast<u8>(255 * left) });
        FrameInterpolation_RecordCloseChild();
    }
}

static void DrawSweep(const BossGanon& dorf, PlayState* play) {
    const bool aiming = (dorf.actionFunc == GanondorfSweep) && (sFight.sweepPhase == SweepPhase::Aim);
    if (!aiming && (sFight.beam <= 0.0f)) {
        return;
    }
    const Vec3f& hand = dorf.unk_260;
    const Vec3f origin = SweepOrigin(dorf);
    const Vec3f end = SweepPoint(origin, SWEEP_DRAWN_LENGTH);
    if (aiming) {
        // A thin line shows where the sweep starts and how high it runs.
        const f32 ready = std::min(1.0f, static_cast<f32>(sFight.frame) / SWEEP_AIM_FRAMES);
        SamusBeam_DrawRay(play, end, origin, 1.0f, 5.0f, DARK_CORE, DARK_GLOW, static_cast<u8>(60 + 140 * ready));
        return;
    }
    const u8 alpha = static_cast<u8>(255 * sFight.beam);
    SamusBeam_DrawRay(play, end, origin, 7.0f, 24.0f, DARK_CORE, DARK_GLOW, alpha);
    // Rays fade toward their tails, so the short link from his hand is drawn both ways.
    SamusBeam_DrawRay(play, origin, hand, 7.0f, 20.0f, DARK_CORE, DARK_GLOW, alpha);
    SamusBeam_DrawRay(play, hand, origin, 7.0f, 20.0f, DARK_CORE, DARK_GLOW, alpha);
}

void SamusBossGanondorfAttacks_Draw(const BossGanon& dorf, PlayState* play) {
    DrawWave(play);
    DrawSweep(dorf, play);
    DrawSpears(play);
    DrawFist(dorf, play);
}

void SamusBossGanondorfAttacks_Reset() {
    sFight = FightState{};
}
