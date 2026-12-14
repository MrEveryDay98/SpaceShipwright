#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <optional>
#include <unordered_map>
#include <vector>

#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusAbilities.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusArcShot.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusDamageRules.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusShockwave.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ShipInit.hpp"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "objects/object_kingdodongo/object_kingdodongo.h"
#include "overlays/actors/ovl_Boss_Dodongo/z_boss_dodongo.h"
#include "overlays/actors/ovl_En_Bdfire/z_en_bdfire.h"
#include "overlays/actors/ovl_En_Dodojr/z_en_dodojr.h"
extern PlayState* gPlayState;
s32 Object_Spawn(ObjectContext* objectCtx, s16 objectId);
void EnDodojr_SetupCrawlTowardsTarget(EnDodojr* babyDodongo);
void EnDodojr_CrawlTowardsTarget(EnDodojr* babyDodongo, PlayState* play);
void BossDodongo_Walk(BossDodongo* dodongo, PlayState* play);
void BossDodongo_Inhale(BossDodongo* dodongo, PlayState* play);
void BossDodongo_BlowFire(BossDodongo* dodongo, PlayState* play);
void BossDodongo_Roll(BossDodongo* dodongo, PlayState* play);
void BossDodongo_LayDown(BossDodongo* dodongo, PlayState* play);
void BossDodongo_Vulnerable(BossDodongo* dodongo, PlayState* play);
void BossDodongo_DeathCutscene(BossDodongo* dodongo, PlayState* play);
void BossDodongo_SetupExplode(BossDodongo* dodongo);
void BossDodongo_SetupWalk(BossDodongo* dodongo);
void BossDodongo_SetupRoll(BossDodongo* dodongo);
}

// The corners he walks and rolls between, from z_boss_dodongo.c; his fire turns along the edges between them.
static constexpr Vec3f CORNERS[] = {
    { -1390.0f, 0.0f, -3804.0f },
    { -1390.0f, 0.0f, -2804.0f },
    { -390.0f, 0.0f, -2804.0f },
    { -390.0f, 0.0f, -3804.0f },
};
static constexpr Vec3f ARENA_CENTER = { -890.0f, 0.0f, -3304.0f };
// He rolls 2.2x as fast, spinning to match.
static constexpr f32 ROLL_SPEED_SCALE = 2.2f;
static constexpr s16 VANILLA_ROLL_SPIN_STEP = 2000;
// His breath animation's fire frames, played slower so the sweep can be read.
static constexpr f32 FIRE_FIRST_FRAME = 17.0f;
static constexpr f32 FIRE_LAST_FRAME = 35.0f;
static constexpr f32 FIRE_PLAY_SPEED = 0.75f;
// He winds up aimed to one side of her, then sweeps the flame across her to the other (wider below half health). The
// aim stays within 0x1800 of the edge he stands on, and the flame within 0x0C00 of it toward the wall, so it never
// crosses the arena's bounds sideways, where his fire turns along the next edge.
static constexpr s16 SWEEP_HALF_ANGLE = 0x1000;
static constexpr s16 SWEEP_HALF_ANGLE_ENRAGED = 0x1900;
static constexpr s16 MAX_AIM_OFFSET = 0x1800;
static constexpr s16 MAX_OUTWARD_OFFSET = 0x0C00;
static constexpr s16 AIM_TURN_STEP = 0x400;
static constexpr s16 SWEEP_DRIFT_STEP = 0x100;
static constexpr f32 MIN_SIDESTEP_SPEED = 1.0f;
// While he breathes in (his own bomb check's frames), a missile or charged shot from the front that bursts at his
// mouth is swallowed like a bomb.
static constexpr s16 SWALLOW_FIRST_INHALE_FRAME = 21;
static constexpr s16 SWALLOW_LAST_INHALE_FRAME = 81;
static constexpr f32 MOUTH_REACH = 150.0f;
static constexpr s16 MOUTH_HALF_ARC = 0x3000;
// Below half health he breathes in for 70 frames instead of 100, cutting the end of his bomb window.
static constexpr s16 ENRAGED_INHALE_FRAMES = 70;

// He's only hurt by the beam's sword flag (2 a shot, 4 charged) and his own 2 a bomb, so beam power is applied to his
// health: about 5 downs at 50% power, each a bomb and as many shots as fit in it (vanilla health is 12).
static constexpr s16 HEALTH_AT_HALF_POWER = 75;
static constexpr s16 HEALTH_AT_FULL_POWER = 38;
static constexpr s16 HEALTH_AT_DOUBLE_POWER = 19;
// Shots don't end a down (vanilla gets up at the first hit); it lasts 2.5 seconds instead of vanilla's 100 frames.
static constexpr s16 DOWN_FRAMES = 75;
static constexpr s16 HIT_FLASH_FRAMES = 5;

// Every roll: after his curl, he spins in place for a second, faster and faster, then shoots off at full speed.
static constexpr s16 VANILLA_ROLL_WAIT = 27;
static constexpr s16 ROLL_CURL_FRAMES = 17;
static constexpr s16 ROLL_REV_FRAMES = 30;
static constexpr s16 REV_START_STEP = 200;
static constexpr f32 ROLL_TOP_SPEED = 15.0f;
static constexpr f32 ROLL_POSE_OFFSET = 7700.0f;
static constexpr s16 REV_DUST_EVERY = 3;
// His body only hurts while he rolls (vanilla 4, a quarter heart).
static constexpr u8 ROLL_DAMAGE = 16;

// While he breathes in, Samus in front of him is drawn toward his mouth; reaching it, she's bitten and spat out.
static constexpr f32 SUCTION_REACH = 400.0f;
static constexpr s16 SUCTION_HALF_ARC = 0x2800;
static constexpr f32 SUCTION_SPEED = 3.0f;
static constexpr f32 BITE_REACH = 70.0f;
static constexpr u8 BITE_DAMAGE = 16;
static constexpr f32 BITE_KNOCKBACK_SPEED = 12.0f;
static constexpr f32 BITE_KNOCKBACK_Y_VELOCITY = 8.0f;

