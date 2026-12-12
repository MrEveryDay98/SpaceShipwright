#include <algorithm>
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
#include "overlays/actors/ovl_En_Encount1/z_en_encount1.h"
extern PlayState* gPlayState;
void EnReeba_SetupSurface(EnReeba* leever, PlayState* play);
void EnReeba_Surface(EnReeba* leever, PlayState* play);
void EnReeba_Move(EnReeba* leever, PlayState* play);
void EnReeba_MoveBig(EnReeba* leever, PlayState* play);
}

// Locked on this long while it moves, it burrows; it surfaces this long before it can burrow again.
static constexpr s16 LOCK_ON_FRAMES = 10;
static constexpr s16 BURROW_COOLDOWN_FRAMES = 100;
// Vanilla sinks at a step growing 5 a frame up to 300; burrowing starts faster.
static constexpr f32 SINK_START_STEP = 60.0f;
static constexpr f32 SINK_STEP_GROWTH = 10.0f;
static constexpr f32 SINK_MAX_STEP = 300.0f;
static constexpr s16 HIDDEN_FRAMES = 14;
// Dust, a growing shadow and digging sounds mark where it comes up, this long before it does.
static constexpr s16 TELEGRAPH_FRAMES = 18;
static constexpr s16 TELEGRAPH_DUST_INTERVAL = 2;
static constexpr s16 TELEGRAPH_SFX_INTERVAL = 8;
static constexpr f32 TELEGRAPH_SHADOW_SCALE = 10.0f;
static constexpr f32 RISE_START_STEP = 60.0f;
// Where it comes up: this far behind her, else to her sides, else closer in, on sand at about her floor.
static constexpr f32 SMALL_RESURFACE_DISTANCE = 120.0f;
static constexpr f32 BIG_RESURFACE_DISTANCE = 170.0f;
static constexpr f32 CLOSE_RESURFACE_FRACTION = 0.65f;
static constexpr f32 FLOOR_PROBE_HEIGHT = 120.0f;
static constexpr f32 MAX_FLOOR_STEP = 60.0f;
static constexpr f32 WALL_CHECK_HEIGHT = 30.0f;
static constexpr f32 MAX_BURROW_DISTANCE = 400.0f;
static constexpr s16 RESURFACE_YAWS[] = { 0, 0x2000, -0x2000, 0x4000, -0x4000, 0x6000, -0x6000, 0x7FFF };
static constexpr u32 FLOOR_TYPE_SAND = 4;
static constexpr u32 FLOOR_TYPE_QUICKSAND = 7;
// Groups top back up to at least this many (vanilla rolls 2 to 5, or 1 to 3 in the Haunted Wasteland).
static constexpr s16 MIN_GROUP = 4;
static constexpr s16 MIN_WASTELAND_GROUP = 3;

enum class BurrowPhase : u8 { None, Sinking, Hidden, Telegraph, Rising };

struct LeeverState {
    BurrowPhase phase = BurrowPhase::None;
    s16 frames = 0;
    s16 lockFrames = 0;
    s16 cooldown = 0;
};

static std::unordered_map<const Actor*, LeeverState> sStates;

[[nodiscard]] static bool IsActive() {
    return CVAR_PLAYABLE_SAMUS_VALUE && CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_VALUE;
}

[[nodiscard]] static bool IsSand(CollisionPoly* poly, s32 bgId) {
    const u32 type = SurfaceType_GetFloorType(&gPlayState->colCtx, poly, bgId);
    return (type == FLOOR_TYPE_SAND) || (type == FLOOR_TYPE_QUICKSAND);
}

[[nodiscard]] static bool IsWallBetween(const Vec3f& from, const Vec3f& to) {
    Vec3f fromHigh = { from.x, from.y + WALL_CHECK_HEIGHT, from.z };
    Vec3f toHigh = { to.x, to.y + WALL_CHECK_HEIGHT, to.z };
    Vec3f hitPos;
    CollisionPoly* poly;
    return BgCheck_AnyLineTest1(&gPlayState->colCtx, &fromHigh, &toHigh, &hitPos, &poly, true);
}

