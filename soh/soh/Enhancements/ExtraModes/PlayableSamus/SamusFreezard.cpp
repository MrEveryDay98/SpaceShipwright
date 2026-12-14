#include <algorithm>
#include <array>
#include <cmath>
#include <unordered_map>

#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusAudio.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusBeam.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ShipInit.hpp"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "overlays/actors/ovl_En_Fz/z_en_fz.h"
#include "overlays/effects/ovl_Effect_Ss_HitMark/z_eff_ss_hitmark.h"
extern PlayState* gPlayState;
void EnFz_MoveTowardsPlayer(EnFz* freezard, PlayState* play);
void EnFz_BlowSmoke(EnFz* freezard, PlayState* play);
void EnFz_BlowSmokeStationary(EnFz* freezard, PlayState* play);
void EnFz_Melt(EnFz* freezard, PlayState* play);
void EnFz_Despawn(EnFz* freezard, PlayState* play);
}

namespace {

struct Shard {
    const Actor* owner = nullptr;
    Vec3f pos;
    Vec3f velocity;
    s16 life = 0;
};

} // namespace

// Its ice breath flies 1.5x as fast, so it carries 1.5x as far before slowing, and stops at 1.5x vanilla's 220.
static constexpr f32 BREATH_SPEED_SCALE = 1.5f;
static constexpr f32 BREATH_REACH = 330.0f;
static constexpr f32 BREATH_HEIGHT = 20.0f;
static constexpr s16 ICE_SMOKE_FREEZING = 2;
// A standing Freezard slides on the ice toward her between breaths, no farther than this from where it stood.
static constexpr f32 SLIDE_SPEED = 2.5f;
static constexpr f32 SLIDE_MIN_DISTANCE = 80.0f;
static constexpr f32 SLIDE_MAX_DISTANCE = 500.0f;
static constexpr f32 SLIDE_LEASH = 300.0f;
static constexpr f32 SLIDE_LOOKAHEAD = 60.0f;
static constexpr f32 WALL_TEST_HEIGHT = 20.0f;
// The aim phase of its breathing cycle: vanilla breathes while these bits of its counter are clear.
static constexpr s16 STATIONARY_AIM_BITS = 0xC0;
// A sliding Freezard keeps turning toward her (vanilla slides in a straight line).
static constexpr s16 SLIDE_STEER_STEP = 0x200;
// Shattered, it throws ice shards outward that hurt her (half a heart, no freeze).
static constexpr s32 SHARDS_PER_FREEZARD = 6;
static constexpr f32 SHARD_SPEED = 12.0f;
static constexpr f32 SHARD_RISE = 6.0f;
static constexpr f32 SHARD_GRAVITY = -1.0f;
static constexpr f32 SHARD_SPAWN_HEIGHT = 40.0f;
static constexpr s16 SHARD_LIFE = 20;
static constexpr u8 SHARD_DAMAGE = 8;
static constexpr s16 SHARD_RADIUS = 12;
static constexpr s16 SHARD_HEIGHT = 24;
static constexpr f32 CHEST_HEIGHT = 40.0f;
// Its outer cylinder bounces slingshot seeds and plain arrows, and every Power Beam shot carries both, so the shot
// that stands for the Master Sword never hurt it. Without them, beams reach the body as the sword does.
static constexpr u32 BEAM_BOUNCE_FLAGS = DMG_SLINGSHOT | DMG_ARROW_NORMAL;

static constexpr Color_RGBA8 ICE_PRIM = { 155, 255, 255, 255 };
static constexpr Color_RGBA8 ICE_ENV = { 200, 200, 200, 255 };

static std::unordered_map<const Actor*, EnFzActionFunc> sLastActions;
static std::array<Shard, 24> sShards;
// The shards' hitboxes. They live for the whole run, so no collision check is ever left holding a freed one.
static std::array<ColliderCylinder, 24> sShardColliders;

[[nodiscard]] static bool IsActive() {
    return CVAR_PLAYABLE_SAMUS_VALUE && CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_VALUE;
}

static void SetShellBouncesBeams(EnFz& freezard, bool bounces) {
    u32& dmgFlags = freezard.collider2.info.bumper.dmgFlags;
    dmgFlags = bounces ? (dmgFlags | BEAM_BOUNCE_FLAGS) : (dmgFlags & ~BEAM_BOUNCE_FLAGS);
}

