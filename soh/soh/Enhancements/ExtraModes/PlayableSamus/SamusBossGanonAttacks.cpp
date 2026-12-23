#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <vector>

#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/MorphBall.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusAura.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusBossGanonAttacks.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusBossTwinrovaHazards.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusDamageRules.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusEnemyAi.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusPowerBomb.h"
#include "soh/frame_interpolation.h"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "objects/object_ganon2/object_ganon2.h"
#include "objects/object_ganon_anime3/object_ganon_anime3.h"
#include "overlays/actors/ovl_Boss_Ganon2/z_boss_ganon2.h"
#include "overlays/actors/ovl_Demo_Gj/z_demo_gj.h"
void func_808FD4D4(BossGanon2* ganon, PlayState* play, s16 feet, s16 dust);
void func_808FFAC8(BossGanon2* ganon, PlayState* play, u8 follow);
void func_808FFDB0(BossGanon2* ganon, PlayState* play);
void func_808FFEBC(BossGanon2* ganon, PlayState* play);
void func_808FFFE0(BossGanon2* ganon, PlayState* play);
void func_80900344(BossGanon2* ganon, PlayState* play);
void func_80900580(BossGanon2* ganon, PlayState* play);
void func_80900650(BossGanon2* ganon, PlayState* play);
void func_808FD5F4(BossGanon2* ganon, PlayState* play);
void func_80900890(BossGanon2* ganon, PlayState* play);
void func_8090120C(BossGanon2* ganon, PlayState* play);
}

namespace {

enum class Attack { None, Charge, Blades, Slam };
enum class ChargePhase { WindUp, Rush, Skid, Crash };
enum class CrashPhase { Reel, Dazed, Rise };
enum class SlamPhase { Crouch, Leap, Land };

struct AttackChance {
    Attack attack;
    f32 weight;
};

struct Blade {
    Vec3f pos;
    s16 yaw;
    s16 age;
    s32 id;
};

struct Burst {
    Vec3f pos;
    s16 age;
};

struct Sword {
    Vec3f hilt;
    Vec3f tip;
    bool seen;
};

struct FightState {
    BossGanon2ActionFunc lastAction = nullptr;
    Attack lastAttack = Attack::None;
    s16 cooldown = 0;
    s16 frame = 0;

    ChargePhase chargePhase = ChargePhase::WindUp;
    CrashPhase crashPhase = CrashPhase::Reel;
    bool chargeLanded = false;

    SlamPhase slamPhase = SlamPhase::Crouch;
    Vec3f leapFrom = {};
    Vec3f leapTo = {};

    s16 underFrames = 0;
    bool stomped = false;

    bool enraged = false;
    f32 burn = 0.0f;
    bool throwingBlades = false;
    s32 swingsLeft = 0;
    bool swingReleased = false;
    std::array<Sword, 2> swords = {};

    std::vector<Blade> blades;
    s32 nextBladeId = 0;
    std::optional<Burst> burst;
    TwinrovaPatches flames;

    bool tailOpen = false;
    std::optional<SamusWeapon> tailWeapon;
    bool passable = false;
};

} // namespace

static constexpr s32 CHARGE_HEALTH = 20;
static constexpr s32 ENRAGED_HEALTH = 10;
static constexpr f32 FLOOR_Y = 1086.0f;
static constexpr Vec3f ARENA_CENTER = { -200.0f, FLOOR_Y, -200.0f };
// The ring of fire burns 784 out.
static constexpr f32 FIRE_RING_RADIUS = 784.0f;
static constexpr f32 GANON_BOUNDS = 640.0f;
static constexpr s16 FACING_HALF_ARC = 0x2800;
static constexpr s32 HEAD_ELEMENT = 0;
static constexpr s32 TAIL_ELEMENT = 15;
static constexpr s32 RIGHT_SWORD_LIMB = 13;

static constexpr s16 FIRST_COOLDOWN = 40;
static constexpr f32 COOLDOWN = 70.0f;
static constexpr f32 COOLDOWN_SPREAD = 50.0f;
static constexpr f32 ENRAGED_COOLDOWN = 35.0f;
static constexpr f32 ENRAGED_COOLDOWN_SPREAD = 30.0f;

static constexpr f32 KNOCKBACK_SPEED = 9.0f;
static constexpr f32 KNOCKBACK_LIFT = 6.0f;
static constexpr u32 HEAVY_DAMAGE = 0x30;
static constexpr u32 LIGHT_DAMAGE = 0x20;

// Where a Morph Ball is under him, and how long he puts up with it.
static constexpr f32 UNDER_RADIUS = 85.0f;
static constexpr s16 UNDER_PATIENCE = 36;
static constexpr s16 STOMP_RAISE_FRAMES = 15;
static constexpr s16 STOMP_FRAMES = 30;
// From his foot leaving the floor to it coming down in his walk.
static constexpr f32 STOMP_ANIM_START = 3.0f;
static constexpr f32 STOMP_ANIM_END = 13.0f;
static constexpr f32 STOMP_RADIUS = 95.0f;

static constexpr f32 CHARGE_MIN_DISTANCE = 170.0f;
static constexpr s16 CHARGE_WINDUP_FRAMES = 26;
static constexpr f32 CHARGE_BACK_SPEED = -2.5f;
static constexpr f32 CHARGE_SPEED = 13.0f;
static constexpr f32 CHARGE_ACCEL = 2.0f;
static constexpr s16 CHARGE_AIM_FRAMES = 4;
static constexpr s16 CHARGE_TURN_STEP = 0x90;
static constexpr s16 CHARGE_MAX_FRAMES = 80;
static constexpr f32 CHARGE_OVERRUN = 420.0f;
static constexpr f32 CHARGE_ANIM_SPEED = 3.0f;
static constexpr f32 CHARGE_HIT_AHEAD = 30.0f;
static constexpr f32 CHARGE_HIT_RADIUS = 78.0f;
static constexpr f32 CHARGE_HIT_HEIGHT = 120.0f;
static constexpr s16 SKID_FRAMES = 26;
static constexpr f32 RUBBLE_TOUCH_RANGE = 110.0f;
static constexpr f32 RUBBLE_WALL_RANGE = 200.0f;
static constexpr s16 RUBBLE_AHEAD_ARC = 0x3000;
static constexpr f32 CRASH_RECOIL_SPEED = -7.0f;
static constexpr s16 CRASH_DAZED_FRAMES = 45;

