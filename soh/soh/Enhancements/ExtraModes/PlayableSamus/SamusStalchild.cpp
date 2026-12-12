#include <cmath>
#include <unordered_map>
#include <unordered_set>

#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ShipInit.hpp"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "overlays/actors/ovl_En_Encount1/z_en_encount1.h"
#include "overlays/actors/ovl_En_Skb/z_en_skb.h"
extern PlayState* gPlayState;
void EnSkb_Advance(EnSkb* stalchild, PlayState* play);
}

// Small ones walk 1.5x faster (vanilla: 160 times their scale, legs at 0.96); big ones keep vanilla.
static constexpr f32 WALK_SCALE = 1.5f;
static constexpr f32 VANILLA_WALK_PER_SCALE = 160.0f;
static constexpr f32 VANILLA_WALK_ANIM_SPEED = 0.96f;
// Vanilla Hyrule Field spawners never stop; leave their total alone.
static constexpr s16 ENDLESS_SPAWNS = 10000;
// A Stalchild that would rise inside another goes up beside Samus instead.
static constexpr f32 CROWDED_DISTANCE = 70.0f;
static constexpr f32 SIDE_DISTANCE = 140.0f;
static constexpr f32 SIDE_JITTER = 40.0f;
static constexpr f32 FLOOR_PROBE_HEIGHT = 120.0f;
static constexpr f32 MAX_FLOOR_STEP = 50.0f;
static constexpr f32 WALL_CHECK_HEIGHT = 30.0f;

struct SpawnerState {
    s16 baseMax = 0;
    s16 writtenMax = 0;
    s16 baseTotal = 0;
    bool totalScaled = false;
};

static std::unordered_map<const Actor*, SpawnerState> sSpawners;
static std::unordered_set<const Actor*> sPlaced;

[[nodiscard]] static bool IsActive() {
    return CVAR_PLAYABLE_SAMUS_VALUE && CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_VALUE;
}

// 1.5x, rounded up.
[[nodiscard]] static s16 MoreSpawns(s16 count) {
    return static_cast<s16>((count * 3 + 1) / 2);
}

// Vanilla resets the Hyrule Field group to 2 at the start of each wave, so a changed group size is scaled again.
static void BeforeSpawnerUpdate(void* actorPtr, bool* result) {
    EnEncount1& spawner = *static_cast<EnEncount1*>(actorPtr);
    if (!*result || (spawner.spawnType != SPAWNER_STALCHILDREN)) {
        return;
    }
    SpawnerState& state = sSpawners[&spawner.actor];
    if (!state.totalScaled) {
        state.totalScaled = true;
        state.baseTotal = spawner.maxTotalSpawns;
        if (spawner.maxTotalSpawns < ENDLESS_SPAWNS) {
            spawner.maxTotalSpawns = MoreSpawns(spawner.maxTotalSpawns);
        }
    }
    if (spawner.maxCurSpawns != state.writtenMax) {
        state.baseMax = spawner.maxCurSpawns;
        spawner.maxCurSpawns = state.writtenMax = MoreSpawns(spawner.maxCurSpawns);
    }
}

[[nodiscard]] static bool IsCrowded(EnSkb& stalchild) {
    for (Actor* other = gPlayState->actorCtx.actorLists[ACTORCAT_ENEMY].head; other != nullptr; other = other->next) {
        if ((other != &stalchild.actor) && (other->id == ACTOR_EN_SKB) && (other->update != nullptr) &&
            (Math_Vec3f_DistXZ(&other->world.pos, &stalchild.actor.world.pos) < CROWDED_DISTANCE)) {
            return true;
        }
    }
    return false;
}

