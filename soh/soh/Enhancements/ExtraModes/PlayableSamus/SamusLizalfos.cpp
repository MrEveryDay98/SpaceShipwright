#include <algorithm>
#include <cmath>
#include <unordered_map>

#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/ArmCannon.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ShipInit.hpp"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "overlays/actors/ovl_En_Zf/z_en_zf.h"
extern PlayState* gPlayState;
s32 Object_Spawn(ObjectContext* objectCtx, s16 objectId);
void func_80B45384(EnZf* lizalfos);
s32 EnZf_PrimaryFloorCheck(EnZf* lizalfos, PlayState* play, f32 dist);
s32 EnZf_CanAttack(PlayState* play, EnZf* lizalfos);
void EnZf_SetupJumpForward(EnZf* lizalfos);
void EnZf_SetupSlash(EnZf* lizalfos);
void EnZf_SetupCircleAroundPlayer(EnZf* lizalfos, f32 speed);
}

// Vanilla only jumps in from 160 to 180 units, and only Dinolfos do it.
static constexpr f32 JUMP_IN_MIN_DISTANCE = 200.0f;
static constexpr f32 JUMP_IN_MAX_DISTANCE = 350.0f;
static constexpr f32 JUMP_IN_CHANCE = 0.04f;
static constexpr s16 JUMP_IN_FACING = 0x1000;
static constexpr f32 MAX_JUMP_IN_HEIGHT = 60.0f;
static constexpr f32 FLOOR_CHECK_STEP = 60.0f;
static constexpr f32 JUMP_LANDING_GAP = 60.0f;
static constexpr f32 MIN_JUMP_SPEED = 6.0f;
static constexpr f32 MAX_JUMP_SPEED = 18.0f;
static constexpr s16 JUMP_STEER = 0x600;
static constexpr f32 LANDING_SLASH_DISTANCE = 110.0f;
// A charge this far along, aimed its way, makes it sidestep out of the line of fire.
static constexpr f32 CHARGE_DODGE_PROGRESS = 0.3f;
static constexpr f32 CHARGE_DODGE_DISTANCE = 500.0f;
static constexpr s16 CHARGE_DODGE_AIM = 0x1800;
static constexpr f32 CHARGE_DODGE_CHANCE = 0.06f;
static constexpr f32 CHARGE_DODGE_SPEED = 8.0f;
static constexpr f32 CHARGE_DODGE_FLOOR_CHECK = 70.0f;
static constexpr s16 MOVE_COOLDOWN_FRAMES = 50;
// Dinolfos roar out a sweep of Anubis fireballs, which fly 15 units a frame for 30 frames.
static constexpr f32 BREATH_MIN_DISTANCE = 150.0f;
static constexpr f32 BREATH_MAX_DISTANCE = 420.0f;
static constexpr f32 BREATH_CHANCE = 0.03f;
static constexpr s16 BREATH_FACING = 0x1800;
static constexpr f32 MAX_BREATH_HEIGHT = 150.0f;
static constexpr s16 BREATH_FRAMES = 24;
static constexpr s16 BREATH_FIRST_FIREBALL = 8;
static constexpr s16 BREATH_FIREBALL_INTERVAL = 4;
static constexpr s16 BREATH_SWEEP[] = { -0x600, -0x200, 0x200, 0x600 };
static constexpr s16 BREATH_TURN = 0x800;
static constexpr f32 MOUTH_HEIGHT = 50.0f;
static constexpr f32 MOUTH_FORWARD = 30.0f;
static constexpr f32 BREATH_AIM_HEIGHT = 25.0f;
static constexpr s16 BREATH_COOLDOWN_FRAMES = 90;

struct LizalfosState {
    s16 cooldown = 0;
    s16 breathCooldown = 0;
    // -1 when not breathing fire.
    s16 breathFrame = -1;
    bool sweepLeft = false;
    bool steeringJump = false;
};

static std::unordered_map<const Actor*, LizalfosState> sStates;

[[nodiscard]] static bool IsActive() {
    return CVAR_PLAYABLE_SAMUS_VALUE && CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_VALUE;
}