static constexpr f32 BLADES_MIN_DISTANCE = 180.0f;
static constexpr s32 BLADES_SWINGS = 2;
static constexpr f32 BLADE_START_AHEAD = 90.0f;
static constexpr f32 BLADE_SPEED = 17.0f;
static constexpr s16 BLADE_MAX_AIM = 0x1000;
static constexpr s16 BLADE_FAN = 0x0C00;
static constexpr f32 BLADE_HALF_WIDTH = 26.0f;
static constexpr f32 BLADE_LENGTH = 105.0f;
static constexpr f32 BLADE_HEIGHT = 95.0f;
static constexpr f32 BLADE_HIT_HEIGHT = 65.0f;
static constexpr s16 BLADE_GROW_FRAMES = 4;
static constexpr s16 BLADE_TRAIL_INTERVAL = 3;
static constexpr s16 BLADE_TRAIL_FRAMES = 18;
static constexpr f32 BLADE_TRAIL_SIZE = 0.8f;
static constexpr f32 BLADE_RUBBLE_RANGE = 70.0f;

static constexpr f32 SLAM_MIN_DISTANCE = 140.0f;
static constexpr f32 SLAM_MAX_DISTANCE = 700.0f;
static constexpr s16 SLAM_CROUCH_FRAMES = 18;
static constexpr s16 SLAM_LEAP_FRAMES = 28;
static constexpr s16 SLAM_TRACK_FRAMES = 12;
static constexpr s16 SLAM_LAND_FRAMES = 26;
static constexpr f32 SLAM_HEIGHT = 230.0f;
static constexpr f32 SLAM_RADIUS = 110.0f;
static constexpr f32 SLAM_HIT_HEIGHT = 60.0f;
static constexpr f32 SLAM_RUBBLE_RANGE = 170.0f;
static constexpr s16 BURST_FRAMES = 12;

static constexpr f32 ENRAGE_FRAMES = 44.0f;
// Vanilla's swings land this long before their animations end.
static constexpr f32 SWING_HIT_FROM_END = 20.0f;

static constexpr u8 CHARGED_BEAM_DAMAGE = 3;
static constexpr u8 MISSILE_DAMAGE = 2;
static constexpr u8 SUPER_MISSILE_DAMAGE = 4;
static constexpr u8 BOMB_DAMAGE = 4;
static constexpr u8 POWER_BOMB_DAMAGE = 6;
static constexpr u8 SCREW_ATTACK_DAMAGE = 3;
static constexpr u8 SPEED_BOOSTER_DAMAGE = 8;
static constexpr f32 RAM_REACH = 80.0f;
// The tail's end hangs above a bomb on the floor, so its blast is measured from down here.
static constexpr f32 TAIL_BLAST_HEIGHT = 30.0f;

static constexpr s32 FIRE_SCROLL_RATE = 24;
static constexpr s32 BLADE_RINGS = 5;
static constexpr s32 BLADE_RING_SIZE = 5;
static constexpr f32 BLADE_MESH_UNIT = 1000.0f;
static constexpr s16 BLADE_TEX_REPEAT = 2048;

// Stands in for the attacker when the mod decides his tail was hit.
static ColliderInfo sTailHitInfo = {};
static FightState sFight;

static void GanonStomp(BossGanon2* ganon, PlayState* play);
static void GanonCharge(BossGanon2* ganon, PlayState* play);
static void GanonSlam(BossGanon2* ganon, PlayState* play);
static void GanonEnrage(BossGanon2* ganon, PlayState* play);

[[nodiscard]] static bool IsActive() {
    return CVAR_PLAYABLE_SAMUS_VALUE && CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_VALUE;
}

[[nodiscard]] static AnimationHeader* Anim(const char* name) {
    return reinterpret_cast<AnimationHeader*>(const_cast<char*>(name));
}

[[nodiscard]] static s32 Health(const BossGanon2& ganon) {
    return static_cast<s8>(ganon.actor.colChkInfo.health);
}

// Not in his intro, knocked down or awaiting the final blow.
[[nodiscard]] static bool IsFighting(const BossGanon2& ganon) {
    return (ganon.unk_337 == 1) && (ganon.subCamId == 0) && (Health(ganon) > 0) &&
           (ganon.actionFunc != func_808FD5F4) && (ganon.actionFunc != func_80900890) &&
           (ganon.actionFunc != func_8090120C);
}

[[nodiscard]] static bool IsOwnAction(const BossGanon2& ganon) {
    return (ganon.actionFunc == GanonStomp) || (ganon.actionFunc == GanonCharge) || (ganon.actionFunc == GanonSlam) ||
           (ganon.actionFunc == GanonEnrage);
}

[[nodiscard]] static bool IsRushing(const BossGanon2& ganon) {
    return (ganon.actionFunc == GanonCharge) && (sFight.chargePhase == ChargePhase::Rush);
}

[[nodiscard]] static bool IsCrashed(const BossGanon2& ganon) {
    return (ganon.actionFunc == GanonCharge) && (sFight.chargePhase == ChargePhase::Crash);
}

[[nodiscard]] static bool IsAirborne(const BossGanon2& ganon) {
    return (ganon.actionFunc == GanonSlam) && (sFight.slamPhase == SlamPhase::Leap);
}

[[nodiscard]] static s16 YawToSamus(const BossGanon2& ganon) {
    return static_cast<s16>(ganon.actor.yawTowardsPlayer - ganon.actor.shape.rot.y);
}

[[nodiscard]] static bool FacesSamus(const BossGanon2& ganon) {
    return std::abs(YawToSamus(ganon)) < FACING_HALF_ARC;
}

[[nodiscard]] static bool CanAttack(PlayState* play) {
    const Player& player = *GET_PLAYER(play);
    return SamusTwinrova_CanBeHit(player) && !Player_InCsMode(play) && !(player.stateFlags1 & PLAYER_STATE1_DEAD);
}

[[nodiscard]] static f32 DistanceFromCenter(const Vec3f& pos) {
    return sqrtf(SQ(pos.x - ARENA_CENTER.x) + SQ(pos.z - ARENA_CENTER.z));
}

static void KeepInArena(Vec3f& pos) {
    const f32 distance = DistanceFromCenter(pos);
    if (distance > GANON_BOUNDS) {
        const f32 share = GANON_BOUNDS / distance;
        pos.x = ARENA_CENTER.x + (pos.x - ARENA_CENTER.x) * share;
        pos.z = ARENA_CENTER.z + (pos.z - ARENA_CENTER.z) * share;
    }
}

static void BackToGuard(BossGanon2& ganon, PlayState* play) {
    ganon.actor.gravity = -1.0f;
    func_808FFDB0(&ganon, play);
}

static void Embers(PlayState* play, const Vec3f& center, s32 count, f32 spread, f32 speed) {
    Color_RGBA8 prim = { 255, 225, 130, 255 };
    Color_RGBA8 env = { 255, 60, 0, 255 };
    Vec3f accel = { 0.0f, 0.3f, 0.0f };
    for (s32 i = 0; i < count; i++) {
        Vec3f pos = { center.x + Rand_CenteredFloat(spread), center.y + Rand_ZeroFloat(spread * 0.5f),
                      center.z + Rand_CenteredFloat(spread) };
        Vec3f velocity = { Rand_CenteredFloat(speed), Rand_ZeroFloat(speed), Rand_CenteredFloat(speed) };
        EffectSsKiraKira_SpawnDispersed(play, &pos, &velocity, &accel, &prim, &env, 2200, 14);
    }
}

