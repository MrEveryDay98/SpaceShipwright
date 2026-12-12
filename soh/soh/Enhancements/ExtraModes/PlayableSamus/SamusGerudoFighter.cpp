#include <algorithm>
#include <cmath>
#include <unordered_map>

#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusDamageRules.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusEnemyAi.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ShipInit.hpp"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "overlays/actors/ovl_En_GeldB/z_en_geldb.h"
extern PlayState* gPlayState;
void EnGeldB_SetupRollForward(EnGeldB* fighter);
void EnGeldB_SetupSidestep(EnGeldB* fighter, PlayState* play);
void EnGeldB_SetupSlash(EnGeldB* fighter);
}

// Its actions, from z_en_geldb.c.
enum GerudoFighterAction : s32 {
    GELDB_ROLL_BACK = 4,
    GELDB_READY = 5,
    GELDB_BLOCK = 6,
    GELDB_ADVANCE = 8,
    GELDB_PIVOT = 9,
    GELDB_CIRCLE = 10,
    GELDB_SIDESTEP = 13,
    GELDB_ROLL_FORWARD = 14,
};

// A charged shot or a missile on its crossed blades gets through, and the guard stays down this long. It never stuns.
static constexpr s16 GUARD_BREAK_FRAMES = 40;
// Shot at from the front, it walks in behind its crossed blades and slashes once she's in reach.
static constexpr f32 GUARD_ADVANCE_SPEED = 5.0f;
static constexpr s16 GUARD_ADVANCE_TURN = 0x800;
static constexpr f32 GUARD_SLASH_REACH = 80.0f;
static constexpr f32 GUARD_ADVANCE_FLOOR_CHECK = 60.0f;
static constexpr f32 MAX_SLASH_HEIGHT = 60.0f;
// Its legs walk while its arms hold the guard, at the pace its own advance plays the walk (speed / 8 frames a frame).
static constexpr const char* WALK_ANIM = "__OTR__objects/object_geldb/gGerudoRedWalkAnim";
static constexpr f32 WALK_FRAMES_PER_SPEED = 1.0f / 8.0f;
// The dash slash is its forward flip, launched from farther away and steered to land in slashing range.
static constexpr f32 DASH_MIN_DISTANCE = 200.0f;
static constexpr f32 DASH_MAX_DISTANCE = 400.0f;
static constexpr f32 DASH_CHANCE = 0.03f;
static constexpr s16 DASH_FACING = 0x1800;
static constexpr f32 DASH_LANDING_GAP = 45.0f;
static constexpr f32 MAX_DASH_SPEED = 25.0f;
static constexpr s16 DASH_STEER = 0x400;
static constexpr s16 DASH_COOLDOWN_FRAMES = 60;
// A charge aimed its way makes it cartwheel sideways out of the line of fire.
static constexpr f32 CHARGE_DODGE_DISTANCE = 500.0f;
static constexpr f32 CHARGE_DODGE_CHANCE = 0.06f;
static constexpr f32 CHARGE_DODGE_SPEED_SCALE = 3.0f;
static constexpr s16 CHARGE_DODGE_COOLDOWN_FRAMES = 40;
// Shot at from the side far off, it cartwheels aside instead of rolling away.
static constexpr f32 KEEP_ROLL_BACK_DISTANCE = 150.0f;
static constexpr f32 FLOOR_CHECK_STEP = 40.0f;

struct FighterState {
    s32 previousAction = -1;
    s16 guardBroken = 0;
    s16 dashCooldown = 0;
    s16 dodgeCooldown = 0;
    bool steeringDash = false;
    f32 walkFrame = 0.0f;
};

static std::unordered_map<const Actor*, FighterState> sStates;

[[nodiscard]] static bool IsActive() {
    return CVAR_PLAYABLE_SAMUS_VALUE && CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_VALUE;
}

