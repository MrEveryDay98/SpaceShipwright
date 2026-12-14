#include <cmath>

#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusAudio.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusEnemyBlast.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ShipInit.hpp"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "overlays/actors/ovl_En_Am/z_en_am.h"
#include "overlays/effects/ovl_Effect_Ss_HitMark/z_eff_ss_hitmark.h"
extern PlayState* gPlayState;
void EnAm_Sleep(EnAm* armos, PlayState* play);
void EnAm_Lunge(EnAm* armos, PlayState* play);
}

// Vanilla wakes only when touched or hit; it also wakes when she comes this close.
static constexpr f32 WAKE_DISTANCE = 300.0f;
static constexpr f32 WAKE_HEIGHT = 120.0f;
// Each hop carries it 1.5x as far in the same airtime, so its held mid-hop pose doesn't slide.
static constexpr f32 HOP_SPEED_SCALE = 1.5f;
// Vanilla only turns toward her on landing; it also steers in the air.
static constexpr s16 AIR_STEER_STEP = 0x300;
static constexpr f32 STEER_LOOKAHEAD = 60.0f;
static constexpr f32 WALL_TEST_HEIGHT = 20.0f;
// Vanilla's limit on hopping down below its home (EnAm_CanMove).
static constexpr f32 MAX_DROP_BELOW_HOME = 20.0f;
[[nodiscard]] static bool IsActive() {
    return CVAR_PLAYABLE_SAMUS_VALUE && CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_VALUE;
}

[[nodiscard]] static bool IsEnemyArmos(const EnAm& armos) {
    return armos.dyna.actor.params != ARMOS_STATUE;
}

// The stone block cylinder bounces slingshot hits, and every beam carries the slingshot flag, so beams never reached
// the body from any side. Without it they do, and the damage rules decide what the front turns away.
static void SetBlockBouncesBeams(EnAm& armos, bool bounces) {
    if (!IsEnemyArmos(armos)) {
        return;
    }
    u32& dmgFlags = armos.blockCollider.info.bumper.dmgFlags;
    dmgFlags = bounces ? (dmgFlags | DMG_SLINGSHOT) : (dmgFlags & ~DMG_SLINGSHOT);
}

// No wall in the way and no drop further below its home than vanilla allows.
[[nodiscard]] static bool PathClear(const Actor& actor, s16 yaw, f32 distance) {
    Vec3f from = actor.world.pos;
    from.y += WALL_TEST_HEIGHT;
    Vec3f to = { from.x + Math_SinS(yaw) * distance, from.y, from.z + Math_CosS(yaw) * distance };
    Vec3f hitPos;
    CollisionPoly* poly;
    s32 bgId;
    if (BgCheck_EntityLineTest1(&gPlayState->colCtx, &from, &to, &hitPos, &poly, true, false, false, true, &bgId)) {
        return false;
    }
    return BgCheck_EntityRaycastFloor5(gPlayState, &gPlayState->colCtx, &poly, &bgId, const_cast<Actor*>(&actor),
                                       &to) >= actor.home.pos.y - MAX_DROP_BELOW_HOME;
}

// A shot the damage rules turned away clears its hit, but the hurt cylinder, registered every frame, still names it.
[[nodiscard]] static bool ShouldWake(const EnAm& armos) {
    const Actor& actor = armos.dyna.actor;
    return (armos.hurtCollider.base.ac != nullptr) ||
           ((actor.xzDistToPlayer < WAKE_DISTANCE) && (fabsf(actor.yDistToPlayer) < WAKE_HEIGHT));
}

