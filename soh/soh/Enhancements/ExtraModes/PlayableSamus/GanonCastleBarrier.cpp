#include <algorithm>
#include <array>
#include <cfloat>
#include <cmath>
#include <optional>
#include <vector>

#include <fast/resource/type/DisplayList.h>
#include <libultraship/bridge/consolevariablebridge.h>
#include <ship/Context.h>
#include <ship/resource/ResourceManager.h>
#include <spdlog/spdlog.h>

#include "soh/ActorDB.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusMesh.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ShipInit.hpp"
#include "soh/frame_interpolation.h"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "variables.h"
#include "objects/object_demo_kekkai/object_demo_kekkai.h"
extern PlayState* gPlayState;
}

// Until the Rainbow Bridge is built, Ganon's tower barrier surrounds the castle's island, so the Space Jump can't
// cross the chasm early. It lets the player out but turns them back on the way in, and dispels as the tower barrier
// does once the bridge appears. Only while playing as Samus.
static constexpr f32 GRID_STEP = 60.0f;
static constexpr s32 GRID_HALF_CELLS = 50;
static constexpr f32 PROBE_HEIGHT = 4000.0f;
// Ground this far below the castle door still counts as the island; the chasm is far deeper.
static constexpr f32 ISLAND_DROP = 80.0f;
static constexpr f32 BARRIER_MARGIN = 60.0f;
static constexpr f32 BARRIER_SINK = 300.0f;
static constexpr f32 BARRIER_HEADROOM = 600.0f;
static constexpr f32 MIN_BARRIER_HEIGHT = 1500.0f;
static constexpr f32 VANILLA_SCROLL_RATE = 1.0f;
static constexpr f32 DISPEL_SCROLL_RATE = 7.0f;
static constexpr f32 DISPEL_SCROLL_STEP = 0.2f;
static constexpr s16 DISPEL_FRAMES = 60;
static constexpr f32 DISPEL_GROWTH = 0.3f;
static constexpr f32 KNOCKBACK_SPEED = 8.0f;
static constexpr f32 KNOCKBACK_LIFT = 6.0f;
static constexpr u32 KNOCKBACK_DAMAGE = 4;

typedef struct {
    Actor actor;
    f32 radius;
    f32 scroll;
    f32 scrollRate;
    s16 dispelTimer;
    f32 lastPlayerDist;
} GanonCastleBarrier;

static bool sSpawned = false;

[[nodiscard]] static bool BridgeBuilt() {
    return Flags_GetEventChkInf(EVENTCHKINF_RAINBOW_BRIDGE_BUILT);
}

// The barrier model's radius across and its height span, in model units, measured once from its vertices.
struct ModelSpan {
    f32 radius;
    f32 minY;
    f32 maxY;
};

[[nodiscard]] static const std::optional<ModelSpan>& BarrierModelSpan() {
    static std::optional<ModelSpan> sSpan;
    static bool sMeasured = false;
    if (sMeasured) {
        return sSpan;
    }
    sMeasured = true;
    const auto dl = std::static_pointer_cast<Fast::DisplayList>(
        Ship::Context::GetRawInstance()->GetResourceManager()->LoadResource(gTowerBarrierDL + sizeof("__OTR__") - 1));
    if (dl == nullptr) {
        return sSpan;
    }
    const SamusMesh mesh = SamusMesh_Read(dl->Instructions.data());
    if (mesh.points.empty()) {
        return sSpan;
    }
    ModelSpan span = { 0.0f, FLT_MAX, -FLT_MAX };
    for (const Vec3f& point : mesh.points) {
        span.radius = std::max(span.radius, sqrtf(SQ(point.x) + SQ(point.z)));
        span.minY = std::min(span.minY, point.y);
        span.maxY = std::max(span.maxY, point.y);
    }
    if ((span.radius > 0.0f) && (span.maxY > span.minY)) {
        sSpan = span;
    }
    return sSpan;
}

static void GanonCastleBarrier_Init(Actor* thisx, PlayState* play) {
    GanonCastleBarrier& barrier = *reinterpret_cast<GanonCastleBarrier*>(thisx);
    barrier.radius = 0.0f;
    barrier.scroll = 0.0f;
    barrier.scrollRate = VANILLA_SCROLL_RATE;
    barrier.dispelTimer = 0;
    barrier.lastPlayerDist = FLT_MAX;
}

