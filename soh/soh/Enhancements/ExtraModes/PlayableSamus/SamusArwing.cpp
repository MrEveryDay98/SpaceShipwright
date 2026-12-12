#include <cmath>
#include <unordered_map>

#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ShipInit.hpp"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "overlays/actors/ovl_En_Clear_Tag/z_en_clear_tag.h"
extern PlayState* gPlayState;
}

// Each time vanilla would lock on and fly straight at her, the Arwing makes a strafing pass instead: a run through the
// point above her out to the far side, firing while she's ahead, then a short break and another pass. Its lasers fly
// faster and lead her through SamusProjectileLead.cpp.
static constexpr f32 PASS_OVERSHOOT = 350.0f;
static constexpr f32 PASS_HEIGHT = 70.0f;
// Closer than this, the pass line is fixed, so she can sidestep it.
static constexpr f32 PASS_COMMIT_DISTANCE = 450.0f;
static constexpr s16 PASS_MAX_FRAMES = 100;
// Vanilla's flying state lets go of a target this close.
static constexpr f32 PASS_END_DISTANCE = 100.0f;
// Vanilla waits 100 to 200 frames between attacks.
static constexpr s16 BREAK_MIN_FRAMES = 40;
static constexpr s16 BREAK_RANDOM_FRAMES = 30;
// During a pass it moves half a step more of its own velocity a frame: 10.5 instead of 7.
static constexpr f32 PASS_EXTRA_STEP = 0.5f;
// Vanilla's fire rate while locked on: a 75% chance every 4 frames.
static constexpr u8 FIRE_INTERVAL = 4;
static constexpr f32 FIRE_CHANCE = 0.75f;
static constexpr s16 FIRE_CONE = 0x1800;
static constexpr f32 FIRE_MIN_DISTANCE = 120.0f;
static constexpr f32 FIRE_MAX_DISTANCE = 1000.0f;

struct ArwingState {
    bool passing = false;
    bool committed = false;
    s16 frames = 0;
    Vec3f passEnd = { 0.0f, 0.0f, 0.0f };
};

static std::unordered_map<const Actor*, ArwingState> sStates;

[[nodiscard]] static bool IsActive() {
    return CVAR_PLAYABLE_SAMUS_VALUE && CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_VALUE;
}

[[nodiscard]] static Vec3f PassEnd(Actor& arwing, Player& player) {
    Vec3f& samus = player.actor.world.pos;
    const s16 yaw = Math_Vec3f_Yaw(&arwing.world.pos, &samus);
    return { samus.x + Math_SinS(yaw) * PASS_OVERSHOOT, samus.y + PASS_HEIGHT,
             samus.z + Math_CosS(yaw) * PASS_OVERSHOOT };
}

static void StartPass(EnClearTag& arwing, ArwingState& state, Player& player) {
    state.passing = true;
    state.committed = false;
    state.frames = 0;
    state.passEnd = PassEnd(arwing.actor, player);
    arwing.state = CLEAR_TAG_STATE_FLYING;
}

static void EndPass(EnClearTag& arwing, ArwingState& state) {
    state.passing = false;
    arwing.timers[CLEAR_TAG_TIMER_ARWING_UPDATE_STATE] = 0;
    arwing.timers[CLEAR_TAG_TIMER_ARWING_ENTER_LOCKED_ON] =
        BREAK_MIN_FRAMES + static_cast<s16>(Rand_ZeroFloat(BREAK_RANDOM_FRAMES));
}

static void FireIfAhead(EnClearTag& arwing, Player& player) {
    Actor& actor = arwing.actor;
    const f32 distance = Actor_WorldDistXYZToActor(&actor, &player.actor);
    if (((arwing.frameCounter % FIRE_INTERVAL) != 0) || (Rand_ZeroOne() >= FIRE_CHANCE) ||
        (distance < FIRE_MIN_DISTANCE) || (distance > FIRE_MAX_DISTANCE) ||
        (ABS(static_cast<s16>(actor.yawTowardsPlayer - actor.world.rot.y)) > FIRE_CONE)) {
        return;
    }
    Actor_Spawn(&gPlayState->actorCtx, gPlayState, ACTOR_EN_CLEAR_TAG, actor.world.pos.x, actor.world.pos.y,
                actor.world.pos.z, actor.world.rot.x, actor.world.rot.y, actor.world.rot.z, CLEAR_TAG_LASER);
}

static void FlyFaster(EnClearTag& arwing) {
    Actor& actor = arwing.actor;
    Vec3f step = { actor.velocity.x * PASS_EXTRA_STEP, actor.velocity.y * PASS_EXTRA_STEP,
                   actor.velocity.z * PASS_EXTRA_STEP };
    Math_Vec3f_Sum(&actor.world.pos, &step, &actor.world.pos);
    Actor_SetFocus(&actor, 0.0f);
    Collider_UpdateCylinder(&actor, &arwing.collider);
}

static void UpdatePass(EnClearTag& arwing, ArwingState& state, Player& player) {
    Actor& actor = arwing.actor;
    if (!state.committed) {
        state.passEnd = PassEnd(actor, player);
        state.committed = Actor_WorldDistXYZToActor(&actor, &player.actor) < PASS_COMMIT_DISTANCE;
    }
    if ((++state.frames >= PASS_MAX_FRAMES) ||
        (Math_Vec3f_DistXYZ(&actor.world.pos, &state.passEnd) < PASS_END_DISTANCE)) {
        EndPass(arwing, state);
        return;
    }
    // Flying, it keeps this target while its state timer runs, and doesn't lock on while the other one runs.
    arwing.targetPosition = state.passEnd;
    arwing.timers[CLEAR_TAG_TIMER_ARWING_UPDATE_STATE] = PASS_MAX_FRAMES;
    arwing.timers[CLEAR_TAG_TIMER_ARWING_ENTER_LOCKED_ON] = PASS_MAX_FRAMES;
    FlyFaster(arwing);
    FireIfAhead(arwing, player);
}

static void UpdateArwing(void* actorPtr) {
    EnClearTag& arwing = *static_cast<EnClearTag*>(actorPtr);
    if (arwing.actor.params == CLEAR_TAG_LASER) {
        return;
    }
    ArwingState& state = sStates[&arwing.actor];
    const bool flying = (arwing.state == CLEAR_TAG_STATE_FLYING) || (arwing.state == CLEAR_TAG_STATE_TARGET_LOCKED);
    if (!flying || (arwing.cutsceneMode != CLEAR_TAG_CUTSCENE_MODE_NONE) ||
        (arwing.drawMode == CLEAR_TAG_DRAW_MODE_EFFECT)) {
        state.passing = false;
        return;
    }
    Player& player = *GET_PLAYER(gPlayState);
    if (arwing.state == CLEAR_TAG_STATE_TARGET_LOCKED) {
        StartPass(arwing, state, player);
    }
    if (state.passing) {
        UpdatePass(arwing, state, player);
    }
}

static void RegisterSamusArwing() {
    const bool active = IsActive();
    sStates.clear();
    COND_ID_HOOK(OnActorUpdate, ACTOR_EN_CLEAR_TAG, active, UpdateArwing);
    COND_ID_HOOK(OnActorDestroy, ACTOR_EN_CLEAR_TAG, active,
                 [](void* actor) { sStates.erase(static_cast<const Actor*>(actor)); });
    COND_HOOK(OnSceneInit, active, [](int16_t) { sStates.clear(); });
}

static RegisterShipInitFunc initFunc(RegisterSamusArwing,
                                     { CVAR_PLAYABLE_SAMUS_NAME, CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_NAME });