// Walls only, as vanilla aims its breath, or floors and ceilings too.
static bool SurfaceBetween(const Vec3f& from, const Vec3f& to, Vec3f* hitPos, bool floorsAndCeilings) {
    Vec3f posA = from;
    Vec3f posB = to;
    Vec3f result;
    CollisionPoly* poly = nullptr;
    s32 bgId = 0;
    const bool hit = BgCheck_EntityLineTest1(&gPlayState->colCtx, &posA, &posB, &result, &poly, true, floorsAndCeilings,
                                             floorsAndCeilings, true, &bgId);
    if (hit && (hitPos != nullptr)) {
        *hitPos = result;
    }
    return hit;
}

// New breath puffs (spawned and moved once this frame) fly faster, and the breath stops at its longer reach.
static void ExtendBreath(EnFz& freezard) {
    for (EnFzEffectSsIceSmoke& smoke : freezard.iceSmoke) {
        if ((smoke.type == ICE_SMOKE_FREEZING) && (smoke.timer == 1)) {
            smoke.pos.x += smoke.velocity.x * (BREATH_SPEED_SCALE - 1.0f);
            smoke.pos.z += smoke.velocity.z * (BREATH_SPEED_SCALE - 1.0f);
            smoke.velocity.x *= BREATH_SPEED_SCALE;
            smoke.velocity.z *= BREATH_SPEED_SCALE;
        }
    }
    if ((freezard.actionFunc != EnFz_BlowSmoke) && (freezard.actionFunc != EnFz_BlowSmokeStationary)) {
        return;
    }
    const Actor& actor = freezard.actor;
    const Vec3f from = { actor.world.pos.x, actor.world.pos.y + BREATH_HEIGHT, actor.world.pos.z };
    Vec3f target = { from.x + Math_SinS(actor.shape.rot.y) * BREATH_REACH, from.y,
                     from.z + Math_CosS(actor.shape.rot.y) * BREATH_REACH };
    SurfaceBetween(from, target, &target, false);
    freezard.distToTargetSq = SQ(actor.world.pos.x - target.x) + SQ(actor.world.pos.z - target.z);
}

[[nodiscard]] static bool CanSlide(const EnFz& freezard) {
    const Actor& actor = freezard.actor;
    if (!(freezard.counter & STATIONARY_AIM_BITS) || (actor.xzDistToPlayer < SLIDE_MIN_DISTANCE) ||
        (actor.xzDistToPlayer > SLIDE_MAX_DISTANCE) || Player_InCsMode(gPlayState)) {
        return false;
    }
    const s16 yaw = actor.world.rot.y;
    const Vec3f from = { actor.world.pos.x, actor.world.pos.y + WALL_TEST_HEIGHT, actor.world.pos.z };
    const Vec3f ahead = { from.x + Math_SinS(yaw) * SLIDE_LOOKAHEAD, from.y,
                          from.z + Math_CosS(yaw) * SLIDE_LOOKAHEAD };
    Vec3f next = { actor.world.pos.x + Math_SinS(yaw) * SLIDE_SPEED, actor.home.pos.y,
                   actor.world.pos.z + Math_CosS(yaw) * SLIDE_SPEED };
    Vec3f home = actor.home.pos;
    return (Math_Vec3f_DistXZ(&home, &next) <= SLIDE_LEASH) && !SurfaceBetween(from, ahead, nullptr, false) &&
           Actor_TestFloorInDirection(const_cast<Actor*>(&actor), gPlayState, SLIDE_LOOKAHEAD, yaw);
}

// A standing Freezard slides toward her while it aims (vanilla's own speed easing makes it glide in and out); a
// roaming one steers toward her as it slides.
static void SlideTowardSamus(EnFz& freezard) {
    Actor& actor = freezard.actor;
    if (freezard.actionFunc == EnFz_BlowSmokeStationary) {
        freezard.speedXZ = (freezard.isFreezing && CanSlide(freezard)) ? SLIDE_SPEED : 0.0f;
    } else if ((freezard.actionFunc == EnFz_MoveTowardsPlayer) && freezard.isMoving) {
        Math_ScaledStepToS(&actor.world.rot.y, actor.yawTowardsPlayer, SLIDE_STEER_STEP);
        actor.shape.rot.y = actor.world.rot.y;
    }
}