// Stomp: with Samus close beside or behind him, in place of a roll or after a moment near a corner, he crouches, hops
// and lands with a shockwave.
static constexpr f32 STOMP_RANGE = 300.0f;
static constexpr s16 STOMP_OFF_FACING = 0x3000;
static constexpr s16 STOMP_NOTICE_FRAMES = 10;
static constexpr s16 STOMP_CROUCH_FRAMES = 18;
static constexpr f32 STOMP_CROUCH_OFFSET = 8600.0f;
static constexpr f32 WALK_POSE_OFFSET = 9200.0f;
static constexpr f32 STOMP_HOP_VELOCITY = 22.0f;
static constexpr s16 STOMP_COOLDOWN = 120;
static constexpr SamusShockwaveStyle STOMP_WAVE_STYLE = {
    .speed = 12.0f,
    .maxRadius = 500.0f,
    .halfWidth = 25.0f,
    .hitHeight = 30.0f,
    .damage = 8,
    .knockbackSpeed = 8.0f,
    .knockbackYVelocity = 8.0f,
    .color = { 255, 160, 60 },
};

// Lava rain: when a roll ends against the wall with Samus far off (or always below half health), fireballs arc out of
// the lava onto the walkway, the first where she's heading and the rest around it, each burning there a moment.
static constexpr f32 RAIN_MIN_DISTANCE = 450.0f;
static constexpr s32 RAIN_COUNT = 3;
static constexpr s32 RAIN_COUNT_ENRAGED = 5;
static constexpr s16 RAIN_STAGGER_FRAMES = 8;
static constexpr s16 RAIN_FLIGHT_FRAMES = 45;
static constexpr f32 RAIN_ARC_HEIGHT = 300.0f;
static constexpr f32 RAIN_LEAD = 0.6f;
static constexpr f32 RAIN_SCATTER_MIN = 80.0f;
static constexpr f32 RAIN_SCATTER_MAX = 180.0f;
static constexpr f32 LAVA_Y = -1523.76f;
static constexpr f32 LAVA_LAUNCH_RADIUS = 250.0f;
static constexpr f32 WALKWAY_INNER_RADIUS = 380.0f;
// How far from the middle, along either axis, a landing may be: inside his corners' 500 plus a margin short of the
// wall.
static constexpr f32 WALKWAY_OUTER_HALF_SIZE = 560.0f;
static constexpr f32 FIREBALL_SCALE = 2.0f;
static constexpr f32 RAIN_PATCH_SCALE = 2.2f;
static constexpr s16 RAIN_PATCH_FRAMES = 75;
// How far his flame burns from its middle, from z_en_bdfire.c.
static constexpr f32 RAIN_PATCH_REACH = RAIN_PATCH_SCALE * 130.0f / 4.2f;
static constexpr s32 SPLASH_EMBERS = 12;

// Below half health he rolls twice in a row, glowing red-hot, and the second roll leaves fire behind him.
static constexpr s16 TRAIL_EVERY = 5;
static constexpr s16 TRAIL_PATCH_FRAMES = 60;
static constexpr f32 TRAIL_PATCH_SCALE = 1.8f;
// His breath's flames with any params but 0, which plays the breath's sound.
static constexpr s16 FIRE_PATCH_PARAMS = 1;

// Summon: while he walks, with no Baby Dodongos of his out and no lava rain falling, he rears up and roars, and Baby
// Dodongos leap out of the lava onto spots around Samus, then crawl at her.
static constexpr s16 SUMMON_FIRST_WAIT = 300;
static constexpr s16 SUMMON_COOLDOWN = 600;
static constexpr s32 SUMMON_COUNT = 2;
static constexpr s32 SUMMON_COUNT_ENRAGED = 3;
static constexpr s16 SUMMON_LAUNCH_FRAME = 18;
static constexpr s16 SUMMON_STAGGER_FRAMES = 6;
static constexpr s16 SUMMON_FLIGHT_FRAMES = 40;
static constexpr f32 SUMMON_ARC_HEIGHT = 260.0f;
static constexpr f32 SUMMON_MIN_SPREAD = 120.0f;
static constexpr f32 SUMMON_MAX_SPREAD = 200.0f;
static constexpr f32 SUMMON_SHADOW_RADIUS = 30.0f;
// A Baby Dodongo that crawls off the walkway and drops this far is gone.
static constexpr f32 MINION_FALL_LIMIT = 100.0f;

namespace {

struct Fireball {
    Actor* fire = nullptr;
    SamusArcShot arc{};
    s16 delay = 0;
    bool aimed = false;
    bool launched = false;
};

struct Minion {
    Actor* baby = nullptr;
    SamusArcShot arc{};
    s16 delay = 0;
    bool launched = false;
    bool landed = false;
};

struct DodongoState {
    bool breathing = false;
    s8 sweepDirection = 1;
    s8 outwardSign = 1;
    s16 edgeYaw = 0;
    s16 sweepCenter = 0;
    s16 sweepHalfAngle = SWEEP_HALF_ANGLE;
    BossDodongoActionFunc previousFunc = nullptr;
    bool started = false;
    s16 startingHealth = 0;
    bool rollStarted = false;
    bool launched = false;
    bool secondRoll = false;
    s16 trailTimer = 0;
    bool bitten = false;
    s16 besideFrames = 0;
    s16 stompFrames = 0;
    s16 stompCooldown = 0;
    std::optional<SamusShockwave> wave;
    std::vector<Fireball> fireballs;
    s16 summonCooldown = 0;
    s16 summonFrames = 0;
    std::vector<Minion> minions;
};

} // namespace

static std::unordered_map<const Actor*, DodongoState> sStates;

[[nodiscard]] static bool IsActive() {
    return CVAR_PLAYABLE_SAMUS_VALUE && CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_VALUE;
}

[[nodiscard]] static AnimationHeader* Anim(const char* name) {
    return reinterpret_cast<AnimationHeader*>(const_cast<char*>(name));
}

