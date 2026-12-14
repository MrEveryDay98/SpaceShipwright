#include <algorithm>
#include <array>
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
#include "overlays/actors/ovl_En_Crow/z_en_crow.h"
extern PlayState* gPlayState;
void EnCrow_FlyIdle(EnCrow* guay, PlayState* play);
void EnCrow_DiveAttack(EnCrow* guay, PlayState* play);
void EnCrow_SetupDiveAttack(EnCrow* guay);
void EnCrow_Respawn(EnCrow* guay, PlayState* play);
}

// When a Guay dives, up to two others flying near it dive after it, one after another, so they come in as a flock of 3.
static constexpr size_t WINGMEN = 2;
static constexpr f32 FLOCK_RANGE = 500.0f;
static constexpr s32 WINGMAN_SPACING_FRAMES = 6;
// A wingman held up longer than this (frozen, say) stays out.
static constexpr u32 MAX_JOIN_DELAY_FRAMES = 20;
// A wingman joins from farther than vanilla's 300, but not from across the field.
static constexpr f32 WINGMAN_MAX_DISTANCE = 900.0f;
// Vanilla stops diving within this of the water surface.
static constexpr f32 WATER_CLEARANCE = -40.0f;
// It flies 3x as fast across the ground, in every state: two more steps of its own each frame, each stopping at a wall.
static constexpr s32 EXTRA_FLIGHT_STEPS = 2;
static constexpr f32 STEP_WALL_TEST_HEIGHT = 20.0f;

struct GuayState {
    bool diving = false;
    bool wingman = false;
    u32 joinFrame = 0;
};

static std::unordered_map<Actor*, GuayState> sStates;

[[nodiscard]] static bool IsActive() {
    return CVAR_PLAYABLE_SAMUS_VALUE && CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_VALUE;
}

[[nodiscard]] static bool CanJoin(const EnCrow& guay) {
    return (guay.actionFunc == EnCrow_FlyIdle) && (guay.actor.colChkInfo.health != 0) && (guay.actor.draw != nullptr);
}

// The flock's other Guays nearest the leader, flying and not already joining.
static void CallWingmen(EnCrow& leader) {
    std::array<std::pair<f32, Actor*>, WINGMEN> nearest;
    nearest.fill({ FLOCK_RANGE, nullptr });
    for (Actor* other = gPlayState->actorCtx.actorLists[ACTORCAT_ENEMY].head; other != nullptr; other = other->next) {
        if ((other == &leader.actor) || (other->id != ACTOR_EN_CROW) || !CanJoin(*reinterpret_cast<EnCrow*>(other))) {
            continue;
        }
        auto found = sStates.find(other);
        if ((found != sStates.end()) && (found->second.joinFrame != 0)) {
            continue;
        }
        const f32 distance = Actor_WorldDistXYZToActor(&leader.actor, other);
        if (distance >= nearest.back().first) {
            continue;
        }
        nearest.back() = { distance, other };
        std::sort(nearest.begin(), nearest.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    }
    u32 joinFrame = gPlayState->gameplayFrames;
    for (const auto& [distance, wingman] : nearest) {
        if (wingman == nullptr) {
            break;
        }
        joinFrame += WINGMAN_SPACING_FRAMES;
        GuayState& state = sStates[wingman];
        state.joinFrame = joinFrame;
        state.wingman = true;
    }
}

// Vanilla's own dive conditions, apart from its 300 range and idle timer.
static void TryJoinDive(EnCrow& guay, GuayState& state, const Player& player) {
    if (gPlayState->gameplayFrames < state.joinFrame) {
        return;
    }
    const bool late = (gPlayState->gameplayFrames - state.joinFrame) > MAX_JOIN_DELAY_FRAMES;
    state.joinFrame = 0;
    if (late || !CanJoin(guay) || (guay.actor.xzDistToPlayer > WINGMAN_MAX_DISTANCE) ||
        (player.stateFlags1 & PLAYER_STATE1_ON_HORSE) || (guay.actor.yDistToWater >= WATER_CLEARANCE) ||
        (Player_GetMask(gPlayState) == PLAYER_MASK_SKULL) ||
        !GameInteractor_Should(VB_GUAY_DO_DIVE_ATTACK, true, &guay)) {
        state.wingman = false;
        return;
    }
    EnCrow_SetupDiveAttack(&guay);
}

static void FlyFaster(EnCrow& guay) {
    Actor& actor = guay.actor;
    if ((guay.actionFunc == EnCrow_Respawn) || (actor.freezeTimer != 0) ||
        Player_InBlockingCsMode(gPlayState, GET_PLAYER(gPlayState))) {
        return;
    }
    for (s32 i = 0; i < EXTRA_FLIGHT_STEPS; i++) {
        Vec3f from = actor.world.pos;
        from.y += STEP_WALL_TEST_HEIGHT;
        Vec3f to = { from.x + actor.velocity.x, from.y, from.z + actor.velocity.z };
        Vec3f hitPos;
        CollisionPoly* poly;
        s32 bgId;
        if (BgCheck_EntityLineTest1(&gPlayState->colCtx, &from, &to, &hitPos, &poly, true, false, false, true, &bgId)) {
            return;
        }
        actor.world.pos.x = to.x;
        actor.world.pos.z = to.z;
    }
}

static void UpdateGuay(void* actorPtr) {
    EnCrow& guay = *static_cast<EnCrow*>(actorPtr);
    GuayState& state = sStates[&guay.actor];
    if (state.joinFrame != 0) {
        TryJoinDive(guay, state, *GET_PLAYER(gPlayState));
    }
    const bool diving = guay.actionFunc == EnCrow_DiveAttack;
    if (diving && !state.diving && !state.wingman) {
        CallWingmen(guay);
    }
    if (!diving && state.diving) {
        state.wingman = false;
    }
    state.diving = diving;
    FlyFaster(guay);
}

static void RegisterSamusGuay() {
    const bool active = IsActive();
    sStates.clear();
    COND_ID_HOOK(OnActorUpdate, ACTOR_EN_CROW, active, UpdateGuay);
    COND_ID_HOOK(OnActorDestroy, ACTOR_EN_CROW, active, [](void* actor) { sStates.erase(static_cast<Actor*>(actor)); });
    COND_HOOK(OnSceneInit, active, [](int16_t) { sStates.clear(); });
}

static RegisterShipInitFunc initFunc(RegisterSamusGuay,
                                     { CVAR_PLAYABLE_SAMUS_NAME, CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_NAME });
