#include <algorithm>
#include <cmath>

#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ShipInit.hpp"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "overlays/actors/ovl_Boss_Va/z_boss_va.h"
extern PlayState* gPlayState;
void BossVa_BodyPhase2(BossVa* barinade, PlayState* play);
void BossVa_BodyPhase3(BossVa* barinade, PlayState* play);
void BossVa_BodyPhase4(BossVa* barinade, PlayState* play);
void BossVa_BariPhase2Attack(BossVa* biri, PlayState* play);
void BossVa_BariPhase3Attack(BossVa* biri, PlayState* play);
void BossVa_Spark(PlayState* play, BossVa* barinade, s32 count, s16 scale, f32 xzSpread, f32 ySpread, u8 mode,
                  f32 range, u8 fixed);
void BossVa_SetSparkEnv(PlayState* play);
}

namespace {

struct ArcState {
    const Actor* body = nullptr;
    s16 cooldown = 0;
    s16 windUp = 0;
    bool locked = false;
    Vec3f aim = {};
};

} // namespace

// Its Biri circle it this much faster: while it spins with them spread out, and when they ring it, after its fall.
static constexpr f32 SPREAD_ORBIT_SCALE = 1.5f;
static constexpr f32 RING_ORBIT_SCALE = 1.3f;
// Its Biri ringing it rest while their timer's low bits are below this.
static constexpr s16 RING_REST_FRAMES = 128;
// Between its Biri's attacks (and while it chases her once they're gone), it arcs to her from range.
static constexpr f32 ARC_MIN_RANGE = 150.0f;
static constexpr f32 ARC_MAX_RANGE = 800.0f;
static constexpr f32 ARC_ORIGIN_RISE = 20.0f;
static constexpr s16 WIND_UP_FRAMES = 24;
// For the last frames of the wind-up the arc's aim is fixed where she stood, marked on the spot, so she can step off.
static constexpr s16 LOCK_FRAMES = 10;
static constexpr s16 ARC_COOLDOWN_FRAMES = 90;
static constexpr s16 ARC_COOLDOWN_RANDOM = 40;
// It waits this long once a lull begins, and this long to retry when she was out of reach.
static constexpr s16 LULL_DELAY_FRAMES = 20;
static constexpr s16 RETRY_FRAMES = 15;
// Surfaced enough, during its last phase, to arc.
static constexpr f32 SURFACED_Y_OFFSET = -100.0f;
// Vanilla's body shock: half a heart, through the player's electrified hit.
static constexpr u8 ARC_DAMAGE = 8;
static constexpr s16 ARC_RADIUS = 30;
static constexpr s16 ARC_HALF_HEIGHT = 45;
static constexpr f32 ARC_SEGMENT_LENGTH = 40.0f;
static constexpr f32 ARC_JITTER = 14.0f;
static constexpr s32 MAX_ARC_SEGMENTS = 16;
static constexpr s16 ARC_LIFE = 8;
// BossVa's spark mode for sparks on its body.
static constexpr u8 SPARK_BODY = 5;

static constexpr Color_RGBA8 SPARK_PRIM = { 255, 255, 255, 255 };
static constexpr Color_RGBA8 SPARK_ENV = { 200, 255, 255, 255 };

static ArcState sArc;
// The arc's hitbox. It lives for the whole run, so no collision check is ever left holding a freed one.
static ColliderCylinder sArcCollider;

[[nodiscard]] static bool IsActive() {
    return CVAR_PLAYABLE_SAMUS_VALUE && CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_VALUE;
}

[[nodiscard]] static bool IsBiri(const Actor& actor) {
    return (actor.params >= BOSSVA_BARI_UPPER_1) && (actor.params <= BOSSVA_BARI_LOWER_5);
}

[[nodiscard]] static s16 ScaledStep(s16 step, f32 scale) {
    return static_cast<s16>(step * (scale - 1.0f));
}

// Called after a Biri's update, which already turned it once along its orbit.
static void HurryBiri(void* actorPtr) {
    BossVa& biri = *static_cast<BossVa*>(actorPtr);
    if (!IsBiri(biri.actor) || (biri.actor.parent == nullptr)) {
        return;
    }
    const BossVa& body = *reinterpret_cast<const BossVa*>(biri.actor.parent);
    if (biri.actionFunc == BossVa_BariPhase2Attack) {
        if (body.actor.colorFilterTimer != 0) {
            return;
        }
        // Its update already counted this frame; the spin direction came from the count before.
        const s16 step = ScaledStep(biri.unk_1AC, SPREAD_ORBIT_SCALE);
        biri.actor.world.rot.y += ((biri.timer2 - 1) & 0x400) ? -step : step;
        biri.actor.world.pos.x = Math_SinS(biri.actor.world.rot.y) * biri.unk_1A0 + body.unk_1D8.x;
        biri.actor.world.pos.z = Math_CosS(biri.actor.world.rot.y) * biri.unk_1A0 + body.unk_1D8.z;
    } else if (biri.actionFunc == BossVa_BariPhase3Attack) {
        biri.actor.world.rot.y += ScaledStep(biri.unk_1AC, RING_ORBIT_SCALE);
    }
}