[[nodiscard]] static bool IsEnraged(const BossDodongo& dodongo, const DodongoState& state) {
    return state.started && (dodongo.health <= state.startingHealth / 2);
}

[[nodiscard]] static s16 StartingHealth() {
    switch (SamusAbilities_GetSwordPower()) {
        case SamusSwordPower::MasterSword:
            return HEALTH_AT_FULL_POWER;
        case SamusSwordPower::BigSword:
            return HEALTH_AT_DOUBLE_POWER;
        default:
            return HEALTH_AT_HALF_POWER;
    }
}

[[nodiscard]] static Actor* GetSwallowableShot(const ColliderInfo& info) {
    if (!(info.bumperFlags & BUMP_HIT)) {
        return nullptr;
    }
    const std::optional<SamusWeapon> weapon = SamusDamageRules_GetWeapon(info.acHit);
    if ((weapon != SamusWeapon::Missile) && (weapon != SamusWeapon::SuperMissile) &&
        (weapon != SamusWeapon::ChargedBeam)) {
        return nullptr;
    }
    Actor* shot = info.acHit->actor;
    return (shot->update != nullptr) ? shot : nullptr;
}

[[nodiscard]] static Actor* FindShotInMouth(BossDodongo& dodongo) {
    for (s32 i = 0; i < dodongo.collider.count; i++) {
        Actor* shot = GetSwallowableShot(dodongo.collider.elements[i].info);
        if (shot == nullptr) {
            continue;
        }
        const s16 offStraightOn =
            static_cast<s16>(shot->world.rot.y - (dodongo.actor.shape.rot.y + static_cast<s16>(0x8000)));
        if ((std::abs(offStraightOn) <= MOUTH_HALF_ARC) &&
            (Math_Vec3f_DistXYZ(&shot->world.pos, &dodongo.mouthPos) <= MOUTH_REACH)) {
            return shot;
        }
    }
    return nullptr;
}

static void ClearHits(BossDodongo& dodongo) {
    dodongo.collider.base.acFlags &= ~AC_HIT;
    for (s32 i = 0; i < dodongo.collider.count; i++) {
        dodongo.collider.elements[i].info.bumperFlags &= ~BUMP_HIT;
    }
}

// Its update runs the inhale's frame count and timer one step on, so this checks the frame about to be played.
static void SwallowShot(BossDodongo& dodongo) {
    const s16 inhaleFrame = static_cast<s16>(dodongo.unk_1AC + 1);
    if ((dodongo.actionFunc != BossDodongo_Inhale) || (dodongo.unk_1DA <= 1) ||
        (inhaleFrame < SWALLOW_FIRST_INHALE_FRAME) || (inhaleFrame > SWALLOW_LAST_INHALE_FRAME)) {
        return;
    }
    Actor* shot = FindShotInMouth(dodongo);
    if (shot == nullptr) {
        return;
    }
    ClearHits(dodongo);
    Actor_Kill(shot);
    Audio_PlayActorSound2(&dodongo.actor, NA_SE_EN_DODO_K_DRINK);
    BossDodongo_SetupExplode(&dodongo);
}

// Vanilla sends him back up at the first hit in a down; Samus's hits each take their share and leave him down.
static void TakeHitWhileDown(BossDodongo& dodongo, PlayState* play) {
    if ((dodongo.actionFunc != BossDodongo_Vulnerable) && (dodongo.actionFunc != BossDodongo_LayDown)) {
        return;
    }
    ColliderInfo& head = dodongo.collider.elements[0].info;
    if (!(head.bumperFlags & BUMP_HIT) || !SamusDamageRules_GetWeapon(head.acHit).has_value()) {
        return;
    }
    head.bumperFlags &= ~BUMP_HIT;
    if (dodongo.unk_1C0 != 0) {
        return;
    }
    const u8 damage = CollisionCheck_GetSwordDamage(head.acHitInfo->toucher.dmgFlags, play);
    if (damage == 0) {
        return;
    }
    Audio_PlayActorSound2(&dodongo.actor, NA_SE_EN_DODO_K_DAMAGE);
    dodongo.unk_1C0 = HIT_FLASH_FRAMES;
    dodongo.health -= damage;
}

[[nodiscard]] static s16 SnapToEdge(s16 yaw) {
    return static_cast<s16>((static_cast<u16>(yaw) + 0x2000) & 0xC000);
}

// Which way from the edge points at the wall rather than the lava pit.
[[nodiscard]] static s8 GetOutwardSign(const Actor& actor, s16 edgeYaw) {
    Vec3f pos = actor.world.pos;
    Vec3f center = ARENA_CENTER;
    const s16 towardCenter = static_cast<s16>(Math_Vec3f_Yaw(&pos, &center) - edgeYaw);
    return (towardCenter > 0) ? -1 : 1;
}

[[nodiscard]] static s16 LimitOutward(s16 yaw, const DodongoState& state) {
    const s16 offset = static_cast<s16>(yaw - state.edgeYaw);
    if (offset * state.outwardSign > MAX_OUTWARD_OFFSET) {
        return static_cast<s16>(state.edgeYaw + state.outwardSign * MAX_OUTWARD_OFFSET);
    }
    return yaw;
}

[[nodiscard]] static s16 GetAimCenter(const Actor& actor, const DodongoState& state) {
    const s16 offset = static_cast<s16>(actor.yawTowardsPlayer - state.edgeYaw);
    return static_cast<s16>(state.edgeYaw + std::clamp<s16>(offset, -MAX_AIM_OFFSET, MAX_AIM_OFFSET));
}

// The sweep starts on the side she's moving away from and follows her; standing still, it alternates.
[[nodiscard]] static s8 ChooseSweepDirection(const Actor& actor, const Player& player, s8 previous) {
    const s16 yaw = actor.yawTowardsPlayer;
    const f32 sideways = player.actor.velocity.x * Math_CosS(yaw) - player.actor.velocity.z * Math_SinS(yaw);
    if (fabsf(sideways) < MIN_SIDESTEP_SPEED) {
        return static_cast<s8>(-previous);
    }
    return (sideways > 0.0f) ? 1 : -1;
}

