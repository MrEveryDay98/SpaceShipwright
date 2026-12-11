#include <algorithm>
#include <array>
#include <cfloat>
#include <vector>

#include <libultraship/bridge/consolevariablebridge.h>
#include <spdlog/spdlog.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/MetroidLarva.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusAbilities.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ShipInit.hpp"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "variables.h"
extern PlayState* gPlayState;
}

// Metroid larvae patrolling areas that already hold enemies, spread over the ground reachable from where the player
// arrives. Only once Samus can shake one off (the morph ball and its bombs), since nothing else frees her.
struct LarvaPlacement {
    s16 scene;
    s32 count;
    // Grid spacing for sampling the ground; the grid reaches 50 cells each way.
    f32 step;
    // Placed even where the area has no other enemies.
    bool always;
};

static constexpr std::array<LarvaPlacement, 6> PLACEMENTS = { {
    { SCENE_OUTSIDE_GANONS_CASTLE, 10, 60.0f, true },
    { SCENE_HYRULE_FIELD, 4, 150.0f, false },
    { SCENE_DEATH_MOUNTAIN_CRATER, 3, 60.0f, false },
    { SCENE_HAUNTED_WASTELAND, 3, 120.0f, false },
    { SCENE_GERUDO_VALLEY, 2, 80.0f, false },
    { SCENE_GRAVEYARD, 2, 60.0f, false },
} };

static constexpr s32 GRID_HALF_CELLS = 50;
static constexpr f32 PROBE_HEIGHT = 1000.0f;
// Neighboring ground this much higher or lower isn't walkable from one to the other.
static constexpr f32 MAX_STEP = 50.0f;
// No larva starts this close to where the player arrives.
static constexpr f32 ARRIVAL_CLEARANCE = 500.0f;
static constexpr f32 PATROL_RADIUS = 300.0f;
// Ground this far below the arrival point is a pit, like the chasm under Ganon's Castle, not somewhere to patrol.
static constexpr f32 MAX_DROP_BELOW_ARRIVAL = 400.0f;

static bool sPlaced = false;

[[nodiscard]] static bool CanShakeOff() {
    return SamusAbilities_Owns(SamusAbility::MorphBall) && SamusAbilities_Owns(SamusAbility::Bombs);
}

// Floors that void the player out or take an exit when stood on.
[[nodiscard]] static bool IsVoidOrExit(PlayState* play, CollisionPoly* poly, s32 bgId) {
    if (poly == nullptr) {
        return false;
    }
    const u32 property = func_80041EA4(&play->colCtx, poly, bgId);
    return (property == FLOOR_PROPERTY_5) || (property == FLOOR_PROPERTY_12) ||
           (SurfaceType_GetSceneExitIndex(&play->colCtx, poly, bgId) != 0);
}

// The dry ground reachable on foot from `start`, sampled on a grid, short of voids, exits and deep pits.
[[nodiscard]] static std::vector<Vec3f> ReachableGround(PlayState* play, const Vec3f& start, f32 step) {
    constexpr s32 SIDE = (2 * GRID_HALF_CELLS) + 1;
    std::vector<f32> height(SIDE * SIDE, BGCHECK_Y_MIN);
    auto cellPos = [&](s32 cell) {
        return Vec3f{ start.x + (((cell % SIDE) - GRID_HALF_CELLS) * step), height[cell],
                      start.z + (((cell / SIDE) - GRID_HALF_CELLS) * step) };
    };
    for (s32 cell = 0; cell < SIDE * SIDE; cell++) {
        Vec3f probe = cellPos(cell);
        probe.y = start.y + PROBE_HEIGHT;
        CollisionPoly* poly = nullptr;
        s32 bgId = BGCHECK_SCENE;
        f32 floor = BgCheck_EntityRaycastFloor3(&play->colCtx, &poly, &bgId, &probe);
        WaterBox* water = nullptr;
        f32 surface = 0.0f;
        if ((floor > BGCHECK_Y_MIN) &&
            ((WaterBox_GetSurface1(play, &play->colCtx, probe.x, probe.z, &surface, &water) && (surface > floor)) ||
             (floor < (start.y - MAX_DROP_BELOW_ARRIVAL)) || IsVoidOrExit(play, poly, bgId))) {
            floor = BGCHECK_Y_MIN;
        }
        height[cell] = floor;
    }

    std::vector<Vec3f> ground;
    std::vector<bool> seen(SIDE * SIDE, false);
    const s32 origin = (GRID_HALF_CELLS * SIDE) + GRID_HALF_CELLS;
    if (height[origin] <= BGCHECK_Y_MIN) {
        return ground;
    }
    std::vector<s32> pending = { origin };
    seen[origin] = true;
    while (!pending.empty()) {
        const s32 cell = pending.back();
        pending.pop_back();
        ground.push_back(cellPos(cell));
        const s32 row = cell / SIDE;
        const s32 col = cell % SIDE;
        for (const auto& [dr, dc] :
             std::array<std::pair<s32, s32>, 4>{ { { -1, 0 }, { 1, 0 }, { 0, -1 }, { 0, 1 } } }) {
            const s32 r = row + dr;
            const s32 c = col + dc;
            const s32 next = (r * SIDE) + c;
            if ((r < 0) || (r >= SIDE) || (c < 0) || (c >= SIDE) || seen[next] || (height[next] <= BGCHECK_Y_MIN) ||
                (fabsf(height[next] - height[cell]) > MAX_STEP)) {
                continue;
            }
            seen[next] = true;
            pending.push_back(next);
        }
    }
    return ground;
}