static void RiseBesideSamus(EnSkb& stalchild) {
    Actor& actor = stalchild.actor;
    Player& player = *GET_PLAYER(gPlayState);
    const s16 firstSide = (Rand_ZeroOne() < 0.5f) ? 0x4000 : -0x4000;
    for (const s16 side : { firstSide, static_cast<s16>(-firstSide) }) {
        const s16 yaw = static_cast<s16>(player.actor.shape.rot.y + side);
        const f32 distance = SIDE_DISTANCE + Rand_CenteredFloat(SIDE_JITTER);
        Vec3f probe = { player.actor.world.pos.x + Math_SinS(yaw) * distance,
                        player.actor.floorHeight + FLOOR_PROBE_HEIGHT,
                        player.actor.world.pos.z + Math_CosS(yaw) * distance };
        CollisionPoly* poly = nullptr;
        s32 bgId = BGCHECK_SCENE;
        const f32 floorY = BgCheck_EntityRaycastFloor3(&gPlayState->colCtx, &poly, &bgId, &probe);
        if ((poly == nullptr) || (fabsf(floorY - player.actor.floorHeight) > MAX_FLOOR_STEP)) {
            continue;
        }
        Vec3f from = { player.actor.world.pos.x, player.actor.world.pos.y + WALL_CHECK_HEIGHT,
                       player.actor.world.pos.z };
        Vec3f to = { probe.x, floorY + WALL_CHECK_HEIGHT, probe.z };
        Vec3f hitPos;
        CollisionPoly* wall;
        if (BgCheck_AnyLineTest1(&gPlayState->colCtx, &from, &to, &hitPos, &wall, true)) {
            continue;
        }
        actor.world.pos = actor.prevPos = actor.home.pos = { probe.x, floorY, probe.z };
        actor.floorHeight = floorY;
        actor.world.rot.y = actor.shape.rot.y = Math_Vec3f_Yaw(&actor.world.pos, &player.actor.world.pos);
        return;
    }
}

static void BeforeStalchildUpdate(void* actorPtr, bool* result) {
    EnSkb& stalchild = *static_cast<EnSkb*>(actorPtr);
    if (!*result || !sPlaced.insert(&stalchild.actor).second) {
        return;
    }
    const Actor* parent = stalchild.actor.parent;
    if ((parent != nullptr) && (parent->id == ACTOR_EN_ENCOUNT1) && IsCrowded(stalchild)) {
        RiseBesideSamus(stalchild);
    }
}

static void WalkFaster(void* actorPtr) {
    EnSkb& stalchild = *static_cast<EnSkb*>(actorPtr);
    if ((stalchild.actor.params != 0) || (stalchild.actionFunc != EnSkb_Advance)) {
        return;
    }
    stalchild.actor.speedXZ = stalchild.actor.scale.y * VANILLA_WALK_PER_SCALE * WALK_SCALE;
    stalchild.skelAnime.playSpeed = VANILLA_WALK_ANIM_SPEED * WALK_SCALE;
}

static void RestoreAll() {
    for (auto& [actor, state] : sSpawners) {
        EnEncount1& spawner = *reinterpret_cast<EnEncount1*>(const_cast<Actor*>(actor));
        if (spawner.maxCurSpawns == state.writtenMax) {
            spawner.maxCurSpawns = state.baseMax;
        }
        if (state.totalScaled) {
            spawner.maxTotalSpawns = state.baseTotal;
        }
    }
    sSpawners.clear();
    sPlaced.clear();
}

static void RegisterSamusStalchild() {
    const bool active = IsActive();
    RestoreAll();
    COND_ID_HOOK(ShouldActorUpdate, ACTOR_EN_ENCOUNT1, active, BeforeSpawnerUpdate);
    COND_ID_HOOK(ShouldActorUpdate, ACTOR_EN_SKB, active, BeforeStalchildUpdate);
    COND_ID_HOOK(OnActorUpdate, ACTOR_EN_SKB, active, WalkFaster);
    COND_ID_HOOK(OnActorDestroy, ACTOR_EN_ENCOUNT1, active,
                 [](void* actor) { sSpawners.erase(static_cast<const Actor*>(actor)); });
    COND_ID_HOOK(OnActorDestroy, ACTOR_EN_SKB, active,
                 [](void* actor) { sPlaced.erase(static_cast<const Actor*>(actor)); });
    COND_HOOK(OnSceneInit, active, [](int16_t) {
        sSpawners.clear();
        sPlaced.clear();
    });
}

static RegisterShipInitFunc initFunc(RegisterSamusStalchild,
                                     { CVAR_PLAYABLE_SAMUS_NAME, CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_NAME });