static void GanonCastleBarrier_Destroy(Actor* thisx, PlayState* play) {
}

// Turns the player back where they cross into the barrier from outside.
static void TurnBack(GanonCastleBarrier& barrier, PlayState* play) {
    Player* player = GET_PLAYER(play);
    Vec3f& pos = player->actor.world.pos;
    const f32 dist = Math_Vec3f_DistXZ(&barrier.actor.world.pos, &pos);
    if ((barrier.lastPlayerDist >= barrier.radius) && (dist < barrier.radius)) {
        const s16 outward = Math_Vec3f_Yaw(&barrier.actor.world.pos, &pos);
        pos.x = barrier.actor.world.pos.x + (Math_SinS(outward) * barrier.radius);
        pos.z = barrier.actor.world.pos.z + (Math_CosS(outward) * barrier.radius);
        player->linearVelocity = 0.0f;
        Actor_SetPlayerKnockbackSmall(play, &barrier.actor, KNOCKBACK_SPEED, outward, KNOCKBACK_LIFT, KNOCKBACK_DAMAGE);
        Player_PlaySfx(&player->actor, NA_SE_IT_SHIELD_REFLECT_MG);
        barrier.lastPlayerDist = barrier.radius;
        return;
    }
    barrier.lastPlayerDist = dist;
}

static void GanonCastleBarrier_Update(Actor* thisx, PlayState* play) {
    GanonCastleBarrier& barrier = *reinterpret_cast<GanonCastleBarrier*>(thisx);
    barrier.scroll += barrier.scrollRate;

    if ((barrier.dispelTimer == 0) && BridgeBuilt()) {
        barrier.dispelTimer = 1;
    }
    if (barrier.dispelTimer > 0) {
        if (barrier.scrollRate < DISPEL_SCROLL_RATE) {
            barrier.scrollRate += DISPEL_SCROLL_STEP;
            return;
        }
        if (++barrier.dispelTimer > DISPEL_FRAMES) {
            Actor_Kill(&barrier.actor);
            return;
        }
        const f32 growth = 1.0f + (DISPEL_GROWTH / DISPEL_FRAMES);
        barrier.actor.scale.x *= growth;
        barrier.actor.scale.z *= growth;
        return;
    }
    TurnBack(barrier, play);
    Actor_PlaySfx_Flagged(&barrier.actor, NA_SE_EV_TOWER_BARRIER - SFX_FLAG);
}

// As the tower barrier draws itself, fading out over its dispel.
static void GanonCastleBarrier_Draw(Actor* thisx, PlayState* play) {
    const GanonCastleBarrier& barrier = *reinterpret_cast<GanonCastleBarrier*>(thisx);
    const s32 scroll = static_cast<s32>(barrier.scroll) & 0xFFFF;
    const u8 alpha =
        (barrier.dispelTimer > 1) ? static_cast<u8>(255 * (DISPEL_FRAMES - barrier.dispelTimer) / DISPEL_FRAMES) : 255;

    OPEN_DISPS(play->state.gfxCtx);
    Gfx_SetupDL_25Xlu(play->state.gfxCtx);
    gSPMatrix(POLY_XLU_DISP++, MATRIX_NEWMTX(play->state.gfxCtx), G_MTX_NOPUSH | G_MTX_LOAD | G_MTX_MODELVIEW);
    gDPSetPrimColor(POLY_XLU_DISP++, 0x00, 0x80, 255, 170, 255, alpha);
    gSPSegment(
        POLY_XLU_DISP++, 0x08,
        reinterpret_cast<uintptr_t>(Gfx_TwoTexScrollEx(play->state.gfxCtx, 0, scroll * 2, scroll * -4, 0x20, 0x40, 1,
                                                       scroll * 2, scroll * -4, 0x20, 0x40, 2, -4, 2, -4)));
    gSPDisplayList(POLY_XLU_DISP++, const_cast<Gfx*>(reinterpret_cast<const Gfx*>(gTowerBarrierDL)));
    CLOSE_DISPS(play->state.gfxCtx);
}

