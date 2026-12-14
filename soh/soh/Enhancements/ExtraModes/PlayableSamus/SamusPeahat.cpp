#include <algorithm>
#include <bit>
#include <optional>
#include <unordered_map>

#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/cvar_prefixes.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusAudio.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusBeam.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusDamageRules.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ShipInit.hpp"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "overlays/actors/ovl_En_Peehat/z_en_peehat.h"
#include "overlays/effects/ovl_Effect_Ss_HitMark/z_eff_ss_hitmark.h"
extern PlayState* gPlayState;
}

// Its states, from z_en_peehat.c.
enum PeahatState : s32 {
    PEAHAT_DYING = 0,
    PEAHAT_EXPLODE = 1,
    PEAHAT_LANDING = 10,
    PEAHAT_STUNNED = 13,
    PEAHAT_SEEK_PLAYER = 14,
};

// While its blades spin at least this fast, uncharged shots glance off it; vanilla spins them at 4000.
static constexpr s16 BLADE_GUARD_SPEED = 3000;
// Vanilla's ranges: to rise (grounded), to chase from home (grounded) and to spawn larvae (flying).
static constexpr f32 GROUNDED_RISE_RANGE = 740.0f;
static constexpr f32 GROUNDED_CHASE_RANGE = 1200.0f;
static constexpr f32 FLYING_LARVA_RANGE = 1400.0f;
static constexpr f32 RANGE_SCALE = 2.0f;
// It lands to rest after chasing this long (vanilla 400 to 600 frames), and rests at least this long (vanilla 40).
static constexpr s16 CHASE_FRAMES = 200;
static constexpr s16 REST_FRAMES = 60;
// Larvae fly and turn twice as fast, and veer off half as long after striking her.
static constexpr f32 LARVA_SPEED_SCALE = 2.0f;
static constexpr s16 LARVA_TURN_STEP = 2 * 830;
static constexpr s16 VANILLA_VEER_FRAMES = 40;
static constexpr s16 LARVA_VEER_FRAMES = 20;
// A swarm's larvae fan out up to this far off straight at her, closing in from either side as they near her.
static constexpr u8 SWARM_SIZE = 3;
static constexpr s16 SWARM_FAN_YAW = 0x2000;
static constexpr f32 SWARM_CLOSE_DISTANCE = 80.0f;
static constexpr f32 SWARM_FAR_DISTANCE = 400.0f;
static constexpr s32 EXPLOSIVE_DAMAGE_INDEX = 3;

struct PeahatGuard {
    bool guarded = false;
    s32 lastState = -1;
};

namespace {

struct LarvaState {
    std::optional<u8> slot;
    s16 yawBeforeUpdate = 0;
};

} // namespace

static std::unordered_map<const Actor*, PeahatGuard> sPeahats;
static std::unordered_map<const Actor*, LarvaState> sLarvae;

[[nodiscard]] static bool IsActive() {
    return CVAR_PLAYABLE_SAMUS_VALUE && CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_VALUE;
}

// Vanilla's day behavior, which Enemy Randomizer keeps at night; at night a grounded one stays buried.
[[nodiscard]] static bool IsAwake() {
    return IS_DAY || CVarGetInteger(CVAR_ENHANCEMENT("RandomizedEnemies"), 0);
}

static void ApplyRanges(EnPeehat& peahat, bool active) {
    const f32 scale = active ? RANGE_SCALE : 1.0f;
    if (peahat.actor.params == PEAHAT_TYPE_GROUNDED) {
        peahat.xzDistToRise = GROUNDED_RISE_RANGE * scale;
        peahat.xzDistMax = GROUNDED_CHASE_RANGE * scale;
    } else if (peahat.actor.params == PEAHAT_TYPE_FLYING) {
        peahat.xzDistMax = FLYING_LARVA_RANGE * scale;
    }
}