// Runs before its update, so the flame spawned this frame leaves along the swept heading.
static void SweepBreath(BossDodongo& dodongo, DodongoState& state, const Player& player) {
    Actor& actor = dodongo.actor;
    if (!state.breathing) {
        state.breathing = true;
        state.edgeYaw = SnapToEdge(actor.world.rot.y);
        state.outwardSign = GetOutwardSign(actor, state.edgeYaw);
        state.sweepDirection = ChooseSweepDirection(actor, player, state.sweepDirection);
        state.sweepCenter = GetAimCenter(actor, state);
        state.sweepHalfAngle = IsEnraged(dodongo, state) ? SWEEP_HALF_ANGLE_ENRAGED : SWEEP_HALF_ANGLE;
    }
    const f32 updateRate = R_UPDATE_RATE * 0.5f;
    const f32 curFrame = dodongo.skelAnime.curFrame;
    dodongo.skelAnime.playSpeed =
        ((curFrame >= FIRE_FIRST_FRAME - updateRate) && (curFrame < FIRE_LAST_FRAME)) ? FIRE_PLAY_SPEED : 1.0f;
    const f32 frame = curFrame + dodongo.skelAnime.playSpeed * updateRate;
    if (frame <= FIRE_FIRST_FRAME) {
        state.sweepCenter = GetAimCenter(actor, state);
        const s16 aim = static_cast<s16>(state.sweepCenter - state.sweepDirection * state.sweepHalfAngle);
        Math_ScaledStepToS(&actor.world.rot.y, LimitOutward(aim, state), AIM_TURN_STEP);
    } else if (frame < FIRE_LAST_FRAME) {
        Math_ScaledStepToS(&state.sweepCenter, GetAimCenter(actor, state), SWEEP_DRIFT_STEP);
        const f32 progress = (frame - FIRE_FIRST_FRAME) / (FIRE_LAST_FRAME - FIRE_FIRST_FRAME);
        const f32 offset = -cosf(progress * static_cast<f32>(M_PI)) * state.sweepHalfAngle * state.sweepDirection;
        actor.world.rot.y = LimitOutward(static_cast<s16>(state.sweepCenter + static_cast<s16>(offset)), state);
    }
    actor.shape.rot.y = actor.world.rot.y;
}

static void BeforeDodongoUpdate(void* actorPtr, bool* result) {
    BossDodongo& dodongo = *static_cast<BossDodongo*>(actorPtr);
    DodongoState& state = sStates[&dodongo.actor];
    if (!*result) {
        return;
    }
    SwallowShot(dodongo);
    if (state.started) {
        TakeHitWhileDown(dodongo, gPlayState);
    }
    if (dodongo.actionFunc == BossDodongo_BlowFire) {
        SweepBreath(dodongo, state, *GET_PLAYER(gPlayState));
    } else {
        state.breathing = false;
    }
}

[[nodiscard]] static bool IsAlive(const Actor* target, PlayState* play) {
    for (Actor* actor = play->actorCtx.actorLists[ACTORCAT_ENEMY].head; actor != nullptr; actor = actor->next) {
        if (actor == target) {
            return actor->update != nullptr;
        }
    }
    return false;
}

static void BurnFor(Actor& fire, s16 frames, f32 scale) {
    EnBdfire& flame = reinterpret_cast<EnBdfire&>(fire);
    flame.unk_154 = frames;
    flame.unk_188 = scale;
    flame.unk_18C = 255.0f;
    fire.speedXZ = 0.0f;
    fire.gravity = 0.0f;
    fire.velocity = { 0.0f, 0.0f, 0.0f };
}

// His breath's flame, held still on the floor; it burns her on touch as the breath does.
static Actor* SpawnFlame(BossDodongo& dodongo, PlayState* play, const Vec3f& pos, s16 frames, f32 scale) {
    Actor* fire = Actor_SpawnAsChild(&play->actorCtx, &dodongo.actor, play, ACTOR_EN_BDFIRE, pos.x, pos.y, pos.z, 0, 0,
                                     0, FIRE_PATCH_PARAMS);
    if (fire != nullptr) {
        BurnFor(*fire, frames, scale);
    }
    return fire;
}

[[nodiscard]] static Vec3f OnWalkway(Vec3f pos) {
    pos.x = std::clamp(pos.x, ARENA_CENTER.x - WALKWAY_OUTER_HALF_SIZE, ARENA_CENTER.x + WALKWAY_OUTER_HALF_SIZE);
    pos.z = std::clamp(pos.z, ARENA_CENTER.z - WALKWAY_OUTER_HALF_SIZE, ARENA_CENTER.z + WALKWAY_OUTER_HALF_SIZE);
    const f32 dx = pos.x - ARENA_CENTER.x;
    const f32 dz = pos.z - ARENA_CENTER.z;
    const f32 distance = sqrtf(SQ(dx) + SQ(dz));
    if ((distance < WALKWAY_INNER_RADIUS) && (distance > 0.0f)) {
        pos.x = ARENA_CENTER.x + dx * WALKWAY_INNER_RADIUS / distance;
        pos.z = ARENA_CENTER.z + dz * WALKWAY_INNER_RADIUS / distance;
    }
    return pos;
}

[[nodiscard]] static Vec3f LavaLaunchPoint() {
    const f32 angle = Rand_ZeroOne() * 2.0f * static_cast<f32>(M_PI);
    const f32 radius = Rand_ZeroOne() * LAVA_LAUNCH_RADIUS;
    return { ARENA_CENTER.x + sinf(angle) * radius, LAVA_Y, ARENA_CENTER.z + cosf(angle) * radius };
}