// The floor check looks along world.rot.y, so this aims it first and puts it back if the path has a gap.
[[nodiscard]] static bool HasFloorToward(EnZf& lizalfos, s16 yaw, f32 distance) {
    const s16 previousYaw = lizalfos.actor.world.rot.y;
    lizalfos.actor.world.rot.y = yaw;
    bool hasFloor = true;
    for (f32 step = FLOOR_CHECK_STEP; hasFloor && (step < distance); step += FLOOR_CHECK_STEP) {
        hasFloor = !EnZf_PrimaryFloorCheck(&lizalfos, gPlayState, step);
    }
    lizalfos.actor.world.rot.y = previousYaw;
    return hasFloor;
}

[[nodiscard]] static bool TryJumpIn(EnZf& lizalfos, Player& player) {
    Actor& actor = lizalfos.actor;
    const f32 distance = Actor_WorldDistXZToActor(&actor, &player.actor);
    const s16 yaw = Actor_WorldYawTowardActor(&actor, &player.actor);
    if ((distance < JUMP_IN_MIN_DISTANCE) || (distance > JUMP_IN_MAX_DISTANCE) ||
        (ABS(static_cast<s16>(yaw - actor.shape.rot.y)) > JUMP_IN_FACING) ||
        (fabsf(player.actor.world.pos.y - actor.world.pos.y) > MAX_JUMP_IN_HEIGHT) ||
        (Rand_ZeroOne() >= JUMP_IN_CHANCE) || !HasFloorToward(lizalfos, yaw, distance)) {
        return false;
    }
    actor.shape.rot.y = actor.world.rot.y = yaw;
    EnZf_SetupJumpForward(&lizalfos);
    return true;
}

[[nodiscard]] static bool IsAimedAt(const EnZf& lizalfos, Player& player) {
    if (player.focusActor == &lizalfos.actor) {
        return true;
    }
    Actor& playerActor = player.actor;
    const s16 yawToLizalfos = Actor_WorldYawTowardActor(&playerActor, const_cast<Actor*>(&lizalfos.actor));
    return ABS(static_cast<s16>(yawToLizalfos - playerActor.shape.rot.y)) < CHARGE_DODGE_AIM;
}

[[nodiscard]] static bool TryDodgeCharge(EnZf& lizalfos, Player& player) {
    Actor& actor = lizalfos.actor;
    if (!ArmCannon_IsCharging() || (ArmCannon_GetChargeProgress() < CHARGE_DODGE_PROGRESS) ||
        (Actor_WorldDistXZToActor(&actor, &player.actor) > CHARGE_DODGE_DISTANCE) || !IsAimedAt(lizalfos, player) ||
        (Rand_ZeroOne() >= CHARGE_DODGE_CHANCE)) {
        return false;
    }
    const s16 sideYaw = actor.shape.rot.y + 0x3FFF;
    const bool leftOpen = HasFloorToward(lizalfos, sideYaw, CHARGE_DODGE_FLOOR_CHECK + 1.0f);
    const bool rightOpen = HasFloorToward(lizalfos, sideYaw + 0x8000, CHARGE_DODGE_FLOOR_CHECK + 1.0f);
    if (!leftOpen && !rightOpen) {
        return false;
    }
    const bool goLeft = leftOpen && (!rightOpen || (Rand_ZeroOne() < 0.5f));
    EnZf_SetupCircleAroundPlayer(&lizalfos, goLeft ? CHARGE_DODGE_SPEED : -CHARGE_DODGE_SPEED);
    return true;
}

[[nodiscard]] static bool FireballObjectLoaded() {
    const s32 bankIndex = Object_GetIndex(&gPlayState->objectCtx, OBJECT_ANUBICE);
    return (bankIndex >= 0) && Object_IsLoaded(&gPlayState->objectCtx, bankIndex);
}

