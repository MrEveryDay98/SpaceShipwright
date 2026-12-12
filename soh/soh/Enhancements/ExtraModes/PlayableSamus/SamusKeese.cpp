#include <algorithm>
#include <unordered_map>

#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/Enhancements/game-interactor/GameInteractor_Hooks.h"
#include "soh/ShipInit.hpp"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "overlays/actors/ovl_En_Firefly/z_en_firefly.h"
extern PlayState* gPlayState;
void EnFirefly_FlyIdle(EnFirefly* keese, PlayState* play);
void EnFirefly_DiveAttack(EnFirefly* keese, PlayState* play);
void EnFirefly_Rebound(EnFirefly* keese, PlayState* play);
void EnFirefly_FlyAway(EnFirefly* keese, PlayState* play);
void EnFirefly_DisturbDiveAttack(EnFirefly* keese, PlayState* play);
void EnFirefly_SetupDiveAttack(EnFirefly* keese);
}

// Vanilla dives from 200; these dive from farther.
static constexpr f32 DIVE_START_DISTANCE = 300.0f;
static constexpr f32 DIVE_FLAP_SPEED = 2.0f;
// Every flight moves this many extra steps of its own velocity a frame after its update, so it flies 3x vanilla speed.
static constexpr s32 EXTRA_FLIGHT_STEPS = 2;
// After hitting her it slows to a hover far faster than vanilla's 0.15 a frame, and hovers at most this long.
static constexpr f32 REBOUND_BRAKE = 0.6f;
static constexpr s16 REBOUND_HOVER_FRAMES = 2;
// Dives start at least this long apart, so a flock comes in one after another.
static constexpr s16 DIVE_SPACING_FRAMES = 16;
static constexpr s16 DIVE_SPACING_JITTER_FRAMES = 10;
// Locked on this long during a dive and within range, it barrel-rolls aside, once a dive, dropping the lock-on.
static constexpr s16 ROLL_REACTION_FRAMES = 6;
static constexpr f32 ROLL_MIN_DISTANCE = 80.0f;
static constexpr f32 ROLL_MAX_DISTANCE = 300.0f;
static constexpr s16 ROLL_FRAMES = 10;
static constexpr f32 ROLL_STEP = 7.0f;
static constexpr f32 ROLL_WALL_MARGIN = 20.0f;
static constexpr f32 BODY_HEIGHT = 10.0f;

struct KeeseState {
    bool diving = false;
    bool rolled = false;
    s16 lockedFrames = 0;
    s16 rollFrames = 0;
    s16 rollYaw = 0;
    s8 rollSide = 0;
    bool restoreAttention = false;
};

static std::unordered_map<Actor*, KeeseState> sStates;
static u32 sNextDiveFrame = 0;

[[nodiscard]] static bool IsActive() {
    return CVAR_PLAYABLE_SAMUS_VALUE && CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_VALUE;
}

[[nodiscard]] static Vec3f BodyPos(const Actor& actor) {
    return { actor.world.pos.x, actor.world.pos.y + BODY_HEIGHT, actor.world.pos.z };
}

[[nodiscard]] static bool IsPathClear(const Actor& actor, s16 yaw, f32 distance) {
    Vec3f from = BodyPos(actor);
    Vec3f to = { from.x + Math_SinS(yaw) * distance, from.y, from.z + Math_CosS(yaw) * distance };
    Vec3f hit;
    CollisionPoly* poly;
    s32 bgId;
    return !BgCheck_EntityLineTest1(&gPlayState->colCtx, &from, &to, &hit, &poly, true, true, true, true, &bgId);
}

static void EndRoll(Actor& actor, KeeseState& state) {
    actor.shape.rot.z = 0;
    if (state.restoreAttention && (actor.update != nullptr) && (actor.colChkInfo.health > 0)) {
        actor.flags |= ACTOR_FLAG_ATTENTION_ENABLED;
    }
    state.restoreAttention = false;
    state.rollFrames = 0;
}