// A hit this frame lands first, so burrowing never swallows one.
[[nodiscard]] static bool CanBurrow(const EnReeba& leever, const Player& player) {
    return ((leever.actionfunc == EnReeba_Move) || (leever.actionfunc == EnReeba_MoveBig)) &&
           (leever.actor.colChkInfo.health > 0) && !(leever.collider.base.acFlags & AC_HIT) &&
           (leever.actor.xzDistToPlayer < MAX_BURROW_DISTANCE) &&
           !Player_InBlockingCsMode(gPlayState, const_cast<Player*>(&player));
}

static void StartBurrow(EnReeba& leever, LeeverState& state) {
    Actor& actor = leever.actor;
    Audio_PlayActorSound2(&actor, NA_SE_EN_AKINDONUTS_HIDE);
    actor.flags |= ACTOR_FLAG_LOCK_ON_DISABLED;
    actor.flags &= ~(ACTOR_FLAG_ATTENTION_ENABLED | ACTOR_FLAG_HOSTILE);
    actor.speedXZ = 0.0f;
    leever.yOffsetStep = SINK_START_STEP;
    state.phase = BurrowPhase::Sinking;
    state.lockFrames = 0;
}

static void UpdateSinking(EnReeba& leever, LeeverState& state) {
    Actor& actor = leever.actor;
    SkelAnime_Update(&leever.skelanime);
    Math_ApproachZeroF(&actor.shape.shadowScale, 1.0f, 1.0f);
    if ((gPlayState->gameplayFrames % 4) == 0) {
        Actor_SpawnFloorDustRing(gPlayState, &actor, &actor.world.pos, actor.shape.shadowScale, 1, 8.0f, 500, 10, true);
    }
    Math_ApproachF(&actor.shape.yOffset, leever.yOffsetTarget, 1.0f, leever.yOffsetStep);
    Math_ApproachF(&leever.yOffsetStep, SINK_MAX_STEP, 1.0f, SINK_STEP_GROWTH);
    if (actor.shape.yOffset <= leever.yOffsetTarget) {
        actor.shape.shadowScale = 0.0f;
        leever.yOffsetStep = 0.0f;
        state.phase = BurrowPhase::Hidden;
        state.frames = HIDDEN_FRAMES;
    }
}

// Moves it under a sand spot behind her, or leaves it where it burrowed if there's none.
static void PickResurfaceSpot(EnReeba& leever, const Player& player) {
    Actor& actor = leever.actor;
    const Vec3f& her = player.actor.world.pos;
    const f32 distance = leever.isBig ? BIG_RESURFACE_DISTANCE : SMALL_RESURFACE_DISTANCE;
    const s16 behind = static_cast<s16>(player.actor.shape.rot.y + 0x8000);
    for (const f32 fraction : { 1.0f, CLOSE_RESURFACE_FRACTION }) {
        for (const s16 offset : RESURFACE_YAWS) {
            const s16 yaw = static_cast<s16>(behind + offset);
            Vec3f probe = { her.x + Math_SinS(yaw) * distance * fraction, player.actor.floorHeight + FLOOR_PROBE_HEIGHT,
                            her.z + Math_CosS(yaw) * distance * fraction };
            CollisionPoly* poly = nullptr;
            s32 bgId = BGCHECK_SCENE;
            const f32 floorY = BgCheck_EntityRaycastFloor3(&gPlayState->colCtx, &poly, &bgId, &probe);
            if ((poly == nullptr) || (fabsf(floorY - player.actor.floorHeight) > MAX_FLOOR_STEP) ||
                !IsSand(poly, bgId)) {
                continue;
            }
            const Vec3f spot = { probe.x, floorY, probe.z };
            if (IsWallBetween(her, spot)) {
                continue;
            }
            actor.world.pos = actor.prevPos = spot;
            actor.floorHeight = floorY;
            actor.floorPoly = poly;
            actor.floorBgId = bgId;
            actor.world.rot.y = actor.shape.rot.y = Math_Vec3f_Yaw(&actor.world.pos, const_cast<Vec3f*>(&her));
            return;
        }
    }
}

static void UpdateTelegraph(EnReeba& leever, LeeverState& state) {
    Actor& actor = leever.actor;
    if ((state.frames % TELEGRAPH_DUST_INTERVAL) == 0) {
        Actor_SpawnFloorDustRing(gPlayState, &actor, &actor.world.pos, actor.shape.shadowScale * 2.0f, 2, 8.0f, 500, 10,
                                 true);
    }
    if ((state.frames % TELEGRAPH_SFX_INTERVAL) == 0) {
        Audio_PlayActorSound2(&actor, NA_SE_EN_RIVA_MOVE);
    }
    Math_ApproachF(&actor.shape.shadowScale, TELEGRAPH_SHADOW_SCALE, 1.0f,
                   TELEGRAPH_SHADOW_SCALE / static_cast<f32>(TELEGRAPH_FRAMES));
}

