#include <algorithm>
#include <bit>
#include <optional>
#include <vector>

#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusBeam.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusColliders.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusDamageRules.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ShipInit.hpp"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "overlays/actors/ovl_Obj_Switch/z_obj_switch.h"
#include "overlays/actors/ovl_Obj_Kibako2/z_obj_kibako2.h"
#include "overlays/actors/ovl_Shot_Sun/z_shot_sun.h"
extern PlayState* gPlayState;
}

// Missiles don't break what only bombs (or the hammer) can, though super missiles count as the hammer. Enemies hit by a
// super missile take four times a missile's explosive damage rather than the hammer's, which the damage table would
// pick as the higher flag.
static constexpr s32 EXPLOSIVE_DAMAGE_INDEX = 3;

namespace {

struct HurtboxRecord {
    Collider* collider;
    Actor* actor;
    bool bombOnly;
};

} // namespace

// The hurtboxes registered for the next collision check, which runs before any actor updates.
static std::vector<HurtboxRecord> sRecords;

[[nodiscard]] static bool IsEnemy(const Actor& actor) {
    return (actor.category == ACTORCAT_ENEMY) || (actor.category == ACTORCAT_BOSS);
}

[[nodiscard]] static bool IsBombOnly(Collider& collider) {
    u32 flags = 0;
    SamusColliders_ForEachInfo(collider, [&flags](const ColliderInfo& info) { flags |= info.bumper.dmgFlags; });
    return (flags & DMG_EXPLOSIVE) && !(flags & ~(DMG_EXPLOSIVE | DMG_HAMMER));
}

[[nodiscard]] static std::optional<s16> MissileShot(const Collider* attacker) {
    if ((attacker == nullptr) || (attacker->actor == nullptr) || (attacker->actor->id != SamusBeam_GetActorId())) {
        return std::nullopt;
    }
    const s16 shot = attacker->actor->params;
    if ((shot != SAMUS_SHOT_MISSILE) && (shot != SAMUS_SHOT_SUPER_MISSILE)) {
        return std::nullopt;
    }
    return shot;
}

static void RecordHurtboxes() {
    sRecords.clear();
    const CollisionCheckContext& ctx = gPlayState->colChkCtx;
    for (s32 i = 0; i < ctx.colACCount; i++) {
        Collider* collider = ctx.colAC[i];
        Actor* actor = collider->actor;
        if (actor == nullptr) {
            continue;
        }
        if (IsEnemy(*actor)) {
            sRecords.push_back({ collider, actor, false });
        } else if (IsBombOnly(*collider)) {
            sRecords.push_back({ collider, actor, true });
        }
    }
}

static void BlockMissileHits(Collider& collider) {
    bool stillHit = false;
    SamusColliders_ForEachInfo(collider, [&stillHit](ColliderInfo& info) {
        if (!(info.bumperFlags & BUMP_HIT)) {
            return;
        }
        const std::optional<s16> shot = MissileShot(info.acHit);
        if (shot.has_value() && !((*shot == SAMUS_SHOT_SUPER_MISSILE) && (info.bumper.dmgFlags & DMG_HAMMER))) {
            info.bumperFlags &= ~BUMP_HIT;
            return;
        }
        stillHit = true;
    });
    if (!stillHit) {
        collider.acFlags &= ~AC_HIT;
    }
}

static void UseExplosiveDamage(Collider& collider, Actor& actor) {
    const DamageTable* table = actor.colChkInfo.damageTable;
    if ((table == nullptr) || (collider.acFlags & AC_HARD)) {
        return;
    }
    SamusColliders_ForEachInfo(collider, [&actor, table](const ColliderInfo& info) {
        if (!(info.bumperFlags & BUMP_HIT) || (info.bumperFlags & BUMP_NO_DAMAGE) || (info.acHitInfo == nullptr) ||
            !(info.acHitInfo->toucher.dmgFlags & DMG_HAMMER_SWING) ||
            (MissileShot(info.acHit) != std::optional<s16>(SAMUS_SHOT_SUPER_MISSILE))) {
            return;
        }
        // The hammer's entry, or the Fire Arrow's for a missile lit by a torch.
        const s32 usedIndex = std::bit_width(info.acHitInfo->toucher.dmgFlags) - 1;
        const s32 damage = actor.colChkInfo.damage - (table->table[usedIndex] & 0xF) +
                           (table->table[EXPLOSIVE_DAMAGE_INDEX] & 0xF) * SAMUS_SUPER_MISSILE_DAMAGE_MULTIPLIER;
        actor.colChkInfo.damage = static_cast<u8>(std::clamp(damage, 0, 0xFF));
        actor.colChkInfo.damageEffect = (table->table[EXPLOSIVE_DAMAGE_INDEX] >> 4) & 0xF;
    });
}

