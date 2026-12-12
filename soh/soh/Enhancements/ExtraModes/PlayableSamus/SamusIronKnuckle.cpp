#include <algorithm>
#include <cmath>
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
#include "overlays/actors/ovl_En_Ik/z_en_ik.h"
extern PlayState* gPlayState;
void func_80A74E2C(EnIk* ik);
void func_80A751C8(EnIk* ik);
}

// Iron Knuckle states (EnIk::unk_2F8) and attacks (EnIk::unk_2FF).
static constexpr u8 IK_STATE_IDLE = 4;
static constexpr u8 IK_STATE_WALK = 5;
static constexpr u8 IK_STATE_ATTACK = 6;
static constexpr s8 IK_ATTACK_VERTICAL = 1;
static constexpr s8 IK_ATTACK_HORIZONTAL = 2;
// The vertical swing's axe hits the ground on this frame, and the horizontal swing's first sweep ends on this one.
static constexpr f32 VERTICAL_IMPACT_FRAME = 21.0f;
static constexpr f32 HORIZONTAL_SWEEP_END_FRAME = 9.0f;
// Vanilla swings once the player is within 100 units; these start from farther and lunge the rest of the way.
static constexpr f32 LUNGE_START_DISTANCE = 220.0f;
static constexpr f32 LUNGE_STOP_DISTANCE = 60.0f;
static constexpr f32 MAX_LUNGE_SPEED = 16.0f;
static constexpr f32 HORIZONTAL_LUNGE_FRAMES = 5.0f;
static constexpr f32 LEDGE_TEST_DISTANCE = 40.0f;
static constexpr s16 LUNGE_START_YAW = 0x1800;
static constexpr f32 MAX_ATTACK_HEIGHT = 100.0f;
// Vanilla walks at 0.9 armored and runs at 2.5 without armor.
static constexpr f32 ARMORED_WALK_SPEED = 1.8f;
static constexpr f32 UNARMORED_RUN_SPEED = 4.0f;
static constexpr f32 ARMORED_WALK_ANIM_SPEED = 2.0f;
static constexpr f32 UNARMORED_RUN_ANIM_SPEED = 1.6f;
// Turning added to vanilla's 0x320 (armored) or 0x4B0 a frame while walking.
static constexpr s16 EXTRA_WALK_TURN = 0x640;
static constexpr s16 WINDUP_TURN = 0x800;
static constexpr f32 WINDUP_TURN_END_FRAME = 12.0f;
// From farther than this it slams the ground to send a shockwave at the player, once every so often.
static constexpr f32 RANGED_SLAM_MIN_DISTANCE = 350.0f;
static constexpr f32 RANGED_SLAM_MAX_DISTANCE = 650.0f;
static constexpr u16 RANGED_SLAM_COOLDOWN_FRAMES = 70;
static constexpr f32 SHOCKWAVE_MIN_DISTANCE = 100.0f;
static constexpr f32 SHOCKWAVE_SPEED = 14.0f;
static constexpr s16 SHOCKWAVE_FRAMES = 48;
static constexpr f32 SHOCKWAVE_HIT_RADIUS = 40.0f;
static constexpr f32 SHOCKWAVE_HIT_HEIGHT = 30.0f;
static constexpr f32 SHOCKWAVE_MAX_STEP_HEIGHT = 40.0f;
static constexpr f32 SHOCKWAVE_WALL_TEST_HEIGHT = 20.0f;
static constexpr f32 SHOCKWAVE_KNOCKBACK_SPEED = 8.0f;
static constexpr f32 SHOCKWAVE_KNOCKBACK_Y_VELOCITY = 8.0f;
// A heart; the axe does four.
static constexpr u32 SHOCKWAVE_DAMAGE = 16;

namespace {

struct IronKnuckleState {
    bool slammed = false;
    bool rangedSlam = false;
    u16 slamCooldown = 0;
};

struct Shockwave {
    Actor* source;
    Vec3f pos;
    s16 yaw;
    s16 framesLeft;
};

} // namespace

static std::unordered_map<const Actor*, IronKnuckleState> sStates;
static std::vector<Shockwave> sShockwaves;

[[nodiscard]] static bool IsActive() {
    return CVAR_PLAYABLE_SAMUS_VALUE && CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_VALUE;
}

[[nodiscard]] static bool IsArmored(const EnIk& ik) {
    return ik.armorStatusFlag == 0;
}

// Measured here rather than read from the actor, which other hooks may have changed for its update.
[[nodiscard]] static f32 DistanceToPlayer(EnIk& ik) {
    return Actor_WorldDistXZToActor(&ik.actor, &GET_PLAYER(gPlayState)->actor);
}

