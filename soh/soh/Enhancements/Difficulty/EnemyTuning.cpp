#include <cmath>
#include <set>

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

// Extra movement steps look for walls this far above the enemy's origin, so a slope doesn't read as one.
static constexpr f32 STEP_WALL_TEST_HEIGHT = 20.0f;
// A grounded enemy's extra step stops rather than drop further than this.
static constexpr f32 STEP_MAX_DROP = 40.0f;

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
static void ApplySpeed(void* refActor) {
    Actor& actor = *static_cast<Actor*>(refActor);
    if (!IsTuningActive(actor)) {
        return;
    }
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
static void ApplyAttackSpeed(void* refActor) {
    Actor& actor = *static_cast<Actor*>(refActor);
    if (!IsTuningActive(actor)) {
        return;
    }
    const s32 extraUpdates = RollExtraSteps(GetAttackSpeed(actor));
    for (s32 i = 0; i < extraUpdates; i++) {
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

static void RegisterEnemyTuning() {
    const bool speedActive = AnyAboveOne([](const EnemyTuningEntry& entry) { return entry.speedCvarName; },
                                         CVAR_ENEMY_TUNING_FALLBACK_SPEED_NAME);
    const bool attackSpeedActive = AnyAboveOne([](const EnemyTuningEntry& entry) { return entry.attackSpeedCvarName; },
                                               CVAR_ENEMY_TUNING_FALLBACK_ATTACK_SPEED_NAME);
    COND_HOOK(OnActorUpdate, speedActive, ApplySpeed);
    COND_HOOK(OnActorUpdate, attackSpeedActive, ApplyAttackSpeed);
    // Damage settings are read on each hit, so this needs no CVars to watch.
    COND_VB_SHOULD(VB_DEAL_ATTACK_DAMAGE, true, {
        Actor* victim = va_arg(args, Actor*);
        Actor* attacker = va_arg(args, Actor*);
        TuneDamage(victim, attacker, va_arg(args, f32*));
    });
}

[[nodiscard]] static std::set<std::string> WatchedCvars() {
    std::set<std::string> cvars = { CVAR_ENEMY_TUNING_FALLBACK_SPEED_NAME,
                                    CVAR_ENEMY_TUNING_FALLBACK_ATTACK_SPEED_NAME };
    for (const EnemyTuningEntry& entry : GetEnemyTuningTable()) {
        cvars.insert(entry.speedCvarName);
        cvars.insert(entry.attackSpeedCvarName);
    }
    return cvars;
}

static RegisterShipInitFunc initFunc(RegisterEnemyTuning, WatchedCvars());

void ResetEnemyTuningToDefaults() {
    CVarClearBlock(CVAR_ENHANCEMENT("EnemyTuning"));
    CVarSave();
    RegisterEnemyTuning();
}
