#include <algorithm>
#include <array>
#include <unordered_map>

#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ShipInit.hpp"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "overlays/actors/ovl_En_Bw/z_en_bw.h"
extern PlayState* gPlayState;
void func_809CEA24(EnBw* slug, PlayState* play);
}

namespace {

struct TrailFlame {
    const Actor* owner = nullptr;
    Vec3f pos;
    s16 life = 0;
};

struct SlugState {
    Vec3f lastDrop;
    bool dropped = false;
};

} // namespace

// It crawls 1.5x as far each frame, and its body pulses 1.5x as fast to match.
static constexpr f32 CRAWL_SPEED_SCALE = 1.5f;
static constexpr f32 WALL_TEST_HEIGHT = 20.0f;
static constexpr f32 MAX_STEP_DROP = 40.0f;
// Vanilla lights its body flames (and its burning touch) above this.
static constexpr f32 LIT_FLAME_SIZE = 0.4f;
// While lit, it leaves flames on the floor behind it, every 30 units, that burn for 50 frames (its own flame puffs
// last 20) and hurt her on touch (half a heart, without setting her alight).
static constexpr f32 TRAIL_SPACING = 30.0f;
static constexpr s16 FLAME_LIFE = 50;
static constexpr s16 FLAME_FADE_FRAMES = 15;
static constexpr u8 FLAME_DAMAGE = 8;
static constexpr s16 FLAME_RADIUS = 15;
static constexpr s16 FLAME_HEIGHT = 20;
static constexpr s16 FLAME_PUFF_SCALE = 30;
// Few puffs at a time, since soft effects share 85 slots.
static constexpr s16 FLAME_PUFF_INTERVAL = 4;
static constexpr s16 FLAME_PUFF_LIFE = 8;

static constexpr Color_RGBA8 FLAME_PRIM = { 255, 200, 0, 255 };
static constexpr Color_RGBA8 FLAME_ENV = { 255, 80, 0, 255 };

static std::unordered_map<const Actor*, SlugState> sSlugs;
static std::array<TrailFlame, 48> sFlames;
// The flames' hitboxes. They live for the whole run, so no collision check is ever left holding a freed one.
static std::array<ColliderCylinder, 48> sFlameColliders;

[[nodiscard]] static bool IsActive() {
    return CVAR_PLAYABLE_SAMUS_VALUE && CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_VALUE;
}

[[nodiscard]] static bool IsCrawling(const EnBw& slug) {
    return (slug.actionFunc == func_809CEA24) && (slug.actor.colChkInfo.health != 0);
}

[[nodiscard]] static bool IsLit(const EnBw& slug) {
    return (slug.unk_221 != 1) && (slug.unk_220 < 5) && (slug.unk_248 > LIT_FLAME_SIZE);
}

// The extra step follows its heading, only where vanilla would have moved it (floor ahead), with no wall or drop.
static void CrawlFaster(EnBw& slug) {
    Actor& actor = slug.actor;
    slug.unk_240 += slug.unk_244 * (CRAWL_SPEED_SCALE - 1.0f);
    const f32 extra = actor.speedXZ * (CRAWL_SPEED_SCALE - 1.0f);
    if ((extra <= 0.0f) || (slug.unk_234 == 0)) {
        return;
    }
    Vec3f from = actor.world.pos;
    from.y += WALL_TEST_HEIGHT;
    Vec3f to = { from.x + Math_SinS(actor.world.rot.y) * extra, from.y, from.z + Math_CosS(actor.world.rot.y) * extra };
    Vec3f hitPos;
    CollisionPoly* poly;
    s32 bgId;
    if (BgCheck_EntityLineTest1(&gPlayState->colCtx, &from, &to, &hitPos, &poly, true, false, false, true, &bgId) ||
        (BgCheck_EntityRaycastFloor5(gPlayState, &gPlayState->colCtx, &poly, &bgId, &actor, &to) <
         actor.world.pos.y - MAX_STEP_DROP)) {
        return;
    }
    actor.world.pos.x = to.x;
    actor.world.pos.z = to.z;
}

static void DropFlame(const Actor& slug) {
    for (TrailFlame& flame : sFlames) {
        if (flame.life <= 0) {
            flame = { &slug, slug.world.pos, FLAME_LIFE };
            return;
        }
    }
}