static void Shatter(const EnFz& freezard) {
    const Actor& actor = freezard.actor;
    const s16 offset = static_cast<s16>(static_cast<s32>(Rand_ZeroOne() * 0x10000));
    s32 launched = 0;
    for (Shard& shard : sShards) {
        if ((shard.life > 0) || (launched >= SHARDS_PER_FREEZARD)) {
            continue;
        }
        const s16 yaw = static_cast<s16>(offset + launched * (0x10000 / SHARDS_PER_FREEZARD));
        shard.owner = &actor;
        shard.pos = { actor.world.pos.x, actor.world.pos.y + SHARD_SPAWN_HEIGHT, actor.world.pos.z };
        shard.velocity = { Math_SinS(yaw) * SHARD_SPEED, SHARD_RISE, Math_CosS(yaw) * SHARD_SPEED };
        shard.life = SHARD_LIFE;
        launched++;
    }
}

static void SpawnIce(const Vec3f& pos, const Vec3f& velocity, f32 scale, s32 life) {
    Vec3f icePos = pos;
    Vec3f iceVelocity = velocity;
    Vec3f accel = { 0.0f, 0.0f, 0.0f };
    Color_RGBA8 prim = ICE_PRIM;
    Color_RGBA8 env = ICE_ENV;
    EffectSsEnIce_Spawn(gPlayState, &icePos, scale, &iceVelocity, &accel, &prim, &env, life);
}

static void EndShard(Shard& shard) {
    for (s32 i = 0; i < 3; i++) {
        const Vec3f burst = { Rand_CenteredFloat(4.0f), Rand_ZeroFloat(3.0f), Rand_CenteredFloat(4.0f) };
        SpawnIce(shard.pos, burst, 0.4f, 8);
    }
    shard.life = 0;
    shard.owner = nullptr;
}

// Each shard flies until it hits her, a wall or the floor, trailing ice, with a hitbox that hurts her on touch.
static void UpdateShards(Actor& freezard) {
    static ColliderCylinderInit sShardInit = {
        { COLTYPE_NONE, AT_ON | AT_TYPE_ENEMY, AC_NONE, OC1_NONE, OC2_NONE, COLSHAPE_CYLINDER },
        { ELEMTYPE_UNK0,
          { 0xFFCFFFFF, HIT_SPECIAL_EFFECT_NONE, SHARD_DAMAGE },
          { 0, 0, 0 },
          TOUCH_ON | TOUCH_SFX_NORMAL,
          BUMP_NONE,
          OCELEM_NONE },
        { SHARD_RADIUS, SHARD_HEIGHT, 0, { 0, 0, 0 } },
    };
    const Actor* player = &GET_PLAYER(gPlayState)->actor;
    for (size_t i = 0; i < sShards.size(); i++) {
        Shard& shard = sShards[i];
        ColliderCylinder& collider = sShardColliders[i];
        if ((shard.life <= 0) || (shard.owner != &freezard)) {
            continue;
        }
        if ((collider.base.atFlags & AT_HIT) && (collider.base.at == player)) {
            collider.base.atFlags &= ~AT_HIT;
            EndShard(shard);
            continue;
        }
        const Vec3f from = shard.pos;
        shard.pos.x += shard.velocity.x;
        shard.pos.y += shard.velocity.y;
        shard.pos.z += shard.velocity.z;
        shard.velocity.y += SHARD_GRAVITY;
        if ((--shard.life <= 0) || SurfaceBetween(from, shard.pos, &shard.pos, true)) {
            EndShard(shard);
            continue;
        }
        const Vec3f drift = { shard.velocity.x * 0.2f, shard.velocity.y * 0.2f, shard.velocity.z * 0.2f };
        if (shard.life & 1) {
            SpawnIce(shard.pos, drift, 0.7f, 4);
        }
        Collider_InitCylinder(gPlayState, &collider);
        Collider_SetCylinder(gPlayState, &collider, &freezard, &sShardInit);
        collider.dim.pos = { static_cast<s16>(shard.pos.x), static_cast<s16>(shard.pos.y - SHARD_HEIGHT / 2),
                             static_cast<s16>(shard.pos.z) };
        CollisionCheck_SetAT(gPlayState, &gPlayState->colChkCtx, &collider.base);
    }
}

[[nodiscard]] static bool IsShot(const Actor* attacker, std::initializer_list<s16> types) {
    return (attacker != nullptr) && (attacker->id == SamusBeam_GetActorId()) &&
           (std::find(types.begin(), types.end(), attacker->params) != types.end());
}

static void ReflectAsIce(const Vec3f& from) {
    const Player* player = GET_PLAYER(gPlayState);
    const Vec3f chest = { player->actor.world.pos.x, player->actor.world.pos.y + CHEST_HEIGHT,
                          player->actor.world.pos.z };
    SamusBeam_SpawnReflectedIce(from, chest);
}

