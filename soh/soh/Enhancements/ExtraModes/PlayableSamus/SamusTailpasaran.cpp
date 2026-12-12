#include <algorithm>
#include <array>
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
#include "overlays/actors/ovl_En_Tp/z_en_tp.h"
extern PlayState* gPlayState;
void EnTp_Head_ApproachPlayer(EnTp* tailpasaran, PlayState* play);
void EnTp_Head_TakeOff(EnTp* tailpasaran, PlayState* play);
}

namespace {

struct BurstState {
    s16 cooldown = 0;
    s16 windUp = 0;
};

} // namespace

// It flies 1.5x as far each frame, and turns toward her 1.5x as fast while it comes for her.
static constexpr f32 FLY_SPEED_SCALE = 1.5f;
static constexpr s16 VANILLA_APPROACH_TURN_STEP = 750;
// While she's this close to its head, it winds up and bursts; at the burst she must still be in reach.
static constexpr f32 BURST_TRIGGER_RANGE = 110.0f;
static constexpr f32 BURST_REACH = 100.0f;
static constexpr s16 WIND_UP_FRAMES = 12;
static constexpr s16 BURST_COOLDOWN = 80;
static constexpr s16 FIRST_COOLDOWN = 30;
// Vanilla's touch shock: half a heart, through the player's electrified hit.
static constexpr u8 SHOCK_DAMAGE = 8;
static constexpr s32 BURST_SPARKS = 8;
static constexpr f32 BURST_RING_RADIUS = 30.0f;
static constexpr f32 ARC_SEGMENT_LENGTH = 22.0f;
static constexpr f32 ARC_JITTER = 10.0f;
static constexpr s32 MAX_ARC_SEGMENTS = 8;

static constexpr Color_RGBA8 SPARK_PRIM = { 255, 255, 255, 255 };
static constexpr Color_RGBA8 SPARK_ENV = { 100, 160, 255, 255 };

static std::unordered_map<const Actor*, BurstState> sBursts;

// The shocks' hitboxes. They live for the whole run, so no collision check is ever left holding a freed one.
static std::array<ColliderCylinder, 2> sShockColliders;
static u32 sShockFrame = 0;
static size_t sShocksThisFrame = 0;

[[nodiscard]] static bool IsActive() {
    return CVAR_PLAYABLE_SAMUS_VALUE && CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_VALUE;
}

[[nodiscard]] static bool IsFlyingHead(const EnTp& tailpasaran) {
    return (tailpasaran.actor.params <= TAILPASARAN_HEAD) && (tailpasaran.actor.colChkInfo.health != 0) &&
           ((tailpasaran.actionFunc == EnTp_Head_ApproachPlayer) || (tailpasaran.actionFunc == EnTp_Head_TakeOff));
}

[[nodiscard]] static Vec3f HurtboxCenter(const Player& player) {
    const Cylinder16& dim = player.cylinder.dim;
    return { static_cast<f32>(dim.pos.x), static_cast<f32>(dim.pos.y + dim.yShift) + dim.height * 0.5f,
             static_cast<f32>(dim.pos.z) };
}

[[nodiscard]] static bool HasLineOfSight(const Vec3f& from, const Vec3f& to) {
    Vec3f posA = from;
    Vec3f posB = to;
    Vec3f result;
    CollisionPoly* poly = nullptr;
    s32 bgId = 0;
    return !BgCheck_EntityLineTest1(&gPlayState->colCtx, &posA, &posB, &result, &poly, true, true, true, true, &bgId);
}

[[nodiscard]] static bool CanReach(const Actor& head, f32 reach) {
    const Player& player = *GET_PLAYER(gPlayState);
    if (Player_InCsMode(gPlayState) || (player.actor.colChkInfo.health == 0)) {
        return false;
    }
    Vec3f target = HurtboxCenter(player);
    Vec3f from = head.world.pos;
    return (Math_Vec3f_DistXYZ(&from, &target) <= reach) && HasLineOfSight(from, target);
}

[[nodiscard]] static s16 RandomYaw() {
    return static_cast<s16>(static_cast<s32>(Rand_ZeroOne() * 0x10000));
}

