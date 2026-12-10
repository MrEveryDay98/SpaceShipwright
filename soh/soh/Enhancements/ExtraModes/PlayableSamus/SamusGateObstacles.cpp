#include <cmath>
#include <optional>
#include <vector>

#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/ActorDB.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/MetroidGates.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusBeam.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusHammerTargets.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusPowerBomb.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/Enhancements/randomizer/randomizerTypes.h"
#include "soh/ShipInit.hpp"
#include "soh/frame_interpolation.h"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "variables.h"
#include "objects/gameplay_dangeon_keep/gameplay_dangeon_keep.h"
#include "objects/object_bombiwa/object_bombiwa.h"
#include "objects/object_heavy_object/object_heavy_object.h"
#include "overlays/actors/ovl_En_Door/z_en_door.h"
#include "overlays/effects/ovl_Effect_Ss_Hahen/z_eff_ss_hahen.h"
#include "overlays/effects/ovl_Effect_Ss_Kakera/z_eff_ss_kakera.h"
#include "soh/Enhancements/randomizer/randomizer_grotto.h"
extern PlayState* gPlayState;
s32 Object_Spawn(ObjectContext* objectCtx, s16 objectId);
}

// Metroid-gated doorways in game: each unbroken gate puts its obstacle at the doorway's exit, building door or grotto
// hole, and the doorway refuses passage until the obstacle is broken. Only while playing as Samus.
static constexpr f32 CLUSTER_JOIN_DIST = 300.0f;
static constexpr f32 DOOR_CLUSTER_DIST = 150.0f;
static constexpr f32 EXIT_INWARD_OFFSET = 20.0f;
static constexpr f32 DOOR_FRONT_OFFSET = 25.0f;
static constexpr f32 FLOOR_PROBE_HEIGHT = 50.0f;
static constexpr f32 SIGHT_LINE_HEIGHT = 40.0f;
// How far below the last ground an exit has to be met for the player to have fallen into it, as
// `Player_HandleExitsAndVoids` measures it.
static constexpr f32 HOLE_FALL_HEIGHT = 100.0f;
static constexpr f32 GROTTO_BLOCK_DIST = 30.0f;
static constexpr s16 CHAIN_FRAMES = 10;
static constexpr s16 CHAIN_TINT_FOG_FAR = 1200;
static constexpr Color_RGB8 RED_CHAIN_COLOR = { 255, 40, 30 };
static constexpr Color_RGB8 GREEN_CHAIN_COLOR = { 40, 255, 60 };
static constexpr f32 CHAIN_ANGLE = 0.54f;
static constexpr f32 CHAIN_LENGTH = 6000.0f;
static constexpr f32 CHAIN_Y_SHIFT = 5000.0f;
static constexpr f32 BOMBIWA_SCALE = 0.1f;
static constexpr f32 BOMBIWA_Y_OFFSET = -200.0f;
static constexpr f32 BOMBIWA_RAISE = 20.0f;
static constexpr s16 BOMBIWA_FRAGMENT_SCALES[] = { 16, 13, 11, 9, 7, 5 };
static constexpr f32 HAMMER_ROCK_SCALE = 0.4f;
static constexpr f32 HAMMER_ROCK_Y_OFFSET = 80.0f;
static constexpr f32 OBELISK_SCALE = 0.33f;
static constexpr f32 OBELISK_HEIGHT = 100.0f;
static constexpr s32 OBELISK_RUBBLE_BURSTS = 4;
// A large silver rock whose switch flag is the temporary 0x3F, so lifting it sets nothing that lasts.
static constexpr s16 GRAY_BOULDER_PARAMS = static_cast<s16>(0xF0C1);

typedef struct SamusGateObstacle {
    Actor actor;
    ColliderCylinder collider;
    MetroidObstacle kind;
    s16 breakTimer;
    // The grotto hole or building door it guards; it shares that actor's room.
    Actor* anchor;
    // The gray boulder's real silver rock, which the player lifts.
    Actor* rock;
    bool rockSpawned;
} SamusGateObstacle;

struct ExitCluster {
    s32 exitIndex;
    Vec3f center;
    s32 count;
};

static ColliderCylinderInit sColliderInit = {
    {
        COLTYPE_HARD,
        AT_NONE,
        AC_ON | AC_HARD | AC_TYPE_PLAYER,
        OC1_ON | OC1_TYPE_ALL,
        OC2_TYPE_2,
        COLSHAPE_CYLINDER,
    },
    {
        ELEMTYPE_UNK0,
        { 0x00000000, 0x00, 0x00 },
        { 0x00000000, 0x00, 0x00 },
        TOUCH_NONE,
        BUMP_ON,
        OCELEM_ON,
    },
    { 45, 100, 0, { 0, 0, 0 } },
};