static void LoadFireballObject(void* actor) {
    if ((static_cast<Actor*>(actor)->params == ENZF_TYPE_DINOLFOS) &&
        (Object_GetIndex(&gPlayState->objectCtx, OBJECT_ANUBICE) < 0)) {
        Object_Spawn(&gPlayState->objectCtx, OBJECT_ANUBICE);
    }
}

[[nodiscard]] static bool TryBreatheFire(EnZf& dinolfos, LizalfosState& state, Player& player) {
    Actor& actor = dinolfos.actor;
    const f32 distance = Actor_WorldDistXZToActor(&actor, &player.actor);
    if ((actor.params != ENZF_TYPE_DINOLFOS) || (state.breathCooldown != 0) || (distance < BREATH_MIN_DISTANCE) ||
        (distance > BREATH_MAX_DISTANCE) ||
        (ABS(static_cast<s16>(Actor_WorldYawTowardActor(&actor, &player.actor) - actor.shape.rot.y)) > BREATH_FACING) ||
        (fabsf(player.actor.world.pos.y - actor.world.pos.y) > MAX_BREATH_HEIGHT) ||
        (Rand_ZeroOne() >= BREATH_CHANCE) || !FireballObjectLoaded()) {
        return false;
    }
    func_80B45384(&dinolfos);
    state.breathFrame = 0;
    state.sweepLeft = Rand_ZeroOne() < 0.5f;
    state.breathCooldown = BREATH_COOLDOWN_FRAMES;
    Audio_PlayActorSound2(&actor, NA_SE_EN_RIZA_CRY);
    return true;
}

static void SpawnFireball(EnZf& dinolfos, Player& player, s16 sweep) {
    Actor& actor = dinolfos.actor;
    const Vec3f mouth = { actor.world.pos.x + Math_SinS(actor.shape.rot.y) * MOUTH_FORWARD,
                          actor.world.pos.y + MOUTH_HEIGHT,
                          actor.world.pos.z + Math_CosS(actor.shape.rot.y) * MOUTH_FORWARD };
    const f32 dx = player.actor.world.pos.x - mouth.x;
    const f32 dy = player.actor.world.pos.y + BREATH_AIM_HEIGHT - mouth.y;
    const f32 dz = player.actor.world.pos.z - mouth.z;
    const s16 pitch = -RADF_TO_BINANG(Math_FAtan2F(dy, sqrtf(SQ(dx) + SQ(dz))));
    const s16 yaw = RADF_TO_BINANG(Math_FAtan2F(dx, dz)) + sweep;
    Actor_Spawn(&gPlayState->actorCtx, gPlayState, ACTOR_EN_ANUBICE_FIRE, mouth.x, mouth.y, mouth.z, pitch, yaw, 0, 0);
}

// Holds the roar (the vanilla stand-and-cry state) while it breathes, and ends if anything knocks it out of that.
static void UpdateBreath(EnZf& dinolfos, LizalfosState& state, Player& player) {
    if (dinolfos.action != ENZF_ACTION_3) {
        state.breathFrame = -1;
        return;
    }
    Actor& actor = dinolfos.actor;
    Math_SmoothStepToS(&actor.shape.rot.y, Actor_WorldYawTowardActor(&actor, &player.actor), 1, BREATH_TURN, 0);
    actor.world.rot.y = actor.shape.rot.y;
    dinolfos.unk_3F0 = std::max(dinolfos.unk_3F0, 2);
    const s16 sinceFirst = state.breathFrame - BREATH_FIRST_FIREBALL;
    if ((sinceFirst >= 0) && ((sinceFirst % BREATH_FIREBALL_INTERVAL) == 0)) {
        const size_t index = static_cast<size_t>(sinceFirst / BREATH_FIREBALL_INTERVAL);
        if (index < std::size(BREATH_SWEEP)) {
            const s16 sweep = BREATH_SWEEP[index];
            SpawnFireball(dinolfos, player, state.sweepLeft ? sweep : static_cast<s16>(-sweep));
        }
    }
    if (++state.breathFrame > BREATH_FRAMES) {
        state.breathFrame = -1;
        dinolfos.unk_3F0 = 0;
    }
}