// Read before its update, which throws the bounced hit away.
static void BreakGuard(void* actorPtr, bool* result) {
    EnGeldB& fighter = *static_cast<EnGeldB*>(actorPtr);
    ColliderTris& guard = fighter.blockCollider;
    if (!*result || !IsActive() || !(guard.base.acFlags & AC_BOUNCED) || !SamusDamageRules_BreaksGuard(guard.base.ac) ||
        (fighter.actor.colChkInfo.health == 0)) {
        return;
    }
    guard.base.acFlags &= ~(AC_ON | AC_HIT | AC_BOUNCED);
    sStates[&fighter.actor].guardBroken = GUARD_BREAK_FRAMES;
}

[[nodiscard]] static bool HasFloorToward(Actor& actor, s16 yaw, f32 distance) {
    for (f32 step = FLOOR_CHECK_STEP; step < distance; step += FLOOR_CHECK_STEP) {
        if (!Actor_TestFloorInDirection(&actor, gPlayState, step, yaw)) {
            return false;
        }
    }
    return Actor_TestFloorInDirection(&actor, gPlayState, distance, yaw);
}

static void WalkLegs(EnGeldB& fighter, FighterState& state) {
    SamusEnemyAi_PoseLimbsFromAnimation(fighter.skelAnime, WALK_ANIM, state.walkFrame,
                                        fighter.actor.speedXZ * WALK_FRAMES_PER_SPEED,
                                        { GELDB_LIMB_L_THIGH, GELDB_LIMB_L_SHIN, GELDB_LIMB_L_FOOT, GELDB_LIMB_R_THIGH,
                                          GELDB_LIMB_R_SHIN, GELDB_LIMB_R_FOOT });
}

// Its block holds the guard pose while its timer runs, so the timer is kept up until she's in reach.
static void AdvanceBehindGuard(EnGeldB& fighter, FighterState& state, Player& player) {
    Actor& actor = fighter.actor;
    const s16 yaw = Actor_WorldYawTowardActor(&actor, &player.actor);
    Math_SmoothStepToS(&actor.shape.rot.y, yaw, 1, GUARD_ADVANCE_TURN, 0);
    actor.world.rot.y = actor.shape.rot.y;
    if ((Actor_WorldDistXZToActor(&actor, &player.actor) <= GUARD_SLASH_REACH) &&
        (fabsf(player.actor.world.pos.y - actor.world.pos.y) < MAX_SLASH_HEIGHT)) {
        EnGeldB_SetupSlash(&fighter);
        return;
    }
    if (fighter.skelAnime.curFrame == 0.0f) {
        fighter.timer = std::max(fighter.timer, 2);
    }
    actor.speedXZ = HasFloorToward(actor, actor.world.rot.y, GUARD_ADVANCE_FLOOR_CHECK) ? GUARD_ADVANCE_SPEED : 0.0f;
    if (actor.speedXZ > 0.0f) {
        WalkLegs(fighter, state);
    }
}

[[nodiscard]] static bool TryDash(EnGeldB& fighter, Player& player) {
    Actor& actor = fighter.actor;
    const f32 distance = Actor_WorldDistXZToActor(&actor, &player.actor);
    const s16 yaw = Actor_WorldYawTowardActor(&actor, &player.actor);
    if ((distance < DASH_MIN_DISTANCE) || (distance > DASH_MAX_DISTANCE) ||
        (ABS(static_cast<s16>(yaw - actor.shape.rot.y)) > DASH_FACING) ||
        (fabsf(player.actor.world.pos.y - actor.world.pos.y) > MAX_SLASH_HEIGHT) || (Rand_ZeroOne() >= DASH_CHANCE) ||
        !HasFloorToward(actor, yaw, distance - DASH_LANDING_GAP)) {
        return false;
    }
    EnGeldB_SetupRollForward(&fighter);
    return true;
}

// The flip plays backward to frame 0, so the frames left are its current frame.
static void SteerDash(EnGeldB& fighter, Player& player) {
    Actor& actor = fighter.actor;
    Math_SmoothStepToS(&actor.shape.rot.y, Actor_WorldYawTowardActor(&actor, &player.actor), 1, DASH_STEER, 0);
    actor.world.rot.y = actor.shape.rot.y;
    const f32 framesLeft = std::max(fighter.skelAnime.curFrame, 1.0f);
    const f32 distance = Actor_WorldDistXZToActor(&actor, &player.actor) - DASH_LANDING_GAP;
    const f32 speed = std::clamp(distance / framesLeft, 0.0f, MAX_DASH_SPEED);
    actor.speedXZ = Actor_TestFloorInDirection(&actor, gPlayState, speed * 2.0f, actor.world.rot.y) ? speed : 0.0f;
}