static std::vector<ExitCluster> sClusters;
static bool sClustersReady = false;
static bool sExitObstaclesSpawned = false;

static s16 GateObstacle_GetActorId();

[[nodiscard]] static bool GatesActive() {
    return IS_RANDO && CVAR_PLAYABLE_SAMUS_VALUE && !MetroidGates_Get().empty();
}

[[nodiscard]] static bool IsChain(MetroidObstacle kind) {
    return (kind == MetroidObstacle::RedChain) || (kind == MetroidObstacle::GreenChain);
}

[[nodiscard]] static bool IsHidden(const SamusGateObstacle& obstacle) {
    return (obstacle.anchor != nullptr) && (obstacle.anchor->id == ACTOR_DOOR_ANA) &&
           (obstacle.anchor->scale.x == 0.0f);
}

// The vanilla entrance a scene exit leads to; inside a grotto that is the grotto's own exit.
[[nodiscard]] static s16 ExitEntrance(PlayState* play, s32 exitIndex) {
    const s16 entrance = play->setupExitList[exitIndex - 1];
    if (entrance == ENTR_RETURN_GROTTO) {
        return static_cast<s16>(ENTRANCE_GROTTO_EXIT_START + Grotto_CurrentGrotto());
    }
    return entrance;
}

[[nodiscard]] static std::optional<size_t> UnbrokenGate(s16 entrance) {
    const std::optional<size_t> gate = MetroidGates_FindByEntrance(entrance);
    if (!gate.has_value() || MetroidGates_IsBroken(*gate)) {
        return std::nullopt;
    }
    return gate;
}

static void SetBroken(SamusGateObstacle& obstacle) {
    MetroidGates_SetBroken(static_cast<size_t>(obstacle.actor.params));
    Sfx_PlaySfxCentered(NA_SE_SY_CORRECT_CHIME);
}

static void BreakBrownBoulder(SamusGateObstacle& obstacle, PlayState* play) {
    Gfx* dList = const_cast<Gfx*>(reinterpret_cast<const Gfx*>(object_bombiwa_DL_0009E0));
    for (const s16 scale : BOMBIWA_FRAGMENT_SCALES) {
        Vec3f pos = { obstacle.actor.home.pos.x + (Rand_ZeroOne() - 0.5f) * 10.0f,
                      obstacle.actor.home.pos.y + Rand_ZeroOne() * 5.0f + 8.0f,
                      obstacle.actor.home.pos.z + (Rand_ZeroOne() - 0.5f) * 10.0f };
        Vec3f velocity = { (Rand_ZeroOne() - 0.5f) * 15.0f, Rand_ZeroOne() * 16.0f + 5.0f,
                           (Rand_ZeroOne() - 0.5f) * 15.0f };
        EffectSsKakera_Spawn(play, &pos, &velocity, &pos, -400, (scale >= 11) ? 37 : 33, 10, 2, 0, scale, 1, 0, 80,
                             KAKERA_COLOR_NONE, OBJECT_GAMEPLAY_KEEP, dList);
    }
    func_80033480(play, &obstacle.actor.world.pos, 60.0f, 8, 100, 160, 1);
    SoundSource_PlaySfxAtFixedWorldPos(play, &obstacle.actor.world.pos, 80, NA_SE_EV_WALL_BROKEN);
}

static void BreakObelisk(SamusGateObstacle& obstacle, PlayState* play) {
    for (s32 i = 0; i < OBELISK_RUBBLE_BURSTS; i++) {
        Vec3f pos = obstacle.actor.world.pos;
        pos.y += OBELISK_HEIGHT * i / (OBELISK_RUBBLE_BURSTS - 1);
        EffectSsHahen_SpawnBurst(play, &pos, 8.0f, 0, 40, 25, 6, HAHEN_OBJECT_DEFAULT, 15, nullptr);
    }
    func_80033480(play, &obstacle.actor.world.pos, 80.0f, 10, 120, 160, 1);
    const s16 quake = Quake_Add(GET_ACTIVE_CAM(play), 3);
    Quake_SetSpeed(quake, 28000);
    Quake_SetQuakeValues(quake, 8, 2, 100, 0);
    Quake_SetCountdown(quake, 20);
    SoundSource_PlaySfxAtFixedWorldPos(play, &obstacle.actor.world.pos, 30, NA_SE_EV_ELECTRIC_EXPLOSION);
}