static void HitSamus(BossGanon2& ganon, PlayState* play, s16 yaw, u32 damage) {
    Actor_SetPlayerKnockbackLarge(play, &ganon.actor, KNOCKBACK_SPEED, yaw, KNOCKBACK_LIFT, damage);
}

[[nodiscard]] static bool IsBreakableRubble(const Actor& actor) {
    const s32 type = actor.params & 0xFF;
    return (actor.id == ACTOR_DEMO_GJ) && (actor.update != nullptr) &&
           ((type == DEMOGJ_TYPE_DESTRUCTABLE_RUBBLE_1) || (type == DEMOGJ_TYPE_DESTRUCTABLE_RUBBLE_2) ||
            (type == DEMOGJ_TYPE_DESTRUCTABLE_RUBBLE_TALL));
}

template <typename Accept> [[nodiscard]] static DemoGj* FindRubble(PlayState* play, Accept accept) {
    for (Actor* prop = play->actorCtx.actorLists[ACTORCAT_PROP].head; prop != nullptr; prop = prop->next) {
        if (IsBreakableRubble(*prop) && !reinterpret_cast<DemoGj*>(prop)->killFlag && accept(*prop)) {
            return reinterpret_cast<DemoGj*>(prop);
        }
    }
    return nullptr;
}

[[nodiscard]] static DemoGj* RubbleNear(PlayState* play, const Vec3f& pos, f32 range) {
    Vec3f from = pos;
    return FindRubble(play, [&](Actor& rubble) { return Math_Vec3f_DistXZ(&from, &rubble.world.pos) < range; });
}

static void SmashRubble(DemoGj& rubble, s16 yaw) {
    rubble.unk_26C = { Math_SinS(yaw), 0.0f, Math_CosS(yaw) };
    rubble.killFlag = true;
}

static void StartAction(BossGanon2& ganon, BossGanon2ActionFunc action) {
    ganon.actionFunc = action;
    sFight.frame = 0;
    Audio_StopSfxById(NA_SE_EN_MGANON_UNARI);
}

static void StartStomp(BossGanon2& ganon) {
    StartAction(ganon, GanonStomp);
    sFight.underFrames = 0;
    sFight.stomped = false;
    Animation_Change(&ganon.skelAnime, Anim(gGanonWalkAnim), (STOMP_ANIM_END - STOMP_ANIM_START) / STOMP_RAISE_FRAMES,
                     STOMP_ANIM_START, STOMP_ANIM_END, ANIMMODE_ONCE, -5.0f);
    Audio_PlayActorSound2(&ganon.actor, NA_SE_EN_MGANON_BREATH);
}

static void GanonStomp(BossGanon2* ganon, PlayState* play) {
    if (!IsActive()) {
        BackToGuard(*ganon, play);
        return;
    }
    SkelAnime_Update(&ganon->skelAnime);
    sFight.frame++;
    Math_ApproachZeroF(&ganon->actor.speedXZ, 0.5f, 1.0f);
    if (!sFight.stomped && (sFight.frame > STOMP_RAISE_FRAMES)) {
        sFight.stomped = true;
        func_808FD4D4(ganon, play, 1, 3);
        Audio_PlayActorSound2(&ganon->actor, NA_SE_EN_MGANON_SWDIMP);
        const Player& player = *GET_PLAYER(play);
        if ((ganon->actor.xzDistToPlayer < STOMP_RADIUS) && SamusTwinrova_CanBeHit(player) &&
            (player.actor.world.pos.y < ganon->actor.world.pos.y + 30.0f)) {
            HitSamus(*ganon, play, ganon->actor.yawTowardsPlayer, LIGHT_DAMAGE);
        }
    }
    if (sFight.frame >= STOMP_FRAMES) {
        BackToGuard(*ganon, play);
    }
}

static void SetChargePhase(ChargePhase phase) {
    sFight.chargePhase = phase;
    sFight.frame = 0;
}

static void StartCharge(BossGanon2& ganon) {
    StartAction(ganon, GanonCharge);
    SetChargePhase(ChargePhase::WindUp);
    sFight.chargeLanded = false;
    Animation_MorphToLoop(&ganon.skelAnime, Anim(gGanonGuardWalkAnim), -6.0f);
    Audio_PlayActorSound2(&ganon.actor, NA_SE_EN_MGANON_ROAR);
}

static void StartSkid(BossGanon2& ganon) {
    SetChargePhase(ChargePhase::Skid);
    Animation_MorphToLoop(&ganon.skelAnime, Anim(gGanonGuardIdleAnim), -8.0f);
}

static void StartCrash(BossGanon2& ganon, DemoGj& rubble, PlayState* play) {
    SmashRubble(rubble, ganon.actor.world.rot.y);
    SetChargePhase(ChargePhase::Crash);
    sFight.crashPhase = CrashPhase::Reel;
    ganon.actor.speedXZ = CRASH_RECOIL_SPEED;
    Animation_MorphToPlayOnce(&ganon.skelAnime, Anim(gGanonStunStartAnim), -3.0f);
    Actor_RequestQuakeAndRumble(&ganon.actor, play, 6, 24);
    Audio_PlayActorSound2(&ganon.actor, NA_SE_EV_GRAVE_EXPLOSION);
    Audio_PlayActorSound2(&ganon.actor, NA_SE_EN_MGANON_DAMAGE);
}

static void StepChargeWindUp(BossGanon2& ganon, PlayState* play) {
    Math_ApproachS(&ganon.actor.world.rot.y, ganon.actor.yawTowardsPlayer, 3, 0x1000);
    Math_ApproachF(&ganon.actor.speedXZ, CHARGE_BACK_SPEED, 0.5f, 0.5f);
    if ((sFight.frame % 10) == 5) {
        func_808FD4D4(&ganon, play, ((sFight.frame / 10) % 2) + 1, 3);
    }
    if (sFight.frame >= CHARGE_WINDUP_FRAMES) {
        SetChargePhase(ChargePhase::Rush);
        ganon.actor.speedXZ = 0.0f;
        Animation_MorphToLoop(&ganon.skelAnime, Anim(gGanonWalkAnim), -4.0f);
        ganon.skelAnime.playSpeed = CHARGE_ANIM_SPEED;
        Audio_PlayActorSound2(&ganon.actor, NA_SE_EN_MGANON_SWORD);
    }
}