// Spreads `count` spots over the ground, each as far as it can be from the arrival point and the spots before it.
[[nodiscard]] static std::vector<Vec3f> SpreadSpots(const std::vector<Vec3f>& ground, Vec3f arrival, s32 count) {
    std::vector<Vec3f> spots;
    std::vector<f32> nearest(ground.size());
    for (size_t i = 0; i < ground.size(); i++) {
        Vec3f point = ground[i];
        nearest[i] = Math_Vec3f_DistXZ(&point, &arrival);
    }
    for (s32 n = 0; n < count; n++) {
        size_t best = 0;
        for (size_t i = 1; i < ground.size(); i++) {
            if (nearest[i] > nearest[best]) {
                best = i;
            }
        }
        if (ground.empty() || (nearest[best] < ARRIVAL_CLEARANCE)) {
            break;
        }
        Vec3f chosen = ground[best];
        spots.push_back(chosen);
        for (size_t i = 0; i < ground.size(); i++) {
            Vec3f point = ground[i];
            nearest[i] = std::min(nearest[i], Math_Vec3f_DistXZ(&point, &chosen));
        }
    }
    return spots;
}

static void PlaceLarvae(PlayState* play, const LarvaPlacement& placement) {
    Vec3f arrival = GET_PLAYER(play)->actor.world.pos;
    const std::vector<Vec3f> ground = ReachableGround(play, arrival, placement.step);
    const std::vector<Vec3f> spots = SpreadSpots(ground, arrival, placement.count);
    for (const Vec3f& spot : spots) {
        Actor* larva = MetroidLarva_Spawn(play, spot, PATROL_RADIUS);
        if (larva != nullptr) {
            larva->room = -1;
        }
    }
    SPDLOG_INFO("Metroid larvae: {} of {} placed in scene {:#x} over {} ground samples", spots.size(), placement.count,
                play->sceneNum, ground.size());
}

// Whether the area spawned any enemy of its own, counting the spawners that send enemies out over time.
[[nodiscard]] static bool HasOtherEnemies(PlayState* play) {
    if (play->actorCtx.actorLists[ACTORCAT_ENEMY].length > 0) {
        return true;
    }
    for (s32 category = 0; category < ACTORCAT_MAX; category++) {
        for (Actor* actor = play->actorCtx.actorLists[category].head; actor != nullptr; actor = actor->next) {
            if (actor->id == ACTOR_EN_ENCOUNT1) {
                return true;
            }
        }
    }
    return false;
}

static void OnSceneSpawnActors() {
    if (sPlaced || !CanShakeOff()) {
        return;
    }
    sPlaced = true;
    for (const LarvaPlacement& placement : PLACEMENTS) {
        if ((placement.scene == gPlayState->sceneNum) && (placement.always || HasOtherEnemies(gPlayState))) {
            PlaceLarvae(gPlayState, placement);
        }
    }
}

static void RegisterMetroidLarvaPlacements() {
    const bool active = CVAR_PLAYABLE_SAMUS_VALUE && CVAR_PLAYABLE_SAMUS_METROIDS_VALUE;

    COND_HOOK(OnSceneInit, active, [](int16_t) { sPlaced = false; });
    COND_HOOK(OnSceneSpawnActors, active, OnSceneSpawnActors);
}

static RegisterShipInitFunc initFunc(RegisterMetroidLarvaPlacements,
                                     { CVAR_PLAYABLE_SAMUS_NAME, CVAR_PLAYABLE_SAMUS_METROIDS_NAME });