static void Break(SamusGateObstacle& obstacle, PlayState* play) {
    SetBroken(obstacle);
    switch (obstacle.kind) {
        case MetroidObstacle::RedChain:
        case MetroidObstacle::GreenChain:
            obstacle.breakTimer = CHAIN_FRAMES;
            SoundSource_PlaySfxAtFixedWorldPos(play, &obstacle.actor.world.pos, 20, NA_SE_EV_CHAIN_KEY_UNLOCK);
            return;
        case MetroidObstacle::BrownBoulder:
            BreakBrownBoulder(obstacle, play);
            break;
        case MetroidObstacle::BronzeBoulder:
            SamusHammerRock_Shatter(play, obstacle.actor.world.pos);
            break;
        case MetroidObstacle::Obelisk:
            BreakObelisk(obstacle, play);
            break;
        default:
            break;
    }
    Actor_Kill(&obstacle.actor);
}

[[nodiscard]] static bool ShotBreaksChain(const SamusGateObstacle& obstacle) {
    const Actor* attacker = obstacle.collider.base.ac;
    if ((attacker == nullptr) || (attacker->id != SamusBeam_GetActorId())) {
        return false;
    }
    return (attacker->params == SAMUS_SHOT_SUPER_MISSILE) ||
           ((obstacle.kind == MetroidObstacle::RedChain) && (attacker->params == SAMUS_SHOT_MISSILE));
}

static void GateObstacle_Init(Actor* thisx, PlayState* play) {
    SamusGateObstacle& obstacle = *reinterpret_cast<SamusGateObstacle*>(thisx);
    const std::vector<MetroidGate>& gates = MetroidGates_Get();
    const size_t gate = static_cast<size_t>(obstacle.actor.params);

    if ((gate >= gates.size()) || MetroidGates_IsBroken(gate)) {
        Actor_Kill(&obstacle.actor);
        return;
    }
    obstacle.kind = gates[gate].obstacle;
    obstacle.breakTimer = 0;
    obstacle.anchor = nullptr;
    obstacle.rock = nullptr;
    obstacle.rockSpawned = false;
    obstacle.actor.colChkInfo.mass = MASS_IMMOVABLE;
    obstacle.actor.uncullZoneForward = 2000.0f;
    obstacle.actor.uncullZoneScale = 300.0f;
    obstacle.actor.uncullZoneDownward = 300.0f;

    Collider_InitCylinder(play, &obstacle.collider);
    Collider_SetCylinder(play, &obstacle.collider, &obstacle.actor, &sColliderInit);
    switch (obstacle.kind) {
        case MetroidObstacle::RedChain:
        case MetroidObstacle::GreenChain:
            Actor_SetScale(&obstacle.actor, 1.0f);
            // The arrow flag keeps missile hits from being dropped as bomb-only hurtbox hits.
            obstacle.collider.info.bumper.dmgFlags = DMG_EXPLOSIVE | DMG_HAMMER | DMG_ARROW_NORMAL;
            break;
        case MetroidObstacle::BrownBoulder:
            Actor_SetScale(&obstacle.actor, BOMBIWA_SCALE);
            obstacle.actor.shape.yOffset = BOMBIWA_Y_OFFSET;
            obstacle.actor.world.pos.y += BOMBIWA_RAISE;
            obstacle.collider.dim.radius = 55;
            obstacle.collider.dim.height = 70;
            obstacle.collider.info.bumper.dmgFlags = DMG_EXPLOSIVE;
            break;
        case MetroidObstacle::BronzeBoulder:
            Actor_SetScale(&obstacle.actor, HAMMER_ROCK_SCALE);
            obstacle.actor.shape.yOffset = HAMMER_ROCK_Y_OFFSET;
            obstacle.collider.dim.radius = 50;
            obstacle.collider.dim.height = 70;
            obstacle.collider.info.bumper.dmgFlags = DMG_HAMMER;
            break;
        case MetroidObstacle::Obelisk:
            Actor_SetScale(&obstacle.actor, OBELISK_SCALE);
            obstacle.collider.dim.radius = 35;
            obstacle.collider.info.bumper.dmgFlags = DMG_EXPLOSIVE | DMG_ARROW_NORMAL;
            break;
        default:
            break;
    }
    Collider_UpdateCylinder(&obstacle.actor, &obstacle.collider);
}