static void LandCharge(BossGanon2& ganon, PlayState* play) {
    const Player& player = *GET_PLAYER(play);
    const Vec3f& pos = ganon.actor.world.pos;
    const s16 yaw = ganon.actor.world.rot.y;
    Vec3f front = { pos.x + Math_SinS(yaw) * CHARGE_HIT_AHEAD, pos.y, pos.z + Math_CosS(yaw) * CHARGE_HIT_AHEAD };
    Vec3f samus = player.actor.world.pos;
    if (sFight.chargeLanded || !SamusTwinrova_CanBeHit(player) || (samus.y > pos.y + CHARGE_HIT_HEIGHT) ||
        (Math_Vec3f_DistXZ(&front, &samus) > CHARGE_HIT_RADIUS)) {
        return;
    }
    sFight.chargeLanded = true;
    // Thrown off to the side he caught her on, out of his way.
    const s16 side = (static_cast<s16>(Math_Vec3f_Yaw(&front, &samus) - yaw) >= 0) ? 0x2000 : -0x2000;
    HitSamus(ganon, play, static_cast<s16>(yaw + side), HEAVY_DAMAGE);
    Audio_PlayActorSound2(&ganon.actor, NA_SE_EN_MGANON_SWDIMP);
}

static void StepChargeRush(BossGanon2& ganon, PlayState* play) {
    Actor& actor = ganon.actor;
    const bool passed = (sFight.frame > CHARGE_AIM_FRAMES) && (std::abs(YawToSamus(ganon)) > 0x4000);
    if (!passed) {
        const s16 step = (sFight.frame <= CHARGE_AIM_FRAMES) ? 0x800 : CHARGE_TURN_STEP;
        Math_ApproachS(&actor.world.rot.y, actor.yawTowardsPlayer, 1, step);
    }
    Math_ApproachF(&actor.speedXZ, CHARGE_SPEED, 1.0f, CHARGE_ACCEL);
    if (Animation_OnFrame(&ganon.skelAnime, 13.0f)) {
        func_808FD4D4(&ganon, play, 1, 2);
    } else if (Animation_OnFrame(&ganon.skelAnime, 28.0f)) {
        func_808FD4D4(&ganon, play, 2, 2);
    }
    LandCharge(ganon, play);

    const s16 heading = actor.world.rot.y;
    const f32 range = (actor.bgCheckFlags & BGCHECKFLAG_WALL) ? RUBBLE_WALL_RANGE : RUBBLE_TOUCH_RANGE;
    DemoGj* rubble = FindRubble(play, [&](Actor& piece) {
        const s16 off = static_cast<s16>(Math_Vec3f_Yaw(&actor.world.pos, &piece.world.pos) - heading);
        return (std::abs(off) < RUBBLE_AHEAD_ARC) && (Math_Vec3f_DistXZ(&actor.world.pos, &piece.world.pos) < range);
    });
    if (rubble != nullptr) {
        StartCrash(ganon, *rubble, play);
        return;
    }
    const Vec3f outward = { actor.world.pos.x - ARENA_CENTER.x, 0.0f, actor.world.pos.z - ARENA_CENTER.z };
    const bool atEdge = (DistanceFromCenter(actor.world.pos) > GANON_BOUNDS - 20.0f) &&
                        (outward.x * Math_SinS(heading) + outward.z * Math_CosS(heading) > 0.0f);
    if (atEdge || (actor.bgCheckFlags & BGCHECKFLAG_WALL) || (passed && (actor.xzDistToPlayer > CHARGE_OVERRUN)) ||
        (sFight.frame >= CHARGE_MAX_FRAMES)) {
        StartSkid(ganon);
    }
}

// His own momentum leaves him reeling; Samus didn't stun him.
[[nodiscard]] static bool StepChargeCrash(BossGanon2& ganon) {
    Math_ApproachZeroF(&ganon.actor.speedXZ, 0.3f, 1.0f);
    const bool played = ganon.skelAnime.curFrame >= ganon.skelAnime.endFrame;
    switch (sFight.crashPhase) {
        case CrashPhase::Reel:
            if (played) {
                sFight.crashPhase = CrashPhase::Dazed;
                sFight.frame = 0;
                Animation_MorphToLoop(&ganon.skelAnime, Anim(gGanonStunLoopAnim), 0.0f);
            }
            return false;
        case CrashPhase::Dazed:
            if (sFight.frame >= CRASH_DAZED_FRAMES) {
                sFight.crashPhase = CrashPhase::Rise;
                Animation_MorphToPlayOnce(&ganon.skelAnime, Anim(gGanonStunEndAnim), -5.0f);
            }
            return false;
        default:
            return played;
    }
}

static void GanonCharge(BossGanon2* ganon, PlayState* play) {
    if (!IsActive()) {
        BackToGuard(*ganon, play);
        return;
    }
    SkelAnime_Update(&ganon->skelAnime);
    sFight.frame++;
    switch (sFight.chargePhase) {
        case ChargePhase::WindUp:
            StepChargeWindUp(*ganon, play);
            func_808FFAC8(ganon, play, 1);
            break;
        case ChargePhase::Rush:
            StepChargeRush(*ganon, play);
            Math_ApproachS(&ganon->unk_31A, 0, 5, 0x7D0);
            break;
        case ChargePhase::Skid:
            Math_ApproachZeroF(&ganon->actor.speedXZ, 0.2f, 1.0f);
            if ((sFight.frame <= 12) && ((sFight.frame % 4) == 1)) {
                func_808FD4D4(ganon, play, 0, 2);
            }
            if (sFight.frame >= SKID_FRAMES) {
                BackToGuard(*ganon, play);
            }
            break;
        case ChargePhase::Crash:
            if (StepChargeCrash(*ganon)) {
                BackToGuard(*ganon, play);
            }
            break;
    }
}

static void StartBlades(BossGanon2& ganon, PlayState* play) {
    ganon.unk_311 = 0;
    sFight.throwingBlades = true;
    sFight.swingsLeft = BLADES_SWINGS - 1;
    func_80900580(&ganon, play);
}

static void AddBlade(const BossGanon2& ganon, s16 yaw) {
    const Vec3f& pos = ganon.actor.world.pos;
    sFight.blades.push_back(
        { { pos.x + Math_SinS(yaw) * BLADE_START_AHEAD, FLOOR_Y, pos.z + Math_CosS(yaw) * BLADE_START_AHEAD },
          yaw,
          0,
          sFight.nextBladeId++ });
}

// The first swing sends three, the second two into the gaps between them.
static void ReleaseBlades(BossGanon2& ganon) {
    const s16 aim = std::clamp<s16>(YawToSamus(ganon), -BLADE_MAX_AIM, BLADE_MAX_AIM);
    const s16 yaw = static_cast<s16>(ganon.actor.shape.rot.y + aim);
    if (ganon.unk_311 == 0) {
        AddBlade(ganon, yaw);
        AddBlade(ganon, static_cast<s16>(yaw - BLADE_FAN));
        AddBlade(ganon, static_cast<s16>(yaw + BLADE_FAN));
    } else {
        AddBlade(ganon, static_cast<s16>(yaw - BLADE_FAN / 2));
        AddBlade(ganon, static_cast<s16>(yaw + BLADE_FAN / 2));
    }
    Audio_PlayActorSound2(&ganon.actor, NA_SE_EN_FANTOM_FIRE);
}

