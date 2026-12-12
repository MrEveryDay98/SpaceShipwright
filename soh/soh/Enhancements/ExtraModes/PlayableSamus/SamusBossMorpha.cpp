#include <algorithm>
#include <cmath>

#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusAbilities.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusAudio.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ShipInit.hpp"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "overlays/actors/ovl_Boss_Mo/z_boss_mo.h"
#include "overlays/effects/ovl_Effect_Ss_HitMark/z_eff_ss_hitmark.h"
extern PlayState* gPlayState;
s32 BossMo_NearLand(Vec3f* pos, f32 margin);
}

// Its states, from z_boss_mo.c.
enum MorphaCoreAction : s16 {
    MORPHA_CORE_MOVE = 0,
    MORPHA_CORE_UNDERWATER = 2,
    MORPHA_CORE_ATTACK = 10,
};

enum MorphaTentAction : s16 {
    MORPHA_TENT_READY = 0,
    MORPHA_TENT_SWING = 1,
    MORPHA_TENT_SPAWN = 11,
    MORPHA_TENT_RETREAT = 101,
    MORPHA_TENT_DESPAWN = 102,
};

static constexpr s16 MORPHA_BATTLE = 0;

// Weapon hits bounce off the nucleus unless a grapple pulled it; then it takes this many, until it's back in the water
// or this many frames pass.
static constexpr s32 HITS_PER_PULL = 3;
static constexpr s16 PULL_WINDOW_FRAMES = 120;
static constexpr s16 PULL_GRACE_FRAMES = 15;
// Vanilla brings the second tentacle after three nucleus hits; here it comes after the first.
static constexpr u8 SECOND_TENTACLE_HITS = 1;
static constexpr u8 VANILLA_SECOND_TENTACLE_HITS = 3;
// The nucleus waits half as long in the open before raising a new tentacle.
static constexpr f32 CORE_MOVE_TIME_SCALE = 0.5f;
// Tentacles swing 1.5x faster and drift toward her twice as fast; their waits, rise and sinking run twice as fast.
static constexpr f32 EXTRA_SWING_RATE = 0.5f;
static constexpr f32 DRIFT_LAND_MARGIN = 40.0f;
static constexpr s16 SPAWN_FADE_FRAMES = 20;
static constexpr f32 DESPAWN_FADE_STEP = 5.0f;

struct CoreState {
    s16 action = -1;
    s16 pullFrames = 0;
    s32 pullHits = 0;
    bool pulled = false;
};

static CoreState sCoreState;

[[nodiscard]] static bool IsActive() {
    return CVAR_PLAYABLE_SAMUS_VALUE && CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_VALUE;
}

[[nodiscard]] static bool IsCore(const BossMo& morpha) {
    return morpha.actor.params != BOSSMO_TENTACLE;
}

[[nodiscard]] static const BossMo* FindCore() {
    for (Actor* actor = gPlayState->actorCtx.actorLists[ACTORCAT_BOSS].head; actor != nullptr; actor = actor->next) {
        if ((actor->id == ACTOR_BOSS_MO) && (actor->params != BOSSMO_TENTACLE)) {
            return reinterpret_cast<const BossMo*>(actor);
        }
    }
    return nullptr;
}

[[nodiscard]] static f32 WaterLevel() {
    return gPlayState->colCtx.colHeader->waterBoxes[0].ySurface;
}

static void ClosePull() {
    sCoreState.pulled = false;
    sCoreState.pullFrames = 0;
    sCoreState.pullHits = 0;
}

static void DeflectFromCore(BossMo& core) {
    ColliderInfo& info = core.coreCollider.info;
    Vec3f hitPos = { static_cast<f32>(info.bumper.hitPos.x), static_cast<f32>(info.bumper.hitPos.y),
                     static_cast<f32>(info.bumper.hitPos.z) };
    core.coreCollider.base.acFlags &= ~AC_HIT;
    info.bumperFlags &= ~BUMP_HIT;
    EffectSsHitMark_SpawnFixedScale(gPlayState, EFFECT_HITMARK_METAL, &hitPos);
    if (!SamusAudio_Play(SamusSfx::DudShot)) {
        Audio_PlayActorSound2(&core.actor, NA_SE_IT_SHIELD_REFLECT_SW);
    }
}

// Without the Grapple Beam the nucleus takes hits as in vanilla, so the randomizer's no-Hookshot trick still works.
static void BeforeCoreUpdate(BossMo& core) {
    ColliderCylinder& collider = core.coreCollider;
    if (!(collider.base.acFlags & AC_HIT) || (collider.info.acHitInfo == nullptr) || (core.csState != MORPHA_BATTLE)) {
        return;
    }
    const u32 dmgFlags = collider.info.acHitInfo->toucher.dmgFlags;
    const s16 action = core.work[MO_TENT_ACTION_STATE];
    if (dmgFlags & DMG_HOOKSHOT) {
        sCoreState.pulled = true;
        sCoreState.pullFrames = 0;
        sCoreState.pullHits = 0;
        return;
    }
    if ((CollisionCheck_GetSwordDamage(dmgFlags, gPlayState) == 0) || !SamusAbilities_Owns(SamusAbility::GrappleBeam)) {
        return;
    }
    if (!sCoreState.pulled) {
        DeflectFromCore(core);
        return;
    }
    // Its invincibility counts down once more before the hit lands.
    const bool damages =
        (action != MORPHA_CORE_UNDERWATER) && (action < MORPHA_CORE_ATTACK) && (core.work[MO_TENT_INVINC_TIMER] <= 1);
    if (damages && (++sCoreState.pullHits >= HITS_PER_PULL)) {
        ClosePull();
    }
}