static void StartRoll(Actor& actor, KeeseState& state, Player& player) {
    const f32 rollDistance = ROLL_STEP * ROLL_FRAMES + ROLL_WALL_MARGIN;
    s8 side = (Rand_ZeroOne() < 0.5f) ? 1 : -1;
    const s16 towardHer = Actor_WorldYawTowardActor(&actor, &player.actor);
    if (!IsPathClear(actor, towardHer + side * 0x4000, rollDistance)) {
        side = -side;
        if (!IsPathClear(actor, towardHer + side * 0x4000, rollDistance)) {
            return;
        }
    }
    state.rolled = true;
    state.rollFrames = ROLL_FRAMES;
    state.rollSide = side;
    state.rollYaw = towardHer + side * 0x4000;
    state.restoreAttention = (actor.flags & ACTOR_FLAG_ATTENTION_ENABLED) != 0;
    actor.flags &= ~ACTOR_FLAG_ATTENTION_ENABLED;
    Audio_PlayActorSound2(&actor, NA_SE_EN_BUBLE_WING);
}

// Moves it aside after its own update, so its hurtbox and focus point move with it this frame.
static void ContinueRoll(EnFirefly& keese, KeeseState& state) {
    Actor& actor = keese.actor;
    Vec3f step = { Math_SinS(state.rollYaw) * ROLL_STEP, 0.0f, Math_CosS(state.rollYaw) * ROLL_STEP };
    if (IsPathClear(actor, state.rollYaw, ROLL_STEP + ROLL_WALL_MARGIN)) {
        Math_Vec3f_Sum(&actor.world.pos, &step, &actor.world.pos);
        Math_Vec3f_Sum(&actor.focus.pos, &step, &actor.focus.pos);
        Vec3s& center = keese.collider.elements[0].dim.worldSphere.center;
        center.x = static_cast<s16>(actor.world.pos.x);
        center.z = static_cast<s16>(actor.world.pos.z);
    }
    state.rollFrames--;
    actor.shape.rot.z = static_cast<s16>(state.rollSide * (ROLL_FRAMES - state.rollFrames) * (0x10000 / ROLL_FRAMES));
    if (state.rollFrames == 0) {
        EndRoll(actor, state);
    }
}

static void TryRoll(Actor& actor, KeeseState& state, Player& player) {
    if (state.rolled || (player.focusActor != &actor)) {
        state.lockedFrames = 0;
        return;
    }
    if (++state.lockedFrames < ROLL_REACTION_FRAMES) {
        return;
    }
    const f32 distance = Actor_WorldDistXZToActor(&actor, &player.actor);
    if ((distance >= ROLL_MIN_DISTANCE) && (distance <= ROLL_MAX_DISTANCE)) {
        StartRoll(actor, state, player);
    }
}

// Vanilla only checks the dive from 200; this starts it from farther, through the same VB so the stagger and the
// No Keese Targeting cheat still apply.
[[nodiscard]] static bool IsFlying(const EnFirefly& keese) {
    return (keese.actionFunc == EnFirefly_FlyIdle) || (keese.actionFunc == EnFirefly_FlyAway) ||
           (keese.actionFunc == EnFirefly_DiveAttack) || (keese.actionFunc == EnFirefly_DisturbDiveAttack);
}

// Extra steps after its own wall checks, each line-tested so it stops at a wall instead of passing through.
static void FlyFaster(EnFirefly& keese) {
    Actor& actor = keese.actor;
    for (s32 i = 0; i < EXTRA_FLIGHT_STEPS; i++) {
        Vec3f from = { actor.world.pos.x, actor.world.pos.y + BODY_HEIGHT, actor.world.pos.z };
        Vec3f to = { from.x + actor.velocity.x, from.y + actor.velocity.y, from.z + actor.velocity.z };
        Vec3f hitPos;
        CollisionPoly* poly;
        s32 bgId;
        if (BgCheck_EntityLineTest1(&gPlayState->colCtx, &from, &to, &hitPos, &poly, true, true, true, true, &bgId)) {
            break;
        }
        actor.world.pos = { to.x, to.y - BODY_HEIGHT, to.z };
    }
    Vec3s& center = keese.collider.elements[0].dim.worldSphere.center;
    center.x = static_cast<s16>(actor.world.pos.x);
    center.y = static_cast<s16>(actor.world.pos.y + BODY_HEIGHT);
    center.z = static_cast<s16>(actor.world.pos.z);
}