[[nodiscard]] static s16 YawToPlayer(EnIk& ik) {
    return Actor_WorldYawTowardActor(&ik.actor, &GET_PLAYER(gPlayState)->actor);
}

static void TurnToward(EnIk& ik, s16 yaw, s16 step) {
    Math_SmoothStepToS(&ik.actor.world.rot.y, yaw, 1, step, 0);
    ik.actor.shape.rot.y = ik.actor.world.rot.y;
}

static void Lunge(EnIk& ik, f32 framesLeft) {
    const f32 distance = DistanceToPlayer(ik);
    f32 speed = std::clamp((distance - LUNGE_STOP_DISTANCE) / std::max(framesLeft, 1.0f), 0.0f, MAX_LUNGE_SPEED);
    if (!Actor_TestFloorInDirection(&ik.actor, gPlayState, LEDGE_TEST_DISTANCE, ik.actor.world.rot.y)) {
        speed = 0.0f;
    }
    ik.actor.speedXZ = speed;
}

static void SpawnShockwave(EnIk& ik) {
    const s16 yaw = YawToPlayer(ik);
    Vec3f pos = ik.actor.world.pos;
    pos.x += Math_SinS(ik.actor.shape.rot.y) * LUNGE_STOP_DISTANCE;
    pos.z += Math_CosS(ik.actor.shape.rot.y) * LUNGE_STOP_DISTANCE;
    sShockwaves.push_back({ &ik.actor, pos, yaw, SHOCKWAVE_FRAMES });
}

static void UpdateWalk(EnIk& ik, IronKnuckleState& state) {
    const bool armored = IsArmored(ik);
    ik.actor.speedXZ = armored ? ARMORED_WALK_SPEED : UNARMORED_RUN_SPEED;
    ik.skelAnime.playSpeed = armored ? ARMORED_WALK_ANIM_SPEED : UNARMORED_RUN_ANIM_SPEED;
    if (!(ik.actor.bgCheckFlags & BGCHECKFLAG_WALL)) {
        TurnToward(ik, YawToPlayer(ik), EXTRA_WALK_TURN);
    }
}

// From the walk or a standstill, swing from farther than vanilla, lunging in, or slam from range for a shockwave.
static void StartAttacks(EnIk& ik, IronKnuckleState& state) {
    const f32 distance = DistanceToPlayer(ik);
    const s16 facingOff = static_cast<s16>(YawToPlayer(ik) - ik.actor.shape.rot.y);
    const bool facing = ABS(facingOff) <= LUNGE_START_YAW;
    if (!facing || (ABS(ik.actor.yDistToPlayer) >= MAX_ATTACK_HEIGHT)) {
        return;
    }
    if (distance < LUNGE_START_DISTANCE) {
        state.rangedSlam = false;
        if (gPlayState->gameplayFrames & 1) {
            func_80A74E2C(&ik);
        } else {
            func_80A751C8(&ik);
        }
    } else if ((state.slamCooldown == 0) && (distance >= RANGED_SLAM_MIN_DISTANCE) &&
               (distance <= RANGED_SLAM_MAX_DISTANCE)) {
        state.rangedSlam = true;
        func_80A74E2C(&ik);
    }
}

static void UpdateAttack(EnIk& ik, IronKnuckleState& state) {
    const f32 frame = ik.skelAnime.curFrame;
    const f32 playSpeed = std::max(ik.skelAnime.playSpeed, 0.3f);
    if (ik.unk_2FF == IK_ATTACK_VERTICAL) {
        if (frame < WINDUP_TURN_END_FRAME) {
            TurnToward(ik, YawToPlayer(ik), WINDUP_TURN);
        }
        if (frame < VERTICAL_IMPACT_FRAME) {
            if (!state.rangedSlam) {
                Lunge(ik, (VERTICAL_IMPACT_FRAME - frame) / playSpeed);
            }
        } else {
            ik.actor.speedXZ = 0.0f;
            if (!state.slammed) {
                state.slammed = true;
                state.slamCooldown = RANGED_SLAM_COOLDOWN_FRAMES;
                if (DistanceToPlayer(ik) > SHOCKWAVE_MIN_DISTANCE) {
                    SpawnShockwave(ik);
                }
            }
        }
    } else if (ik.unk_2FF == IK_ATTACK_HORIZONTAL) {
        if (frame < HORIZONTAL_SWEEP_END_FRAME) {
            TurnToward(ik, YawToPlayer(ik), WINDUP_TURN);
            Lunge(ik, HORIZONTAL_LUNGE_FRAMES);
        } else {
            ik.actor.speedXZ *= 0.6f;
        }
    }
}

