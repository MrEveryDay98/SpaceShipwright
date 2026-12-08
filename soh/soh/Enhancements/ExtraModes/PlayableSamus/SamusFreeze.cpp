#include <algorithm>
#include <vector>

#include <libultraship/bridge/consolevariablebridge.h>
#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusAudio.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusFreeze.h"
#include "soh/Enhancements/game-interactor/GameInteractor_Hooks.h"
#include "soh/ShipInit.hpp"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
extern PlayState* gPlayState;
}

static constexpr s16 FREEZE_FRAMES = 100;
static constexpr s16 THAW_FADE_FRAMES = 10;
static constexpr s16 MAX_PENDING_FRAMES = 30;
static constexpr s32 ICE_SHARDS = 8;
static constexpr s32 SHATTER_SHARDS = 14;
static constexpr f32 SHARD_SPREAD = 36.0f;

namespace {

struct FrozenEnemy {
    Actor* actor;
    std::vector<Collider*> hurtboxes;
};

struct HurtboxRecord {
    Collider* collider;
    Actor* actor;
};

struct PendingFreeze {
    Actor* actor;
    s16 framesLeft;
};

} // namespace

static std::vector<FrozenEnemy> sFrozen;
static std::vector<PendingFreeze> sPending;
// The enemy hurtboxes the next collision check uses; that check clears its list before the player's update.
static std::vector<HurtboxRecord> sCheckedHurtboxes;

[[nodiscard]] static bool HasBlueFilter(const Actor& actor) {
    return (actor.colorFilterTimer != 0) && !(actor.colorFilterParams & 0xC000);
}

[[nodiscard]] static FrozenEnemy* FindFrozen(const Actor& actor) {
    auto entry = std::find_if(sFrozen.begin(), sFrozen.end(), [&](const FrozenEnemy& e) { return e.actor == &actor; });
    return (entry != sFrozen.end()) ? &*entry : nullptr;
}

[[nodiscard]] static bool IsPending(const Actor& actor) {
    return std::any_of(sPending.begin(), sPending.end(), [&](const PendingFreeze& p) { return p.actor == &actor; });
}

// Shattering kills the enemy outright, so enemies whose defeat or grab does more than that are left alone.
[[nodiscard]] static bool HasSpecialDefeat(const Actor& actor) {
    switch (actor.id) {
        case ACTOR_EN_BA:
        case ACTOR_EN_BIGOKUTA:
        case ACTOR_EN_DH:
        case ACTOR_EN_DHA:
        case ACTOR_EN_FD:
        case ACTOR_EN_FW:
        case ACTOR_EN_GELDB:
        case ACTOR_EN_GOMA:
        case ACTOR_EN_IK:
        case ACTOR_EN_PO_FIELD:
        case ACTOR_EN_PO_SISTERS:
        case ACTOR_EN_RR:
        case ACTOR_EN_TORCH2:
        case ACTOR_EN_WALLMAS:
        case ACTOR_EN_ZF:
            return true;
        case ACTOR_EN_SW:
            return ((actor.params & 0xE000) >> 0xD) != 0;
        default:
            return false;
    }
}

// Enemies that freeze from Ice Arrows turn blue in their own update, which runs before the beam sees its hit.
[[nodiscard]] static bool CanFreeze(const Actor& actor) {
    return (actor.category == ACTORCAT_ENEMY) && (actor.id < ACTOR_ID_MAX) && (actor.update != nullptr) &&
           (actor.colChkInfo.health > 0) && !HasBlueFilter(actor) && !HasSpecialDefeat(actor);
}

// A frozen actor doesn't update, so its hurtboxes are re-registered for it to stay shootable.
[[nodiscard]] static std::vector<Collider*> CollectHurtboxes(const Actor& actor, PlayState* play) {
    std::vector<Collider*> hurtboxes;
    for (s32 i = 0; i < play->colChkCtx.colACCount; i++) {
        if (play->colChkCtx.colAC[i]->actor == &actor) {
            hurtboxes.push_back(play->colChkCtx.colAC[i]);
        }
    }
    return hurtboxes;
}

