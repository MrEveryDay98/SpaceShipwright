#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <set>
#include <unordered_map>

#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/Enhancements/Difficulty/EnemyTuningTable.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ShipInit.hpp"

extern "C" {
#include "functions.h"
#include "macros.h"
extern PlayState* gPlayState;
}

#define CVAR_ENEMY_TUNING_FALLBACK_SPEED_NAME CVAR_ENHANCEMENT("EnemyTuning.Fallback.Speed")
#define CVAR_ENEMY_TUNING_FALLBACK_ATTACK_SPEED_NAME CVAR_ENHANCEMENT("EnemyTuning.Fallback.AttackSpeed")
#define CVAR_ENEMY_TUNING_FALLBACK_DAMAGE_NAME CVAR_ENHANCEMENT("EnemyTuning.Fallback.Damage")
#define CVAR_ENEMY_TUNING_FALLBACK_TURN_SPEED_NAME CVAR_ENHANCEMENT("EnemyTuning.Fallback.TurnSpeed")
#define CVAR_ENEMY_TUNING_FALLBACK_NOTICE_RANGE_NAME CVAR_ENHANCEMENT("EnemyTuning.Fallback.NoticeRange")
#define CVAR_ENEMY_TUNING_FALLBACK_HEALTH_NAME CVAR_ENHANCEMENT("EnemyTuning.Fallback.Health")
#define CVAR_ENEMY_TUNING_CHASE_WHEN_HIT_NAME CVAR_ENHANCEMENT("EnemyTuning.ChaseWhenHit")

// Extra movement steps look for walls this far above the enemy's origin, so a slope doesn't read as one.
static constexpr f32 STEP_WALL_TEST_HEIGHT = 20.0f;
// A grounded enemy's extra step stops rather than drop further than this.
static constexpr f32 STEP_MAX_DROP = 40.0f;
// Notice Range stretches only distances past this, so the closer ranges enemies attack from stay as they are.
static constexpr f32 NOTICE_NEAR_DISTANCE = 300.0f;
// An enemy hit from past NOTICE_NEAR_DISTANCE sees the player this much nearer, for this long after each such hit.
static constexpr f32 CHASE_NOTICE_RANGE = 8.0f;
static constexpr u32 CHASE_FRAMES = 100;

namespace {

// What an enemy's update changes and the Enemy Tuning hooks need from before it ran.
struct PendingUpdate {
    Actor* actor = nullptr;
    f32 xzDistToPlayer = 0.0f;
    f32 xyzDistToPlayerSq = 0.0f;
    s16 shapeYaw = 0;
    s16 worldYaw = 0;
};

} // namespace

static PendingUpdate sPending;
static std::unordered_map<const Actor*, u32> sChaseUntilFrame;

// Fire rocks and their spawner break when updated off-cycle, as Hyper Enemies knows.
[[nodiscard]] static bool IsExcludedEnemy(const Actor& actor) {
    return (actor.id == ACTOR_EN_FIRE_ROCK) || (actor.id == ACTOR_EN_ENCOUNT2);
}

// The same enemies as Hyper Enemies, plus every listed enemy whatever its category (Blade Traps are props).
[[nodiscard]] static bool IsTunedEnemy(const Actor& actor) {
    if (FindEnemyTuningEntry(actor.id) != nullptr) {
        return true;
    }
    return ((actor.category == ACTORCAT_ENEMY) || (actor.id == ACTOR_EN_TORCH2)) && !IsExcludedEnemy(actor);
}

[[nodiscard]] static f32 GetSpeed(const Actor& actor) {
    if (const EnemyTuningEntry* entry = FindEnemyTuningEntry(actor.id)) {
        return CVarGetFloat(entry->speedCvarName.c_str(), 1.0f);
    }
    return CVarGetFloat(CVAR_ENEMY_TUNING_FALLBACK_SPEED_NAME, 1.0f);
}

[[nodiscard]] static f32 GetAttackSpeed(const Actor& actor) {
    if (const EnemyTuningEntry* entry = FindEnemyTuningEntry(actor.id)) {
        return CVarGetFloat(entry->attackSpeedCvarName.c_str(), 1.0f);
    }
    return CVarGetFloat(CVAR_ENEMY_TUNING_FALLBACK_ATTACK_SPEED_NAME, 1.0f);
}

[[nodiscard]] static f32 GetTurnSpeed(const Actor& actor) {
    if (const EnemyTuningEntry* entry = FindEnemyTuningEntry(actor.id)) {
        return CVarGetFloat(entry->turnSpeedCvarName.c_str(), 1.0f);
    }
    return CVarGetFloat(CVAR_ENEMY_TUNING_FALLBACK_TURN_SPEED_NAME, 1.0f);
}