static void GateObstacle_Destroy(Actor* thisx, PlayState* play) {
    Collider_DestroyCylinder(play, &reinterpret_cast<SamusGateObstacle*>(thisx)->collider);
}

// The gray boulder is a real silver rock, since the Silver Gauntlets lift only works on that actor. It shares this
// actor's room, and the gate opens as soon as it's lifted.
static void UpdateGrayBoulder(SamusGateObstacle& obstacle, PlayState* play) {
    if (!obstacle.rockSpawned) {
        s32 bankIndex = Object_GetIndex(&play->objectCtx, OBJECT_GAMEPLAY_FIELD_KEEP);
        if (bankIndex < 0) {
            bankIndex = Object_Spawn(&play->objectCtx, OBJECT_GAMEPLAY_FIELD_KEEP);
        }
        if ((bankIndex < 0) || !Object_IsLoaded(&play->objectCtx, bankIndex)) {
            return;
        }
        obstacle.rockSpawned = true;
        obstacle.rock =
            Actor_Spawn(&play->actorCtx, play, ACTOR_EN_ISHI, obstacle.actor.world.pos.x, obstacle.actor.world.pos.y,
                        obstacle.actor.world.pos.z, 0, obstacle.actor.shape.rot.y, 0, GRAY_BOULDER_PARAMS);
        if (obstacle.rock != nullptr) {
            obstacle.rock->room = obstacle.actor.room;
        }
        return;
    }
    if ((obstacle.rock != nullptr) && (obstacle.rock->parent != nullptr)) {
        obstacle.rock = nullptr;
        SetBroken(obstacle);
        Actor_Kill(&obstacle.actor);
    }
}

static void GateObstacle_Update(Actor* thisx, PlayState* play) {
    SamusGateObstacle& obstacle = *reinterpret_cast<SamusGateObstacle*>(thisx);

    if (obstacle.breakTimer > 0) {
        if (DECR(obstacle.breakTimer) == 0) {
            Actor_Kill(&obstacle.actor);
        }
        return;
    }
    if (IsHidden(obstacle)) {
        return;
    }

    const bool hit = (obstacle.collider.base.acFlags & AC_HIT) != 0;
    obstacle.collider.base.acFlags &= ~AC_HIT;
    switch (obstacle.kind) {
        case MetroidObstacle::RedChain:
        case MetroidObstacle::GreenChain:
            if (hit && ShotBreaksChain(obstacle)) {
                Break(obstacle, play);
                return;
            }
            break;
        case MetroidObstacle::BrownBoulder:
            if (func_80033684(play, &obstacle.actor) != nullptr) {
                Break(obstacle, play);
                return;
            }
            break;
        case MetroidObstacle::BronzeBoulder:
            if (hit) {
                Break(obstacle, play);
                return;
            }
            break;
        case MetroidObstacle::Obelisk: {
            Vec3f center = obstacle.actor.world.pos;
            center.y += OBELISK_HEIGHT / 2.0f;
            if (SamusPowerBomb_BlastReaches(play, center)) {
                Break(obstacle, play);
                return;
            }
            break;
        }
        case MetroidObstacle::GrayBoulder:
            UpdateGrayBoulder(obstacle, play);
            return;
        default:
            return;
    }
    Collider_UpdateCylinder(&obstacle.actor, &obstacle.collider);
    CollisionCheck_SetAC(play, &play->colChkCtx, &obstacle.collider.base);
    CollisionCheck_SetOC(play, &play->colChkCtx, &obstacle.collider.base);
}