// While its ring of Biri rests, none of them still lashing about.
[[nodiscard]] static bool RingRests() {
    bool found = false;
    for (Actor* actor = gPlayState->actorCtx.actorLists[ACTORCAT_BOSS].head; actor != nullptr; actor = actor->next) {
        if ((actor->id != ACTOR_BOSS_VA) || !IsBiri(*actor)) {
            continue;
        }
        const BossVa& biri = *reinterpret_cast<const BossVa*>(actor);
        if (biri.actionFunc != BossVa_BariPhase3Attack) {
            continue;
        }
        if ((biri.timer2 & 0x1FF) >= RING_REST_FRAMES) {
            return false;
        }
        found = true;
    }
    return found;
}

// The lulls it arcs in: its spread Biri resting, its ring resting, or chasing her alone once surfaced. Never while
// it's stunned, so the boomerang windows stay as they are.
[[nodiscard]] static bool InLull(const BossVa& body) {
    if (body.actionFunc == BossVa_BodyPhase2) {
        return (body.actor.speedXZ == 0.0f) && (body.actor.colorFilterTimer == 0);
    }
    if (body.actionFunc == BossVa_BodyPhase3) {
        return (body.timer == 0) && RingRests();
    }
    if (body.actionFunc == BossVa_BodyPhase4) {
        return (body.timer == 0) && (body.actor.shape.yOffset >= SURFACED_Y_OFFSET);
    }
    return false;
}

[[nodiscard]] static Vec3f ArcOrigin(const BossVa& body) {
    return { body.actor.focus.pos.x, body.actor.focus.pos.y + ARC_ORIGIN_RISE, body.actor.focus.pos.z };
}

// The middle of her hurtbox, where an arc strikes.
[[nodiscard]] static Vec3f HurtboxCenter(const Player& player) {
    const Cylinder16& dim = player.cylinder.dim;
    return { static_cast<f32>(dim.pos.x), static_cast<f32>(dim.pos.y + dim.yShift) + dim.height * 0.5f,
             static_cast<f32>(dim.pos.z) };
}

// Whether the line is clear, leaving where it's blocked in `end` otherwise.
[[nodiscard]] static bool TraceLine(const Vec3f& from, Vec3f& end) {
    Vec3f posA = from;
    Vec3f posB = end;
    Vec3f result;
    CollisionPoly* poly = nullptr;
    s32 bgId = 0;
    if (BgCheck_EntityLineTest1(&gPlayState->colCtx, &posA, &posB, &result, &poly, true, true, true, true, &bgId)) {
        end = result;
        return false;
    }
    return true;
}

[[nodiscard]] static bool CanTarget(const BossVa& body) {
    const Player& player = *GET_PLAYER(gPlayState);
    if (Player_InCsMode(gPlayState) || (player.actor.colChkInfo.health == 0) ||
        (body.actor.xzDistToPlayer < ARC_MIN_RANGE) || (body.actor.xzDistToPlayer > ARC_MAX_RANGE)) {
        return false;
    }
    Vec3f target = HurtboxCenter(player);
    return TraceLine(ArcOrigin(body), target);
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

// A chain of lightning bolts along the line, each turned on screen to meet the next, as vanilla's branching bolts do.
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
            SpawnSpark(point, static_cast<s16>(angle + 0x4000), scale, ARC_LIFE, 0);
        }
        point = next;
    }
    for (s32 i = 0; i < 4; i++) {
        SpawnSpark(to, RandomYaw(), 15, 6, 1);
    }
}

