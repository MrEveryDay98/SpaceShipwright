#include <algorithm>
#include <cfloat>
#include <cmath>
#include <optional>
#include <vector>

#include <fast/resource/type/DisplayList.h>
#include <libultraship/bridge/consolevariablebridge.h>
#include <ship/Context.h>
#include <ship/resource/ResourceManager.h>

#include "soh/ActorDB.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/MetroidGates.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusBeam.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusHammerTargets.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusMesh.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusPowerBomb.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/Enhancements/randomizer/randomizerTypes.h"
#include "soh/ResourceManagerHelpers.h"
#include "soh/ShipInit.hpp"
#include "soh/frame_interpolation.h"

#include <spdlog/spdlog.h>

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "variables.h"
#include "objects/gameplay_dangeon_keep/gameplay_dangeon_keep.h"
#include "objects/gameplay_keep/gameplay_keep.h"
#include "objects/object_bombiwa/object_bombiwa.h"
#include "objects/object_heavy_object/object_heavy_object.h"
#include "overlays/actors/ovl_En_Door/z_en_door.h"
#include "overlays/actors/ovl_En_Ishi/z_en_ishi.h"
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
// The scrolling energy field behind the chains: noise blended from the dark color up to the bright one, and as
// see-through as the noise is dark.
static constexpr Color_RGB8 RED_FIELD_BRIGHT = { 255, 80, 40 };
static constexpr Color_RGB8 RED_FIELD_DARK = { 80, 0, 50 };
static constexpr Color_RGB8 GREEN_FIELD_BRIGHT = { 40, 230, 110 };
static constexpr Color_RGB8 GREEN_FIELD_DARK = { 20, 20, 150 };
static constexpr u8 FIELD_ALPHA = 255;
static constexpr f32 FIELD_BEHIND_CHAINS = 6.0f;
// The user's 32x32 noise, tiling every 128 units as the scenery's textures do; the effect noise stands in without it.
static constexpr const char* FIELD_TEX = "__OTR__textures/samus/gSamusGateFieldTex";
static constexpr f32 FIELD_TEXELS_PER_UNIT = 0.25f;
static constexpr f32 CHAIN_ANGLE = 0.54f;
static constexpr f32 CHAIN_LENGTH = 6000.0f;
static constexpr f32 CHAIN_Y_SHIFT = 5000.0f;
// Exit openings smaller than this either way, like a floor loading zone, keep the door-sized chains.
static constexpr f32 MIN_FITTED_OPENING = 40.0f;
static constexpr f32 MAX_OPENING_HALF_WIDTH = 400.0f;
static constexpr f32 MAX_OPENING_HEIGHT = 400.0f;
static constexpr f32 CEILING_PROBE_START = 5.0f;
static constexpr s32 CEILING_PROBES = 3;
static constexpr f32 FORWARD_PROBE_STEP = 10.0f;
static constexpr f32 MAX_DRAW_FORWARD = 120.0f;
// The chains stay at least this far short of where the player arrives, so they don't draw over her.
static constexpr f32 ARRIVAL_CLEARANCE = 50.0f;
// A boulder or the obelisk stands this far back inside a passage's mouth, up to this far out from the exit, and with
// this much room left before the arrival point for a grown boulder.
static constexpr f32 PASSAGE_MOUTH_MARGIN = 40.0f;
static constexpr f32 MAX_PASSAGE_FORWARD = 600.0f;
static constexpr f32 PASSAGE_ARRIVAL_CLEARANCE = 150.0f;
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
static constexpr s16 ISHI_NO_FLOOR_SNAP = 0x20;
// An exit this far below the arrival point, with flat exit polygons, is a hole in the floor, like a grave's.
static constexpr f32 HOLE_MIN_DEPTH = 40.0f;
static constexpr f32 HOLE_MAX_FLATNESS = 30.0f;
// Where the rim's height is read, past the hole's edge toward the arrival point.
static constexpr f32 HOLE_RIM_MARGIN = 20.0f;
static constexpr f32 HOLE_COVER_PROBE_HEIGHT = 300.0f;
static constexpr f32 HOLE_COVER_TOLERANCE = 10.0f;
// A gray boulder at an exit grows to fill the passage, up to this much. Its vanilla collider stands in for its size.
static constexpr f32 MAX_BOULDER_GROWTH = 3.0f;
static constexpr f32 BOULDER_FILL = 0.95f;
static constexpr f32 LARGE_ROCK_RADIUS = 55.0f;
static constexpr f32 LARGE_ROCK_HEIGHT = 70.0f;
// The grown boulder is offered for lifting this far past its edge, since vanilla only offers it within 80 units.
static constexpr f32 BOULDER_LIFT_REACH = 30.0f;
// An exit's polygons this close together, for the same gate, get one obstacle.
static constexpr f32 SAME_GATE_JOIN_DIST = 500.0f;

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
    f32 rockGrowth;
    bool overHole;
    bool holeCovered;
    // Stretches the chains or the obelisk across an exit opening, in world units in the actor's own frame.
    f32 fitScaleX;
    f32 fitScaleY;
    f32 fitOffsetX;
    f32 fitOffsetY;
    f32 fitOffsetZ;
} SamusGateObstacle;