// The locked-door chains without the lock, sliding apart as they break, tinted through the fog the way the game tints
// a damaged actor.
static void DrawChains(const SamusGateObstacle& obstacle, PlayState* play) {
    const Color_RGB8& color = (obstacle.kind == MetroidObstacle::RedChain) ? RED_CHAIN_COLOR : GREEN_CHAIN_COLOR;
    const s16 frame = (obstacle.breakTimer > 0) ? obstacle.breakTimer : CHAIN_FRAMES;
    const f32 slide = (CHAIN_FRAMES - frame) * 0.1f * CHAIN_LENGTH;
    MtxF baseMtxF;
    f32 rotZ = 0.0f;

    OPEN_DISPS(play->state.gfxCtx);

    Gfx_SetupDL_25Opa(play->state.gfxCtx);
    gDPSetFogColor(POLY_OPA_DISP++, color.r, color.g, color.b, 255);
    gSPFogPosition(POLY_OPA_DISP++, 0, CHAIN_TINT_FOG_FAR);
    Matrix_Scale(0.01f, 0.01f, 0.025f, MTXMODE_APPLY);
    Matrix_Translate(0.0f, CHAIN_Y_SHIFT, 0.0f, MTXMODE_APPLY);
    Matrix_Get(&baseMtxF);
    for (s32 i = 0; i < 4; i++) {
        FrameInterpolation_RecordOpenChild(&obstacle, i);
        Matrix_Put(&baseMtxF);
        Matrix_RotateZ(rotZ, MTXMODE_APPLY);
        Matrix_Translate(-sinf(CHAIN_ANGLE - rotZ) * slide, cosf(CHAIN_ANGLE - rotZ) * slide, 0.0f, MTXMODE_APPLY);
        gSPMatrix(POLY_OPA_DISP++, MATRIX_NEWMTX(play->state.gfxCtx), G_MTX_MODELVIEW | G_MTX_LOAD);
        gSPDisplayList(POLY_OPA_DISP++, const_cast<Gfx*>(reinterpret_cast<const Gfx*>(gDoorChainDL)));
        rotZ += (i % 2) ? (2.0f * CHAIN_ANGLE) : (M_PI - 2.0f * CHAIN_ANGLE);
        FrameInterpolation_RecordCloseChild();
    }
    POLY_OPA_DISP = Play_SetFog(play, POLY_OPA_DISP);

    CLOSE_DISPS(play->state.gfxCtx);
}

static void GateObstacle_Draw(Actor* thisx, PlayState* play) {
    const SamusGateObstacle& obstacle = *reinterpret_cast<SamusGateObstacle*>(thisx);
    if (IsHidden(obstacle)) {
        return;
    }

    switch (obstacle.kind) {
        case MetroidObstacle::RedChain:
        case MetroidObstacle::GreenChain:
            DrawChains(obstacle, play);
            break;
        case MetroidObstacle::BrownBoulder:
            Gfx_DrawDListOpa(play, const_cast<Gfx*>(reinterpret_cast<const Gfx*>(object_bombiwa_DL_0009E0)));
            break;
        case MetroidObstacle::BronzeBoulder:
            SamusHammerRock_DrawModel(play);
            break;
        case MetroidObstacle::Obelisk:
            Gfx_DrawDListOpa(play, const_cast<Gfx*>(reinterpret_cast<const Gfx*>(gHeavyBlockEntirePillarDL)));
            break;
        default:
            break;
    }
}

static s16 GateObstacle_GetActorId() {
    static std::optional<s16> sActorId;

    if (!sActorId.has_value()) {
        ActorDBInit init;
        init.name = "En_Samus_Gate";
        init.desc = "Samus Doorway Gate";
        init.category = ACTORCAT_PROP;
        init.flags = ACTOR_FLAG_UPDATE_CULLING_DISABLED;
        init.objectId = OBJECT_GAMEPLAY_KEEP;
        init.instanceSize = sizeof(SamusGateObstacle);
        init.init = GateObstacle_Init;
        init.destroy = GateObstacle_Destroy;
        init.update = GateObstacle_Update;
        init.draw = GateObstacle_Draw;
        sActorId = static_cast<s16>(ActorDB::Instance->AddEntry(init).entry.id);
    }
    return *sActorId;
}

static void SpawnObstacle(PlayState* play, size_t gate, const Vec3f& pos, s16 yaw, s8 room, Actor* anchor) {
    Actor* actor = Actor_Spawn(&play->actorCtx, play, GateObstacle_GetActorId(), pos.x, pos.y, pos.z, 0, yaw, 0,
                               static_cast<s16>(gate));
    if (actor == nullptr) {
        return;
    }
    actor->room = room;
    reinterpret_cast<SamusGateObstacle*>(actor)->anchor = anchor;
}