static void LaunchFireball(BossDodongo& dodongo, Fireball& fireball, PlayState* play) {
    fireball.launched = true;
    const Player& player = *GET_PLAYER(play);
    Vec3f target = player.actor.world.pos;
    target.x += player.actor.velocity.x * RAIN_FLIGHT_FRAMES * RAIN_LEAD;
    target.z += player.actor.velocity.z * RAIN_FLIGHT_FRAMES * RAIN_LEAD;
    if (!fireball.aimed) {
        const f32 angle = Rand_ZeroOne() * 2.0f * static_cast<f32>(M_PI);
        const f32 scatter = RAIN_SCATTER_MIN + Rand_ZeroOne() * (RAIN_SCATTER_MAX - RAIN_SCATTER_MIN);
        target.x += sinf(angle) * scatter;
        target.z += cosf(angle) * scatter;
    }
    target = OnWalkway(target);
    target.y = player.actor.floorHeight;
    Vec3f start = LavaLaunchPoint();
    fireball.fire = SpawnFlame(dodongo, play, start, RAIN_FLIGHT_FRAMES + RAIN_PATCH_FRAMES, FIREBALL_SCALE);
    fireball.arc = { start, target, RAIN_ARC_HEIGHT, RAIN_FLIGHT_FRAMES, RAIN_PATCH_REACH };
    EffectSsGMagma_Spawn(play, &start);
}

static void Splash(Actor& fire, PlayState* play) {
    static Color_RGBA8 emberPrim = { 255, 255, 0, 255 };
    static Color_RGBA8 emberEnv = { 255, 10, 0, 255 };
    EnBdfire& flame = reinterpret_cast<EnBdfire&>(fire);
    flame.unk_188 = RAIN_PATCH_SCALE;
    Audio_PlayActorSound2(&fire, NA_SE_EN_DODO_K_COLI2);
    for (s32 i = 0; i < SPLASH_EMBERS; i++) {
        Vec3f velocity = { Rand_CenteredFloat(8.0f), 3.0f + Rand_ZeroOne() * 5.0f, Rand_CenteredFloat(8.0f) };
        Vec3f accel = { velocity.x * -0.1f, -0.4f, velocity.z * -0.1f };
        Vec3f pos = fire.world.pos;
        func_8002836C(play, &pos, &velocity, &accel, &emberPrim, &emberEnv, 400, 10, 12);
    }
}

static void StartLavaRain(BossDodongo& dodongo, DodongoState& state) {
    const s32 count = IsEnraged(dodongo, state) ? RAIN_COUNT_ENRAGED : RAIN_COUNT;
    Audio_PlayActorSound2(&dodongo.actor, NA_SE_EN_DODO_K_CRY);
    for (s32 i = 0; i < count; i++) {
        Fireball fireball;
        fireball.delay = static_cast<s16>(i * RAIN_STAGGER_FRAMES);
        fireball.aimed = (i == 0);
        state.fireballs.push_back(fireball);
    }
}

static void UpdateFireballs(BossDodongo& dodongo, DodongoState& state, PlayState* play) {
    std::erase_if(state.fireballs, [&](Fireball& fireball) {
        if (fireball.delay > 0) {
            fireball.delay--;
            return false;
        }
        if (!fireball.launched) {
            LaunchFireball(dodongo, fireball, play);
        }
        if ((fireball.fire == nullptr) || !IsAlive(fireball.fire, play)) {
            return true;
        }
        if (!SamusArcShot_Update(fireball.arc, *fireball.fire, play)) {
            return false;
        }
        Splash(*fireball.fire, play);
        return true;
    });
}

static void DropFireballs(DodongoState& state, PlayState* play) {
    for (const Fireball& fireball : state.fireballs) {
        if (fireball.launched && (fireball.fire != nullptr) && IsAlive(fireball.fire, play)) {
            Actor_Kill(fireball.fire);
        }
    }
    state.fireballs.clear();
}

// Held by the arc until it lands; vanilla doesn't hit, hurt or draw it in its own waiting state.
static void HeldByArc(EnDodojr*, PlayState*) {
}

static void LaunchMinion(Minion& minion, s32 index, s32 count, PlayState* play) {
    minion.launched = true;
    const Player& player = *GET_PLAYER(play);
    const f32 angle = (static_cast<f32>(index) / count + Rand_ZeroOne() * 0.15f) * 2.0f * static_cast<f32>(M_PI);
    const f32 spread = SUMMON_MIN_SPREAD + Rand_ZeroOne() * (SUMMON_MAX_SPREAD - SUMMON_MIN_SPREAD);
    Vec3f target = { player.actor.world.pos.x + sinf(angle) * spread, 0.0f,
                     player.actor.world.pos.z + cosf(angle) * spread };
    target = OnWalkway(target);
    target.y = player.actor.floorHeight;
    Vec3f start = LavaLaunchPoint();
    minion.baby = Actor_Spawn(&play->actorCtx, play, ACTOR_EN_DODOJR, start.x, start.y, start.z, 0,
                              static_cast<s16>(Math_Vec3f_Yaw(&start, &target)), 0, 0);
    if (minion.baby == nullptr) {
        return;
    }
    reinterpret_cast<EnDodojr*>(minion.baby)->actionFunc = HeldByArc;
    minion.arc = { start, target, SUMMON_ARC_HEIGHT, SUMMON_FLIGHT_FRAMES, SUMMON_SHADOW_RADIUS };
    EffectSsGMagma_Spawn(play, &start);
    Audio_PlayActorSound2(minion.baby, NA_SE_EN_DODO_M_CRY);
}

static void LandMinion(Minion& minion, PlayState* play) {
    minion.landed = true;
    EnDodojr& baby = *reinterpret_cast<EnDodojr*>(minion.baby);
    Actor& actor = baby.actor;
    actor.home.pos = actor.world.pos;
    actor.world.rot.y = actor.shape.rot.y = actor.yawTowardsPlayer;
    actor.shape.shadowDraw = ActorShadow_DrawCircle;
    actor.flags |= ACTOR_FLAG_ATTENTION_ENABLED;
    baby.dustPos = actor.world.pos;
    Audio_PlayActorSound2(&actor, NA_SE_EN_DODO_M_DOWN);
    Actor_SpawnFloorDustRing(play, &actor, &actor.world.pos, 30.0f, 8, 6.0f, 400, 10, false);
    EnDodojr_SetupCrawlTowardsTarget(&baby);
    baby.actionFunc = EnDodojr_CrawlTowardsTarget;
}