// Runs the burrow while it's under; returns whether vanilla's update should run.
static bool UpdateBurrow(EnReeba& leever, LeeverState& state, const Player& player) {
    switch (state.phase) {
        case BurrowPhase::Sinking:
            UpdateSinking(leever, state);
            return false;
        case BurrowPhase::Hidden:
            if (--state.frames > 0) {
                return false;
            }
            PickResurfaceSpot(leever, player);
            state.phase = BurrowPhase::Telegraph;
            state.frames = TELEGRAPH_FRAMES;
            return false;
        case BurrowPhase::Telegraph:
            UpdateTelegraph(leever, state);
            if (--state.frames > 0) {
                return false;
            }
            // It comes straight at her, and vanilla's surfacing takes it from here.
            leever.aimType = 0;
            leever.actionfunc = EnReeba_SetupSurface;
            state.phase = BurrowPhase::Rising;
            return true;
        case BurrowPhase::Rising:
            // The telegraph was the warning, so it pops up without vanilla's wait.
            if (leever.actionfunc == EnReeba_Surface) {
                leever.waitTimer = 0;
                leever.yOffsetStep = RISE_START_STEP;
            }
            state.phase = BurrowPhase::None;
            state.cooldown = BURROW_COOLDOWN_FRAMES;
            return true;
        case BurrowPhase::None:
            break;
    }
    return true;
}

static void BeforeLeeverUpdate(void* actorPtr, bool* result) {
    if (!*result) {
        return;
    }
    EnReeba& leever = *static_cast<EnReeba*>(actorPtr);
    LeeverState& state = sStates[&leever.actor];
    const Player& player = *GET_PLAYER(gPlayState);
    if (state.phase != BurrowPhase::None) {
        *result = UpdateBurrow(leever, state, player);
        return;
    }
    if (state.cooldown > 0) {
        state.cooldown--;
    }
    if (!CanBurrow(leever, player) || (player.focusActor != &leever.actor)) {
        state.lockFrames = 0;
        return;
    }
    if ((++state.lockFrames >= LOCK_ON_FRAMES) && (state.cooldown == 0)) {
        StartBurrow(leever, state);
        *result = false;
    }
}

// Vanilla rerolls the group size after every spawn and tops the group up to it; this keeps the target high.
static void BeforeSpawnerUpdate(void* actorPtr, bool* result) {
    EnEncount1& spawner = *static_cast<EnEncount1*>(actorPtr);
    if (!*result || (spawner.spawnType != SPAWNER_LEEVER)) {
        return;
    }
    spawner.maxCurSpawns = std::max(spawner.maxCurSpawns, spawner.reduceLeevers ? MIN_WASTELAND_GROUP : MIN_GROUP);
}

// Turned off mid-burrow, a Leever surfaces where it is.
static void RestoreAll() {
    for (auto& [actor, state] : sStates) {
        if ((state.phase == BurrowPhase::Sinking) || (state.phase == BurrowPhase::Hidden) ||
            (state.phase == BurrowPhase::Telegraph)) {
            reinterpret_cast<EnReeba*>(const_cast<Actor*>(actor))->actionfunc = EnReeba_SetupSurface;
        }
    }
    sStates.clear();
}

static void RegisterSamusLeever() {
    const bool active = IsActive();
    RestoreAll();
    COND_ID_HOOK(ShouldActorUpdate, ACTOR_EN_REEBA, active, BeforeLeeverUpdate);
    COND_ID_HOOK(ShouldActorUpdate, ACTOR_EN_ENCOUNT1, active, BeforeSpawnerUpdate);
    COND_ID_HOOK(OnActorDestroy, ACTOR_EN_REEBA, active,
                 [](void* actor) { sStates.erase(static_cast<const Actor*>(actor)); });
    COND_HOOK(OnSceneInit, active, [](int16_t) { sStates.clear(); });
}

static RegisterShipInitFunc initFunc(RegisterSamusLeever,
                                     { CVAR_PLAYABLE_SAMUS_NAME, CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_NAME });