// The scene's exit polygons, grouped per exit into chains of polygons near each other (one group per opening, however
// many polygons it's built from), with the centre of each group.
[[nodiscard]] static const std::vector<ExitCluster>& ExitClusters(PlayState* play) {
    if (sClustersReady) {
        return sClusters;
    }
    sClustersReady = true;
    sClusters.clear();
    const CollisionHeader* header = play->colCtx.colHeader;
    if ((header == nullptr) || (header->polyList == nullptr) || (header->vtxList == nullptr)) {
        return sClusters;
    }
    std::vector<ExitCluster> polys;
    for (s32 i = 0; i < header->numPolygons; i++) {
        CollisionPoly* poly = &header->polyList[i];
        const s32 exitIndex = static_cast<s32>(SurfaceType_GetSceneExitIndex(&play->colCtx, poly, BGCHECK_SCENE));
        if (exitIndex == 0) {
            continue;
        }
        const Vec3s& a = header->vtxList[COLPOLY_VTX_INDEX(poly->flags_vIA)];
        const Vec3s& b = header->vtxList[COLPOLY_VTX_INDEX(poly->flags_vIB)];
        const Vec3s& c = header->vtxList[poly->vIC];
        polys.push_back(
            { exitIndex, { (a.x + b.x + c.x) / 3.0f, (a.y + b.y + c.y) / 3.0f, (a.z + b.z + c.z) / 3.0f }, 1 });
    }

    std::vector<size_t> group(polys.size());
    for (size_t i = 0; i < polys.size(); i++) {
        group[i] = i;
    }
    auto root = [&](size_t i) {
        while (group[i] != i) {
            i = group[i] = group[group[i]];
        }
        return i;
    };
    for (size_t i = 0; i < polys.size(); i++) {
        for (size_t j = i + 1; j < polys.size(); j++) {
            if ((polys[i].exitIndex == polys[j].exitIndex) &&
                (Math_Vec3f_DistXYZ(&polys[i].center, &polys[j].center) < CLUSTER_JOIN_DIST)) {
                group[root(j)] = root(i);
            }
        }
    }
    std::vector<std::optional<size_t>> clusterOf(polys.size());
    for (size_t i = 0; i < polys.size(); i++) {
        std::optional<size_t>& cluster = clusterOf[root(i)];
        if (!cluster.has_value()) {
            cluster = sClusters.size();
            sClusters.push_back({ polys[i].exitIndex, { 0.0f, 0.0f, 0.0f }, 0 });
        }
        ExitCluster& joined = sClusters[*cluster];
        joined.center.x += polys[i].center.x;
        joined.center.y += polys[i].center.y;
        joined.center.z += polys[i].center.z;
        joined.count++;
    }
    for (ExitCluster& cluster : sClusters) {
        cluster.center = { cluster.center.x / cluster.count, cluster.center.y / cluster.count,
                           cluster.center.z / cluster.count };
    }
    return sClusters;
}

[[nodiscard]] static bool IsSceneExitDoor(s16 actorId, s16 params) {
    return (actorId == ACTOR_EN_DOOR) && (((params >> 7) & 7) == DOOR_SCENEEXIT);
}

// Scene exits behind a building door are guarded at the door instead.
[[nodiscard]] static bool HasSceneExitDoorNear(PlayState* play, Vec3f center) {
    for (s32 i = 0; i < play->transiActorCtx.numActors; i++) {
        const TransitionActorEntry& entry = play->transiActorCtx.list[i];
        Vec3f pos = { static_cast<f32>(entry.pos.x), static_cast<f32>(entry.pos.y), static_cast<f32>(entry.pos.z) };
        if (IsSceneExitDoor(static_cast<s16>(ABS(entry.id) & 0x1FFF), entry.params) &&
            (Math_Vec3f_DistXYZ(&pos, &center) < DOOR_CLUSTER_DIST)) {
            return true;
        }
    }
    return false;
}

// Where the player appears in this scene on coming through the doorway's other side, if the entrance table says.
[[nodiscard]] static std::optional<Vec3f> ArrivalSpawn(PlayState* play, s16 entrance) {
    if ((entrance < 0) || (entrance >= ENTR_MAX) || (gEntranceTable[entrance].scene != play->sceneNum) ||
        (play->linkActorEntry == nullptr) || (play->setupEntranceList == nullptr)) {
        return std::nullopt;
    }
    const ActorEntry* entries = play->linkActorEntry - play->setupEntranceList[play->curSpawn].spawn;
    const ActorEntry& spawn = entries[play->setupEntranceList[gEntranceTable[entrance].spawn].spawn];
    return Vec3f{ static_cast<f32>(spawn.pos.x), static_cast<f32>(spawn.pos.y), static_cast<f32>(spawn.pos.z) };
}

[[nodiscard]] static f32 FloorBelow(PlayState* play, const Vec3f& pos) {
    Vec3f probe = { pos.x, pos.y + FLOOR_PROBE_HEIGHT, pos.z };
    CollisionPoly* poly = nullptr;
    const f32 floorY = BgCheck_EntityRaycastFloor1(&play->colCtx, &poly, &probe);
    return (floorY > BGCHECK_Y_MIN) ? floorY : pos.y;
}