[[nodiscard]] static f32 GetNoticeRange(const Actor& actor) {
    f32 range = CVarGetFloat(CVAR_ENEMY_TUNING_FALLBACK_NOTICE_RANGE_NAME, 1.0f);
    if (const EnemyTuningEntry* entry = FindEnemyTuningEntry(actor.id)) {
        range = CVarGetFloat(entry->noticeRangeCvarName.c_str(), 1.0f);
    }
    const auto chase = sChaseUntilFrame.find(&actor);
    if ((chase != sChaseUntilFrame.end()) && (gPlayState->gameplayFrames < chase->second)) {
        range = std::max(range, CHASE_NOTICE_RANGE);
    }
    return range;
}

[[nodiscard]] static f32 GetHealth(const Actor& actor) {
    if (const EnemyTuningEntry* entry = FindEnemyTuningEntry(actor.id)) {
        return CVarGetFloat(entry->healthCvarName.c_str(), 1.0f);
    }
    return CVarGetFloat(CVAR_ENEMY_TUNING_FALLBACK_HEALTH_NAME, 1.0f);
}

// Scales the health the enemy set itself up with. An enemy that can be hurt always keeps at least 1.
static void TuneHealth(void* refActor) {
    Actor& actor = *static_cast<Actor*>(refActor);
    if ((actor.colChkInfo.health == 0) || !IsTunedEnemy(actor)) {
        return;
    }
    const f32 health = std::round(actor.colChkInfo.health * GetHealth(actor));
    actor.colChkInfo.health = static_cast<u8>(std::clamp(health, 1.0f, 255.0f));
}

// A multiplier of 2.4 is 1 extra step, plus a second 40% of the time.
[[nodiscard]] static s32 RollExtraSteps(f32 multiplier) {
    const f32 extraSteps = multiplier - 1.0f;
    const s32 wholeSteps = static_cast<s32>(extraSteps);
    return wholeSteps + ((Rand_ZeroOne() < extraSteps - wholeSteps) ? 1 : 0);
}

// Mods' own actors (ids past the vanilla ones) aren't built for extra updates, and a frozen enemy holds still.
[[nodiscard]] static bool IsTuningActive(Actor& actor) {
    return (actor.id < ACTOR_ID_MAX) && IsTunedEnemy(actor) && !IsExcludedEnemy(actor) && (actor.freezeTimer == 0) &&
           !Player_InBlockingCsMode(gPlayState, GET_PLAYER(gPlayState));
}

// Extra steps along the enemy's heading, after its own wall and floor checks have run, so each step checks for a
// wall itself, and a grounded enemy won't step off a ledge. Vertical motion is left alone so gravity isn't repeated.
static void ApplySpeed(Actor& actor) {
    const s32 extraSteps = RollExtraSteps(GetSpeed(actor));
    const bool grounded = (actor.bgCheckFlags & BGCHECKFLAG_GROUND) != 0;
    for (s32 i = 0; i < extraSteps; i++) {
        Vec3f from = actor.world.pos;
        from.y += STEP_WALL_TEST_HEIGHT;
        Vec3f to = { from.x + actor.velocity.x, from.y, from.z + actor.velocity.z };
        Vec3f hitPos;
        CollisionPoly* poly;
        s32 bgId;
        if (BgCheck_EntityLineTest1(&gPlayState->colCtx, &from, &to, &hitPos, &poly, true, false, false, true, &bgId)) {
            break;
        }
        if (grounded && (BgCheck_EntityRaycastFloor5(gPlayState, &gPlayState->colCtx, &poly, &bgId, &actor, &to) <
                         actor.world.pos.y - STEP_MAX_DROP)) {
            break;
        }
        actor.world.pos.x = to.x;
        actor.world.pos.z = to.z;
    }
}

// Runs the enemy's update again, as Hyper Enemies does, so whatever it's doing plays out faster, then undoes the
// extra movement, which the Speed setting covers.
static void ApplyAttackSpeed(Actor& actor) {
    const s32 extraUpdates = RollExtraSteps(GetAttackSpeed(actor));
    for (s32 i = 0; (i < extraUpdates) && (actor.update != nullptr); i++) {
        const Vec3f pos = actor.world.pos;
        const Vec3f prevPos = actor.prevPos;
        const Vec3f velocity = actor.velocity;
        const f32 speedXZ = actor.speedXZ;
        GameInteractor::RawAction::UpdateActor(&actor);
        if (actor.update == nullptr) {
            break;
        }
        actor.world.pos = pos;
        actor.prevPos = prevPos;
        actor.velocity = velocity;
        actor.speedXZ = speedXZ;
    }
}