static void ShortenRebound(EnFirefly& keese) {
    Math_StepToF(&keese.actor.speedXZ, 0.0f, REBOUND_BRAKE);
    keese.timer = std::min<s16>(keese.timer, REBOUND_HOVER_FRAMES);
}

static void TryLongDive(EnFirefly& keese, Player& player) {
    if ((keese.timer != 0) || (Actor_WorldDistXZToActor(&keese.actor, &player.actor) >= DIVE_START_DISTANCE) ||
        (Player_GetMask(gPlayState) == PLAYER_MASK_SKULL) ||
        !GameInteractor_Should(VB_KEESE_DO_DIVE_ATTACK, true, &keese)) {
        return;
    }
    EnFirefly_SetupDiveAttack(&keese);
}

static void UpdateKeese(void* actorPtr) {
    EnFirefly& keese = *static_cast<EnFirefly*>(actorPtr);
    Actor& actor = keese.actor;
    KeeseState& state = sStates[&actor];
    Player& player = *GET_PLAYER(gPlayState);

    if (state.rollFrames > 0) {
        if (keese.actionFunc == EnFirefly_DiveAttack) {
            ContinueRoll(keese, state);
        } else {
            EndRoll(actor, state);
        }
    }
    if (actor.colChkInfo.health == 0) {
        state.diving = false;
        return;
    }
    if (keese.actionFunc == EnFirefly_Rebound) {
        ShortenRebound(keese);
    }
    if (IsFlying(keese) && (state.rollFrames == 0)) {
        FlyFaster(keese);
    }
    if (keese.actionFunc == EnFirefly_FlyIdle) {
        TryLongDive(keese, player);
    }

    const bool diving = keese.actionFunc == EnFirefly_DiveAttack;
    if (diving && !state.diving) {
        sNextDiveFrame =
            gPlayState->gameplayFrames + DIVE_SPACING_FRAMES + Rand_S16Offset(0, DIVE_SPACING_JITTER_FRAMES);
    }
    state.diving = diving;
    if (!diving) {
        state.rolled = false;
        state.lockedFrames = 0;
        return;
    }

    if (keese.skelAnime.playSpeed > 0.0f) {
        keese.skelAnime.playSpeed = std::max(keese.skelAnime.playSpeed, DIVE_FLAP_SPEED);
    }
    TryRoll(actor, state, player);
}

// A Keese frozen mid-roll doesn't update, so it can't finish the roll; it stops rolling so Samus can lock onto it.
static void StopFrozenRolls() {
    for (auto& [actor, state] : sStates) {
        if ((state.rollFrames > 0) && (actor->freezeTimer != 0)) {
            EndRoll(*actor, state);
        }
    }
}

static void EndAllRolls() {
    for (auto& [actor, state] : sStates) {
        if (state.rollFrames > 0) {
            EndRoll(*actor, state);
        }
    }
    sStates.clear();
    sNextDiveFrame = 0;
}

static void RegisterSamusKeese() {
    const bool active = IsActive();
    // Keese still in the scene can be locked onto again when this turns off.
    EndAllRolls();
    COND_ID_HOOK(OnActorUpdate, ACTOR_EN_FIREFLY, active, UpdateKeese);
    COND_HOOK(OnPlayerUpdate, active, StopFrozenRolls);
    COND_VB_SHOULD(VB_KEESE_DO_DIVE_ATTACK, active, {
        if ((gPlayState != nullptr) && (gPlayState->gameplayFrames < sNextDiveFrame)) {
            *should = false;
        }
    });
    COND_ID_HOOK(OnActorDestroy, ACTOR_EN_FIREFLY, active,
                 [](void* actor) { sStates.erase(static_cast<Actor*>(actor)); });
    COND_HOOK(OnSceneInit, active, [](int16_t) {
        sStates.clear();
        sNextDiveFrame = 0;
    });
}

static RegisterShipInitFunc initFunc(RegisterSamusKeese,
                                     { CVAR_PLAYABLE_SAMUS_NAME, CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_NAME });