static void UpdateIronKnuckle(void* actorPtr) {
    EnIk& ik = *static_cast<EnIk*>(actorPtr);
    if (!IsActive() || (ik.actor.update == nullptr) || (ik.actor.colChkInfo.health == 0) ||
        Player_InBlockingCsMode(gPlayState, GET_PLAYER(gPlayState))) {
        return;
    }
    IronKnuckleState& state = sStates[&ik.actor];
    if (state.slamCooldown > 0) {
        state.slamCooldown--;
    }
    if (ik.unk_2F8 != IK_STATE_ATTACK) {
        state.slammed = false;
    }
    switch (ik.unk_2F8) {
        case IK_STATE_WALK:
            UpdateWalk(ik, state);
            StartAttacks(ik, state);
            break;
        case IK_STATE_IDLE:
            StartAttacks(ik, state);
            break;
        case IK_STATE_ATTACK:
            UpdateAttack(ik, state);
            break;
        default:
            break;
    }
}

[[nodiscard]] static bool HitsPlayer(const Shockwave& wave, const Player& player) {
    const f32 dx = player.actor.world.pos.x - wave.pos.x;
    const f32 dz = player.actor.world.pos.z - wave.pos.z;
    return (player.actor.bgCheckFlags & BGCHECKFLAG_GROUND) && (SQ(dx) + SQ(dz) < SQ(SHOCKWAVE_HIT_RADIUS)) &&
           (std::abs(player.actor.world.pos.y - wave.pos.y) < SHOCKWAVE_HIT_HEIGHT);
}

// Moves along the floor, stopping at walls, drops and steps too tall; returns false once it's spent.
[[nodiscard]] static bool AdvanceShockwave(Shockwave& wave, PlayState* play) {
    if (--wave.framesLeft <= 0) {
        return false;
    }
    Vec3f from = { wave.pos.x, wave.pos.y + SHOCKWAVE_WALL_TEST_HEIGHT, wave.pos.z };
    Vec3f to = { from.x + Math_SinS(wave.yaw) * SHOCKWAVE_SPEED, from.y,
                 from.z + Math_CosS(wave.yaw) * SHOCKWAVE_SPEED };
    Vec3f hitPos;
    CollisionPoly* poly;
    s32 bgId;
    if (BgCheck_EntityLineTest1(&play->colCtx, &from, &to, &hitPos, &poly, true, false, false, true, &bgId)) {
        return false;
    }
    Vec3f probe = { to.x, wave.pos.y + SHOCKWAVE_MAX_STEP_HEIGHT, to.z };
    const f32 floorY = BgCheck_EntityRaycastFloor1(&play->colCtx, &poly, &probe);
    if (std::abs(floorY - wave.pos.y) > SHOCKWAVE_MAX_STEP_HEIGHT) {
        return false;
    }
    wave.pos = { to.x, floorY, to.z };
    func_80033480(play, &wave.pos, 2.0f, 2, 150, 90, 1);
    return true;
}

static void UpdateShockwaves() {
    if (sShockwaves.empty()) {
        return;
    }
    Player& player = *GET_PLAYER(gPlayState);
    std::erase_if(sShockwaves, [&player](Shockwave& wave) {
        if (!AdvanceShockwave(wave, gPlayState)) {
            return true;
        }
        if ((player.invincibilityTimer == 0) && HitsPlayer(wave, player)) {
            Actor_SetPlayerKnockbackLarge(gPlayState, wave.source, SHOCKWAVE_KNOCKBACK_SPEED, wave.yaw,
                                          SHOCKWAVE_KNOCKBACK_Y_VELOCITY, SHOCKWAVE_DAMAGE);
            return true;
        }
        return false;
    });
}

static void ForgetIronKnuckle(void* actor) {
    sStates.erase(static_cast<const Actor*>(actor));
    std::erase_if(sShockwaves, [actor](const Shockwave& wave) { return wave.source == actor; });
}

static void RegisterSamusIronKnuckle() {
    sStates.clear();
    sShockwaves.clear();
    const bool active = IsActive();
    COND_ID_HOOK(OnActorUpdate, ACTOR_EN_IK, active, UpdateIronKnuckle);
    COND_ID_HOOK(OnActorDestroy, ACTOR_EN_IK, active, ForgetIronKnuckle);
    COND_HOOK(OnPlayerUpdate, active, UpdateShockwaves);
    COND_HOOK(OnSceneInit, active, [](int16_t) {
        sStates.clear();
        sShockwaves.clear();
    });
}

static RegisterShipInitFunc initFunc(RegisterSamusIronKnuckle,
                                     { CVAR_PLAYABLE_SAMUS_NAME, CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_NAME });