// Scales how far the enemy turned toward the player in its update, never past facing the player.
[[nodiscard]] static s16 TurnFaster(s16 before, s16 after, s16 towardPlayer, f32 multiplier) {
    const s16 turned = static_cast<s16>(after - before);
    const s32 offBefore = std::abs(static_cast<s16>(towardPlayer - before));
    const s32 offAfter = std::abs(static_cast<s16>(towardPlayer - after));
    if ((turned == 0) || (offAfter >= offBefore)) {
        return after;
    }
    const f32 extra = turned * (multiplier - 1.0f);
    if (std::fabs(extra) >= offAfter) {
        return towardPlayer;
    }
    return static_cast<s16>(after + static_cast<s16>(extra));
}

static void ApplyTurnSpeed(Actor& actor, const PendingUpdate& before) {
    const f32 multiplier = GetTurnSpeed(actor);
    if (multiplier <= 1.0f) {
        return;
    }
    actor.shape.rot.y = TurnFaster(before.shapeYaw, actor.shape.rot.y, actor.yawTowardsPlayer, multiplier);
    actor.world.rot.y = TurnFaster(before.worldYaw, actor.world.rot.y, actor.yawTowardsPlayer, multiplier);
}

static void RestoreDistances() {
    if (sPending.actor == nullptr) {
        return;
    }
    sPending.actor->xzDistToPlayer = sPending.xzDistToPlayer;
    sPending.actor->xyzDistToPlayerSq = sPending.xyzDistToPlayerSq;
    sPending.actor = nullptr;
}

// Notice Range shows the enemy the player nearer than they are, for its update only, so lock-on and other actors
// still see the true distance. Distances within NOTICE_NEAR_DISTANCE are left alone.
static void BeforeEnemyUpdate(void* refActor, bool* result) {
    RestoreDistances();
    Actor& actor = *static_cast<Actor*>(refActor);
    if (!*result || !IsTuningActive(actor)) {
        return;
    }
    sPending = { &actor, actor.xzDistToPlayer, actor.xyzDistToPlayerSq, actor.shape.rot.y, actor.world.rot.y };
    const f32 noticeRange = GetNoticeRange(actor);
    if ((noticeRange > 1.0f) && (actor.xzDistToPlayer > NOTICE_NEAR_DISTANCE)) {
        actor.xzDistToPlayer = NOTICE_NEAR_DISTANCE + (actor.xzDistToPlayer - NOTICE_NEAR_DISTANCE) / noticeRange;
        actor.xyzDistToPlayerSq = SQ(actor.xzDistToPlayer) + SQ(actor.yDistToPlayer);
    }
}

// One handler, so the extra updates see the same distances as the first, turning counts them, and the extra steps
// follow the final heading.
static void AfterEnemyUpdate(void* refActor) {
    Actor& actor = *static_cast<Actor*>(refActor);
    if (sPending.actor != &actor) {
        return;
    }
    if (actor.update != nullptr) {
        ApplyAttackSpeed(actor);
        ApplyTurnSpeed(actor, sPending);
        ApplySpeed(actor);
    }
    RestoreDistances();
}

// An enemy the player hits from afar comes for them, rather than waiting until they come near.
static void ChaseWhenHit(Actor* victim, Actor* attacker) {
    if ((victim == nullptr) || (attacker == nullptr) || (victim->category == ACTORCAT_PLAYER) ||
        (attacker->category == ACTORCAT_ENEMY) || (attacker->category == ACTORCAT_BOSS) || !IsTunedEnemy(*victim) ||
        (victim->xzDistToPlayer <= NOTICE_NEAR_DISTANCE)) {
        return;
    }
    sChaseUntilFrame[victim] = gPlayState->gameplayFrames + CHASE_FRAMES;
}

// Base Damage scales all of an enemy's attacks by how far it moved from the main attack's damage, so at its default
// every attack is vanilla and a harmless touch stays harmless.
static void TuneDamage(Actor* victim, Actor* attacker, f32* damage) {
    if ((victim == nullptr) || (victim->category != ACTORCAT_PLAYER) || (attacker == nullptr)) {
        return;
    }
    f32 scale = 1.0f;
    if (const EnemyTuningEntry* entry = FindEnemyTuningEntry(attacker->id)) {
        scale = CVarGetFloat(entry->damageCvarName.c_str(), 1.0f);
        const s32 baseDamage = CVarGetInteger(entry->baseDamageCvarName.c_str(), entry->defaultDamage);
        if ((baseDamage != entry->defaultDamage) && (entry->defaultDamage > 0)) {
            scale *= static_cast<f32>(baseDamage) / entry->defaultDamage;
        }
    } else if (attacker->category == ACTORCAT_ENEMY) {
        scale = CVarGetFloat(CVAR_ENEMY_TUNING_FALLBACK_DAMAGE_NAME, 1.0f);
    }
    *damage = std::round(*damage * scale);
}