// Runs just before each actor's update, after this frame's collision check. The enemy's armor and poise come last, so
// they see the missile damage.
static void FilterMissileHits(void* actorPtr, bool* result) {
    Actor* actor = static_cast<Actor*>(actorPtr);
    std::vector<Collider*> enemyHits;
    for (const HurtboxRecord& record : sRecords) {
        if ((record.actor != actor) || !(record.collider->acFlags & AC_HIT)) {
            continue;
        }
        if (record.bombOnly) {
            BlockMissileHits(*record.collider);
        } else {
            UseExplosiveDamage(*record.collider, *actor);
            enemyHits.push_back(record.collider);
        }
    }
    if (!enemyHits.empty()) {
        SamusDamageRules_Apply(*actor, enemyHits);
    }
}

static void ForgetActor(void* actor) {
    std::erase_if(sRecords, [actor](const HurtboxRecord& record) { return record.actor == actor; });
}

static constexpr s16 OBJ_SWITCH_TYPE_MASK = 7;
// The Shot_Sun types that are song fairy spots rather than the sun.
static constexpr s16 SONG_FAIRY_SUNS = 0x40;
static constexpr s16 SONG_FAIRY_STORMS = 0x41;
static constexpr s16 SUN_HIT_RADIUS = 50;
static constexpr s16 SUN_HIT_HEIGHT = 100;
static constexpr s16 SUN_HIT_Y_SHIFT = -20;

// Missiles stand in for the Bow, so eye switches take them too. The switch still needs the shot to come from in front.
static void LetMissilesHitEyeSwitch(void* actorPtr) {
    ObjSwitch& eyeSwitch = *static_cast<ObjSwitch*>(actorPtr);
    if ((eyeSwitch.dyna.actor.params & OBJ_SWITCH_TYPE_MASK) != OBJSWITCH_TYPE_EYE) {
        return;
    }
    for (ColliderTrisElement& element : eyeSwitch.tris.items) {
        element.info.bumper.dmgFlags |= DMG_EXPLOSIVE;
    }
}

// Samus can't roll into a large crate, so her shots break it: every beam carries the sword flag, missiles explode.
static void LetShotsBreakLargeCrate(void* actorPtr) {
    static_cast<ObjKibako2*>(actorPtr)->collider.info.bumper.dmgFlags |= DMG_SLASH_MASTER | DMG_EXPLOSIVE;
}

// The Lake Hylia sun takes any shot, as an arrow. Its hitbox is wider because the cannon fires from beside her view.
static void LetShotsHitSun(void* actorPtr) {
    ShotSun& sun = *static_cast<ShotSun*>(actorPtr);
    const s16 type = sun.actor.params & 0xFF;
    if ((type == SONG_FAIRY_SUNS) || (type == SONG_FAIRY_STORMS)) {
        return;
    }
    sun.collider.info.bumper.dmgFlags |= DMG_SLASH_MASTER | DMG_EXPLOSIVE;
    sun.collider.dim.radius = SUN_HIT_RADIUS;
    sun.collider.dim.height = SUN_HIT_HEIGHT;
    sun.collider.dim.yShift = SUN_HIT_Y_SHIFT;
}

static void RegisterSamusMissileHits() {
    sRecords.clear();
    COND_HOOK(OnPlayDrawBegin, CVAR_PLAYABLE_SAMUS_VALUE, RecordHurtboxes);
    COND_HOOK(ShouldActorUpdate, CVAR_PLAYABLE_SAMUS_VALUE, FilterMissileHits);
    COND_HOOK(OnActorDestroy, CVAR_PLAYABLE_SAMUS_VALUE, ForgetActor);
    COND_ID_HOOK(OnActorInit, ACTOR_OBJ_SWITCH, CVAR_PLAYABLE_SAMUS_VALUE, LetMissilesHitEyeSwitch);
    COND_ID_HOOK(OnActorInit, ACTOR_SHOT_SUN, CVAR_PLAYABLE_SAMUS_VALUE, LetShotsHitSun);
    COND_ID_HOOK(OnActorInit, ACTOR_OBJ_KIBAKO2, CVAR_PLAYABLE_SAMUS_VALUE, LetShotsBreakLargeCrate);
    COND_HOOK(OnSceneInit, CVAR_PLAYABLE_SAMUS_VALUE, [](int16_t) { sRecords.clear(); });
}

static RegisterShipInitFunc initFunc(RegisterSamusMissileHits, { CVAR_PLAYABLE_SAMUS_NAME });