// Only blasts hurt it: bombs, missiles, power bombs and Armos death blasts. Everything else glances off.
static void ShrugOffHits(EnAm& armos) {
    ColliderCylinder& hurt = armos.hurtCollider;
    if (!(hurt.base.acFlags & AC_HIT)) {
        return;
    }
    const ColliderInfo* attacker = hurt.info.acHitInfo;
    if ((attacker != nullptr) && (attacker->toucher.dmgFlags & DMG_EXPLOSIVE)) {
        return;
    }
    Vec3f hitPos = { static_cast<f32>(hurt.info.bumper.hitPos.x), static_cast<f32>(hurt.info.bumper.hitPos.y),
                     static_cast<f32>(hurt.info.bumper.hitPos.z) };
    hurt.base.acFlags &= ~AC_HIT;
    hurt.info.bumperFlags &= ~BUMP_HIT;
    armos.dyna.actor.colChkInfo.damage = 0;
    armos.dyna.actor.colChkInfo.damageEffect = 0;
    EffectSsHitMark_SpawnFixedScale(gPlayState, EFFECT_HITMARK_METAL, &hitPos);
    if (!SamusAudio_Play(SamusSfx::DudShot)) {
        Audio_PlayActorSound2(&armos.dyna.actor, NA_SE_IT_SHIELD_REFLECT_SW);
    }
}

static void BeforeArmosUpdate(void* actorPtr, bool* result) {
    EnAm& armos = *static_cast<EnAm*>(actorPtr);
    if (!*result || !IsEnemyArmos(armos)) {
        return;
    }
    if ((armos.actionFunc == EnAm_Sleep) && ShouldWake(armos)) {
        armos.unk_258 = 1;
    }
    ShrugOffHits(armos);
}

static void UpdateHop(EnAm& armos) {
    Actor& actor = armos.dyna.actor;
    if (!(actor.bgCheckFlags & 8)) {
        s16 yaw = actor.world.rot.y;
        Math_ScaledStepToS(&yaw, actor.yawTowardsPlayer, AIR_STEER_STEP);
        if ((actor.speedXZ <= 0.0f) || PathClear(actor, yaw, STEER_LOOKAHEAD)) {
            actor.world.rot.y = yaw;
            actor.shape.rot.y = yaw;
        }
    }
    const f32 extra = actor.speedXZ * (HOP_SPEED_SCALE - 1.0f);
    if ((extra > 0.0f) && PathClear(actor, actor.world.rot.y, extra)) {
        actor.world.pos.x += Math_SinS(actor.world.rot.y) * extra;
        actor.world.pos.z += Math_CosS(actor.world.rot.y) * extra;
    }
}

// Lunging hops (not the death throes) are airborne from their take-off frame until landing clears unk_264.
static void AfterArmosUpdate(void* actorPtr) {
    EnAm& armos = *static_cast<EnAm*>(actorPtr);
    if (IsEnemyArmos(armos) && (armos.actionFunc == EnAm_Lunge) && (armos.deathTimer == 0) && (armos.unk_264 != 0)) {
        UpdateHop(armos);
    }
}

static void RegisterSamusArmos() {
    const bool samus = CVAR_PLAYABLE_SAMUS_VALUE;
    const bool active = IsActive();
    if (gPlayState != nullptr) {
        for (Actor* actor = gPlayState->actorCtx.actorLists[ACTORCAT_ENEMY].head; actor != nullptr;
             actor = actor->next) {
            if (actor->id == ACTOR_EN_AM) {
                SetBlockBouncesBeams(*reinterpret_cast<EnAm*>(actor), !samus);
            }
        }
    }
    COND_ID_HOOK(OnActorInit, ACTOR_EN_AM, samus,
                 [](void* actor) { SetBlockBouncesBeams(*static_cast<EnAm*>(actor), false); });
    COND_ID_HOOK(ShouldActorUpdate, ACTOR_EN_AM, active, BeforeArmosUpdate);
    COND_ID_HOOK(OnActorUpdate, ACTOR_EN_AM, active, AfterArmosUpdate);
    COND_VB_SHOULD(VB_SPAWN_ARMOS_DEATH_BOMB, active, {
        // Replaces vanilla's bomb (half a heart, out to about 80): six hearts out to 180.
        SamusEnemyBlast_Spawn(gPlayState, va_arg(args, EnAm*)->dyna.actor.world.pos, SamusEnemyBlastKind::Armos);
        *should = false;
    });
}

static RegisterShipInitFunc initFunc(RegisterSamusArmos,
                                     { CVAR_PLAYABLE_SAMUS_NAME, CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_NAME });