template <typename GetCvarName>
[[nodiscard]] static bool AnyAboveOne(GetCvarName getCvarName, const char* fallbackCvarName) {
    for (const EnemyTuningEntry& entry : GetEnemyTuningTable()) {
        if (CVarGetFloat(getCvarName(entry).c_str(), 1.0f) > 1.0f) {
            return true;
        }
    }
    return CVarGetFloat(fallbackCvarName, 1.0f) > 1.0f;
}

[[nodiscard]] static bool AnyHealthChanged() {
    for (const EnemyTuningEntry& entry : GetEnemyTuningTable()) {
        if (CVarGetFloat(entry.healthCvarName.c_str(), 1.0f) != 1.0f) {
            return true;
        }
    }
    return CVarGetFloat(CVAR_ENEMY_TUNING_FALLBACK_HEALTH_NAME, 1.0f) != 1.0f;
}

static void RegisterEnemyTuning() {
    sPending = {};
    sChaseUntilFrame.clear();
    const bool chaseWhenHit = CVarGetInteger(CVAR_ENEMY_TUNING_CHASE_WHEN_HIT_NAME, 0) != 0;
    const bool active = chaseWhenHit ||
                        AnyAboveOne([](const EnemyTuningEntry& entry) { return entry.speedCvarName; },
                                    CVAR_ENEMY_TUNING_FALLBACK_SPEED_NAME) ||
                        AnyAboveOne([](const EnemyTuningEntry& entry) { return entry.attackSpeedCvarName; },
                                    CVAR_ENEMY_TUNING_FALLBACK_ATTACK_SPEED_NAME) ||
                        AnyAboveOne([](const EnemyTuningEntry& entry) { return entry.turnSpeedCvarName; },
                                    CVAR_ENEMY_TUNING_FALLBACK_TURN_SPEED_NAME) ||
                        AnyAboveOne([](const EnemyTuningEntry& entry) { return entry.noticeRangeCvarName; },
                                    CVAR_ENEMY_TUNING_FALLBACK_NOTICE_RANGE_NAME);
    COND_HOOK(OnActorInit, AnyHealthChanged(), TuneHealth);
    COND_HOOK(ShouldActorUpdate, active, BeforeEnemyUpdate);
    COND_HOOK(OnActorUpdate, active, AfterEnemyUpdate);
    COND_HOOK(OnActorDestroy, chaseWhenHit, [](void* actor) { sChaseUntilFrame.erase(static_cast<Actor*>(actor)); });
    COND_HOOK(OnSceneInit, active, [](int16_t) {
        sPending = {};
        sChaseUntilFrame.clear();
    });
    // Damage settings are read on each hit, so they need no CVars to watch.
    COND_VB_SHOULD(VB_DEAL_ATTACK_DAMAGE, true, {
        Actor* victim = va_arg(args, Actor*);
        Actor* attacker = va_arg(args, Actor*);
        f32* damage = va_arg(args, f32*);
        TuneDamage(victim, attacker, damage);
        if (CVarGetInteger(CVAR_ENEMY_TUNING_CHASE_WHEN_HIT_NAME, 0)) {
            ChaseWhenHit(victim, attacker);
        }
    });
}

[[nodiscard]] static std::set<std::string> WatchedCvars() {
    std::set<std::string> cvars = {
        CVAR_ENEMY_TUNING_FALLBACK_SPEED_NAME,      CVAR_ENEMY_TUNING_FALLBACK_ATTACK_SPEED_NAME,
        CVAR_ENEMY_TUNING_FALLBACK_TURN_SPEED_NAME, CVAR_ENEMY_TUNING_FALLBACK_NOTICE_RANGE_NAME,
        CVAR_ENEMY_TUNING_FALLBACK_HEALTH_NAME,     CVAR_ENEMY_TUNING_CHASE_WHEN_HIT_NAME
    };
    for (const EnemyTuningEntry& entry : GetEnemyTuningTable()) {
        cvars.insert(entry.speedCvarName);
        cvars.insert(entry.attackSpeedCvarName);
        cvars.insert(entry.turnSpeedCvarName);
        cvars.insert(entry.noticeRangeCvarName);
        cvars.insert(entry.healthCvarName);
    }
    return cvars;
}

static RegisterShipInitFunc initFunc(RegisterEnemyTuning, WatchedCvars());

void ResetEnemyTuningToDefaults() {
    CVarClearBlock(CVAR_ENHANCEMENT("EnemyTuning"));
    CVarSave();
    RegisterEnemyTuning();
}