// Strikes the marked spot with vanilla's body shock: a hitbox there that carries the electric effect, so the player's
// own hit handling shocks her if she's still in it and Enemy Tuning scales the damage.
static void Strike(BossVa& body) {
    const Vec3f origin = ArcOrigin(body);
    Vec3f end = sArc.aim;
    const bool clear = TraceLine(origin, end);
    DrawArc(origin, end);
    Audio_PlayActorSound2(&body.actor, NA_SE_EN_BALINADE_THUNDER);
    BossVa_SetSparkEnv(gPlayState);
    if (!clear) {
        return;
    }
    static ColliderCylinderInit sArcInit = {
        { COLTYPE_NONE, AT_ON | AT_TYPE_ENEMY, AC_NONE, OC1_NONE, OC2_NONE, COLSHAPE_CYLINDER },
        { ELEMTYPE_UNK0,
          { 0xFFCFFFFF, HIT_SPECIAL_EFFECT_ELECTRIC, ARC_DAMAGE },
          { 0, 0, 0 },
          TOUCH_ON | TOUCH_SFX_NONE,
          BUMP_NONE,
          OCELEM_NONE },
        { 0, 0, 0, { 0, 0, 0 } },
    };
    Collider_InitCylinder(gPlayState, &sArcCollider);
    Collider_SetCylinder(gPlayState, &sArcCollider, &body.actor, &sArcInit);
    sArcCollider.dim.radius = ARC_RADIUS;
    sArcCollider.dim.height = ARC_HALF_HEIGHT * 2;
    sArcCollider.dim.yShift = 0;
    sArcCollider.dim.pos = { static_cast<s16>(end.x), static_cast<s16>(end.y - ARC_HALF_HEIGHT),
                             static_cast<s16>(end.z) };
    CollisionCheck_SetAT(gPlayState, &gPlayState->colChkCtx, &sArcCollider.base);
}

static void Crackle(BossVa& body, s16 framesLeft) {
    const Vec3f origin = ArcOrigin(body);
    const s16 charge = WIND_UP_FRAMES - framesLeft;
    Vec3f pos = { origin.x + Rand_CenteredFloat(60.0f), origin.y + Rand_CenteredFloat(30.0f),
                  origin.z + Rand_CenteredFloat(60.0f) };
    SpawnSpark(pos, RandomYaw(), static_cast<s16>(12 + charge), 6, 1);
    if ((framesLeft % 3) == 0) {
        BossVa_Spark(gPlayState, &body, 1, 100, 50.0f, 10.0f, SPARK_BODY, 10.0f, false);
    }
    Actor_PlaySfx_Flagged(&body.actor, NA_SE_EN_BIRI_SPARK - SFX_FLAG);
}

// Sparks crackling on the spot it will strike.
static void MarkAim() {
    Vec3f pos = { sArc.aim.x + Rand_CenteredFloat(30.0f), sArc.aim.y + Rand_CenteredFloat(40.0f),
                  sArc.aim.z + Rand_CenteredFloat(30.0f) };
    SpawnSpark(pos, RandomYaw(), 10, 5, 1);
}

static void CancelArc(s16 cooldown) {
    sArc.windUp = 0;
    sArc.locked = false;
    sArc.cooldown = std::max(sArc.cooldown, cooldown);
}

static void UpdateArcs(BossVa& body) {
    if (sArc.body != &body.actor) {
        sArc = {};
        sArc.body = &body.actor;
        sArc.cooldown = LULL_DELAY_FRAMES;
    }
    if (!InLull(body)) {
        CancelArc(LULL_DELAY_FRAMES);
        return;
    }
    if (sArc.windUp == 0) {
        if (sArc.cooldown > 0) {
            sArc.cooldown--;
        } else if (CanTarget(body)) {
            sArc.windUp = WIND_UP_FRAMES;
            Audio_PlayActorSound2(&body.actor, NA_SE_EN_BALINADE_HIT_RINK);
        } else {
            sArc.cooldown = RETRY_FRAMES;
        }
        return;
    }

    sArc.windUp--;
    Crackle(body, sArc.windUp);
    if (sArc.windUp == LOCK_FRAMES) {
        if (!CanTarget(body)) {
            CancelArc(RETRY_FRAMES);
            return;
        }
        sArc.aim = HurtboxCenter(*GET_PLAYER(gPlayState));
        sArc.locked = true;
        Audio_PlayActorSound2(&body.actor, NA_SE_EN_BALINADE_BL_SPARK);
    }
    if (sArc.locked) {
        MarkAim();
    }
    if (sArc.windUp == 0) {
        Strike(body);
        sArc.locked = false;
        sArc.cooldown = static_cast<s16>(ARC_COOLDOWN_FRAMES + Rand_ZeroOne() * ARC_COOLDOWN_RANDOM);
    }
}

static void UpdateBarinadePart(void* actorPtr) {
    BossVa& part = *static_cast<BossVa*>(actorPtr);
    if (part.actor.params == BOSSVA_BODY) {
        UpdateArcs(part);
    } else {
        HurryBiri(actorPtr);
    }
}

static void RegisterSamusBossBarinade() {
    const bool active = IsActive();
    sArc = {};
    COND_ID_HOOK(OnActorUpdate, ACTOR_BOSS_VA, active, UpdateBarinadePart);
    COND_HOOK(OnSceneInit, active, [](int16_t) { sArc = {}; });
}

static RegisterShipInitFunc initFunc(RegisterSamusBossBarinade,
                                     { CVAR_PLAYABLE_SAMUS_NAME, CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_NAME });
