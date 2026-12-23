#include <algorithm>
#include <bit>
#include <optional>
#include <span>
#include <unordered_map>
#include <vector>

#include <libultraship/bridge/consolevariablebridge.h>
#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusAudio.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusBeam.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusColliders.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusDamageRules.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusFreeze.h"
#include "soh/Enhancements/game-interactor/GameInteractor_Hooks.h"
#include "soh/ShipInit.hpp"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "overlays/actors/ovl_En_Peehat/z_en_peehat.h"
extern PlayState* gPlayState;
}

static constexpr s16 FREEZE_FRAMES = 100;
static constexpr s16 HEAVY_FREEZE_FRAMES = 50;
static constexpr s16 THAW_FADE_FRAMES = 10;
static constexpr s16 MAX_PENDING_FRAMES = 30;
static constexpr s32 ICE_SHARDS = 8;
static constexpr s32 SHATTER_SHARDS = 14;
static constexpr f32 SHARD_SPREAD = 36.0f;
// Ice hits that don't freeze yet wear off one at a time, this long after the last one.
static constexpr u32 BUILD_UP_DECAY_FRAMES = 40;
static constexpr u32 FROST_INTERVAL_FRAMES = 6;
static constexpr u8 CHARGED_ICE_HITS = 2;
static constexpr u8 SMALL_MAX_HEALTH = 4;
static constexpr u8 MEDIUM_MAX_HEALTH = 12;
static constexpr size_t ICE_ARROW_ENTRY = std::countr_zero(static_cast<u32>(DMG_ARROW_ICE));
static constexpr size_t MASTER_SLASH_ENTRY = std::countr_zero(static_cast<u32>(DMG_SLASH_MASTER));
static constexpr s16 CLUB_MOBLIN = 0;

namespace {

struct FrozenEnemy {
    Actor* actor;
    std::vector<Collider*> hurtboxes;
};

namespace {

struct HurtboxRecord {
    Collider* collider;
    Actor* actor;
};

} // namespace

struct PendingFreeze {
    Actor* actor;
    s16 framesLeft;
};

struct FreezeBuildUp {
    u8 hits = 0;
    u32 lastHitFrame = 0;
    u32 lastChangeFrame = 0;
};

enum class BuildUpResult : u8 {
    // A second hit in the same frame, which doesn't count.
    Repeat,
    Building,
    Frozen,
};

enum class FreezeSize : u8 {
    Small,
    Medium,
    Heavy,
};

struct SizeOverride {
    s16 actorId;
    std::optional<s16> params;
    FreezeSize size;
};

} // namespace

// Enemies whose bulk their health doesn't show; the rest go by the health they spawned with.
static const SizeOverride sSizeOverrides[] = {
    { ACTOR_EN_TEST, std::nullopt, FreezeSize::Heavy },
    { ACTOR_EN_MB, CLUB_MOBLIN, FreezeSize::Heavy },
    { ACTOR_EN_MB, std::nullopt, FreezeSize::Medium },
    { ACTOR_EN_PEEHAT, PEAHAT_TYPE_GROUNDED, FreezeSize::Heavy },
    { ACTOR_EN_PEEHAT, PEAHAT_TYPE_FLYING, FreezeSize::Heavy },
    { ACTOR_EN_DODONGO, std::nullopt, FreezeSize::Medium },
    { ACTOR_EN_ST, std::nullopt, FreezeSize::Medium },
};

static std::vector<FrozenEnemy> sFrozen;
static std::vector<PendingFreeze> sPending;
// The enemy hurtboxes the next collision check uses; that check clears its list before the player's update.
static std::vector<HurtboxRecord> sCheckedHurtboxes;
static std::unordered_map<Actor*, FreezeBuildUp> sBuildUps;
static std::unordered_map<const Actor*, u8> sSpawnHealth;