// Whether the way from where the doorway's other side drops the player to its exit is open. In the era without the
// doorway, such as child Kakariko's gallery under construction, the exit polygons are still there but walled off.
[[nodiscard]] static bool IsOpenFrom(PlayState* play, Vec3f from, Vec3f exitCenter, s32 exitIndex) {
    from.y += SIGHT_LINE_HEIGHT;
    exitCenter.y += SIGHT_LINE_HEIGHT;
    Vec3f hit;
    CollisionPoly* poly = nullptr;
    s32 bgId = BGCHECK_SCENE;
    if (!BgCheck_EntityLineTest1(&play->colCtx, &from, &exitCenter, &hit, &poly, true, false, false, true, &bgId)) {
        return true;
    }
    return (poly != nullptr) &&
           (static_cast<s32>(SurfaceType_GetSceneExitIndex(&play->colCtx, poly, bgId)) == exitIndex);
}

static void SpawnExitObstacles(PlayState* play) {
    for (const ExitCluster& cluster : ExitClusters(play)) {
        const s16 entrance = ExitEntrance(play, cluster.exitIndex);
        const std::optional<size_t> gate = UnbrokenGate(entrance);
        if (!gate.has_value() || HasSceneExitDoorNear(play, cluster.center)) {
            continue;
        }
        const MetroidGate& data = MetroidGates_Get()[*gate];
        const s16 otherSide = (entrance == data.entrance) ? data.reverseEntrance : data.entrance;
        Vec3f center = cluster.center;
        Vec3f pos = center;
        s16 yaw = 0;
        if (std::optional<Vec3f> spawn = ArrivalSpawn(play, otherSide); spawn.has_value()) {
            if (!IsOpenFrom(play, *spawn, center, cluster.exitIndex)) {
                continue;
            }
            yaw = Math_Vec3f_Yaw(&center, &*spawn);
            pos.x += Math_SinS(yaw) * EXIT_INWARD_OFFSET;
            pos.z += Math_CosS(yaw) * EXIT_INWARD_OFFSET;
        }
        pos.y = FloorBelow(play, pos);
        SpawnObstacle(play, *gate, pos, yaw, -1, nullptr);
    }
}

static void OnSceneSpawnActors() {
    if (sExitObstaclesSpawned || !GatesActive()) {
        return;
    }
    sExitObstaclesSpawned = true;
    SpawnExitObstacles(gPlayState);
}

static void OnSceneInit(int16_t sceneNum) {
    sClusters.clear();
    sClustersReady = false;
    sExitObstaclesSpawned = false;
}

static void GuardBuildingDoor(void* actorPtr) {
    Actor& door = *static_cast<Actor*>(actorPtr);
    if (!GatesActive() || !IsSceneExitDoor(door.id, door.params)) {
        return;
    }
    const ExitCluster* nearest = nullptr;
    f32 nearestDist = DOOR_CLUSTER_DIST;
    for (const ExitCluster& cluster : ExitClusters(gPlayState)) {
        Vec3f center = cluster.center;
        const f32 dist = Math_Vec3f_DistXYZ(&center, &door.world.pos);
        if (dist < nearestDist) {
            nearest = &cluster;
            nearestDist = dist;
        }
    }
    if (nearest == nullptr) {
        return;
    }
    const std::optional<size_t> gate = UnbrokenGate(ExitEntrance(gPlayState, nearest->exitIndex));
    if (!gate.has_value()) {
        return;
    }
    Vec3f center = nearest->center;
    const s16 yaw = Math_Vec3f_Yaw(&center, &door.world.pos);
    Vec3f pos = { door.world.pos.x + Math_SinS(yaw) * DOOR_FRONT_OFFSET, door.world.pos.y,
                  door.world.pos.z + Math_CosS(yaw) * DOOR_FRONT_OFFSET };
    SpawnObstacle(gPlayState, *gate, pos, yaw, door.room, &door);
}

static void GuardGrotto(void* actorPtr) {
    Actor& hole = *static_cast<Actor*>(actorPtr);
    if (!GatesActive()) {
        return;
    }
    const s16 entrance = Grotto_GetRenamedGrottoIndexFromOriginal(static_cast<s8>(hole.params & 0xFF),
                                                                  static_cast<s8>(gPlayState->sceneNum));
    const std::optional<size_t> gate = UnbrokenGate(entrance);
    if (gate.has_value()) {
        SpawnObstacle(gPlayState, *gate, hole.world.pos, hole.shape.rot.y, hole.room, &hole);
    }
}