// Every swing sends blades once he's enraged; from afar he always swings twice.
static void UpdateSwings(BossGanon2& ganon, PlayState* play) {
    if (ganon.actionFunc != func_80900650) {
        if ((sFight.lastAction == func_80900650) && (ganon.actionFunc == func_808FFEBC) && (sFight.swingsLeft > 0)) {
            sFight.swingsLeft--;
            ganon.unk_311 = 1;
            func_80900580(&ganon, play);
        } else {
            sFight.throwingBlades = false;
            sFight.swingsLeft = 0;
        }
        sFight.swingReleased = false;
        return;
    }
    const bool struck = ganon.skelAnime.curFrame >= ganon.unk_198;
    if (!struck) {
        // Up close, vanilla goes straight on to the second swing itself.
        if (sFight.swingReleased) {
            sFight.swingsLeft = 0;
        }
        sFight.swingReleased = false;
    } else if (!sFight.swingReleased) {
        sFight.swingReleased = true;
        if (sFight.enraged) {
            ReleaseBlades(ganon);
        }
    }
}

[[nodiscard]] static bool BladeHits(const Blade& blade, const Player& player) {
    const Vec3f& samus = player.actor.world.pos;
    const f32 dx = samus.x - blade.pos.x;
    const f32 dz = samus.z - blade.pos.z;
    const f32 along = dx * Math_SinS(blade.yaw) + dz * Math_CosS(blade.yaw);
    const f32 across = dx * Math_CosS(blade.yaw) - dz * Math_SinS(blade.yaw);
    return (along < 15.0f) && (along > -BLADE_LENGTH * 0.7f) && (std::abs(across) < BLADE_HALF_WIDTH) &&
           (samus.y < FLOOR_Y + BLADE_HIT_HEIGHT);
}

static void UpdateBlades(BossGanon2& ganon, PlayState* play) {
    const Player& player = *GET_PLAYER(play);
    std::erase_if(sFight.blades, [&](Blade& blade) {
        blade.age++;
        blade.pos.x += Math_SinS(blade.yaw) * BLADE_SPEED;
        blade.pos.z += Math_CosS(blade.yaw) * BLADE_SPEED;
        if ((blade.age % BLADE_TRAIL_INTERVAL) == 0) {
            const Vec3f behind = { blade.pos.x - Math_SinS(blade.yaw) * BLADE_LENGTH * 0.8f, FLOOR_Y,
                                   blade.pos.z - Math_CosS(blade.yaw) * BLADE_LENGTH * 0.8f };
            SamusTwinrova_AddPatch(sFight.flames, TwinrovaElement::Fire, behind, BLADE_TRAIL_FRAMES, BLADE_TRAIL_SIZE,
                                   false);
        }
        if (SamusTwinrova_CanBeHit(player) && !Player_InCsMode(play) && BladeHits(blade, player)) {
            HitSamus(ganon, play, blade.yaw, LIGHT_DAMAGE);
        }
        const bool blocked = RubbleNear(play, blade.pos, BLADE_RUBBLE_RANGE) != nullptr;
        if (blocked) {
            Embers(play, blade.pos, 14, 50.0f, 12.0f);
            SoundSource_PlaySfxAtFixedWorldPos(play, &blade.pos, 20, NA_SE_EN_TWINROBA_FIRE_EXP);
        }
        return blocked || (DistanceFromCenter(blade.pos) > FIRE_RING_RADIUS);
    });
}

static void SetSlamPhase(SlamPhase phase) {
    sFight.slamPhase = phase;
    sFight.frame = 0;
}

static void StartSlam(BossGanon2& ganon) {
    StartAction(ganon, GanonSlam);
    SetSlamPhase(SlamPhase::Crouch);
    Animation_MorphToLoop(&ganon.skelAnime, Anim(gGanonGuardIdleAnim), -6.0f);
    Audio_PlayActorSound2(&ganon.actor, NA_SE_EN_MGANON_ROAR);
}

static void StartLeap(BossGanon2& ganon, PlayState* play) {
    SetSlamPhase(SlamPhase::Leap);
    sFight.leapFrom = ganon.actor.world.pos;
    sFight.leapTo = GET_PLAYER(play)->actor.world.pos;
    ganon.actor.gravity = 0.0f;
    ganon.actor.speedXZ = 0.0f;
    AnimationHeader* swing = Anim(gGanonRightSwordSwingAnim);
    const f32 last = Animation_GetLastFrame(swing);
    // His sword comes down as he does.
    Animation_Change(&ganon.skelAnime, swing, (last - SWING_HIT_FROM_END) / SLAM_LEAP_FRAMES, 0.0f, last, ANIMMODE_ONCE,
                     -5.0f);
    func_808FD4D4(&ganon, play, 0, 3);
    Audio_PlayActorSound2(&ganon.actor, NA_SE_EN_MGANON_SWORD);
}

static void LandSlam(BossGanon2& ganon, PlayState* play) {
    SetSlamPhase(SlamPhase::Land);
    ganon.actor.world.pos.y = FLOOR_Y;
    ganon.actor.gravity = -1.0f;
    ganon.skelAnime.playSpeed = 1.0f;
    sFight.burst = Burst{ ganon.actor.world.pos, 0 };
    func_808FD4D4(&ganon, play, 0, 5);
    Actor_RequestQuakeAndRumble(&ganon.actor, play, 7, 24);
    Audio_PlayActorSound2(&ganon.actor, NA_SE_IT_BOMB_EXPLOSION);
    Audio_PlayActorSound2(&ganon.actor, NA_SE_EN_TWINROBA_FIRE_EXP);
    Embers(play, ganon.actor.world.pos, 30, 200.0f, 16.0f);
    while (DemoGj* rubble = RubbleNear(play, ganon.actor.world.pos, SLAM_RUBBLE_RANGE)) {
        SmashRubble(*rubble, Math_Vec3f_Yaw(&ganon.actor.world.pos, &rubble->dyna.actor.world.pos));
    }
    const Player& player = *GET_PLAYER(play);
    if ((ganon.actor.xzDistToPlayer < SLAM_RADIUS) && SamusTwinrova_CanBeHit(player) &&
        (player.actor.world.pos.y < FLOOR_Y + SLAM_HIT_HEIGHT)) {
        HitSamus(ganon, play, ganon.actor.yawTowardsPlayer, HEAVY_DAMAGE);
    }
}