// Lands JUMP_LANDING_GAP short of Samus, given its jump speed and gravity, then slashes if she's in reach.
static void SteerJump(EnZf& lizalfos, LizalfosState& state, Player& player) {
    Actor& actor = lizalfos.actor;
    if (actor.bgCheckFlags & BGCHECKFLAG_GROUND) {
        if ((actor.velocity.y <= 0.0f) && (lizalfos.unk_3F0 != 0)) {
            state.steeringJump = false;
            if ((Actor_WorldDistXZToActor(&actor, &player.actor) < LANDING_SLASH_DISTANCE) &&
                EnZf_CanAttack(gPlayState, &lizalfos)) {
                actor.shape.rot.y = actor.world.rot.y = Actor_WorldYawTowardActor(&actor, &player.actor);
                EnZf_SetupSlash(&lizalfos);
            }
        }
        return;
    }
    const s16 yaw = Actor_WorldYawTowardActor(&actor, &player.actor);
    Math_SmoothStepToS(&actor.world.rot.y, yaw, 1, JUMP_STEER, 0);
    actor.shape.rot.y = actor.world.rot.y;
    const f32 fall = -actor.gravity;
    if (fall <= 0.0f) {
        return;
    }
    const f32 height = std::max(actor.world.pos.y - actor.floorHeight, 0.0f);
    const f32 framesLeft = (actor.velocity.y + sqrtf(SQ(actor.velocity.y) + 2.0f * fall * height)) / fall;
    const f32 distance = Actor_WorldDistXZToActor(&actor, &player.actor) - JUMP_LANDING_GAP;
    actor.speedXZ = std::clamp(distance / std::max(framesLeft, 1.0f), MIN_JUMP_SPEED, MAX_JUMP_SPEED);
}

static void UpdateLizalfos(void* actorPtr) {
    EnZf& lizalfos = *static_cast<EnZf*>(actorPtr);
    if (!IsActive() || (lizalfos.actor.update == nullptr) || (lizalfos.actor.colChkInfo.health == 0) ||
        Player_InBlockingCsMode(gPlayState, GET_PLAYER(gPlayState))) {
        return;
    }
    Player& player = *GET_PLAYER(gPlayState);
    LizalfosState& state = sStates[&lizalfos.actor];
    DECR(state.cooldown);
    DECR(state.breathCooldown);

    if (state.breathFrame >= 0) {
        UpdateBreath(lizalfos, state, player);
        return;
    }

    if (lizalfos.action == ENZF_ACTION_JUMP_FORWARD) {
        if (state.steeringJump) {
            SteerJump(lizalfos, state, player);
        }
        return;
    }
    state.steeringJump = false;
    if ((lizalfos.action != ENZF_ACTION_APPROACH_PLAYER) || (state.cooldown != 0)) {
        return;
    }
    if (TryDodgeCharge(lizalfos, player)) {
        state.cooldown = MOVE_COOLDOWN_FRAMES;
    } else if (TryBreatheFire(lizalfos, state, player)) {
        state.cooldown = MOVE_COOLDOWN_FRAMES;
    } else if (TryJumpIn(lizalfos, player)) {
        state.cooldown = MOVE_COOLDOWN_FRAMES;
        state.steeringJump = true;
    }
}

static void RegisterSamusLizalfos() {
    const bool active = IsActive();
    sStates.clear();
    COND_ID_HOOK(OnActorInit, ACTOR_EN_ZF, active, LoadFireballObject);
    COND_ID_HOOK(OnActorUpdate, ACTOR_EN_ZF, active, UpdateLizalfos);
    COND_ID_HOOK(OnActorDestroy, ACTOR_EN_ZF, active,
                 [](void* actor) { sStates.erase(static_cast<const Actor*>(actor)); });
    COND_HOOK(OnSceneInit, active, [](int16_t) { sStates.clear(); });
}

static RegisterShipInitFunc initFunc(RegisterSamusLizalfos,
                                     { CVAR_PLAYABLE_SAMUS_NAME, CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_NAME });