template <typename Fn> static void ForEachObstacle(PlayState* play, Fn&& fn) {
    for (Actor* actor = play->actorCtx.actorLists[ACTORCAT_PROP].head; actor != nullptr; actor = actor->next) {
        if ((actor->id == GateObstacle_GetActorId()) && (actor->update != nullptr)) {
            fn(*reinterpret_cast<SamusGateObstacle*>(actor));
        }
    }
}

// A gated exit acts as a wall while its obstacle stands in the scene, so an exit that got no obstacle never traps the
// player. That holds mid-jump too, whatever the height; only an exit fallen into from well above, like a grave's hole,
// voids out instead of holding the player midair.
static void BlockGatedExit(va_list args, bool* should) {
    const s32 exitIndex = va_arg(args, s32);
    Player* player = va_arg(args, Player*);
    const std::optional<size_t> gate = GatesActive() ? UnbrokenGate(ExitEntrance(gPlayState, exitIndex)) : std::nullopt;
    if (!gate.has_value()) {
        return;
    }
    bool guarded = false;
    ForEachObstacle(gPlayState, [&](SamusGateObstacle& obstacle) {
        guarded |= (static_cast<size_t>(obstacle.actor.params) == *gate);
    });
    if (!guarded) {
        return;
    }
    *should = false;
    const bool fellIn = (player->unk_A84 - player->actor.world.pos.y) >= HOLE_FALL_HEIGHT;
    if (!fellIn || (player->stateFlags1 & PLAYER_STATE1_IN_WATER)) {
        player->actor.world.pos = player->actor.prevPos;
        player->linearVelocity = 0.0f;
        player->actor.speedXZ = 0.0f;
    } else {
        Play_TriggerVoidOut(gPlayState);
    }
}

static void BlockGatedDoor(va_list args, bool* should) {
    const Vec3f& relativePos = *va_arg(args, Vec3f*);
    const Player* player = GET_PLAYER(gPlayState);
    ForEachObstacle(gPlayState, [&](SamusGateObstacle& obstacle) {
        if ((obstacle.anchor == nullptr) || (obstacle.anchor->id != ACTOR_EN_DOOR)) {
            return;
        }
        Vec3f doorRelative;
        Vec3f playerPos = player->actor.world.pos;
        Actor_WorldToActorCoords(obstacle.anchor, &doorRelative, &playerPos);
        if (Math_Vec3f_DistXYZ(&doorRelative, const_cast<Vec3f*>(&relativePos)) < 1.0f) {
            *should = false;
        }
    });
}

static void BlockGatedGrotto(bool* should) {
    const Player* player = GET_PLAYER(gPlayState);
    ForEachObstacle(gPlayState, [&](SamusGateObstacle& obstacle) {
        if ((obstacle.anchor != nullptr) && (obstacle.anchor->id == ACTOR_DOOR_ANA) && !IsHidden(obstacle) &&
            (Actor_WorldDistXZToActor(obstacle.anchor, const_cast<Actor*>(&player->actor)) < GROTTO_BLOCK_DIST)) {
            *should = false;
        }
    });
}

static void RegisterGateObstacles() {
    const bool active = CVAR_PLAYABLE_SAMUS_VALUE && IS_RANDO;

    GateObstacle_GetActorId();
    COND_HOOK(OnSceneInit, active, OnSceneInit);
    COND_HOOK(OnSceneSpawnActors, active, OnSceneSpawnActors);
    COND_ID_HOOK(OnActorInit, ACTOR_EN_DOOR, active, GuardBuildingDoor);
    COND_ID_HOOK(OnActorInit, ACTOR_DOOR_ANA, active, GuardGrotto);
    COND_VB_SHOULD(VB_PLAYER_TAKE_SCENE_EXIT, active, { BlockGatedExit(args, should); });
    COND_VB_SHOULD(VB_EN_DOOR_OFFER_OPEN, active, { BlockGatedDoor(args, should); });
    COND_VB_SHOULD(VB_DOOR_ANA_GRAB_PLAYER, active, { BlockGatedGrotto(should); });
}

static RegisterShipInitFunc initFunc(RegisterGateObstacles, { CVAR_PLAYABLE_SAMUS_NAME, "IS_RANDO" });