// The spinning blades cover its root and body, which then bounce every hit; the hits are sorted before its update.
static void SetGuarded(EnPeehat& peahat, bool guarded) {
    ColliderInfo& rootInfo = peahat.colJntSph.elements[0].info;
    if (guarded) {
        peahat.colJntSph.base.acFlags |= AC_HARD;
        peahat.colCylinder.base.acFlags |= AC_HARD;
        rootInfo.bumperFlags |= BUMP_NO_HITMARK;
        peahat.colCylinder.info.bumperFlags |= BUMP_NO_HITMARK;
    } else {
        peahat.colJntSph.base.acFlags &= ~AC_HARD;
        peahat.colCylinder.base.acFlags &= ~AC_HARD;
        rootInfo.bumperFlags &= ~BUMP_NO_HITMARK;
        peahat.colCylinder.info.bumperFlags &= ~BUMP_NO_HITMARK;
    }
}

[[nodiscard]] static bool BladesGuard(const EnPeehat& peahat) {
    return (peahat.actor.colChkInfo.health > 0) && (peahat.bladeRotVel >= BLADE_GUARD_SPEED) &&
           (peahat.state != PEAHAT_DYING) && (peahat.state != PEAHAT_EXPLODE) && (peahat.state != PEAHAT_STUNNED);
}

[[nodiscard]] static bool IsHit(const Collider& collider, const ColliderInfo& info) {
    return (collider.acFlags & AC_HIT) && (info.bumperFlags & BUMP_HIT) && (info.acHitInfo != nullptr);
}

[[nodiscard]] static Vec3f HitPos(const ColliderInfo& info) {
    return { static_cast<f32>(info.bumper.hitPos.x), static_cast<f32>(info.bumper.hitPos.y),
             static_cast<f32>(info.bumper.hitPos.z) };
}

static void ClearHit(Collider& collider, ColliderInfo& info) {
    collider.acFlags &= ~(AC_HIT | AC_BOUNCED);
    info.bumperFlags &= ~BUMP_HIT;
}

// The damage table entry the hit would have dealt on an unarmored hurtbox; a super missile deals four explosions.
static void SetTableDamage(Actor& actor, const ColliderInfo& hurtboxInfo) {
    const DamageTable* table = actor.colChkInfo.damageTable;
    const u32 dmgFlags = hurtboxInfo.acHitInfo->toucher.dmgFlags;
    if ((table == nullptr) || (dmgFlags == 0)) {
        return;
    }
    const bool superMissile = SamusDamageRules_GetWeapon(hurtboxInfo.acHit) == SamusWeapon::SuperMissile;
    const s32 index = superMissile ? EXPLOSIVE_DAMAGE_INDEX : (31 - std::countl_zero(dmgFlags));
    const u8 entry = table->table[index];
    const s32 damage = (entry & 0xF) * (superMissile ? SAMUS_SUPER_MISSILE_DAMAGE_MULTIPLIER : 1);
    actor.colChkInfo.damage = static_cast<u8>(std::min(damage, 0xFF));
    actor.colChkInfo.damageEffect = entry >> 4;
}

// Moves a hit onto the root, the only hurtbox its own update takes damage through.
static void LandOnRoot(EnPeehat& peahat, Collider& from, ColliderInfo& fromInfo) {
    ColliderJntSph& root = peahat.colJntSph;
    ColliderInfo& rootInfo = root.elements[0].info;
    if (&fromInfo != &rootInfo) {
        rootInfo.acHit = fromInfo.acHit;
        rootInfo.acHitInfo = fromInfo.acHitInfo;
        rootInfo.bumper.hitPos = fromInfo.bumper.hitPos;
        rootInfo.bumperFlags |= BUMP_HIT;
        root.base.ac = from.ac;
        root.base.acFlags |= AC_HIT;
        ClearHit(from, fromInfo);
    }
    root.base.acFlags &= ~AC_BOUNCED;
}

static void Ricochet(Actor& actor, Vec3f hitPos) {
    EffectSsHitMark_SpawnFixedScale(gPlayState, EFFECT_HITMARK_METAL, &hitPos);
    if (!SamusAudio_Play(SamusSfx::DudShot)) {
        Audio_PlayActorSound2(&actor, NA_SE_IT_SHIELD_REFLECT_SW);
    }
}