static void UpdateMinions(DodongoState& state, PlayState* play) {
    const s32 count = static_cast<s32>(state.minions.size());
    s32 index = 0;
    std::erase_if(state.minions, [&](Minion& minion) {
        const s32 slot = index++;
        if (minion.delay > 0) {
            minion.delay--;
            return false;
        }
        if (!minion.launched) {
            LaunchMinion(minion, slot, count, play);
        }
        if ((minion.baby == nullptr) || !IsAlive(minion.baby, play)) {
            return true;
        }
        if (minion.landed) {
            if (minion.baby->world.pos.y < minion.baby->home.pos.y - MINION_FALL_LIMIT) {
                Actor_Kill(minion.baby);
                return true;
            }
            return false;
        }
        if (SamusArcShot_Update(minion.arc, *minion.baby, play)) {
            LandMinion(minion, play);
        }
        return false;
    });
}

static void DropMinions(DodongoState& state, PlayState* play) {
    for (const Minion& minion : state.minions) {
        if ((minion.baby != nullptr) && IsAlive(minion.baby, play)) {
            Actor_Kill(minion.baby);
        }
    }
    state.minions.clear();
}

[[nodiscard]] static bool BabyObjectLoaded(PlayState* play) {
    const s32 bankIndex = Object_GetIndex(&play->objectCtx, OBJECT_DODOJR);
    return (bankIndex >= 0) && Object_IsLoaded(&play->objectCtx, bankIndex);
}

static void LoadBabyObject(void*) {
    if (Object_GetIndex(&gPlayState->objectCtx, OBJECT_DODOJR) < 0) {
        Object_Spawn(&gPlayState->objectCtx, OBJECT_DODOJR);
    }
}

static void SummonAction(BossDodongo* dodongoPtr, PlayState* play) {
    BossDodongo& dodongo = *dodongoPtr;
    DodongoState& state = sStates[&dodongo.actor];
    SkelAnime_Update(&dodongo.skelAnime);
    state.summonFrames++;
    if (state.summonFrames == SUMMON_LAUNCH_FRAME) {
        Actor_RequestQuakeAndRumble(&dodongo.actor, play, 4, 20);
        const s32 count = IsEnraged(dodongo, state) ? SUMMON_COUNT_ENRAGED : SUMMON_COUNT;
        for (s32 i = 0; i < count; i++) {
            Minion minion;
            minion.delay = static_cast<s16>(i * SUMMON_STAGGER_FRAMES);
            state.minions.push_back(minion);
        }
    }
    if (Animation_OnFrame(&dodongo.skelAnime, Animation_GetLastFrame(Anim(object_kingdodongo_Anim_008EEC)))) {
        BossDodongo_SetupWalk(&dodongo);
    }
}

static void StartSummon(BossDodongo& dodongo, DodongoState& state) {
    Animation_Change(&dodongo.skelAnime, Anim(object_kingdodongo_Anim_008EEC), 1.0f, 0.0f,
                     Animation_GetLastFrame(Anim(object_kingdodongo_Anim_008EEC)), ANIMMODE_ONCE, -5.0f);
    dodongo.unk_1E4 = 0.0f;
    dodongo.actor.speedXZ = 0.0f;
    state.summonFrames = 0;
    state.summonCooldown = SUMMON_COOLDOWN;
    state.rollStarted = false;
    Audio_PlayActorSound2(&dodongo.actor, NA_SE_EN_DODO_K_CRY);
    dodongo.actionFunc = SummonAction;
}

static void WatchForSummon(BossDodongo& dodongo, DodongoState& state, PlayState* play) {
    if (state.summonCooldown > 0) {
        state.summonCooldown--;
        return;
    }
    if ((dodongo.actionFunc == BossDodongo_Walk) && (dodongo.unk_1BC == 0) && state.minions.empty() &&
        state.fireballs.empty() && BabyObjectLoaded(play)) {
        StartSummon(dodongo, state);
    }
}

// Curled up, he spins faster and faster where he stands, then shoots off at full speed.
static void UpdateRoll(BossDodongo& dodongo, DodongoState& state, PlayState* play) {
    if (!state.rollStarted) {
        state.rollStarted = true;
        state.launched = false;
        state.trailTimer = 0;
        dodongo.unk_1DA = static_cast<s16>(dodongo.unk_1DA + ROLL_REV_FRAMES);
    }
    Actor& actor = dodongo.actor;
    const s16 revLeft = dodongo.unk_1DA;
    if (revLeft > 0) {
        const s16 revFrames = VANILLA_ROLL_WAIT + ROLL_REV_FRAMES - ROLL_CURL_FRAMES;
        if (revLeft > revFrames) {
            return;
        }
        const f32 progress = 1.0f - static_cast<f32>(revLeft) / revFrames;
        const f32 topStep = VANILLA_ROLL_SPIN_STEP * ROLL_SPEED_SCALE;
        dodongo.unk_1C4 =
            static_cast<s16>(dodongo.unk_1C4 + REV_START_STEP + (topStep - REV_START_STEP) * progress * progress);
        if (actor.bgCheckFlags & BGCHECKFLAG_GROUND) {
            dodongo.unk_228 = ROLL_POSE_OFFSET;
        }
        Audio_PlayActorSound2(&actor, NA_SE_EN_DODO_K_ROLL - SFX_FLAG);
        if ((revLeft % REV_DUST_EVERY) == 0) {
            Actor_SpawnFloorDustRing(play, &actor, &actor.world.pos, 40.0f, 3 + static_cast<s32>(progress * 6.0f), 8.0f,
                                     500, 10, false);
        }
        return;
    }
    if (!state.launched) {
        state.launched = true;
        dodongo.unk_1E4 = ROLL_TOP_SPEED;
    }
    // Its roll steps toward the next corner by its roll speed on each axis; this adds the rest of the 2.2x.
    if ((dodongo.unk_1A0 < 0) || (dodongo.unk_1A0 >= static_cast<s16>(ARRAY_COUNT(CORNERS)))) {
        return;
    }
    const Vec3f& corner = CORNERS[dodongo.unk_1A0];
    const f32 extraStep = dodongo.unk_1E4 * (ROLL_SPEED_SCALE - 1.0f);
    Math_SmoothStepToF(&actor.world.pos.x, corner.x, 1.0f, extraStep, 0.0f);
    Math_SmoothStepToF(&actor.world.pos.z, corner.z, 1.0f, extraStep, 0.0f);
    dodongo.unk_1C4 = static_cast<s16>(dodongo.unk_1C4 + VANILLA_ROLL_SPIN_STEP * (ROLL_SPEED_SCALE - 1.0f));
    if (state.secondRoll && (++state.trailTimer % TRAIL_EVERY) == 0) {
        Vec3f pos = { actor.world.pos.x, actor.floorHeight, actor.world.pos.z };
        (void)SpawnFlame(dodongo, play, pos, TRAIL_PATCH_FRAMES, TRAIL_PATCH_SCALE);
    }
}