static void SpawnSpark(const Vec3f& pos, s16 yaw, s16 scale, s16 life, s16 bolts) {
    Vec3f sparkPos = pos;
    Color_RGBA8 prim = SPARK_PRIM;
    Color_RGBA8 env = SPARK_ENV;
    EffectSsLightning_Spawn(gPlayState, &sparkPos, &prim, &env, scale, yaw, life, bolts);
}

// A chain of lightning bolts from its head to her, each turned on screen to meet the next.
static void DrawArc(const Vec3f& from, const Vec3f& to) {
    const s16 camYaw = Camera_GetInputDirYaw(GET_ACTIVE_CAM(gPlayState));
    const f32 rightX = -Math_CosS(camYaw);
    const f32 rightZ = Math_SinS(camYaw);
    Vec3f start = from;
    Vec3f end = to;
    const f32 length = Math_Vec3f_DistXYZ(&start, &end);
    const s32 segments = std::clamp(static_cast<s32>(std::ceil(length / ARC_SEGMENT_LENGTH)), 2, MAX_ARC_SEGMENTS);

    Vec3f point = from;
    for (s32 i = 1; i <= segments; i++) {
        const f32 t = static_cast<f32>(i) / segments;
        Vec3f next = { from.x + (to.x - from.x) * t, from.y + (to.y - from.y) * t, from.z + (to.z - from.z) * t };
        if (i < segments) {
            next.x += Rand_CenteredFloat(ARC_JITTER);
            next.y += Rand_CenteredFloat(ARC_JITTER);
            next.z += Rand_CenteredFloat(ARC_JITTER);
        }
        const f32 across = (next.x - point.x) * rightX + (next.z - point.z) * rightZ;
        const f32 up = next.y - point.y;
        const f32 screenLength = std::sqrt(across * across + up * up);
        if (screenLength >= 1.0f) {
            const s16 angle = static_cast<s16>(static_cast<s32>(std::atan2(up, across) * (0x8000 / M_PI)));
            const s16 scale = static_cast<s16>(std::max(1.0f, screenLength / 0.8f));
            SpawnSpark(point, static_cast<s16>(angle + 0x4000), scale, 6, 0);
        }
        point = next;
    }
}

// Vanilla's touch shock on her: a hitbox on her that carries the electric effect, so the player's own hit handling
// shocks her and Enemy Tuning scales the damage.
static void Shock(Actor& head) {
    const u32 frame = gPlayState->gameplayFrames;
    if (sShockFrame != frame) {
        sShockFrame = frame;
        sShocksThisFrame = 0;
    }
    if (sShocksThisFrame >= sShockColliders.size()) {
        return;
    }
    static ColliderCylinderInit sShockInit = {
        { COLTYPE_NONE, AT_ON | AT_TYPE_ENEMY, AC_NONE, OC1_NONE, OC2_NONE, COLSHAPE_CYLINDER },
        { ELEMTYPE_UNK0,
          { 0xFFCFFFFF, HIT_SPECIAL_EFFECT_ELECTRIC, SHOCK_DAMAGE },
          { 0, 0, 0 },
          TOUCH_ON | TOUCH_SFX_NONE,
          BUMP_NONE,
          OCELEM_NONE },
        { 0, 0, 0, { 0, 0, 0 } },
    };
    const Player& player = *GET_PLAYER(gPlayState);
    ColliderCylinder& shock = sShockColliders[sShocksThisFrame++];
    Collider_InitCylinder(gPlayState, &shock);
    Collider_SetCylinder(gPlayState, &shock, &head, &sShockInit);
    shock.dim = player.cylinder.dim;
    shock.dim.radius += 10;
    shock.dim.height += 20;
    shock.dim.yShift -= 10;
    CollisionCheck_SetAT(gPlayState, &gPlayState->colChkCtx, &shock.base);
}

static void Burst(Actor& head) {
    for (s32 i = 0; i < BURST_SPARKS; i++) {
        const s16 yaw = static_cast<s16>(i * (0x10000 / BURST_SPARKS) + RandomYaw() / 8);
        Vec3f pos = head.world.pos;
        pos.x += Math_SinS(yaw) * BURST_RING_RADIUS;
        pos.y += Rand_CenteredFloat(20.0f);
        pos.z += Math_CosS(yaw) * BURST_RING_RADIUS;
        SpawnSpark(pos, RandomYaw(), 30, 6, 2);
    }
    Audio_PlayActorSound2(&head, NA_SE_EN_BALINADE_THUNDER);
    if (CanReach(head, BURST_REACH)) {
        DrawArc(head.world.pos, HurtboxCenter(*GET_PLAYER(gPlayState)));
        Shock(head);
    }
}