// The Ice Beam rules (hits to freeze, shorter heavy freezes, which weapons shatter) come with Tougher Enemies.
[[nodiscard]] static bool RulesActive() {
    return CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_VALUE;
}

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
        case ACTOR_EN_AM:
        case ACTOR_EN_BA:
        case ACTOR_EN_BIGOKUTA:
        case ACTOR_EN_DH:
        case ACTOR_EN_DHA:
        case ACTOR_EN_FD:
        case ACTOR_EN_FW:
        case ACTOR_EN_FZ:
        case ACTOR_EN_GELDB:
        case ACTOR_EN_GOMA:
        case ACTOR_EN_IK:
        case ACTOR_EN_PO_FIELD:
        case ACTOR_EN_PO_SISTERS:
        case ACTOR_EN_RR:
        case ACTOR_EN_TORCH2:
        case ACTOR_EN_VM:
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

[[nodiscard]] static FreezeSize GetSize(const Actor& actor) {
    for (const SizeOverride& entry : sSizeOverrides) {
        if ((entry.actorId == actor.id) && (!entry.params.has_value() || (*entry.params == actor.params))) {
            return entry.size;
        }
    }
    u8 health = actor.colChkInfo.health;
    if (auto spawn = sSpawnHealth.find(&actor); spawn != sSpawnHealth.end()) {
        health = std::max(health, spawn->second);
    }
    if (health <= SMALL_MAX_HEALTH) {
        return FreezeSize::Small;
    }
    return (health <= MEDIUM_MAX_HEALTH) ? FreezeSize::Medium : FreezeSize::Heavy;
}

[[nodiscard]] static u8 HitsToFreeze(FreezeSize size) {
    switch (size) {
        case FreezeSize::Small:
            return 1;
        case FreezeSize::Medium:
            return 2;
        default:
            return 3;
    }
}