static void OnRollEnded(BossDodongo& dodongo, DodongoState& state) {
    if (IsEnraged(dodongo, state) && !state.secondRoll) {
        state.secondRoll = true;
        state.rollStarted = false;
        BossDodongo_SetupRoll(&dodongo);
        return;
    }
    const bool wasSecond = state.secondRoll;
    state.secondRoll = false;
    if (wasSecond || IsEnraged(dodongo, state) || (dodongo.actor.xzDistToPlayer > RAIN_MIN_DISTANCE)) {
        StartLavaRain(dodongo, state);
    }
}

static void InhaleSamus(BossDodongo& dodongo, DodongoState& state, PlayState* play) {
    if ((dodongo.unk_1AC < SWALLOW_FIRST_INHALE_FRAME) || (dodongo.unk_1AC > SWALLOW_LAST_INHALE_FRAME)) {
        return;
    }
    Player& player = *GET_PLAYER(play);
    Vec3f mouth = dodongo.mouthPos;
    Vec3f pos = player.actor.world.pos;
    const f32 distance = Math_Vec3f_DistXZ(&mouth, &pos);
    const s16 offFacing = static_cast<s16>(Math_Vec3f_Yaw(&dodongo.actor.world.pos, &pos) - dodongo.actor.shape.rot.y);
    if ((distance > SUCTION_REACH) || (std::abs(offFacing) > SUCTION_HALF_ARC)) {
        return;
    }
    if (distance < BITE_REACH) {
        if (!state.bitten) {
            state.bitten = true;
            Audio_PlayActorSound2(&dodongo.actor, NA_SE_EN_DODO_K_COLI2);
            Actor_SetPlayerKnockbackLarge(play, &dodongo.actor, BITE_KNOCKBACK_SPEED, dodongo.actor.shape.rot.y,
                                          BITE_KNOCKBACK_Y_VELOCITY, BITE_DAMAGE);
        }
        return;
    }
    const f32 step = std::fmin(SUCTION_SPEED, distance) / distance;
    player.actor.world.pos.x += (mouth.x - pos.x) * step;
    player.actor.world.pos.z += (mouth.z - pos.z) * step;
}

static void StompAction(BossDodongo* dodongoPtr, PlayState* play) {
    BossDodongo& dodongo = *dodongoPtr;
    DodongoState& state = sStates[&dodongo.actor];
    state.stompFrames++;
    if (state.stompFrames < STOMP_CROUCH_FRAMES) {
        dodongo.unk_228 = STOMP_CROUCH_OFFSET;
        return;
    }
    if (state.stompFrames == STOMP_CROUCH_FRAMES) {
        dodongo.unk_228 = WALK_POSE_OFFSET;
        dodongo.actor.velocity.y = STOMP_HOP_VELOCITY;
        Audio_PlayActorSound2(&dodongo.actor, NA_SE_EN_DODO_K_CRY);
        return;
    }
    if (!(dodongo.actor.bgCheckFlags & BGCHECKFLAG_GROUND) || (dodongo.actor.velocity.y > 0.0f)) {
        return;
    }
    Audio_PlayActorSound2(&dodongo.actor, NA_SE_EN_DODO_K_COLI);
    Actor_RequestQuakeAndRumble(&dodongo.actor, play, 6, 15);
    state.wave = SamusShockwave{ dodongo.actor.world.pos };
    state.stompCooldown = STOMP_COOLDOWN;
    BossDodongo_SetupWalk(&dodongo);
}

[[nodiscard]] static bool SamusBesideOrBehind(const BossDodongo& dodongo) {
    const s16 offFacing = static_cast<s16>(dodongo.actor.yawTowardsPlayer - dodongo.actor.shape.rot.y);
    return (dodongo.actor.xzDistToPlayer < STOMP_RANGE) && (std::abs(offFacing) > STOMP_OFF_FACING);
}

static void StartStomp(BossDodongo& dodongo, DodongoState& state) {
    Animation_PlayLoop(&dodongo.skelAnime, Anim(object_kingdodongo_Anim_01CAE0));
    dodongo.skelAnime.playSpeed = 0.0f;
    dodongo.unk_1E4 = 0.0f;
    dodongo.actor.speedXZ = 0.0f;
    state.besideFrames = 0;
    state.stompFrames = 0;
    state.rollStarted = false;
    dodongo.actionFunc = StompAction;
}