static s16 GanonCastleBarrier_GetActorId() {
    static std::optional<s16> sActorId;

    if (!sActorId.has_value()) {
        ActorDBInit init;
        init.name = "En_Samus_Ganon_Barrier";
        init.desc = "Samus Ganon's Castle Barrier";
        init.category = ACTORCAT_PROP;
        init.flags = ACTOR_FLAG_UPDATE_CULLING_DISABLED | ACTOR_FLAG_DRAW_CULLING_DISABLED;
        init.objectId = OBJECT_GAMEPLAY_KEEP;
        init.instanceSize = sizeof(GanonCastleBarrier);
        init.init = GanonCastleBarrier_Init;
        init.destroy = GanonCastleBarrier_Destroy;
        init.update = GanonCastleBarrier_Update;
        init.draw = GanonCastleBarrier_Draw;
        sActorId = static_cast<s16>(ActorDB::Instance->AddEntry(init).entry.id);
    }
    return *sActorId;
}

// The middle of the castle's entrance, from the exit polygons leading inside.
[[nodiscard]] static std::optional<Vec3f> CastleDoor(PlayState* play) {
    const CollisionHeader* header = play->colCtx.colHeader;
    if ((header == nullptr) || (header->polyList == nullptr) || (header->vtxList == nullptr) ||
        (play->setupExitList == nullptr)) {
        return std::nullopt;
    }
    Vec3f sum = { 0.0f, 0.0f, 0.0f };
    s32 count = 0;
    for (s32 i = 0; i < header->numPolygons; i++) {
        CollisionPoly* poly = &header->polyList[i];
        const s32 exitIndex = static_cast<s32>(SurfaceType_GetSceneExitIndex(&play->colCtx, poly, BGCHECK_SCENE));
        if (exitIndex == 0) {
            continue;
        }
        const s16 entrance = play->setupExitList[exitIndex - 1];
        if ((entrance < 0) || (entrance >= ENTR_MAX) ||
            (gEntranceTable[entrance].scene != SCENE_INSIDE_GANONS_CASTLE)) {
            continue;
        }
        const std::array<u16, 3> corners = { static_cast<u16>(COLPOLY_VTX_INDEX(poly->flags_vIA)),
                                             static_cast<u16>(COLPOLY_VTX_INDEX(poly->flags_vIB)), poly->vIC };
        for (const u16 index : corners) {
            const Vec3s& v = header->vtxList[index];
            sum = { sum.x + v.x, sum.y + v.y, sum.z + v.z };
            count++;
        }
    }
    if (count == 0) {
        return std::nullopt;
    }
    return Vec3f{ sum.x / count, sum.y / count, sum.z / count };
}

struct Island {
    Vec3f center;
    f32 radius;
    f32 top;
};