static void StepLeap(BossGanon2& ganon, PlayState* play) {
    if (sFight.frame <= SLAM_TRACK_FRAMES) {
        sFight.leapTo = GET_PLAYER(play)->actor.world.pos;
        KeepInArena(sFight.leapTo);
        Math_ApproachS(&ganon.actor.world.rot.y, Math_Vec3f_Yaw(&sFight.leapFrom, &sFight.leapTo), 2, 0x1000);
    }
    const f32 t = std::min(1.0f, static_cast<f32>(sFight.frame) / SLAM_LEAP_FRAMES);
    // Closes on the point she held rather than jumping to it as it moves.
    Vec3f& pos = ganon.actor.world.pos;
    const f32 share = 1.0f / std::max(1, SLAM_LEAP_FRAMES - sFight.frame + 1);
    pos.x += (sFight.leapTo.x - pos.x) * share;
    pos.z += (sFight.leapTo.z - pos.z) * share;
    pos.y = FLOOR_Y + SLAM_HEIGHT * 4.0f * t * (1.0f - t);
    ganon.actor.velocity.y = 0.0f;
    if (t >= 1.0f) {
        LandSlam(ganon, play);
    }
}

static void GanonSlam(BossGanon2* ganon, PlayState* play) {
    if (!IsActive()) {
        BackToGuard(*ganon, play);
        return;
    }
    SkelAnime_Update(&ganon->skelAnime);
    sFight.frame++;
    switch (sFight.slamPhase) {
        case SlamPhase::Crouch:
            Math_ApproachZeroF(&ganon->actor.speedXZ, 0.5f, 1.0f);
            Math_ApproachS(&ganon->actor.world.rot.y, ganon->actor.yawTowardsPlayer, 3, 0x1000);
            if ((sFight.frame % 6) == 3) {
                func_808FD4D4(ganon, play, 0, 2);
            }
            if (sFight.frame >= SLAM_CROUCH_FRAMES) {
                StartLeap(*ganon, play);
            }
            break;
        case SlamPhase::Leap:
            StepLeap(*ganon, play);
            break;
        case SlamPhase::Land:
            if (sFight.frame >= SLAM_LAND_FRAMES) {
                BackToGuard(*ganon, play);
            }
            break;
    }
}

static void StartEnrage(BossGanon2& ganon) {
    StartAction(ganon, GanonEnrage);
    sFight.enraged = true;
    AnimationHeader* roar = Anim(gGanonRoarAnim);
    const f32 last = Animation_GetLastFrame(roar);
    Animation_Change(&ganon.skelAnime, roar, last / ENRAGE_FRAMES, 0.0f, last, ANIMMODE_ONCE, -6.0f);
    Audio_PlayActorSound2(&ganon.actor, NA_SE_EN_MGANON_ROAR);
    Audio_PlayActorSound2(&ganon.actor, NA_SE_EV_FLAME_IGNITION_GANON);
}

static void GanonEnrage(BossGanon2* ganon, PlayState* play) {
    SkelAnime_Update(&ganon->skelAnime);
    sFight.frame++;
    Math_ApproachZeroF(&ganon->actor.speedXZ, 0.5f, 1.0f);
    if (!IsActive() || (sFight.frame >= ENRAGE_FRAMES)) {
        BackToGuard(*ganon, play);
    }
}

