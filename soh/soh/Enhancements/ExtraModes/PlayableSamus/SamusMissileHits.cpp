#include <algorithm>
#include <optional>
#include <vector>

#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusBeam.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ShipInit.hpp"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "overlays/actors/ovl_Obj_Switch/z_obj_switch.h"
#include "overlays/actors/ovl_Obj_Kibako2/z_obj_kibako2.h"
extern PlayState* gPlayState;
}

// Missiles don't break what only bombs (or the hammer) can, though super missiles count as the hammer. Enemies hit by a
// super missile take four times a missile's explosive damage rather than the hammer's, which the damage table would
// pick as the higher flag.
static constexpr s32 EXPLOSIVE_DAMAGE_INDEX = 3;
static constexpr s32 HAMMER_SWING_DAMAGE_INDEX = 6;

namespace {

struct HurtboxRecord {
    Collider* collider;
    Actor* actor;
    bool bombOnly;
};

} // namespace

// The hurtboxes registered for the next collision check, which runs before any actor updates.
static std::vector<HurtboxRecord> sRecords;

template <typename Visit> static void ForEachInfo(Collider& collider, Visit visit) {
    switch (collider.shape) {
        case COLSHAPE_JNTSPH: {
            ColliderJntSph& jntSph = reinterpret_cast<ColliderJntSph&>(collider);
            for (s32 i = 0; (jntSph.elements != nullptr) && (i < jntSph.count); i++) {
                visit(jntSph.elements[i].info);
            }
            break;
        }
        case COLSHAPE_CYLINDER:
            visit(reinterpret_cast<ColliderCylinder&>(collider).info);
            break;
        case COLSHAPE_TRIS: {
            ColliderTris& tris = reinterpret_cast<ColliderTris&>(collider);
            for (s32 i = 0; (tris.elements != nullptr) && (i < tris.count); i++) {
                visit(tris.elements[i].info);
            }
            break;
        }
        case COLSHAPE_QUAD:
            visit(reinterpret_cast<ColliderQuad&>(collider).info);
            break;
        default:
            break;
    }
}

[[nodiscard]] static bool IsEnemy(const Actor& actor) {
    return (actor.category == ACTORCAT_ENEMY) || (actor.category == ACTORCAT_BOSS);
}

[[nodiscard]] static bool IsBombOnly(Collider& collider) {
    u32 flags = 0;
    ForEachInfo(collider, [&flags](const ColliderInfo& info) { flags |= info.bumper.dmgFlags; });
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
    ForEachInfo(collider, [&stillHit](ColliderInfo& info) {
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
    ForEachInfo(collider, [&actor, table](const ColliderInfo& info) {
        if (!(info.bumperFlags & BUMP_HIT) || (info.bumperFlags & BUMP_NO_DAMAGE) || (info.acHitInfo == nullptr) ||
            !(info.acHitInfo->toucher.dmgFlags & DMG_HAMMER_SWING) ||
            (MissileShot(info.acHit) != std::optional<s16>(SAMUS_SHOT_SUPER_MISSILE))) {
            return;
        }
        const s32 damage = actor.colChkInfo.damage - (table->table[HAMMER_SWING_DAMAGE_INDEX] & 0xF) +
                           (table->table[EXPLOSIVE_DAMAGE_INDEX] & 0xF) * SAMUS_SUPER_MISSILE_DAMAGE_MULTIPLIER;
        actor.colChkInfo.damage = static_cast<u8>(std::clamp(damage, 0, 0xFF));
        actor.colChkInfo.damageEffect = (table->table[EXPLOSIVE_DAMAGE_INDEX] >> 4) & 0xF;
    });
}

// Runs just before each actor's update, after this frame's collision check.
static void FilterMissileHits(void* actorPtr, bool* result) {
    Actor* actor = static_cast<Actor*>(actorPtr);
    for (const HurtboxRecord& record : sRecords) {
        if ((record.actor != actor) || !(record.collider->acFlags & AC_HIT)) {
            continue;
        }
        if (record.bombOnly) {
            BlockMissileHits(*record.collider);
        } else {
            UseExplosiveDamage(*record.collider, *actor);
        }
    }
}

static void ForgetActor(void* actor) {
    std::erase_if(sRecords, [actor](const HurtboxRecord& record) { return record.actor == actor; });
}

static constexpr s16 OBJ_SWITCH_TYPE_MASK = 7;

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

static void RegisterSamusMissileHits() {
    sRecords.clear();
    COND_HOOK(OnPlayDrawBegin, CVAR_PLAYABLE_SAMUS_VALUE, RecordHurtboxes);
    COND_HOOK(ShouldActorUpdate, CVAR_PLAYABLE_SAMUS_VALUE, FilterMissileHits);
    COND_HOOK(OnActorDestroy, CVAR_PLAYABLE_SAMUS_VALUE, ForgetActor);
    COND_ID_HOOK(OnActorInit, ACTOR_OBJ_SWITCH, CVAR_PLAYABLE_SAMUS_VALUE, LetMissilesHitEyeSwitch);
    COND_ID_HOOK(OnActorInit, ACTOR_OBJ_KIBAKO2, CVAR_PLAYABLE_SAMUS_VALUE, LetShotsBreakLargeCrate);
    COND_HOOK(OnSceneInit, CVAR_PLAYABLE_SAMUS_VALUE, [](int16_t) { sRecords.clear(); });
}

static RegisterShipInitFunc initFunc(RegisterSamusMissileHits, { CVAR_PLAYABLE_SAMUS_NAME });