// A short spark burst from the head: a crackling, flashing wind-up while she's close, then a shock if she stayed.
static void UpdateBurst(EnTp& tailpasaran, BurstState& state) {
    Actor& head = tailpasaran.actor;
    if (state.windUp > 0) {
        state.windUp--;
        Vec3f pos = head.world.pos;
        pos.x += Rand_CenteredFloat(20.0f);
        pos.y += Rand_CenteredFloat(20.0f);
        pos.z += Rand_CenteredFloat(20.0f);
        SpawnSpark(pos, RandomYaw(), 15, 5, 1);
        if (state.windUp & 1) {
            Actor_SetColorFilter(&head, -0x8000, 255, 0x2000, 1);
        }
        Actor_PlaySfx_Flagged(&head, NA_SE_EN_BIRI_SPARK - SFX_FLAG);
        if (state.windUp == 0) {
            Burst(head);
            state.cooldown = BURST_COOLDOWN;
        }
        return;
    }
    if (state.cooldown > 0) {
        state.cooldown--;
    } else if ((tailpasaran.actionFunc == EnTp_Head_ApproachPlayer) && CanReach(head, BURST_TRIGGER_RANGE)) {
        state.windUp = WIND_UP_FRAMES;
        Audio_PlayActorSound2(&head, NA_SE_EN_BALINADE_BL_SPARK);
    }
}

static void FlyFaster(EnTp& tailpasaran) {
    Actor& head = tailpasaran.actor;
    if (tailpasaran.actionFunc == EnTp_Head_ApproachPlayer) {
        Math_SmoothStepToS(&head.world.rot.y, head.yawTowardsPlayer, 1,
                           static_cast<s16>(VANILLA_APPROACH_TURN_STEP * (FLY_SPEED_SCALE - 1.0f)), 0);
        head.shape.rot.y = head.world.rot.y;
    }
    const f32 extra = head.speedXZ * (FLY_SPEED_SCALE - 1.0f);
    if (extra <= 0.0f) {
        return;
    }
    Vec3f from = head.world.pos;
    Vec3f to = { from.x + Math_SinS(head.world.rot.y) * extra, from.y, from.z + Math_CosS(head.world.rot.y) * extra };
    Vec3f hitPos;
    CollisionPoly* poly;
    s32 bgId;
    if (!BgCheck_EntityLineTest1(&gPlayState->colCtx, &from, &to, &hitPos, &poly, true, false, false, true, &bgId)) {
        head.world.pos.x = to.x;
        head.world.pos.z = to.z;
    }
}

static void AfterTailpasaranUpdate(void* actorPtr) {
    EnTp& tailpasaran = *static_cast<EnTp*>(actorPtr);
    if (tailpasaran.actor.params > TAILPASARAN_HEAD) {
        return;
    }
    auto [it, added] = sBursts.try_emplace(&tailpasaran.actor);
    BurstState& state = it->second;
    if (added) {
        state.cooldown = FIRST_COOLDOWN;
    }
    if (!IsFlyingHead(tailpasaran)) {
        state.windUp = 0;
        return;
    }
    FlyFaster(tailpasaran);
    UpdateBurst(tailpasaran, state);
}

static void RegisterSamusTailpasaran() {
    const bool active = IsActive();
    sBursts.clear();
    COND_ID_HOOK(OnActorUpdate, ACTOR_EN_TP, active, AfterTailpasaranUpdate);
    COND_ID_HOOK(OnActorDestroy, ACTOR_EN_TP, active, [](void* actor) { sBursts.erase(static_cast<Actor*>(actor)); });
    COND_HOOK(OnSceneInit, active, [](int16_t) { sBursts.clear(); });
}

static RegisterShipInitFunc initFunc(RegisterSamusTailpasaran,
                                     { CVAR_PLAYABLE_SAMUS_NAME, CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_NAME });