struct ExitCluster {
    s32 exitIndex;
    Vec3f center;
    s32 count;
    std::vector<Vec3f> vertices;
};

struct Bounds {
    f32 minX = 0.0f;
    f32 maxX = 0.0f;
    f32 minY = 0.0f;
    f32 maxY = 0.0f;
    f32 minZ = 0.0f;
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
    return obstacle.holeCovered || ((obstacle.anchor != nullptr) && (obstacle.anchor->id == ACTOR_DOOR_ANA) &&
                                    (obstacle.anchor->scale.x == 0.0f));
}

// Whether something solid, like a grave's headstone not yet moved, still covers the hole an obstacle sits over.
[[nodiscard]] static bool IsHoleCovered(PlayState* play, const SamusGateObstacle& obstacle) {
    const Vec3f& rim = obstacle.actor.home.pos;
    Vec3f probe = { rim.x, rim.y + HOLE_COVER_PROBE_HEIGHT, rim.z };
    CollisionPoly* poly = nullptr;
    return BgCheck_EntityRaycastFloor1(&play->colCtx, &poly, &probe) > (rim.y - HOLE_COVER_TOLERANCE);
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
    obstacle.rockGrowth = 1.0f;
    obstacle.overHole = false;
    obstacle.holeCovered = false;
    obstacle.fitScaleX = 1.0f;
    obstacle.fitScaleY = 1.0f;
    obstacle.fitOffsetX = 0.0f;
    obstacle.fitOffsetY = 0.0f;
    obstacle.fitOffsetZ = 0.0f;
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

[[nodiscard]] static bool IsActorLoaded(PlayState* play, const Actor* target) {
    for (Actor* actor = play->actorCtx.actorLists[target->category].head; actor != nullptr; actor = actor->next) {
        if (actor == target) {
            return true;
        }
    }
    return false;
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
                        obstacle.actor.world.pos.z, 0, obstacle.actor.shape.rot.y, 0,
                        obstacle.overHole ? (GRAY_BOULDER_PARAMS | ISHI_NO_FLOOR_SNAP) : GRAY_BOULDER_PARAMS);
        if (obstacle.rock != nullptr) {
            obstacle.rock->room = obstacle.actor.room;
            EnIshi& rock = *reinterpret_cast<EnIshi*>(obstacle.rock);
            Actor_SetScale(&rock.actor, rock.actor.scale.x * obstacle.rockGrowth);
            rock.collider.dim.radius = static_cast<s16>(rock.collider.dim.radius * obstacle.rockGrowth);
            rock.collider.dim.height = static_cast<s16>(rock.collider.dim.height * obstacle.rockGrowth);
            rock.actor.uncullZoneScale *= obstacle.rockGrowth;
        }
        return;
    }
    if ((obstacle.rock != nullptr) && !IsActorLoaded(play, obstacle.rock)) {
        // Broken outright, as a Super Missile's hammer hit does.
        obstacle.rock = nullptr;
        SetBroken(obstacle);
        Actor_Kill(&obstacle.actor);
        return;
    }
    if ((obstacle.rock != nullptr) && (obstacle.rock->parent == nullptr) && (obstacle.rockGrowth > 1.0f)) {
        const EnIshi& rock = *reinterpret_cast<EnIshi*>(obstacle.rock);
        Actor_OfferGetItem(obstacle.rock, play, GI_NONE, rock.collider.dim.radius + BOULDER_LIFT_REACH, 20.0f);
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
    if (obstacle.overHole) {
        obstacle.holeCovered = IsHoleCovered(play, obstacle);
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

// Places the chains as a locked door has them, before any stretching.
static void SetChainBaseMatrix() {
    Matrix_Scale(0.01f, 0.01f, 0.025f, MTXMODE_APPLY);
    Matrix_Translate(0.0f, CHAIN_Y_SHIFT, 0.0f, MTXMODE_APPLY);
}

static void TurnToNextChain(f32* rotZ, s32 chain) {
    *rotZ += (chain % 2) ? (2.0f * CHAIN_ANGLE) : (static_cast<f32>(M_PI) - (2.0f * CHAIN_ANGLE));
}

// The four chains' extent in the actor's own space, from the chain model's vertices.
[[nodiscard]] static const std::optional<Bounds>& ChainBounds() {
    static std::optional<Bounds> sBounds;
    static bool sMeasured = false;
    if (sMeasured) {
        return sBounds;
    }
    sMeasured = true;
    const auto dl = std::static_pointer_cast<Fast::DisplayList>(
        Ship::Context::GetRawInstance()->GetResourceManager()->LoadResource(gDoorChainDL + sizeof("__OTR__") - 1));
    if (dl == nullptr) {
        return sBounds;
    }
    const SamusMesh mesh = SamusMesh_Read(dl->Instructions.data());
    if (mesh.points.empty()) {
        return sBounds;
    }
    Bounds bounds = { FLT_MAX, -FLT_MAX, FLT_MAX, -FLT_MAX };
    f32 rotZ = 0.0f;
    Matrix_Push();
    for (s32 i = 0; i < 4; i++) {
        Matrix_Translate(0.0f, 0.0f, 0.0f, MTXMODE_NEW);
        SetChainBaseMatrix();
        Matrix_RotateZ(rotZ, MTXMODE_APPLY);
        for (Vec3f point : mesh.points) {
            Vec3f local;
            Matrix_MultVec3f(&point, &local);
            bounds = { std::min(bounds.minX, local.x), std::max(bounds.maxX, local.x), std::min(bounds.minY, local.y),
                       std::max(bounds.maxY, local.y), std::min(bounds.minZ, local.z) };
        }
        TurnToNextChain(&rotZ, i);
    }
    Matrix_Pop();
    sBounds = bounds;
    return sBounds;
}

// How far the doorway's side walls or top are along a direction, if within reach. A sloping arch counts as wall, so
// the upward test takes walls as well as ceilings.
[[nodiscard]] static std::optional<f32> DistanceToSurface(PlayState* play, Vec3f from, const Vec3f& dir, f32 reach,
                                                          bool ceiling) {
    Vec3f to = { from.x + (dir.x * reach), from.y + (dir.y * reach), from.z + (dir.z * reach) };
    Vec3f hit;
    CollisionPoly* poly = nullptr;
    s32 bgId = BGCHECK_SCENE;
    if (!BgCheck_EntityLineTest1(&play->colCtx, &from, &to, &hit, &poly, true, false, ceiling, true, &bgId)) {
        return std::nullopt;
    }
    return Math_Vec3f_DistXYZ(&from, &hit);
}

// The exit polygons' span across the doorway and above the floor, in the obstacle's own space.
[[nodiscard]] static std::optional<Bounds> ExitPolygonSpan(const SamusGateObstacle& obstacle,
                                                           const ExitCluster& cluster) {
    if (cluster.vertices.empty()) {
        return std::nullopt;
    }
    const Vec3f& pos = obstacle.actor.world.pos;
    const f32 rightX = Math_CosS(obstacle.actor.shape.rot.y);
    const f32 rightZ = -Math_SinS(obstacle.actor.shape.rot.y);
    Bounds span = { FLT_MAX, -FLT_MAX, FLT_MAX, -FLT_MAX };
    for (const Vec3f& vertex : cluster.vertices) {
        const f32 across = ((vertex.x - pos.x) * rightX) + ((vertex.z - pos.z) * rightZ);
        span = { std::min(span.minX, across), std::max(span.maxX, across), std::min(span.minY, vertex.y - pos.y),
                 std::max(span.maxY, vertex.y - pos.y) };
    }
    span.minY = std::max(span.minY, 0.0f);
    return span;
}

struct Opening {
    f32 minX;
    f32 maxX;
    std::optional<f32> top;
    bool walled;
};

// The opening's span across at a spot: out to the side walls (or the exit polygons where there are none), and its top,
// the highest of several spots across since an arch drops toward its sides. The rectangle's corners above an arch's
// sides disappear into it.
[[nodiscard]] static Opening MeasureOpening(PlayState* play, const Vec3f& base, const Vec3f& right,
                                            const std::optional<Bounds>& polygons) {
    const Vec3f left = { -right.x, 0.0f, -right.z };
    const Vec3f up = { 0.0f, 1.0f, 0.0f };
    const Vec3f wallProbe = { base.x, base.y + SIGHT_LINE_HEIGHT, base.z };
    const std::optional<f32> toLeft = DistanceToSurface(play, wallProbe, left, MAX_OPENING_HALF_WIDTH, false);
    const std::optional<f32> toRight = DistanceToSurface(play, wallProbe, right, MAX_OPENING_HALF_WIDTH, false);
    Opening opening = { toLeft.has_value() ? -*toLeft : (polygons.has_value() ? polygons->minX : 0.0f),
                        toRight.has_value() ? *toRight : (polygons.has_value() ? polygons->maxX : 0.0f), std::nullopt,
                        toLeft.has_value() && toRight.has_value() };
    const f32 width = opening.maxX - opening.minX;
    for (s32 i = 1; i < CEILING_PROBES + 1; i++) {
        const f32 across = opening.minX + (width * i / (CEILING_PROBES + 1));
        const Vec3f probe = { base.x + (right.x * across), base.y + CEILING_PROBE_START, base.z + (right.z * across) };
        const std::optional<f32> distance = DistanceToSurface(play, probe, up, MAX_OPENING_HEIGHT, true);
        if (distance.has_value() && (!opening.top.has_value() || (*distance + CEILING_PROBE_START > *opening.top))) {
            opening.top = *distance + CEILING_PROBE_START;
        }
    }
    return opening;
}

// Stretches the chains or the obelisk over an exit's whole opening, measured from where the obstacle stands. A
// doorway's roof often slopes down going in, so the model is drawn up to `maxForward` units out toward the player,
// wherever between the side walls and under a roof the opening is tallest. Where nothing is in reach, as at a floor
// loading zone out in the open, the exit polygons' span stands in, and with no height to go on the model keeps its
// shape. `model` is the model's extent in world units at its unfitted size.
static void FitToOpening(SamusGateObstacle& obstacle, const ExitCluster& cluster, PlayState* play, f32 maxForward,
                         const Bounds& model) {
    const Vec3f& pos = obstacle.actor.world.pos;
    const s16 yaw = obstacle.actor.shape.rot.y;
    const Vec3f right = { Math_CosS(yaw), 0.0f, -Math_SinS(yaw) };
    const std::optional<Bounds> polygons = ExitPolygonSpan(obstacle, cluster);

    Opening opening = MeasureOpening(play, pos, right, polygons);
    f32 forward = 0.0f;
    for (f32 step = FORWARD_PROBE_STEP; step <= maxForward; step += FORWARD_PROBE_STEP) {
        const Vec3f base = { pos.x + (Math_SinS(yaw) * step), pos.y, pos.z + (Math_CosS(yaw) * step) };
        const Opening further = MeasureOpening(play, base, right, polygons);
        if (further.walled && further.top.has_value() && (!opening.top.has_value() || (*further.top > *opening.top))) {
            opening = further;
            forward = step;
        }
    }

    const f32 width = opening.maxX - opening.minX;
    const f32 modelWidth = model.maxX - model.minX;
    const f32 modelHeight = model.maxY - model.minY;
    f32 height =
        opening.top.has_value() ? *opening.top : (polygons.has_value() ? (polygons->maxY - polygons->minY) : 0.0f);
    if (height < MIN_FITTED_OPENING) {
        height = modelHeight * (width / modelWidth);
    }
    SPDLOG_INFO("Metroid gate fit: opening {:.0f} wide ({}), {:.0f} high ({}), {:.0f} out of {:.0f}", width,
                opening.walled ? "walls" : "exit", height, opening.top.has_value() ? "roof" : "exit", forward,
                maxForward);
    if ((width < MIN_FITTED_OPENING) || (height < MIN_FITTED_OPENING)) {
        return;
    }
    obstacle.fitScaleX = width / modelWidth;
    obstacle.fitScaleY = height / modelHeight;
    obstacle.fitOffsetX = opening.minX - (model.minX * obstacle.fitScaleX);
    obstacle.fitOffsetY = -model.minY * obstacle.fitScaleY;
    obstacle.fitOffsetZ = forward;
}

// The obelisk's extent in world units at its unfitted scale, from the pillar model's vertices.
[[nodiscard]] static const std::optional<Bounds>& ObeliskBounds() {
    static std::optional<Bounds> sBounds;
    static bool sMeasured = false;
    if (sMeasured) {
        return sBounds;
    }
    sMeasured = true;
    const auto dl =
        std::static_pointer_cast<Fast::DisplayList>(Ship::Context::GetRawInstance()->GetResourceManager()->LoadResource(
            gHeavyBlockEntirePillarDL + sizeof("__OTR__") - 1));
    if (dl == nullptr) {
        return sBounds;
    }
    const SamusMesh mesh = SamusMesh_Read(dl->Instructions.data());
    if (mesh.points.empty()) {
        return sBounds;
    }
    Bounds bounds = { FLT_MAX, -FLT_MAX, FLT_MAX, -FLT_MAX, FLT_MAX };
    for (const Vec3f& point : mesh.points) {
        bounds = { std::min(bounds.minX, point.x * OBELISK_SCALE), std::max(bounds.maxX, point.x * OBELISK_SCALE),
                   std::min(bounds.minY, point.y * OBELISK_SCALE), std::max(bounds.maxY, point.y * OBELISK_SCALE),
                   std::min(bounds.minZ, point.z * OBELISK_SCALE) };
    }
    sBounds = bounds;
    return sBounds;
}

static void FitModelToOpening(SamusGateObstacle& obstacle, const ExitCluster& cluster, PlayState* play,
                              f32 maxForward) {
    const std::optional<Bounds>& model = IsChain(obstacle.kind) ? ChainBounds() : ObeliskBounds();
    if (!model.has_value()) {
        SPDLOG_WARN("Metroid gate: couldn't measure the obstacle's model");
        return;
    }
    FitToOpening(obstacle, cluster, play, maxForward, *model);
    if (IsChain(obstacle.kind)) {
        return;
    }
    // The obelisk is solid, so it moves out to where it's drawn, collider and Power Bomb check with it.
    Actor& actor = obstacle.actor;
    actor.world.pos.x += Math_SinS(actor.shape.rot.y) * obstacle.fitOffsetZ;
    actor.world.pos.z += Math_CosS(actor.shape.rot.y) * obstacle.fitOffsetZ;
    actor.home.pos = actor.world.pos;
    obstacle.fitOffsetZ = 0.0f;
    Collider_UpdateCylinder(&actor, &obstacle.collider);
}

// A plane of scrolling noise filling the chains' extent just behind them, fading out as they break.
static void DrawEnergyField(const SamusGateObstacle& obstacle, PlayState* play, s16 frame) {
    const std::optional<Bounds>& chains = ChainBounds();
    if (!chains.has_value()) {
        return;
    }
    const bool red = (obstacle.kind == MetroidObstacle::RedChain);
    const Color_RGB8& bright = red ? RED_FIELD_BRIGHT : GREEN_FIELD_BRIGHT;
    const Color_RGB8& dark = red ? RED_FIELD_DARK : GREEN_FIELD_DARK;
    const u8 alpha = static_cast<u8>(FIELD_ALPHA * frame / CHAIN_FRAMES);
    const s16 left = static_cast<s16>(obstacle.fitOffsetX + (chains->minX * obstacle.fitScaleX));
    const s16 right = static_cast<s16>(obstacle.fitOffsetX + (chains->maxX * obstacle.fitScaleX));
    const s16 bottom = static_cast<s16>(obstacle.fitOffsetY + (chains->minY * obstacle.fitScaleY));
    const s16 top = static_cast<s16>(obstacle.fitOffsetY + (chains->maxY * obstacle.fitScaleY));
    const s16 depth = static_cast<s16>(obstacle.fitOffsetZ + chains->minZ - FIELD_BEHIND_CHAINS);
    const u32 frames = play->gameplayFrames;

    Vtx* vtx = static_cast<Vtx*>(Graph_Alloc(play->state.gfxCtx, 4 * sizeof(Vtx)));
    const s16 corners[4][2] = { { left, bottom }, { right, bottom }, { right, top }, { left, top } };
    for (s32 i = 0; i < 4; i++) {
        const s16 s = static_cast<s16>(corners[i][0] * FIELD_TEXELS_PER_UNIT * 32.0f);
        const s16 t = static_cast<s16>(-corners[i][1] * FIELD_TEXELS_PER_UNIT * 32.0f);
        vtx[i] = { { { corners[i][0], corners[i][1], depth }, 0, { s, t }, { 255, 255, 255, 255 } } };
    }

    OPEN_DISPS(play->state.gfxCtx);

    Gfx_SetupDL_25Xlu(play->state.gfxCtx);
    gSPClearGeometryMode(POLY_XLU_DISP++, G_LIGHTING | G_CULL_BOTH | G_FOG);
    gDPSetRenderMode(POLY_XLU_DISP++, G_RM_PASS, G_RM_AA_ZB_XLU_SURF2);
    const char* texture = ResourceMgr_FileExists(FIELD_TEX) ? FIELD_TEX : gEffUnknown12Tex;
    gDPLoadTextureBlock(POLY_XLU_DISP++, const_cast<char*>(texture), G_IM_FMT_I, G_IM_SIZ_8b, 32, 32, 0,
                        G_TX_NOMIRROR | G_TX_WRAP, G_TX_NOMIRROR | G_TX_WRAP, 5, 5, G_TX_NOLOD, G_TX_NOLOD);
    gSPDisplayList(POLY_XLU_DISP++, Gfx_TexScroll(play->state.gfxCtx, (frames * 2) & 127, (frames * 2) & 127, 32, 32));
    gDPSetCombineLERP(POLY_XLU_DISP++, 0, 0, 0, TEXEL0, TEXEL0, 0, PRIMITIVE, 0, PRIMITIVE, ENVIRONMENT, COMBINED,
                      ENVIRONMENT, 0, 0, 0, COMBINED);
    gDPSetPrimColor(POLY_XLU_DISP++, 0, 0, bright.r, bright.g, bright.b, alpha);
    gDPSetEnvColor(POLY_XLU_DISP++, dark.r, dark.g, dark.b, 255);
    gSPMatrix(POLY_XLU_DISP++, MATRIX_NEWMTX(play->state.gfxCtx), G_MTX_MODELVIEW | G_MTX_LOAD);
    gSPVertex(POLY_XLU_DISP++, reinterpret_cast<uintptr_t>(vtx), 4, 0);
    gSP2Triangles(POLY_XLU_DISP++, 0, 1, 2, 0, 0, 2, 3, 0);

    CLOSE_DISPS(play->state.gfxCtx);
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

    DrawEnergyField(obstacle, play, frame);
    Gfx_SetupDL_25Opa(play->state.gfxCtx);
    gDPSetFogColor(POLY_OPA_DISP++, color.r, color.g, color.b, 255);
    gSPFogPosition(POLY_OPA_DISP++, 0, CHAIN_TINT_FOG_FAR);
    Matrix_Translate(obstacle.fitOffsetX, obstacle.fitOffsetY, obstacle.fitOffsetZ, MTXMODE_APPLY);
    Matrix_Scale(obstacle.fitScaleX, obstacle.fitScaleY, 1.0f, MTXMODE_APPLY);
    SetChainBaseMatrix();
    Matrix_Get(&baseMtxF);
    for (s32 i = 0; i < 4; i++) {
        FrameInterpolation_RecordOpenChild(&obstacle, i);
        Matrix_Put(&baseMtxF);
        Matrix_RotateZ(rotZ, MTXMODE_APPLY);
        Matrix_Translate(-sinf(CHAIN_ANGLE - rotZ) * slide, cosf(CHAIN_ANGLE - rotZ) * slide, 0.0f, MTXMODE_APPLY);
        gSPMatrix(POLY_OPA_DISP++, MATRIX_NEWMTX(play->state.gfxCtx), G_MTX_MODELVIEW | G_MTX_LOAD);
        gSPDisplayList(POLY_OPA_DISP++, const_cast<Gfx*>(reinterpret_cast<const Gfx*>(gDoorChainDL)));
        TurnToNextChain(&rotZ, i);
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
            Matrix_Scale(1.0f / OBELISK_SCALE, 1.0f / OBELISK_SCALE, 1.0f / OBELISK_SCALE, MTXMODE_APPLY);
            Matrix_Translate(obstacle.fitOffsetX, obstacle.fitOffsetY, obstacle.fitOffsetZ, MTXMODE_APPLY);
            Matrix_Scale(obstacle.fitScaleX * OBELISK_SCALE, obstacle.fitScaleY * OBELISK_SCALE, OBELISK_SCALE,
                         MTXMODE_APPLY);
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

static SamusGateObstacle* SpawnObstacle(PlayState* play, size_t gate, const Vec3f& pos, s16 yaw, s8 room,
                                        Actor* anchor) {
    Actor* actor = Actor_Spawn(&play->actorCtx, play, GateObstacle_GetActorId(), pos.x, pos.y, pos.z, 0, yaw, 0,
                               static_cast<s16>(gate));
    if (actor == nullptr) {
        return nullptr;
    }
    actor->room = room;
    SamusGateObstacle* obstacle = reinterpret_cast<SamusGateObstacle*>(actor);
    obstacle->anchor = anchor;
    return obstacle;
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
        polys.push_back({ exitIndex,
                          { (a.x + b.x + c.x) / 3.0f, (a.y + b.y + c.y) / 3.0f, (a.z + b.z + c.z) / 3.0f },
                          1,
                          { Vec3f{ static_cast<f32>(a.x), static_cast<f32>(a.y), static_cast<f32>(a.z) },
                            Vec3f{ static_cast<f32>(b.x), static_cast<f32>(b.y), static_cast<f32>(b.z) },
                            Vec3f{ static_cast<f32>(c.x), static_cast<f32>(c.y), static_cast<f32>(c.z) } } });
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
            sClusters.push_back({ polys[i].exitIndex, { 0.0f, 0.0f, 0.0f }, 0, {} });
        }
        ExitCluster& joined = sClusters[*cluster];
        joined.vertices.insert(joined.vertices.end(), polys[i].vertices.begin(), polys[i].vertices.end());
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

// Grows a gray boulder to fill the passage it stands in, across and up, never shrinking it.
static void FitBoulderToOpening(SamusGateObstacle& obstacle, const ExitCluster& cluster, PlayState* play) {
    const Vec3f right = { Math_CosS(obstacle.actor.shape.rot.y), 0.0f, -Math_SinS(obstacle.actor.shape.rot.y) };
    const Opening opening = MeasureOpening(play, obstacle.actor.world.pos, right, ExitPolygonSpan(obstacle, cluster));
    if (!opening.walled) {
        return;
    }
    f32 growth = (opening.maxX - opening.minX) * BOULDER_FILL / (2.0f * LARGE_ROCK_RADIUS);
    if (opening.top.has_value()) {
        growth = std::min(growth, *opening.top * BOULDER_FILL / LARGE_ROCK_HEIGHT);
    }
    obstacle.rockGrowth = std::clamp(growth, 1.0f, MAX_BOULDER_GROWTH);
    SPDLOG_INFO("Metroid gate boulder: passage {:.0f} wide, grown {:.2f}x", opening.maxX - opening.minX,
                obstacle.rockGrowth);
}

// Where the player arrives in this scene through the gated doorway, the side its obstacle faces.
[[nodiscard]] static std::optional<Vec3f> GateArrival(PlayState* play, size_t gate, s32 exitIndex) {
    const s16 entrance = ExitEntrance(play, exitIndex);
    const MetroidGate& data = MetroidGates_Get()[gate];
    return ArrivalSpawn(play, (entrance == data.entrance) ? data.reverseEntrance : data.entrance);
}

// The scene's exit clusters with a gate, one per gate. Pieces of the same gate close together are joined; of pieces
// far apart, the one nearest where the player arrives through the doorway is kept, since that is the doorway's mouth.
[[nodiscard]] static std::vector<std::pair<size_t, ExitCluster>> GatedClusters(PlayState* play) {
    std::vector<std::pair<size_t, ExitCluster>> gated;
    for (const ExitCluster& cluster : ExitClusters(play)) {
        const std::optional<size_t> gate = UnbrokenGate(ExitEntrance(play, cluster.exitIndex));
        if (!gate.has_value() || HasSceneExitDoorNear(play, cluster.center)) {
            continue;
        }
        auto same = std::ranges::find_if(
            gated, [&](const std::pair<size_t, ExitCluster>& entry) { return entry.first == *gate; });
        if (same == gated.end()) {
            gated.emplace_back(*gate, cluster);
            continue;
        }
        ExitCluster& into = same->second;
        Vec3f center = cluster.center;
        if (Math_Vec3f_DistXYZ(&into.center, &center) >= SAME_GATE_JOIN_DIST) {
            SPDLOG_INFO("Metroid gate {}: exit pieces at ({:.0f}, {:.0f}, {:.0f}) and ({:.0f}, {:.0f}, {:.0f})", *gate,
                        into.center.x, into.center.y, into.center.z, center.x, center.y, center.z);
            if (std::optional<Vec3f> arrival = GateArrival(play, *gate, cluster.exitIndex);
                arrival.has_value() &&
                (Math_Vec3f_DistXYZ(&center, &*arrival) < Math_Vec3f_DistXYZ(&into.center, &*arrival))) {
                into = cluster;
            }
            continue;
        }
        const f32 total = static_cast<f32>(into.count + cluster.count);
        into.center = { ((into.center.x * into.count) + (center.x * cluster.count)) / total,
                        ((into.center.y * into.count) + (center.y * cluster.count)) / total,
                        ((into.center.z * into.count) + (center.z * cluster.count)) / total };
        into.count += cluster.count;
        into.vertices.insert(into.vertices.end(), cluster.vertices.begin(), cluster.vertices.end());
    }
    return gated;
}

// The height of the ground around an exit that is a hole in the floor below the arrival point, if it is one.
[[nodiscard]] static std::optional<f32> HoleRim(PlayState* play, const ExitCluster& cluster, Vec3f arrival) {
    Vec3f center = cluster.center;
    if ((arrival.y - center.y) < HOLE_MIN_DEPTH) {
        return std::nullopt;
    }
    f32 minY = FLT_MAX;
    f32 maxY = -FLT_MAX;
    f32 halfExtent = 0.0f;
    for (Vec3f vertex : cluster.vertices) {
        minY = std::min(minY, vertex.y);
        maxY = std::max(maxY, vertex.y);
        halfExtent = std::max(halfExtent, Math_Vec3f_DistXZ(&vertex, &center));
    }
    if ((maxY - minY) > HOLE_MAX_FLATNESS) {
        return std::nullopt;
    }
    const s16 toArrival = Math_Vec3f_Yaw(&center, &arrival);
    const f32 out = std::min(halfExtent + HOLE_RIM_MARGIN, Math_Vec3f_DistXZ(&center, &arrival));
    const Vec3f rim = { center.x + (Math_SinS(toArrival) * out), arrival.y, center.z + (Math_CosS(toArrival) * out) };
    return FloorBelow(play, rim);
}

// Where a boulder or the obelisk stands in a walled, roofed passage: out at its mouth toward the player, short of the
// arrival point, and centered between its walls. Out in the open it stays at the exit.
[[nodiscard]] static Vec3f PassageSpot(PlayState* play, Vec3f pos, s16 yaw, f32 maxForward) {
    const Vec3f right = { Math_CosS(yaw), 0.0f, -Math_SinS(yaw) };
    const Vec3f ahead = { Math_SinS(yaw), 0.0f, Math_CosS(yaw) };
    Opening opening = MeasureOpening(play, pos, right, std::nullopt);
    if (!opening.walled || !opening.top.has_value()) {
        return pos;
    }
    f32 mouth = 0.0f;
    for (f32 step = FORWARD_PROBE_STEP; step <= maxForward; step += FORWARD_PROBE_STEP) {
        Vec3f base = { pos.x + (ahead.x * step), pos.y, pos.z + (ahead.z * step) };
        base.y = FloorBelow(play, base);
        const Opening further = MeasureOpening(play, base, right, std::nullopt);
        if (!further.walled || !further.top.has_value()) {
            break;
        }
        mouth = step;
    }
    const f32 forward = std::max(0.0f, mouth - PASSAGE_MOUTH_MARGIN);
    Vec3f spot = { pos.x + (ahead.x * forward), pos.y, pos.z + (ahead.z * forward) };
    spot.y = FloorBelow(play, spot);
    opening = MeasureOpening(play, spot, right, std::nullopt);
    if (opening.walled) {
        const f32 middle = (opening.minX + opening.maxX) / 2.0f;
        spot.x += right.x * middle;
        spot.z += right.z * middle;
        spot.y = FloorBelow(play, spot);
    }
    return spot;
}

static void SpawnExitObstacles(PlayState* play) {
    for (const auto& [gate, cluster] : GatedClusters(play)) {
        Vec3f center = cluster.center;
        Vec3f pos = center;
        s16 yaw = 0;
        f32 maxForward = 0.0f;
        f32 maxPassageForward = 0.0f;
        std::optional<f32> rim;
        if (std::optional<Vec3f> spawn = GateArrival(play, gate, cluster.exitIndex); spawn.has_value()) {
            rim = HoleRim(play, cluster, *spawn);
            if (!rim.has_value() && !IsOpenFrom(play, *spawn, center, cluster.exitIndex)) {
                continue;
            }
            yaw = Math_Vec3f_Yaw(&center, &*spawn);
            const f32 room = Math_Vec3f_DistXZ(&center, &*spawn) - EXIT_INWARD_OFFSET;
            maxForward = std::clamp(room - ARRIVAL_CLEARANCE, 0.0f, MAX_DRAW_FORWARD);
            maxPassageForward = std::clamp(room - PASSAGE_ARRIVAL_CLEARANCE, 0.0f, MAX_PASSAGE_FORWARD);
            pos.x += Math_SinS(yaw) * EXIT_INWARD_OFFSET;
            pos.z += Math_CosS(yaw) * EXIT_INWARD_OFFSET;
        }
        pos.y = FloorBelow(play, pos);
        const MetroidObstacle kind = MetroidGates_Get()[gate].obstacle;
        const bool fitted = IsChain(kind) || (kind == MetroidObstacle::Obelisk);
        if (rim.has_value()) {
            pos = { center.x, *rim, center.z };
        } else if (!fitted) {
            pos = PassageSpot(play, pos, yaw, maxPassageForward);
        }
        SPDLOG_INFO("Metroid gate {}: exit {} at ({:.0f}, {:.0f}, {:.0f}), obstacle at ({:.0f}, {:.0f}, {:.0f})", gate,
                    cluster.exitIndex, center.x, center.y, center.z, pos.x, pos.y, pos.z);
        SamusGateObstacle* obstacle = SpawnObstacle(play, gate, pos, yaw, -1, nullptr);
        if (obstacle == nullptr) {
            continue;
        }
        obstacle->overHole = rim.has_value();
        if (rim.has_value()) {
            obstacle->holeCovered = IsHoleCovered(play, *obstacle);
            continue;
        }
        if (fitted) {
            FitModelToOpening(*obstacle, cluster, play, maxForward);
        } else if (obstacle->kind == MetroidObstacle::GrayBoulder) {
            FitBoulderToOpening(*obstacle, cluster, play);
        }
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