static void SpawnShards(Actor& actor, PlayState* play) {
    const f32 height = std::max(actor.focus.pos.y - actor.world.pos.y, 10.0f);
    for (s32 i = 0; i < ICE_SHARDS; i++) {
        Vec3f pos = { actor.focus.pos.x + Rand_CenteredFloat(SHARD_SPREAD),
                      actor.world.pos.y + Rand_ZeroOne() * height * 1.2f,
                      actor.focus.pos.z + Rand_CenteredFloat(SHARD_SPREAD) };
        EffectSsEnIce_SpawnFlyingVec3f(play, &actor, &pos, 150, 150, 150, 250, 235, 245, 255,
                                       1.2f + Rand_ZeroOne() * 0.6f);
    }
}

static void Freeze(Actor& actor, PlayState* play, std::vector<Collider*> hurtboxes) {
    for (Collider* hurtbox : hurtboxes) {
        hurtbox->acFlags &= ~(AC_HIT | AC_BOUNCED);
    }
    sFrozen.push_back({ &actor, std::move(hurtboxes) });
    actor.freezeTimer = FREEZE_FRAMES;
    Actor_SetColorFilter(&actor, 0, 120, 0, THAW_FADE_FRAMES);
    SpawnShards(actor, play);
    if (!SamusAudio_Play(SamusSfx::EnemyFrozen)) {
        Audio_PlayActorSound2(&actor, NA_SE_EV_ICE_FREEZE);
    }
}

static void Shatter(Actor& actor, PlayState* play) {
    static Color_RGBA8 shardPrimColor = { 155, 255, 255, 255 };
    static Color_RGBA8 shardEnvColor = { 200, 200, 200, 255 };
    Vec3f zero = { 0.0f, 0.0f, 0.0f };

    for (s32 i = 0; i < SHATTER_SHARDS; i++) {
        Vec3f pos = { actor.focus.pos.x + Rand_CenteredFloat(SHARD_SPREAD),
                      actor.focus.pos.y + Rand_CenteredFloat(SHARD_SPREAD),
                      actor.focus.pos.z + Rand_CenteredFloat(SHARD_SPREAD) };
        Vec3f velocity = { Rand_CenteredFloat(12.0f), Rand_ZeroFloat(10.0f) + 3.0f, Rand_CenteredFloat(12.0f) };
        Vec3f accel = { 0.0f, -1.0f, 0.0f };
        EffectSsEnIce_Spawn(play, &pos, Rand_CenteredFloat(0.3f) + 0.7f, &velocity, &accel, &shardPrimColor,
                            &shardEnvColor, static_cast<s32>(Rand_CenteredFloat(6.0f)) + 16);
    }
    EffectSsDeadDb_Spawn(play, &actor.focus.pos, &zero, &zero, 120, 7, 255, 255, 255, 255, 0, 255, 120, 1, 9, 1);
    Enemy_StartFinishingBlow(play, &actor);
    if (!SamusAudio_Play(SamusSfx::EnemyKilled)) {
        SoundSource_PlaySfxAtFixedWorldPos(play, &actor.world.pos, 20, NA_SE_EV_ICE_BROKEN);
    }
    Item_DropCollectibleRandom(play, &actor, &actor.world.pos, 0x00);
    GameInteractor_ExecuteOnEnemyDefeat(&actor);
    Actor_Kill(&actor);
}

bool SamusFreeze_IsFrozen(const Actor& actor) {
    return FindFrozen(actor) != nullptr;
}

void SamusFreeze_FreezeBeforeReaction(Actor& target, PlayState* play) {
    if ((FindFrozen(target) != nullptr) || !CanFreeze(target)) {
        return;
    }
    std::vector<Collider*> hurtboxes;
    for (const HurtboxRecord& record : sCheckedHurtboxes) {
        if (record.actor == &target) {
            hurtboxes.push_back(record.collider);
        }
    }
    if (hurtboxes.empty()) {
        return;
    }
    std::erase_if(sPending, [&](const PendingFreeze& p) { return p.actor == &target; });
    target.colChkInfo.damage = 0;
    target.colChkInfo.damageEffect = 0;
    Freeze(target, play, std::move(hurtboxes));
}

static void RecordCheckedHurtboxes() {
    sCheckedHurtboxes.clear();
    const CollisionCheckContext& ctx = gPlayState->colChkCtx;
    for (s32 i = 0; i < ctx.colACCount; i++) {
        Actor* actor = ctx.colAC[i]->actor;
        if ((actor != nullptr) && (actor->category == ACTORCAT_ENEMY)) {
            sCheckedHurtboxes.push_back({ ctx.colAC[i], actor });
        }
    }
}