// Only missiles and the Fire Beam (with the charged Fire Beam's Din's Fire blast) hurt it. Other hits ricochet, and
// Power Beam shots fly back at her as freezing ice. A shot its hard shell bounced is left to vanilla.
static void BeforeFreezardUpdate(void* actorPtr, bool* result) {
    EnFz& freezard = *static_cast<EnFz*>(actorPtr);
    ColliderCylinder& body = freezard.collider1;
    if (!*result || !(body.base.acFlags & AC_HIT) || (freezard.collider2.base.acFlags & AC_BOUNCED)) {
        return;
    }
    const Actor* attacker = body.base.ac;
    if (((attacker != nullptr) && (attacker->id == ACTOR_MAGIC_FIRE)) ||
        IsShot(attacker,
               { SAMUS_SHOT_MISSILE, SAMUS_SHOT_SUPER_MISSILE, SAMUS_SHOT_FIRE_BEAM, SAMUS_SHOT_CHARGED_FIRE_BEAM })) {
        return;
    }
    Vec3f hitPos = { static_cast<f32>(body.info.bumper.hitPos.x), static_cast<f32>(body.info.bumper.hitPos.y),
                     static_cast<f32>(body.info.bumper.hitPos.z) };
    body.base.acFlags &= ~AC_HIT;
    body.info.bumperFlags &= ~BUMP_HIT;
    freezard.actor.colChkInfo.damage = 0;
    freezard.actor.colChkInfo.damageEffect = 0;
    if (IsShot(attacker, { SAMUS_SHOT_POWER_BEAM, SAMUS_SHOT_CHARGED_BEAM })) {
        ReflectAsIce(hitPos);
    }
    EffectSsHitMark_SpawnFixedScale(gPlayState, EFFECT_HITMARK_METAL, &hitPos);
    if (!SamusAudio_Play(SamusSfx::DudShot)) {
        Audio_PlayActorSound2(&freezard.actor, NA_SE_IT_SHIELD_REFLECT_SW);
    }
}

static void AfterFreezardUpdate(void* actorPtr) {
    EnFz& freezard = *static_cast<EnFz*>(actorPtr);
    EnFzActionFunc& lastAction = sLastActions[&freezard.actor];
    if ((freezard.actionFunc == EnFz_Despawn) && (lastAction != EnFz_Despawn) && (lastAction != EnFz_Melt)) {
        Shatter(freezard);
    }
    lastAction = freezard.actionFunc;
    if (!freezard.isDespawning) {
        ExtendBreath(freezard);
        SlideTowardSamus(freezard);
    }
    UpdateShards(freezard.actor);
}

static void ForgetFreezard(void* actorPtr) {
    const Actor* actor = static_cast<const Actor*>(actorPtr);
    sLastActions.erase(actor);
    for (Shard& shard : sShards) {
        if (shard.owner == actor) {
            shard = {};
        }
    }
}

static void ForEachLiveFreezard(void (*visit)(EnFz&)) {
    if (gPlayState == nullptr) {
        return;
    }
    for (Actor* actor = gPlayState->actorCtx.actorLists[ACTORCAT_ENEMY].head; actor != nullptr; actor = actor->next) {
        if (actor->id == ACTOR_EN_FZ) {
            visit(*reinterpret_cast<EnFz*>(actor));
        }
    }
}

static void RegisterSamusFreezard() {
    const bool samus = CVAR_PLAYABLE_SAMUS_VALUE;
    const bool active = IsActive();
    sLastActions.clear();
    sShards = {};
    if (samus) {
        ForEachLiveFreezard([](EnFz& freezard) { SetShellBouncesBeams(freezard, false); });
    } else {
        ForEachLiveFreezard([](EnFz& freezard) { SetShellBouncesBeams(freezard, true); });
    }
    COND_ID_HOOK(OnActorInit, ACTOR_EN_FZ, samus,
                 [](void* actor) { SetShellBouncesBeams(*static_cast<EnFz*>(actor), false); });
    COND_ID_HOOK(ShouldActorUpdate, ACTOR_EN_FZ, active, BeforeFreezardUpdate);
    COND_ID_HOOK(OnActorUpdate, ACTOR_EN_FZ, active, AfterFreezardUpdate);
    COND_ID_HOOK(OnActorDestroy, ACTOR_EN_FZ, active, ForgetFreezard);
    COND_HOOK(OnSceneInit, active, [](int16_t) {
        sLastActions.clear();
        sShards = {};
    });
}

static RegisterShipInitFunc initFunc(RegisterSamusFreezard,
                                     { CVAR_PLAYABLE_SAMUS_NAME, CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_NAME });