[[nodiscard]] static Attack ChooseAttack(const BossGanon2& ganon) {
    if (Health(ganon) > CHARGE_HEALTH) {
        return Attack::None;
    }
    const f32 distance = ganon.actor.xzDistToPlayer;
    std::array<AttackChance, 3> chances = { {
        { Attack::Charge, (distance > CHARGE_MIN_DISTANCE) ? 3.0f : 0.0f },
        { Attack::Blades, (sFight.enraged && (distance > BLADES_MIN_DISTANCE)) ? 3.0f : 0.0f },
        { Attack::Slam,
          (sFight.enraged && (distance > SLAM_MIN_DISTANCE) && (distance < SLAM_MAX_DISTANCE)) ? 3.0f : 0.0f },
    } };
    f32 total = 0.0f;
    for (AttackChance& chance : chances) {
        if (sFight.enraged && (chance.attack == sFight.lastAttack)) {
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
    return Attack::None;
}

static void StartAttack(BossGanon2& ganon, Attack attack, PlayState* play) {
    sFight.lastAttack = attack;
    const f32 base = sFight.enraged ? ENRAGED_COOLDOWN : COOLDOWN;
    const f32 spread = sFight.enraged ? ENRAGED_COOLDOWN_SPREAD : COOLDOWN_SPREAD;
    sFight.cooldown = static_cast<s16>(base + Rand_ZeroFloat(spread));
    switch (attack) {
        case Attack::Blades:
            StartBlades(ganon, play);
            break;
        case Attack::Slam:
            StartSlam(ganon);
            break;
        default:
            StartCharge(ganon);
            break;
    }
}

// His guard after a blocked shot counts as free too, so steady fire can't hold him off.
[[nodiscard]] static bool IsFree(const BossGanon2& ganon) {
    return ((ganon.actionFunc == func_808FFEBC) || (ganon.actionFunc == func_80900344) ||
            (ganon.actionFunc == func_808FFFE0)) &&
           (ganon.unk_1A2[1] == 0);
}

static void PickNextMove(BossGanon2& ganon, PlayState* play) {
    if (!IsFree(ganon)) {
        return;
    }
    if (!sFight.enraged && (Health(ganon) <= ENRAGED_HEALTH)) {
        StartEnrage(ganon);
        return;
    }
    if (sFight.underFrames >= UNDER_PATIENCE) {
        StartStomp(ganon);
        return;
    }
    if (sFight.cooldown > 0) {
        sFight.cooldown--;
        return;
    }
    const Attack attack = CanAttack(play) ? ChooseAttack(ganon) : Attack::None;
    if (attack != Attack::None) {
        StartAttack(ganon, attack, play);
    }
}

static void OpenTail(BossGanon2& ganon, SamusWeapon weapon) {
    ColliderInfo& tail = ganon.unk_424.elements[TAIL_ELEMENT].info;
    sTailHitInfo.toucher.dmgFlags = DMG_SLASH_MASTER;
    tail.bumperFlags |= BUMP_HIT;
    tail.acHit = nullptr;
    tail.acHitInfo = &sTailHitInfo;
    sFight.tailOpen = true;
    sFight.tailWeapon = weapon;
}

// Blasts laid under him reach his tail even while he faces her, and a Speed Booster ram needs only to get to it.
static void CheckTailHits(BossGanon2& ganon, PlayState* play) {
    if ((ganon.unk_316 != 0) || IsAirborne(ganon)) {
        return;
    }
    Vec3f tail = ganon.unk_1C4;
    Vec3f samus = GET_PLAYER(play)->actor.world.pos;
    const Vec3f low = { tail.x, std::min(tail.y, FLOOR_Y + TAIL_BLAST_HEIGHT), tail.z };
    if ((SamusAura_GetMode() == SamusAuraMode::SpeedBooster) && (!FacesSamus(ganon) || IsCrashed(ganon)) &&
        (Math_Vec3f_DistXZ(&tail, &samus) < RAM_REACH) && (samus.y < tail.y + 30.0f)) {
        OpenTail(ganon, SamusWeapon::Body);
    } else if (SamusPowerBomb_BlastReaches(play, low)) {
        OpenTail(ganon, SamusWeapon::PowerBomb);
    } else if (SamusEnemyAi_BlastReaches(low)) {
        OpenTail(ganon, SamusWeapon::Bomb);
    }
}

// Vanilla drops whatever he's doing to block a shot to the face. His own attacks shrug it off; the Light Beam still
// stuns him unless he's in the air.
static void ShrugOffShots(BossGanon2& ganon) {
    if (!IsOwnAction(ganon) && !sFight.throwingBlades) {
        return;
    }
    ColliderInfo& head = ganon.unk_424.elements[HEAD_ELEMENT].info;
    if (IsAirborne(ganon)) {
        ganon.unk_424.elements[TAIL_ELEMENT].info.bumperFlags &= ~BUMP_HIT;
    }
    if (!(head.bumperFlags & BUMP_HIT) || (head.acHitInfo == nullptr)) {
        return;
    }
    if (IsAirborne(ganon) || !(head.acHitInfo->toucher.dmgFlags & DMG_ARROW_LIGHT)) {
        head.bumperFlags &= ~BUMP_HIT;
        if (FacesSamus(ganon)) {
            Audio_PlayActorSound2(&ganon.actor, NA_SE_IT_HOOKSHOT_REFLECT);
        }
    }
}

void SamusBossGanonAttacks_BeforeUpdate(BossGanon2& ganon, PlayState* play) {
    sFight.tailOpen = false;
    sFight.tailWeapon.reset();
    if (IsFighting(ganon)) {
        CheckTailHits(ganon, play);
        ShrugOffShots(ganon);
    }
}

bool SamusBossGanonAttacks_Guards(const BossGanon2& ganon, bool facing) {
    return facing && !sFight.tailOpen && !IsCrashed(ganon);
}

void SamusBossGanonAttacks_TakeTailDamage(const BossGanon2& ganon, u8& damage) {
    const std::optional<SamusWeapon> weapon =
        sFight.tailWeapon.has_value() ? sFight.tailWeapon
                                      : SamusDamageRules_GetWeapon(ganon.unk_424.elements[TAIL_ELEMENT].info.acHit);
    if (!weapon.has_value()) {
        return;
    }
    switch (*weapon) {
        case SamusWeapon::ChargedBeam:
            damage = CHARGED_BEAM_DAMAGE;
            break;
        case SamusWeapon::Missile:
            damage = MISSILE_DAMAGE;
            break;
        case SamusWeapon::SuperMissile:
            damage = SUPER_MISSILE_DAMAGE;
            break;
        case SamusWeapon::Bomb:
            damage = BOMB_DAMAGE;
            break;
        case SamusWeapon::PowerBomb:
            damage = POWER_BOMB_DAMAGE;
            break;
        case SamusWeapon::Body:
            damage = (SamusAura_GetMode() == SamusAuraMode::SpeedBooster) ? SPEED_BOOSTER_DAMAGE : SCREW_ATTACK_DAMAGE;
            break;
        default:
            break;
    }
}

bool SamusBossGanonAttacks_IsPassable(const Actor&) {
    return sFight.passable;
}

static void SetPassable(BossGanon2& ganon, bool passable) {
    sFight.passable = passable;
    if (passable) {
        ganon.unk_424.base.ocFlags1 &= ~OC1_ON;
    } else {
        ganon.unk_424.base.ocFlags1 |= OC1_ON;
    }
}

static void UpdateUnder(const BossGanon2& ganon) {
    if (MorphBall_IsActive() && (ganon.actor.xzDistToPlayer < UNDER_RADIUS)) {
        sFight.underFrames++;
    } else {
        sFight.underFrames = static_cast<s16>(std::max(0, sFight.underFrames - 2));
    }
}

void SamusBossGanonAttacks_AfterUpdate(BossGanon2& ganon, PlayState* play) {
    if (!IsFighting(ganon)) {
        sFight.blades.clear();
        sFight.flames.clear();
        sFight.burst.reset();
        sFight.throwingBlades = false;
        sFight.swingsLeft = 0;
        sFight.lastAction = ganon.actionFunc;
        Math_ApproachF(&sFight.burn, 0.0f, 1.0f, 0.05f);
        SetPassable(ganon, false);
        return;
    }
    UpdateUnder(ganon);
    UpdateSwings(ganon, play);
    UpdateBlades(ganon, play);
    SamusTwinrova_UpdatePatches(sFight.flames, play);
    if (sFight.burst.has_value() && (++sFight.burst->age >= BURST_FRAMES)) {
        sFight.burst.reset();
    }
    PickNextMove(ganon, play);
    KeepInArena(ganon.actor.world.pos);
    Math_ApproachF(&sFight.burn, sFight.enraged ? 1.0f : 0.0f, 1.0f, 0.04f);
    SetPassable(ganon, MorphBall_IsActive() || IsRushing(ganon) || IsAirborne(ganon));
    sFight.lastAction = ganon.actionFunc;
}

void SamusBossGanonAttacks_NoteSword(s32 limbIndex) {
    Vec3f hilt = { 0.0f, 0.0f, 3000.0f };
    Vec3f tip = { 0.0f, 0.0f, 17000.0f };
    Sword& sword = sFight.swords[(limbIndex == RIGHT_SWORD_LIMB) ? 1 : 0];
    Matrix_MultVec3f(&hilt, &sword.hilt);
    Matrix_MultVec3f(&tip, &sword.tip);
    sword.seen = true;
}

// A shark's fin: its leading edge sweeps back as it rises, and its trailing edge fades out.
[[nodiscard]] static std::vector<Vtx> BuildBladeMesh() {
    std::vector<Vtx> vertices;
    for (s32 ring = 0; ring <= BLADE_RINGS; ring++) {
        const f32 rise = static_cast<f32>(ring) / BLADE_RINGS;
        const f32 lead = -0.7f * std::pow(rise, 1.5f);
        const f32 chord = std::pow(1.0f - rise, 0.8f);
        const f32 half = 0.13f * (1.0f - rise);
        const f32 middle = lead - 0.4f * chord;
        const std::array<Vec3f, BLADE_RING_SIZE> points = { { { 0.0f, rise, lead },
                                                              { half, rise, middle },
                                                              { 0.0f, rise, lead - chord },
                                                              { -half, rise, middle },
                                                              { 0.0f, rise, lead } } };
        for (s32 i = 0; i < BLADE_RING_SIZE; i++) {
            const u8 alpha = (i == 2) ? 40 : 255;
            vertices.push_back(
                { { { static_cast<s16>(points[i].x * BLADE_MESH_UNIT), static_cast<s16>(points[i].y * BLADE_MESH_UNIT),
                      static_cast<s16>(points[i].z * BLADE_MESH_UNIT) },
                    0,
                    { static_cast<s16>(i * BLADE_TEX_REPEAT / (BLADE_RING_SIZE - 1)),
                      static_cast<s16>(ring * BLADE_TEX_REPEAT / BLADE_RINGS) },
                    { 255, 255, 255, alpha } } });
        }
    }
    return vertices;
}

static void DrawBladeLayer(PlayState* play, f32 scale, const Color_RGB8& color, u8 alpha) {
    static const std::vector<Vtx> sVertices = BuildBladeMesh();
    OPEN_DISPS(play->state.gfxCtx);
    for (const Blade& blade : sFight.blades) {
        const f32 grown = std::min(1.0f, static_cast<f32>(blade.age + 1) / BLADE_GROW_FRAMES);
        const f32 flicker = 1.0f + 0.08f * sinf((play->gameplayFrames + blade.id * 3) * 1.7f);
        const f32 length = BLADE_LENGTH * scale / BLADE_MESH_UNIT;
        const f32 height = BLADE_HEIGHT * scale * grown * flicker / BLADE_MESH_UNIT;
        FrameInterpolation_RecordOpenChild(&sFight.nextBladeId, blade.id * 2 + ((scale > 1.0f) ? 1 : 0));
        gDPPipeSync(POLY_XLU_DISP++);
        gDPSetPrimColor(POLY_XLU_DISP++, 0, 0, color.r, color.g, color.b, alpha);
        Matrix_Translate(blade.pos.x, blade.pos.y, blade.pos.z, MTXMODE_NEW);
        Matrix_RotateY(BINANG_TO_RAD(blade.yaw), MTXMODE_APPLY);
        Matrix_Scale(length, height, length, MTXMODE_APPLY);
        gSPMatrix(POLY_XLU_DISP++, MATRIX_NEWMTX(play->state.gfxCtx), G_MTX_NOPUSH | G_MTX_LOAD | G_MTX_MODELVIEW);
        for (s32 ring = 0; ring < BLADE_RINGS; ring++) {
            gSPVertex(POLY_XLU_DISP++, reinterpret_cast<uintptr_t>(&sVertices[ring * BLADE_RING_SIZE]),
                      BLADE_RING_SIZE * 2, 0);
            for (s32 i = 0; i < BLADE_RING_SIZE - 1; i++) {
                gSP2Triangles(POLY_XLU_DISP++, i, i + BLADE_RING_SIZE, i + 1, 0, i + 1, i + BLADE_RING_SIZE,
                              i + BLADE_RING_SIZE + 1, 0);
            }
        }
        FrameInterpolation_RecordCloseChild();
    }
    CLOSE_DISPS(play->state.gfxCtx);
}

static void DrawBlades(PlayState* play) {
    if (sFight.blades.empty()) {
        return;
    }
    SamusTwinrova_BeginNoise(play, TwinrovaElement::Fire, FIRE_SCROLL_RATE, true);
    DrawBladeLayer(play, 1.0f, SamusTwinrova_CoreColor(TwinrovaElement::Fire), 210);
    SamusTwinrova_BeginNoise(play, TwinrovaElement::Fire, FIRE_SCROLL_RATE, false);
    DrawBladeLayer(play, 1.25f, SamusTwinrova_GlowColor(TwinrovaElement::Fire), 230);
}

static void DrawBurningSwords(PlayState* play) {
    if (sFight.burn <= 0.01f) {
        return;
    }
    const f32 flicker = 0.9f + 0.1f * sinf(play->gameplayFrames * 1.9f);
    const auto drawLayer = [&](f32 radius, f32 stretch, const Color_RGB8& color, u8 alpha, s32 layer) {
        for (size_t i = 0; i < sFight.swords.size(); i++) {
            const Sword& sword = sFight.swords[i];
            if (!sword.seen) {
                continue;
            }
            const TwinrovaAim aim = SamusTwinrova_AimAt(sword.tip, sword.hilt);
            Vec3f hilt = sword.hilt;
            Vec3f tip = sword.tip;
            const f32 length = Math_Vec3f_DistXYZ(&hilt, &tip) * stretch;
            const Vec3f middle = { (hilt.x + tip.x) * 0.5f, (hilt.y + tip.y) * 0.5f, (hilt.z + tip.z) * 0.5f };
            FrameInterpolation_RecordOpenChild(&sFight.swords, static_cast<s32>(i) * 2 + layer);
            SamusTwinrova_DrawMesh(play, TwinrovaMesh::Lance,
                                   { middle, aim.yaw, aim.pitch, radius * sFight.burn * flicker, length, color,
                                     static_cast<u8>(alpha * sFight.burn) });
            FrameInterpolation_RecordCloseChild();
        }
    };
    SamusTwinrova_BeginNoise(play, TwinrovaElement::Fire, FIRE_SCROLL_RATE, true);
    drawLayer(11.0f, 1.0f, SamusTwinrova_CoreColor(TwinrovaElement::Fire), 150, 0);
    SamusTwinrova_BeginNoise(play, TwinrovaElement::Fire, FIRE_SCROLL_RATE, false);
    drawLayer(20.0f, 1.15f, SamusTwinrova_GlowColor(TwinrovaElement::Fire), 220, 1);
}

static void DrawBurst(PlayState* play) {
    if (!sFight.burst.has_value()) {
        return;
    }
    const f32 along = static_cast<f32>(sFight.burst->age + 1) / BURST_FRAMES;
    const f32 radius = SLAM_RADIUS * (1.0f - SQ(1.0f - along));
    const u8 alpha = static_cast<u8>(220 * (1.0f - along * along));
    FrameInterpolation_RecordOpenChild(&sFight.burst, 0);
    SamusTwinrova_BeginNoise(play, TwinrovaElement::Fire, FIRE_SCROLL_RATE, false);
    // Pitched on end, so the noise climbs it from the floor.
    SamusTwinrova_DrawMesh(
        play, TwinrovaMesh::Sphere,
        { sFight.burst->pos, 0, 0x4000, radius, radius * 0.7f, SamusTwinrova_CoreColor(TwinrovaElement::Fire), alpha });
    FrameInterpolation_RecordCloseChild();
}

void SamusBossGanonAttacks_Draw(const BossGanon2& ganon, PlayState* play) {
    if (!IsFighting(ganon)) {
        return;
    }
    SamusTwinrova_DrawPatches(play, sFight.flames);
    DrawBurningSwords(play);
    DrawBlades(play);
    DrawBurst(play);
}

void SamusBossGanonAttacks_Reset() {
    sFight = FightState{};
    sFight.cooldown = FIRST_COOLDOWN;
}