void SamusFreeze_TryFreeze(Actor& target, PlayState* play) {
    if (FindFrozen(target) != nullptr) {
        target.freezeTimer = FREEZE_FRAMES;
        return;
    }
    if (!CanFreeze(target) || IsPending(target)) {
        return;
    }

    std::vector<Collider*> hurtboxes = CollectHurtboxes(target, play);
    if (hurtboxes.empty()) {
        sPending.push_back({ &target, MAX_PENDING_FRAMES });
        return;
    }
    Freeze(target, play, std::move(hurtboxes));
}

// An enemy hit while it's recoiling may not have registered a hurtbox yet; it freezes once it does.
static void FreezePendingAfterUpdate(void* actorPtr) {
    if (sPending.empty()) {
        return;
    }
    std::erase_if(sPending, [actorPtr](PendingFreeze& pending) {
        if (pending.actor != actorPtr) {
            return false;
        }
        Actor& actor = *pending.actor;
        if (actor.colChkInfo.health == 0) {
            return true;
        }
        std::vector<Collider*> hurtboxes = CollectHurtboxes(actor, gPlayState);
        if (!hurtboxes.empty() || (--pending.framesLeft <= 0)) {
            Freeze(actor, gPlayState, std::move(hurtboxes));
            return true;
        }
        return false;
    });
}

// Hits on a frozen enemy deal their damage through its damage table without thawing it; at zero health it shatters.
[[nodiscard]] static bool TakeHit(Actor& actor, PlayState* play) {
    if (actor.colChkInfo.damage == 0) {
        if (!SamusAudio_Play(SamusSfx::DudShot)) {
            Audio_PlayActorSound2(&actor, NA_SE_IT_SHIELD_REFLECT_SW);
        }
        return false;
    }
    const bool dead = Actor_ApplyDamage(&actor) == 0;
    actor.colChkInfo.damage = 0;
    actor.colChkInfo.damageEffect = 0;
    if (dead) {
        Shatter(actor, play);
        return true;
    }
    return false;
}

void SamusFreeze_UpdateFrozenEnemies(PlayState* play) {
    std::erase_if(sFrozen, [play](FrozenEnemy& frozen) {
        Actor& actor = *frozen.actor;
        if (actor.freezeTimer == 0) {
            return true;
        }
        const bool hit = std::any_of(frozen.hurtboxes.begin(), frozen.hurtboxes.end(),
                                     [](const Collider* c) { return (c->acFlags & AC_HIT) != 0; });
        if (hit && TakeHit(actor, play)) {
            return true;
        }
        for (Collider* hurtbox : frozen.hurtboxes) {
            CollisionCheck_SetAC(play, &play->colChkCtx, hurtbox);
        }
        return false;
    });
}

static void ForgetActor(void* actor) {
    std::erase_if(sFrozen, [actor](const FrozenEnemy& frozen) { return frozen.actor == actor; });
    std::erase_if(sPending, [actor](const PendingFreeze& pending) { return pending.actor == actor; });
    std::erase_if(sCheckedHurtboxes, [actor](const HurtboxRecord& record) { return record.actor == actor; });
}

static void RegisterSamusFreeze() {
    sFrozen.clear();
    sPending.clear();
    sCheckedHurtboxes.clear();
    COND_HOOK(OnPlayDrawBegin, CVAR_PLAYABLE_SAMUS_VALUE, RecordCheckedHurtboxes);
    COND_HOOK(OnActorUpdate, CVAR_PLAYABLE_SAMUS_VALUE, FreezePendingAfterUpdate);
    COND_HOOK(OnActorDestroy, CVAR_PLAYABLE_SAMUS_VALUE, ForgetActor);
    COND_HOOK(OnSceneInit, CVAR_PLAYABLE_SAMUS_VALUE, [](int16_t) {
        sFrozen.clear();
        sPending.clear();
        sCheckedHurtboxes.clear();
    });
}

static RegisterShipInitFunc initFunc(RegisterSamusFreeze, { CVAR_PLAYABLE_SAMUS_NAME });