[[nodiscard]] static s16 FreezeFrames(const Actor& actor) {
    return (RulesActive() && (GetSize(actor) == FreezeSize::Heavy)) ? HEAVY_FREEZE_FRAMES : FREEZE_FRAMES;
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

[[nodiscard]] static bool AnyHit(std::span<Collider* const> hurtboxes) {
    return std::any_of(hurtboxes.begin(), hurtboxes.end(),
                       [](const Collider* c) { return (c->acFlags & AC_HIT) != 0; });
}

template <typename Visit> static void ForEachHit(std::span<Collider* const> hurtboxes, Visit visit) {
    for (Collider* hurtbox : hurtboxes) {
        SamusColliders_ForEachInfo(*hurtbox, [&](const ColliderInfo& info) {
            if (info.bumperFlags & BUMP_HIT) {
                visit(info);
            }
        });
    }
}

[[nodiscard]] static bool IsIceShot(const Collider* attacker) {
    if ((attacker == nullptr) || (attacker->actor == nullptr) || (attacker->actor->id != SamusBeam_GetActorId())) {
        return false;
    }
    return (attacker->actor->params == SAMUS_SHOT_ICE_BEAM) || (attacker->actor->params == SAMUS_SHOT_CHARGED_ICE_BEAM);
}

// The ice shot behind this frame's hit, unless it bounced off something hard or the enemy's armor or guard turned it
// away.
[[nodiscard]] static std::optional<SamusWeapon> IceHit(const Actor& actor, std::span<Collider* const> hurtboxes) {
    std::optional<SamusWeapon> ice;
    for (Collider* hurtbox : hurtboxes) {
        if (hurtbox->acFlags & AC_HARD) {
            continue;
        }
        ForEachHit({ &hurtbox, 1 }, [&](const ColliderInfo& info) {
            if (!IsIceShot(info.acHit) || SamusDamageRules_RicochetsHit(actor, info)) {
                return;
            }
            const SamusWeapon weapon = SamusDamageRules_GetWeapon(info.acHit).value_or(SamusWeapon::Beam);
            if (!ice.has_value() || (weapon == SamusWeapon::ChargedBeam)) {
                ice = weapon;
            }
        });
    }
    return ice;
}

[[nodiscard]] static bool HitByShatteringWeapon(std::span<Collider* const> hurtboxes) {
    bool shatters = false;
    ForEachHit(hurtboxes, [&](const ColliderInfo& info) {
        switch (SamusDamageRules_GetWeapon(info.acHit).value_or(SamusWeapon::Count)) {
            case SamusWeapon::ChargedBeam:
            case SamusWeapon::Missile:
            case SamusWeapon::SuperMissile:
            case SamusWeapon::Bomb:
            case SamusWeapon::PowerBomb:
                shatters = true;
                break;
            default:
                break;
        }
    });
    return shatters;
}

// An ice hit that doesn't freeze lands as the sword slash every beam shot also carries, so the enemy's own Ice Arrow
// reaction doesn't freeze it.
static void LandAsSlash(Actor& actor) {
    const DamageTable* table = actor.colChkInfo.damageTable;
    if (table == nullptr) {
        return;
    }
    const u8 iceEffect = table->table[ICE_ARROW_ENTRY] >> 4;
    if ((iceEffect == 0) || (actor.colChkInfo.damageEffect != iceEffect)) {
        return;
    }
    const u8 slash = table->table[MASTER_SLASH_ENTRY];
    actor.colChkInfo.damageEffect = slash >> 4;
    if (actor.colChkInfo.damage == 0) {
        actor.colChkInfo.damage = slash & 0xF;
    }
}

static void SpawnShards(Actor& actor, PlayState* play, s32 count) {
    const f32 height = std::max(actor.focus.pos.y - actor.world.pos.y, 10.0f);
    for (s32 i = 0; i < count; i++) {
        Vec3f pos = { actor.focus.pos.x + Rand_CenteredFloat(SHARD_SPREAD),
                      actor.world.pos.y + Rand_ZeroOne() * height * 1.2f,
                      actor.focus.pos.z + Rand_CenteredFloat(SHARD_SPREAD) };
        EffectSsEnIce_SpawnFlyingVec3f(play, &actor, &pos, 150, 150, 150, 250, 235, 245, 255,
                                       1.2f + Rand_ZeroOne() * 0.6f);
    }
}

// Frost flaking off an enemy that's partly frozen, more of it the closer it is to freezing.
static void SpawnFrost(Actor& actor, PlayState* play, s32 count) {
    static Color_RGBA8 primColor = { 220, 245, 255, 255 };
    static Color_RGBA8 envColor = { 120, 190, 255, 255 };
    Vec3f accel = { 0.0f, -0.6f, 0.0f };
    const f32 height = std::max(actor.focus.pos.y - actor.world.pos.y, 10.0f);
    for (s32 i = 0; i < count; i++) {
        Vec3f pos = { actor.focus.pos.x + Rand_CenteredFloat(SHARD_SPREAD),
                      actor.world.pos.y + Rand_ZeroOne() * height * 1.2f,
                      actor.focus.pos.z + Rand_CenteredFloat(SHARD_SPREAD) };
        Vec3f velocity = { Rand_CenteredFloat(2.0f), Rand_ZeroFloat(2.0f), Rand_CenteredFloat(2.0f) };
        EffectSsEnIce_Spawn(play, &pos, 0.3f + Rand_ZeroOne() * 0.2f, &velocity, &accel, &primColor, &envColor, 12);
    }
}

static void Freeze(Actor& actor, PlayState* play, std::vector<Collider*> hurtboxes) {
    for (Collider* hurtbox : hurtboxes) {
        hurtbox->acFlags &= ~(AC_HIT | AC_BOUNCED);
    }
    sFrozen.push_back({ &actor, std::move(hurtboxes) });
    sBuildUps.erase(&actor);
    actor.freezeTimer = FreezeFrames(actor);
    Actor_SetColorFilter(&actor, 0, 120, 0, THAW_FADE_FRAMES);
    SpawnShards(actor, play, ICE_SHARDS);
    if (!SamusAudio_Play(SamusSfx::EnemyFrozen)) {
        Audio_PlayActorSound2(&actor, NA_SE_EV_ICE_FREEZE);
    }
}

// Counts ice hits toward the enemy's freeze: 1 hit for small enemies, 2 for medium, 3 for heavy.
[[nodiscard]] static BuildUpResult AddBuildUp(Actor& actor, u8 hits, PlayState* play) {
    const u32 frame = play->gameplayFrames;
    FreezeBuildUp& buildUp = sBuildUps[&actor];
    if ((buildUp.hits > 0) && (buildUp.lastHitFrame == frame)) {
        return BuildUpResult::Repeat;
    }
    buildUp.hits += hits;
    buildUp.lastHitFrame = frame;
    buildUp.lastChangeFrame = frame;
    const u8 needed = HitsToFreeze(GetSize(actor));
    if (buildUp.hits >= needed) {
        return BuildUpResult::Frozen;
    }
    SpawnShards(actor, play, ICE_SHARDS * buildUp.hits / needed);
    return BuildUpResult::Building;
}

// A charged shot counts as 2 hits. Returns true once it's enough; until then the hit lands as a plain beam hit.
[[nodiscard]] static bool BuildUpFreeze(Actor& actor, std::span<Collider* const> hurtboxes, PlayState* play) {
    const std::optional<SamusWeapon> ice = IceHit(actor, hurtboxes);
    if (!ice.has_value()) {
        return false;
    }
    switch (AddBuildUp(actor, (*ice == SamusWeapon::ChargedBeam) ? CHARGED_ICE_HITS : 1, play)) {
        case BuildUpResult::Frozen:
            return true;
        case BuildUpResult::Building:
            LandAsSlash(actor);
            return false;
        default:
            return false;
    }
}

static void UpdateBuildUps(PlayState* play) {
    const u32 frame = play->gameplayFrames;
    std::erase_if(sBuildUps, [&](auto& entry) {
        Actor& actor = *entry.first;
        FreezeBuildUp& buildUp = entry.second;
        if (actor.colChkInfo.health == 0) {
            return true;
        }
        const u32 sinceChange = frame - buildUp.lastChangeFrame;
        if (sinceChange >= BUILD_UP_DECAY_FRAMES) {
            buildUp.lastChangeFrame = frame;
            return --buildUp.hits == 0;
        }
        if ((sinceChange > 0) && (sinceChange % FROST_INTERVAL_FRAMES == 0)) {
            SpawnFrost(actor, play, buildUp.hits * 2);
        }
        return false;
    });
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
    if (hurtboxes.empty() || (RulesActive() && !BuildUpFreeze(target, hurtboxes, play))) {
        return;
    }
    std::erase_if(sPending, [&](const PendingFreeze& p) { return p.actor == &target; });
    target.colChkInfo.damage = 0;
    target.colChkInfo.damageEffect = 0;
    Freeze(target, play, std::move(hurtboxes));
}

[[nodiscard]] static bool InSight(PlayState* play, const Vec3f& from, const Vec3f& to) {
    Vec3f start = from;
    Vec3f end = to;
    Vec3f hitPoint;
    CollisionPoly* hitPoly = nullptr;
    s32 bgId = 0;
    return !BgCheck_ProjectileLineTest(&play->colCtx, &start, &end, &hitPoint, &hitPoly, true, true, true, true, &bgId);
}

void SamusFreeze_FreezeArea(PlayState* play, const Vec3f& center, f32 radius, const Actor* struck) {
    Vec3f from = center;
    for (Actor* actor = play->actorCtx.actorLists[ACTORCAT_ENEMY].head; actor != nullptr; actor = actor->next) {
        if ((actor == struck) || (FindFrozen(*actor) != nullptr) || IsPending(*actor) || !CanFreeze(*actor) ||
            (Math_Vec3f_DistXYZ(&from, &actor->focus.pos) > radius) || !InSight(play, center, actor->focus.pos)) {
            continue;
        }
        if (RulesActive() && (AddBuildUp(*actor, CHARGED_ICE_HITS, play) != BuildUpResult::Frozen)) {
            continue;
        }
        std::vector<Collider*> hurtboxes;
        for (const HurtboxRecord& record : sCheckedHurtboxes) {
            if (record.actor == actor) {
                hurtboxes.push_back(record.collider);
            }
        }
        if (hurtboxes.empty()) {
            sPending.push_back({ actor, MAX_PENDING_FRAMES });
            continue;
        }
        Freeze(*actor, play, std::move(hurtboxes));
    }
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

// With the rules on, freezing happens only in SamusFreeze_FreezeBeforeReaction, and ice hits don't lengthen a freeze.
void SamusFreeze_TryFreeze(Actor& target, PlayState* play) {
    if (RulesActive()) {
        return;
    }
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
// With the rules on, its armor applies, and only charged shots, missiles and bombs shatter it: a killing hit from
// anything else thaws it, so it takes the hit in its own update this frame and dies as it normally would.
// Returns true once the enemy isn't frozen any more.
[[nodiscard]] static bool TakeHit(FrozenEnemy& frozen, PlayState* play) {
    Actor& actor = *frozen.actor;
    if (RulesActive()) {
        const bool shatters = HitByShatteringWeapon(frozen.hurtboxes);
        SamusDamageRules_ApplyToFrozen(actor, frozen.hurtboxes);
        if (!AnyHit(frozen.hurtboxes)) {
            return false;
        }
        if (!shatters && (actor.colChkInfo.damage != 0) && (actor.colChkInfo.damage >= actor.colChkInfo.health)) {
            actor.freezeTimer = 0;
            LandAsSlash(actor);
            return true;
        }
    }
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
        if (AnyHit(frozen.hurtboxes) && TakeHit(frozen, play)) {
            return true;
        }
        for (Collider* hurtbox : frozen.hurtboxes) {
            CollisionCheck_SetAC(play, &play->colChkCtx, hurtbox);
        }
        return false;
    });
    UpdateBuildUps(play);
}

static void RecordSpawnHealth(void* actorPtr) {
    const Actor& actor = *static_cast<const Actor*>(actorPtr);
    if ((actor.category == ACTORCAT_ENEMY) && (actor.colChkInfo.health > 0)) {
        sSpawnHealth[&actor] = actor.colChkInfo.health;
    }
}

static void ForgetActor(void* actor) {
    std::erase_if(sFrozen, [actor](const FrozenEnemy& frozen) { return frozen.actor == actor; });
    std::erase_if(sPending, [actor](const PendingFreeze& pending) { return pending.actor == actor; });
    std::erase_if(sCheckedHurtboxes, [actor](const HurtboxRecord& record) { return record.actor == actor; });
    sBuildUps.erase(static_cast<Actor*>(actor));
    sSpawnHealth.erase(static_cast<const Actor*>(actor));
}

static void ClearAll() {
    sFrozen.clear();
    sPending.clear();
    sCheckedHurtboxes.clear();
    sBuildUps.clear();
    sSpawnHealth.clear();
}

static void RegisterSamusFreeze() {
    for (const FrozenEnemy& frozen : sFrozen) {
        frozen.actor->freezeTimer = 0;
    }
    ClearAll();
    COND_HOOK(OnPlayDrawBegin, CVAR_PLAYABLE_SAMUS_VALUE, RecordCheckedHurtboxes);
    COND_HOOK(OnActorUpdate, CVAR_PLAYABLE_SAMUS_VALUE, FreezePendingAfterUpdate);
    COND_HOOK(OnActorDestroy, CVAR_PLAYABLE_SAMUS_VALUE, ForgetActor);
    COND_HOOK(OnSceneInit, CVAR_PLAYABLE_SAMUS_VALUE, [](int16_t) { ClearAll(); });
    COND_HOOK(OnActorInit, CVAR_PLAYABLE_SAMUS_VALUE && RulesActive(), RecordSpawnHealth);
}

static RegisterShipInitFunc initFunc(RegisterSamusFreeze,
                                     { CVAR_PLAYABLE_SAMUS_NAME, CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_NAME });