static void LeaveTrail(EnBw& slug, SlugState& state) {
    const Actor& actor = slug.actor;
    if (!IsCrawling(slug) || !IsLit(slug) || !(actor.bgCheckFlags & BGCHECKFLAG_GROUND)) {
        state.dropped = false;
        return;
    }
    Vec3f pos = actor.world.pos;
    if (!state.dropped || (Math_Vec3f_DistXZ(&state.lastDrop, &pos) >= TRAIL_SPACING)) {
        DropFlame(actor);
        state.lastDrop = pos;
        state.dropped = true;
    }
}

static void Burn(TrailFlame& flame, ColliderCylinder& collider, Actor& slug) {
    static ColliderCylinderInit sFlameInit = {
        { COLTYPE_NONE, AT_ON | AT_TYPE_ENEMY, AC_NONE, OC1_NONE, OC2_NONE, COLSHAPE_CYLINDER },
        { ELEMTYPE_UNK0,
          { 0xFFCFFFFF, HIT_SPECIAL_EFFECT_NONE, FLAME_DAMAGE },
          { 0, 0, 0 },
          TOUCH_ON | TOUCH_SFX_NORMAL,
          BUMP_NONE,
          OCELEM_NONE },
        { FLAME_RADIUS, FLAME_HEIGHT, 0, { 0, 0, 0 } },
    };
    if ((flame.life % FLAME_PUFF_INTERVAL) == 0) {
        Vec3f pos = { flame.pos.x + Rand_CenteredFloat(10.0f), flame.pos.y, flame.pos.z + Rand_CenteredFloat(10.0f) };
        Vec3f velocity = { Rand_CenteredFloat(1.0f), Rand_ZeroFloat(1.5f) + 2.0f, Rand_CenteredFloat(1.0f) };
        Vec3f accel = { 0.0f, 0.0f, 0.0f };
        Color_RGBA8 prim = FLAME_PRIM;
        Color_RGBA8 env = FLAME_ENV;
        const s16 scale =
            static_cast<s16>(FLAME_PUFF_SCALE * std::min<s16>(flame.life, FLAME_FADE_FRAMES) / FLAME_FADE_FRAMES);
        func_8002836C(gPlayState, &pos, &velocity, &accel, &prim, &env, scale, 0, FLAME_PUFF_LIFE);
    }
    Collider_InitCylinder(gPlayState, &collider);
    Collider_SetCylinder(gPlayState, &collider, &slug, &sFlameInit);
    collider.dim.pos = { static_cast<s16>(flame.pos.x), static_cast<s16>(flame.pos.y), static_cast<s16>(flame.pos.z) };
    CollisionCheck_SetAT(gPlayState, &gPlayState->colChkCtx, &collider.base);
}

static void UpdateTrail(Actor& slug) {
    for (size_t i = 0; i < sFlames.size(); i++) {
        TrailFlame& flame = sFlames[i];
        if ((flame.owner != &slug) || (flame.life <= 0)) {
            continue;
        }
        if (--flame.life <= 0) {
            flame = {};
            continue;
        }
        Burn(flame, sFlameColliders[i], slug);
    }
}

static void AfterSlugUpdate(void* actorPtr) {
    EnBw& slug = *static_cast<EnBw*>(actorPtr);
    SlugState& state = sSlugs[&slug.actor];
    if (IsCrawling(slug)) {
        CrawlFaster(slug);
    }
    LeaveTrail(slug, state);
    UpdateTrail(slug.actor);
}

static void ForgetSlug(void* actorPtr) {
    const Actor* actor = static_cast<const Actor*>(actorPtr);
    sSlugs.erase(actor);
    for (TrailFlame& flame : sFlames) {
        if (flame.owner == actor) {
            flame = {};
        }
    }
}

static void RegisterSamusTorchSlug() {
    const bool active = IsActive();
    sSlugs.clear();
    sFlames = {};
    COND_ID_HOOK(OnActorUpdate, ACTOR_EN_BW, active, AfterSlugUpdate);
    COND_ID_HOOK(OnActorDestroy, ACTOR_EN_BW, active, ForgetSlug);
    COND_HOOK(OnSceneInit, active, [](int16_t) {
        sSlugs.clear();
        sFlames = {};
    });
}

static RegisterShipInitFunc initFunc(RegisterSamusTorchSlug,
                                     { CVAR_PLAYABLE_SAMUS_NAME, CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_NAME });