// Uncharged shots glance off the spinning blades, and off its root and body while they spin. Charged shots, missiles,
// bombs and anything that isn't her beam get through to the root. Once the blades slow, shots on its body (which
// vanilla ignores by day) reach the root too.
static void SortHits(EnPeehat& peahat, bool guarded) {
    Actor& actor = peahat.actor;
    ColliderJntSph& root = peahat.colJntSph;
    ColliderInfo& rootInfo = root.elements[0].info;
    ColliderCylinder& body = peahat.colCylinder;
    ColliderQuad& blades = peahat.colliderQuad;
    const bool flashing = (actor.colorFilterTimer != 0) && (actor.colorFilterParams & 0x4000);
    std::optional<Vec3f> ricochetPos;
    Collider* through = nullptr;
    ColliderInfo* throughInfo = nullptr;
    bool armoredThrough = false;

    const auto sortCovered = [&](Collider& collider, ColliderInfo& info, bool canLand) {
        if (!IsHit(collider, info)) {
            return;
        }
        if (guarded) {
            if (SamusDamageRules_GetWeapon(info.acHit) == SamusWeapon::Beam) {
                ricochetPos = HitPos(info);
                ClearHit(collider, info);
            } else if ((through == nullptr) && canLand) {
                through = &collider;
                throughInfo = &info;
                armoredThrough = true;
            }
        } else if ((&collider == &body.base) && (through == nullptr) && canLand && !(root.base.acFlags & AC_HIT) &&
                   IsAwake()) {
            through = &collider;
            throughInfo = &info;
        }
    };
    sortCovered(root.base, rootInfo, true);
    sortCovered(body.base, body.info, !flashing);

    if ((blades.base.acFlags & AC_BOUNCED) && IsHit(blades.base, blades.info)) {
        const std::optional<SamusWeapon> weapon = SamusDamageRules_GetWeapon(blades.info.acHit);
        if (weapon == SamusWeapon::Beam) {
            ricochetPos = HitPos(blades.info);
        } else if (weapon.has_value() && (through == nullptr) && !flashing) {
            through = &blades.base;
            throughInfo = &blades.info;
            armoredThrough = true;
        }
    }

    if (through != nullptr) {
        LandOnRoot(peahat, *through, *throughInfo);
        blades.base.acFlags &= ~AC_BOUNCED;
        body.base.acFlags &= ~AC_BOUNCED;
        if (armoredThrough) {
            SetTableDamage(actor, rootInfo);
            Vec3f hitPos = HitPos(rootInfo);
            EffectSsHitMark_SpawnFixedScale(gPlayState, EFFECT_HITMARK_WHITE, &hitPos);
        }
    } else if (ricochetPos.has_value()) {
        actor.colChkInfo.damage = 0;
        actor.colChkInfo.damageEffect = 0;
    }
    if (ricochetPos.has_value()) {
        Ricochet(actor, *ricochetPos);
    }
}

static void BeforePeahatUpdate(void* actorPtr, bool* result) {
    EnPeehat& peahat = *static_cast<EnPeehat*>(actorPtr);
    if (!*result) {
        return;
    }
    if (peahat.actor.params == PEAHAT_TYPE_LARVA) {
        sLarvae[&peahat.actor].yawBeforeUpdate = peahat.actor.world.rot.y;
    } else if (peahat.actor.params == PEAHAT_TYPE_GROUNDED) {
        SortHits(peahat, sPeahats[&peahat.actor].guarded);
    }
}

// Shorter chases and longer rests give her a window to shoot it while its blades are still.
static void UpdateGrounded(EnPeehat& peahat) {
    PeahatGuard& guard = sPeahats[&peahat.actor];
    peahat.seekPlayerTimer = std::min(peahat.seekPlayerTimer, CHASE_FRAMES);
    if ((peahat.state == PEAHAT_LANDING) && (guard.lastState != PEAHAT_LANDING)) {
        peahat.riseDelayTimer = std::max(peahat.riseDelayTimer, REST_FRAMES);
    }
    guard.lastState = peahat.state;
    guard.guarded = (peahat.actor.update != nullptr) && BladesGuard(peahat);
    SetGuarded(peahat, guard.guarded);
}