[[nodiscard]] static bool TryDodgeCharge(EnGeldB& fighter, Player& player) {
    if (!SamusEnemyAi_SeesChargeAimed(fighter.actor, player, CHARGE_DODGE_DISTANCE) ||
        (Rand_ZeroOne() >= CHARGE_DODGE_CHANCE)) {
        return false;
    }
    EnGeldB_SetupSidestep(&fighter, gPlayState);
    fighter.actor.speedXZ *= CHARGE_DODGE_SPEED_SCALE;
    return true;
}

static void UpdateFighter(void* actorPtr) {
    EnGeldB& fighter = *static_cast<EnGeldB*>(actorPtr);
    FighterState& state = sStates[&fighter.actor];
    if ((state.guardBroken != 0) && (DECR(state.guardBroken) == 0)) {
        fighter.blockCollider.base.acFlags |= AC_ON;
    }
    Player& player = *GET_PLAYER(gPlayState);
    if ((fighter.actor.update == nullptr) || (fighter.actor.colChkInfo.health == 0) ||
        Player_InBlockingCsMode(gPlayState, &player)) {
        return;
    }
    DECR(state.dashCooldown);
    DECR(state.dodgeCooldown);
    const bool started = fighter.action != state.previousAction;
    state.previousAction = fighter.action;

    switch (fighter.action) {
        case GELDB_ROLL_FORWARD:
            if (state.steeringDash) {
                SteerDash(fighter, player);
            }
            return;
        case GELDB_BLOCK:
            AdvanceBehindGuard(fighter, state, player);
            state.previousAction = fighter.action;
            state.steeringDash = false;
            return;
        case GELDB_ROLL_BACK:
            if (started && (fighter.actor.xzDistToPlayer > KEEP_ROLL_BACK_DISTANCE)) {
                EnGeldB_SetupSidestep(&fighter, gPlayState);
                fighter.actor.speedXZ *= CHARGE_DODGE_SPEED_SCALE;
                state.previousAction = fighter.action;
            }
            state.steeringDash = false;
            return;
        case GELDB_READY:
        case GELDB_ADVANCE:
        case GELDB_PIVOT:
        case GELDB_CIRCLE:
            break;
        default:
            state.steeringDash = false;
            return;
    }
    state.steeringDash = false;
    if ((state.dodgeCooldown == 0) && TryDodgeCharge(fighter, player)) {
        state.dodgeCooldown = CHARGE_DODGE_COOLDOWN_FRAMES;
        state.previousAction = fighter.action;
    } else if ((state.dashCooldown == 0) && TryDash(fighter, player)) {
        state.dashCooldown = DASH_COOLDOWN_FRAMES;
        state.steeringDash = true;
        state.previousAction = fighter.action;
    }
}

static void RestoreAllGuards() {
    for (auto& [actor, state] : sStates) {
        if (state.guardBroken != 0) {
            reinterpret_cast<EnGeldB*>(const_cast<Actor*>(actor))->blockCollider.base.acFlags |= AC_ON;
        }
    }
    sStates.clear();
}

static void RegisterSamusGerudoFighter() {
    const bool active = IsActive();
    // Fighters still in the scene get their guards back when this turns off.
    RestoreAllGuards();
    COND_ID_HOOK(ShouldActorUpdate, ACTOR_EN_GELDB, active, BreakGuard);
    COND_ID_HOOK(OnActorUpdate, ACTOR_EN_GELDB, active, UpdateFighter);
    COND_ID_HOOK(OnActorDestroy, ACTOR_EN_GELDB, active,
                 [](void* actor) { sStates.erase(static_cast<const Actor*>(actor)); });
    COND_HOOK(OnSceneInit, active, [](int16_t) { sStates.clear(); });
}

static RegisterShipInitFunc initFunc(RegisterSamusGerudoFighter,
                                     { CVAR_PLAYABLE_SAMUS_NAME, CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_NAME });