static void BeforeMorphaUpdate(void* actorPtr, bool* result) {
    BossMo& morpha = *static_cast<BossMo*>(actorPtr);
    if (*result && IsCore(morpha)) {
        BeforeCoreUpdate(morpha);
    }
}

[[nodiscard]] static s16 Scaled(s16 frames, f32 scale) {
    return std::max<s16>(1, static_cast<s16>(std::ceil(frames * scale)));
}

static void UpdateCore(BossMo& core) {
    const s16 action = core.work[MO_TENT_ACTION_STATE];
    const bool entered = action != sCoreState.action;
    sCoreState.action = action;
    if (core.csState != MORPHA_BATTLE) {
        ClosePull();
        return;
    }

    if (sCoreState.pulled) {
        sCoreState.pullFrames++;
        const bool backInWater = (sCoreState.pullFrames > PULL_GRACE_FRAMES) && (core.actor.world.pos.y < WaterLevel());
        if (backInWater || (sCoreState.pullFrames >= PULL_WINDOW_FRAMES)) {
            ClosePull();
        }
    }
    if ((core.hitCount >= SECOND_TENTACLE_HITS) && (core.hitCount < VANILLA_SECOND_TENTACLE_HITS)) {
        core.hitCount = VANILLA_SECOND_TENTACLE_HITS;
    }
    if (entered && (action == MORPHA_CORE_MOVE) && (core.timers[0] > 1)) {
        core.timers[0] = Scaled(core.timers[0], CORE_MOVE_TIME_SCALE);
    }
}

static void HurryTimer(BossMo& tentacle) {
    if (tentacle.timers[0] > 1) {
        tentacle.timers[0]--;
    }
}

static void DriftTowardSamus(BossMo& tentacle) {
    Vec3f next = tentacle.actor.world.pos;
    next.x += Math_SinS(tentacle.actor.world.rot.y) * tentacle.actor.speedXZ;
    next.z += Math_CosS(tentacle.actor.world.rot.y) * tentacle.actor.speedXZ;
    if (!BossMo_NearLand(&next, DRIFT_LAND_MARGIN)) {
        tentacle.actor.world.pos.x = next.x;
        tentacle.actor.world.pos.z = next.z;
    }
}

static void UpdateTentacle(BossMo& tentacle) {
    const BossMo* core = FindCore();
    if ((core == nullptr) || (core->csState != MORPHA_BATTLE) || !tentacle.drawActor) {
        return;
    }
    switch (tentacle.work[MO_TENT_ACTION_STATE]) {
        case MORPHA_TENT_SPAWN:
            if (tentacle.timers[0] > SPAWN_FADE_FRAMES) {
                tentacle.timers[0]--;
            }
            break;
        case MORPHA_TENT_READY:
        case MORPHA_TENT_SWING:
            HurryTimer(tentacle);
            tentacle.xSwing += static_cast<s16>(tentacle.fwork[MO_TENT_SWING_RATE_X] * EXTRA_SWING_RATE);
            tentacle.zSwing += static_cast<s16>(tentacle.fwork[MO_TENT_SWING_RATE_Z] * EXTRA_SWING_RATE);
            DriftTowardSamus(tentacle);
            break;
        case MORPHA_TENT_RETREAT:
            // A tentacle that threw her keeps vanilla's timing, since its retreat hands the camera back.
            if (tentacle.csCamera == 0) {
                HurryTimer(tentacle);
            }
            break;
        case MORPHA_TENT_DESPAWN:
            HurryTimer(tentacle);
            Math_ApproachF(&tentacle.baseAlpha, 0.0f, 1.0f, DESPAWN_FADE_STEP);
            break;
        default:
            break;
    }
}

static void UpdateMorpha(void* actorPtr) {
    BossMo& morpha = *static_cast<BossMo*>(actorPtr);
    if (morpha.actor.update == nullptr) {
        return;
    }
    if (IsCore(morpha)) {
        UpdateCore(morpha);
    } else {
        UpdateTentacle(morpha);
    }
}

static void ResetCoreState() {
    sCoreState = {};
}

static void RegisterSamusBossMorpha() {
    const bool active = IsActive();
    ResetCoreState();
    COND_ID_HOOK(ShouldActorUpdate, ACTOR_BOSS_MO, active, BeforeMorphaUpdate);
    COND_ID_HOOK(OnActorUpdate, ACTOR_BOSS_MO, active, UpdateMorpha);
    COND_HOOK(OnSceneInit, active, [](int16_t) { ResetCoreState(); });
}

static RegisterShipInitFunc initFunc(RegisterSamusBossMorpha,
                                     { CVAR_PLAYABLE_SAMUS_NAME, CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_NAME });