// Its place in the swarm: one comes straight in and the others from either side.
[[nodiscard]] static u8 TakeSwarmSlot(const Actor& larva) {
    u8 taken = 0;
    for (const auto& [other, state] : sLarvae) {
        if ((other != &larva) && (other->parent == larva.parent) && state.slot.has_value()) {
            taken++;
        }
    }
    return taken % SWARM_SIZE;
}

static void UpdateLarva(EnPeehat& larva) {
    Actor& actor = larva.actor;
    if ((actor.update == nullptr) || (larva.state != PEAHAT_SEEK_PLAYER)) {
        return;
    }
    LarvaState& state = sLarvae[&actor];
    if (!state.slot.has_value()) {
        state.slot = TakeSwarmSlot(actor);
    }
    if (larva.unk_2D4 == VANILLA_VEER_FRAMES) {
        larva.unk_2D4 = LARVA_VEER_FRAMES;
    }
    if (larva.unk_2D4 == 0) {
        const f32 fan = std::clamp(
            (actor.xzDistToPlayer - SWARM_CLOSE_DISTANCE) / (SWARM_FAR_DISTANCE - SWARM_CLOSE_DISTANCE), 0.0f, 1.0f);
        const s16 side = (*state.slot == 0) ? 0 : ((*state.slot == 1) ? 1 : -1);
        const s16 target = actor.yawTowardsPlayer + static_cast<s16>(side * SWARM_FAN_YAW * fan);
        actor.world.rot.y = state.yawBeforeUpdate;
        Math_SmoothStepToS(&actor.world.rot.y, target, 1, LARVA_TURN_STEP, 0);
    }
    actor.speedXZ = std::min(actor.speedXZ * LARVA_SPEED_SCALE, actor.xzDistToPlayer + 0.0005f);
}

static void UpdatePeahat(void* actorPtr) {
    EnPeehat& peahat = *static_cast<EnPeehat*>(actorPtr);
    if (peahat.actor.params == PEAHAT_TYPE_LARVA) {
        UpdateLarva(peahat);
    } else if (peahat.actor.params == PEAHAT_TYPE_GROUNDED) {
        UpdateGrounded(peahat);
    }
}

static void ForgetPeahat(void* actor) {
    sPeahats.erase(static_cast<const Actor*>(actor));
    sLarvae.erase(static_cast<const Actor*>(actor));
}

// Peahats already in the scene take or lose the changes at once.
static void ApplyToLivePeahats(bool active) {
    if (gPlayState == nullptr) {
        return;
    }
    for (Actor* actor = gPlayState->actorCtx.actorLists[ACTORCAT_ENEMY].head; actor != nullptr; actor = actor->next) {
        if (actor->id != ACTOR_EN_PEEHAT) {
            continue;
        }
        EnPeehat& peahat = *reinterpret_cast<EnPeehat*>(actor);
        ApplyRanges(peahat, active);
        if (peahat.actor.params != PEAHAT_TYPE_LARVA) {
            SetGuarded(peahat, false);
        }
    }
}

static void RegisterSamusPeahat() {
    const bool active = IsActive();
    sPeahats.clear();
    sLarvae.clear();
    ApplyToLivePeahats(active);
    COND_ID_HOOK(OnActorInit, ACTOR_EN_PEEHAT, active,
                 [](void* actor) { ApplyRanges(*static_cast<EnPeehat*>(actor), true); });
    COND_ID_HOOK(ShouldActorUpdate, ACTOR_EN_PEEHAT, active, BeforePeahatUpdate);
    COND_ID_HOOK(OnActorUpdate, ACTOR_EN_PEEHAT, active, UpdatePeahat);
    COND_ID_HOOK(OnActorDestroy, ACTOR_EN_PEEHAT, active, ForgetPeahat);
    COND_HOOK(OnSceneInit, active, [](int16_t) {
        sPeahats.clear();
        sLarvae.clear();
    });
}

static RegisterShipInitFunc initFunc(RegisterSamusPeahat,
                                     { CVAR_PLAYABLE_SAMUS_NAME, CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_NAME });