// The castle's island: the ground around the door connected to it without dropping into the chasm, sampled on a grid
// from above. The unbuilt bridge has no collision, so it doesn't join the island to the far side.
[[nodiscard]] static std::optional<Island> MeasureIsland(PlayState* play, const Vec3f& door) {
    constexpr s32 SIDE = (2 * GRID_HALF_CELLS) + 1;
    std::vector<f32> height(SIDE * SIDE, BGCHECK_Y_MIN);
    for (s32 row = 0; row < SIDE; row++) {
        for (s32 col = 0; col < SIDE; col++) {
            Vec3f probe = { door.x + ((col - GRID_HALF_CELLS) * GRID_STEP), door.y + PROBE_HEIGHT,
                            door.z + ((row - GRID_HALF_CELLS) * GRID_STEP) };
            CollisionPoly* poly = nullptr;
            height[(row * SIDE) + col] = BgCheck_EntityRaycastFloor1(&play->colCtx, &poly, &probe);
        }
    }
    const f32 ground = door.y - ISLAND_DROP;
    std::vector<bool> seen(SIDE * SIDE, false);
    std::vector<s32> pending = { (GRID_HALF_CELLS * SIDE) + GRID_HALF_CELLS };
    std::vector<s32> island;
    seen[pending[0]] = true;
    while (!pending.empty()) {
        const s32 cell = pending.back();
        pending.pop_back();
        if (height[cell] < ground) {
            continue;
        }
        island.push_back(cell);
        const s32 row = cell / SIDE;
        const s32 col = cell % SIDE;
        for (const auto [dr, dc] : { std::pair{ -1, 0 }, std::pair{ 1, 0 }, std::pair{ 0, -1 }, std::pair{ 0, 1 } }) {
            const s32 r = row + dr;
            const s32 c = col + dc;
            if ((r >= 0) && (r < SIDE) && (c >= 0) && (c < SIDE) && !seen[(r * SIDE) + c]) {
                seen[(r * SIDE) + c] = true;
                pending.push_back((r * SIDE) + c);
            }
        }
    }
    if (island.empty()) {
        return std::nullopt;
    }
    Vec3f center = { 0.0f, door.y, 0.0f };
    f32 top = door.y;
    for (const s32 cell : island) {
        center.x += door.x + (((cell % SIDE) - GRID_HALF_CELLS) * GRID_STEP);
        center.z += door.z + (((cell / SIDE) - GRID_HALF_CELLS) * GRID_STEP);
        top = std::max(top, height[cell]);
    }
    center.x /= island.size();
    center.z /= island.size();
    f32 radius = 0.0f;
    for (const s32 cell : island) {
        Vec3f point = { door.x + (((cell % SIDE) - GRID_HALF_CELLS) * GRID_STEP), door.y,
                        door.z + (((cell / SIDE) - GRID_HALF_CELLS) * GRID_STEP) };
        radius = std::max(radius, Math_Vec3f_DistXZ(&center, &point));
    }
    return Island{ center, radius + GRID_STEP + BARRIER_MARGIN, top };
}

static void SpawnBarrier(PlayState* play) {
    const std::optional<ModelSpan>& model = BarrierModelSpan();
    const std::optional<Vec3f> door = CastleDoor(play);
    if (!model.has_value() || !door.has_value()) {
        SPDLOG_WARN("Ganon's Castle barrier: couldn't find the castle door or measure the barrier");
        return;
    }
    const std::optional<Island> island = MeasureIsland(play, *door);
    if (!island.has_value()) {
        return;
    }
    const f32 bottom = door->y - BARRIER_SINK;
    const f32 height = std::max(MIN_BARRIER_HEIGHT, (island->top - bottom) + BARRIER_HEADROOM);
    const f32 scaleXZ = island->radius / model->radius;
    const f32 scaleY = height / (model->maxY - model->minY);
    Actor* actor = Actor_Spawn(&play->actorCtx, play, GanonCastleBarrier_GetActorId(), island->center.x,
                               bottom - (model->minY * scaleY), island->center.z, 0, 0, 0, 0);
    if (actor == nullptr) {
        return;
    }
    actor->room = -1;
    actor->scale = { scaleXZ, scaleY, scaleXZ };
    GanonCastleBarrier& barrier = *reinterpret_cast<GanonCastleBarrier*>(actor);
    barrier.radius = island->radius;
    Player* player = GET_PLAYER(play);
    barrier.lastPlayerDist = Math_Vec3f_DistXZ(&actor->world.pos, &player->actor.world.pos);
    SPDLOG_INFO("Ganon's Castle barrier: door ({:.0f}, {:.0f}, {:.0f}), island center ({:.0f}, {:.0f}), radius "
                "{:.0f}, top {:.0f}",
                door->x, door->y, door->z, island->center.x, island->center.z, island->radius, island->top);
}

static void OnSceneSpawnActors() {
    if (sSpawned || (gPlayState->sceneNum != SCENE_OUTSIDE_GANONS_CASTLE) || BridgeBuilt()) {
        return;
    }
    sSpawned = true;
    SpawnBarrier(gPlayState);
}

static void RegisterGanonCastleBarrier() {
    const bool active = CVAR_PLAYABLE_SAMUS_VALUE;

    GanonCastleBarrier_GetActorId();
    COND_HOOK(OnSceneInit, active, [](int16_t) { sSpawned = false; });
    COND_HOOK(OnSceneSpawnActors, active, OnSceneSpawnActors);
}

static RegisterShipInitFunc initFunc(RegisterGanonCastleBarrier, { CVAR_PLAYABLE_SAMUS_NAME });