// A roll he starts with her close at his side becomes a stomp, as does her lingering there by a corner.
static void WatchForStomp(BossDodongo& dodongo, DodongoState& state) {
    if (state.stompCooldown > 0) {
        state.besideFrames = 0;
        return;
    }
    const bool close = SamusBesideOrBehind(dodongo);
    if ((dodongo.actionFunc == BossDodongo_Roll) && (state.previousFunc == BossDodongo_Walk) && !state.secondRoll &&
        close) {
        StartStomp(dodongo, state);
        return;
    }
    state.besideFrames =
        ((dodongo.actionFunc == BossDodongo_Walk) && (dodongo.unk_1BC == 0) && close) ? state.besideFrames + 1 : 0;
    if (state.besideFrames >= STOMP_NOTICE_FRAMES) {
        StartStomp(dodongo, state);
    }
}

// Below half health he glows hotter, and red-hot through the roll that leaves fire.
static void Glow(BossDodongo& dodongo, const DodongoState& state) {
    if (!IsEnraged(dodongo, state) || (dodongo.unk_1BE != 0) || (dodongo.unk_1C0 >= 2)) {
        return;
    }
    const bool redHot = state.secondRoll && (dodongo.actionFunc == BossDodongo_Roll);
    Math_SmoothStepToF(&dodongo.colorFilterR, 255.0f, 1.0f, 20.0f, 0.0f);
    Math_SmoothStepToF(&dodongo.colorFilterG, redHot ? 20.0f : 90.0f, 1.0f, 20.0f, 0.0f);
    Math_SmoothStepToF(&dodongo.colorFilterB, 0.0f, 1.0f, 20.0f, 0.0f);
    Math_SmoothStepToF(&dodongo.colorFilterMin, redHot ? 900.0f : 970.0f, 1.0f, 10.0f, 0.0f);
    Math_SmoothStepToF(&dodongo.colorFilterMax, 1099.0f, 1.0f, 10.0f, 0.0f);
}

static void OnStateEntered(BossDodongo& dodongo, DodongoState& state) {
    if (dodongo.actionFunc == BossDodongo_Vulnerable) {
        dodongo.unk_1DA = std::min(dodongo.unk_1DA, DOWN_FRAMES);
    } else if (dodongo.actionFunc == BossDodongo_Inhale) {
        state.bitten = false;
        if (IsEnraged(dodongo, state)) {
            dodongo.unk_1DA = std::min(dodongo.unk_1DA, ENRAGED_INHALE_FRAMES);
        }
    } else if ((dodongo.actionFunc == BossDodongo_Walk) && (state.previousFunc == BossDodongo_Roll)) {
        OnRollEnded(dodongo, state);
    }
}

static void UpdateDodongo(void* actorPtr) {
    BossDodongo& dodongo = *static_cast<BossDodongo*>(actorPtr);
    DodongoState& state = sStates[&dodongo.actor];
    PlayState* play = gPlayState;
    if ((dodongo.actionFunc == BossDodongo_DeathCutscene) || (dodongo.health <= 0)) {
        DropFireballs(state, play);
        DropMinions(state, play);
        state.wave.reset();
        state.previousFunc = dodongo.actionFunc;
        return;
    }
    if (!state.started) {
        if ((dodongo.actionFunc != BossDodongo_Walk) || (dodongo.unk_1BC != 0)) {
            state.previousFunc = dodongo.actionFunc;
            return;
        }
        state.started = true;
        state.startingHealth = StartingHealth();
        dodongo.health = state.startingHealth;
        state.summonCooldown = SUMMON_FIRST_WAIT;
        for (s32 i = 0; i < dodongo.collider.count; i++) {
            dodongo.collider.elements[i].info.toucher.damage = ROLL_DAMAGE;
        }
    }

    if (dodongo.actionFunc != state.previousFunc) {
        OnStateEntered(dodongo, state);
    }
    WatchForStomp(dodongo, state);
    WatchForSummon(dodongo, state, play);
    if (dodongo.actionFunc == BossDodongo_Roll) {
        UpdateRoll(dodongo, state, play);
    } else {
        state.rollStarted = false;
    }
    if (dodongo.actionFunc == BossDodongo_Inhale) {
        InhaleSamus(dodongo, state, play);
    }
    if (state.stompCooldown > 0) {
        state.stompCooldown--;
    }
    SamusShockwave_Update(state.wave, dodongo.actor, play, STOMP_WAVE_STYLE);
    UpdateFireballs(dodongo, state, play);
    UpdateMinions(state, play);
    Glow(dodongo, state);
    state.previousFunc = dodongo.actionFunc;
}

static void DrawGroundEffects(void* actorPtr) {
    const auto found = sStates.find(static_cast<const Actor*>(actorPtr));
    if (found == sStates.end()) {
        return;
    }
    const DodongoState& state = found->second;
    SamusShockwave_Draw(state.wave, gPlayState, STOMP_WAVE_STYLE);
    for (const Fireball& fireball : state.fireballs) {
        if (fireball.launched && (fireball.fire != nullptr)) {
            SamusArcShot_DrawShadow(fireball.arc, gPlayState);
        }
    }
    for (const Minion& minion : state.minions) {
        if (minion.launched && !minion.landed && (minion.baby != nullptr)) {
            SamusArcShot_DrawShadow(minion.arc, gPlayState);
        }
    }
}

static void RegisterSamusBossDodongo() {
    const bool active = IsActive();
    sStates.clear();
    COND_ID_HOOK(ShouldActorUpdate, ACTOR_BOSS_DODONGO, active, BeforeDodongoUpdate);
    COND_ID_HOOK(OnActorUpdate, ACTOR_BOSS_DODONGO, active, UpdateDodongo);
    COND_ID_HOOK(OnActorDraw, ACTOR_BOSS_DODONGO, active, DrawGroundEffects);
    COND_ID_HOOK(OnActorInit, ACTOR_BOSS_DODONGO, active, LoadBabyObject);
    COND_ID_HOOK(OnActorDestroy, ACTOR_BOSS_DODONGO, active,
                 [](void* actor) { sStates.erase(static_cast<const Actor*>(actor)); });
    COND_HOOK(OnSceneInit, active, [](int16_t) { sStates.clear(); });
}

static RegisterShipInitFunc initFunc(RegisterSamusBossDodongo,
                                     { CVAR_PLAYABLE_SAMUS_NAME, CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_NAME });
