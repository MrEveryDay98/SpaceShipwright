#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdlib>
#include <initializer_list>
#include <optional>
#include <unordered_map>
#include <vector>

#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusAudio.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusAura.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusBeam.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusColliders.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusDamageRules.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusPowerBomb.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ShipInit.hpp"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "overlays/actors/ovl_En_Test/z_en_test.h"
#include "overlays/actors/ovl_En_Zf/z_en_zf.h"
#include "overlays/effects/ovl_Effect_Ss_HitMark/z_eff_ss_hitmark.h"
extern PlayState* gPlayState;
}

namespace {

using WeaponMask = u8;
using Multipliers = std::array<f32, static_cast<size_t>(SamusWeapon::Count)>;

struct WeaponMultiplier {
    SamusWeapon weapon;
    f32 multiplier;
};

struct DamageRule {
    s16 actorId;
    std::optional<s16> params = std::nullopt;
    // Uncharged beam hits taken without flinching before one gets through, carrying their damage with it.
    u8 poise = 0;
    // Weapons whose hits from the front are scaled by guardMultiplier; at 0 they ricochet.
    WeaponMask guarded = 0;
    f32 guardMultiplier = 0.0f;
    // When set, the guard only holds while this returns true.
    bool (*isGuarding)(const Actor&) = nullptr;
    Multipliers multipliers;
};

struct PoiseState {
    u8 absorbedHits = 0;
    s32 storedDamage = 0;
    u32 lastHitFrame = 0;
};

} // namespace

[[nodiscard]] static constexpr WeaponMask Mask(SamusWeapon weapon) {
    return static_cast<WeaponMask>(1 << static_cast<u8>(weapon));
}

[[nodiscard]] static constexpr Multipliers Scale(std::initializer_list<WeaponMultiplier> changes = {}) {
    Multipliers multipliers{};
    multipliers.fill(1.0f);
    for (const WeaponMultiplier& change : changes) {
        multipliers[static_cast<size_t>(change.weapon)] = change.multiplier;
    }
    return multipliers;
}

static constexpr WeaponMask UNCHARGED_BEAM = Mask(SamusWeapon::Beam);
static constexpr WeaponMask ALL_BEAMS = Mask(SamusWeapon::Beam) | Mask(SamusWeapon::ChargedBeam);
static constexpr s16 CLUB_MOBLIN = 0;

// A Stalfos holds its shield up unless it's attacking, recoiling, hurt, rising or has had its shield knocked aside.
[[nodiscard]] static bool StalfosIsGuarding(const Actor& actor) {
    const EnTest& stalfos = reinterpret_cast<const EnTest&>(actor);
    if (!(stalfos.shieldCollider.base.acFlags & AC_ON)) {
        return false;
    }
    switch (stalfos.unk_7C8) {
        case 0x4:  // Jumping up.
        case 0xA:  // Idle.
        case 0xC:  // Falling.
        case 0xD:  // Walking behind its shield.
        case 0xE:  // Turning in place.
        case 0xF:  // Circling.
        case 0x14: // Jumping back.
        case 0x15: // Stopped behind its shield.
        case 0x16: // Lowering its shield.
        case 0x18: // Sidestepping.
            return true;
        default:
            return false;
    }
}

// Lizalfos and Dinolfos drop their guard to attack, and while hurt.
[[nodiscard]] static bool LizalfosIsGuarding(const Actor& actor) {
    switch (reinterpret_cast<const EnZf&>(actor).action) {
        case ENZF_ACTION_RECOIL_FROM_BLOCKED_SLASH:
        case ENZF_ACTION_SLASH:
        case ENZF_ACTION_JUMP_FORWARD:
        case ENZF_ACTION_STUNNED:
        case ENZF_ACTION_DIE:
        case ENZF_ACTION_DAMAGED:
            return false;
        default:
            return true;
    }
}

// A guard covers shots arriving within this angle either side of straight on, so the sides and back are open.
static constexpr s16 GUARD_HALF_ARC = 0x2800;
// An enemy left alone this long regains its poise; damage it absorbed still waits for its next hit.
static constexpr u32 POISE_RECOVERY_FRAMES = 40;
static constexpr u8 ABSORBED_FLASH_FRAMES = 8;

// Every guard leaves the sides and back open, so no enemy needs more than the Power Beam, which logic counts as a
// sword.
static const DamageRule sRules[] = {
    { .actorId = ACTOR_EN_IK,
      .poise = 4,
      .guarded = UNCHARGED_BEAM,
      .multipliers = Scale({ { SamusWeapon::Missile, 2.0f }, { SamusWeapon::Bomb, 2.0f } }) },
    { .actorId = ACTOR_EN_TEST,
      .poise = 3,
      .guarded = UNCHARGED_BEAM,
      .isGuarding = StalfosIsGuarding,
      .multipliers = Scale() },
    { .actorId = ACTOR_EN_AM, .guarded = ALL_BEAMS, .multipliers = Scale() },
    { .actorId = ACTOR_EN_VM, .multipliers = Scale({ { SamusWeapon::Beam, 0.0f } }) },
    { .actorId = ACTOR_EN_DODONGO, .poise = 2, .guarded = ALL_BEAMS, .guardMultiplier = 0.5f, .multipliers = Scale() },
    { .actorId = ACTOR_EN_ZF,
      .params = ENZF_TYPE_DINOLFOS,
      .poise = 3,
      .guarded = UNCHARGED_BEAM,
      .isGuarding = LizalfosIsGuarding,
      .multipliers = Scale() },
    { .actorId = ACTOR_EN_ZF,
      .poise = 2,
      .guarded = UNCHARGED_BEAM,
      .isGuarding = LizalfosIsGuarding,
      .multipliers = Scale() },
    { .actorId = ACTOR_EN_WF, .poise = 2, .multipliers = Scale() },
    { .actorId = ACTOR_EN_GELDB, .poise = 3, .multipliers = Scale() },
    { .actorId = ACTOR_EN_MB, .params = CLUB_MOBLIN, .poise = 3, .multipliers = Scale() },
    { .actorId = ACTOR_EN_RD, .poise = 3, .multipliers = Scale() },
    { .actorId = ACTOR_EN_DH, .poise = 3, .multipliers = Scale() },
};

static std::unordered_map<const Actor*, PoiseState> sPoise;

[[nodiscard]] static const DamageRule* FindRule(const Actor& actor) {
    for (const DamageRule& rule : sRules) {
        if ((rule.actorId == actor.id) && (!rule.params.has_value() || (*rule.params == actor.params))) {
            return &rule;
        }
    }
    return nullptr;
}

std::optional<SamusWeapon> SamusDamageRules_GetWeapon(const Collider* attacker) {
    if ((attacker == nullptr) || (attacker->actor == nullptr)) {
        return std::nullopt;
    }
    const Actor& actor = *attacker->actor;
    if (actor.id == SamusBeam_GetActorId()) {
        switch (actor.params) {
            case SAMUS_SHOT_CHARGED_BEAM:
            case SAMUS_SHOT_CHARGED_ICE_BEAM:
            case SAMUS_SHOT_CHARGED_FIRE_BEAM:
                return SamusWeapon::ChargedBeam;
            case SAMUS_SHOT_MISSILE:
                return SamusWeapon::Missile;
            case SAMUS_SHOT_SUPER_MISSILE:
                return SamusWeapon::SuperMissile;
            default:
                return SamusWeapon::Beam;
        }
    }
    if (SamusPowerBomb_IsPowerBomb(actor)) {
        return SamusWeapon::PowerBomb;
    }
    if ((actor.id == ACTOR_EN_BOM) || (actor.id == ACTOR_EN_BOMBF)) {
        return SamusWeapon::Bomb;
    }
    if (SamusAura_IsAura(actor)) {
        return SamusWeapon::Body;
    }
    return std::nullopt;
}

// Shots travel along their own heading; anything else hits along the line from where it is.
[[nodiscard]] static bool HitsFront(const Actor& target, const Actor& attacker) {
    Vec3f from = attacker.world.pos;
    Vec3f to = target.world.pos;
    const s16 travelYaw = (attacker.id == SamusBeam_GetActorId()) ? attacker.world.rot.y : Math_Vec3f_Yaw(&from, &to);
    const s16 offStraightOn = static_cast<s16>(travelYaw - (target.shape.rot.y + 0x8000));
    return std::abs(offStraightOn) <= GUARD_HALF_ARC;
}

static void ClearHits(std::span<Collider* const> hurtboxes) {
    for (Collider* hurtbox : hurtboxes) {
        hurtbox->acFlags &= ~AC_HIT;
        SamusColliders_ForEachInfo(*hurtbox, [](ColliderInfo& info) { info.bumperFlags &= ~BUMP_HIT; });
    }
}

static void Ricochet(Actor& actor, std::span<Collider* const> hurtboxes, Vec3f hitPos) {
    ClearHits(hurtboxes);
    actor.colChkInfo.damage = 0;
    actor.colChkInfo.damageEffect = 0;
    EffectSsHitMark_SpawnFixedScale(gPlayState, EFFECT_HITMARK_METAL, &hitPos);
    if (!SamusAudio_Play(SamusSfx::DudShot)) {
        Audio_PlayActorSound2(&actor, NA_SE_IT_SHIELD_REFLECT_SW);
    }
}

bool SamusDamageRules_BreaksGuard(const Actor* attacker) {
    if ((attacker == nullptr) || (attacker->id != SamusBeam_GetActorId())) {
        return false;
    }
    switch (attacker->params) {
        case SAMUS_SHOT_CHARGED_BEAM:
        case SAMUS_SHOT_CHARGED_ICE_BEAM:
        case SAMUS_SHOT_CHARGED_FIRE_BEAM:
        case SAMUS_SHOT_MISSILE:
        case SAMUS_SHOT_SUPER_MISSILE:
            return true;
        default:
            return false;
    }
}

// The hookshot and boomerang only stun most enemies, through a damage table entry that does no damage. Those hits are
// dropped, so they do nothing; hits that do damage stay. Bosses keep theirs, since some fights are built on them.
[[nodiscard]] static bool IsStunOnlyHit(const Actor& actor, const ColliderInfo& info) {
    const DamageTable* table = actor.colChkInfo.damageTable;
    if ((table == nullptr) || (info.acHitInfo == nullptr) || (actor.category == ACTORCAT_BOSS)) {
        return false;
    }
    const u32 dmgFlags = info.acHitInfo->toucher.dmgFlags;
    if ((dmgFlags != DMG_BOOMERANG) && (dmgFlags != DMG_HOOKSHOT)) {
        return false;
    }
    const s32 index = std::countr_zero(dmgFlags);
    return (table->table[index] & 0xF) == 0;
}

static void DropStunOnlyHits(Actor& actor, std::span<Collider* const> hitHurtboxes) {
    bool dropped = false;
    bool otherHits = false;
    for (Collider* hurtbox : hitHurtboxes) {
        bool stillHit = false;
        SamusColliders_ForEachInfo(*hurtbox, [&](ColliderInfo& info) {
            if (!(info.bumperFlags & BUMP_HIT)) {
                return;
            }
            if (IsStunOnlyHit(actor, info)) {
                info.bumperFlags &= ~BUMP_HIT;
                dropped = true;
                return;
            }
            stillHit = true;
        });
        if (!stillHit) {
            hurtbox->acFlags &= ~AC_HIT;
        }
        otherHits = otherHits || stillHit;
    }
    if (dropped && !otherHits) {
        actor.colChkInfo.damageEffect = 0;
    }
}

[[nodiscard]] static bool IsGuarding(const Actor& actor, const DamageRule& rule, SamusWeapon weapon,
                                     const Actor& attacker) {
    return (rule.guarded & Mask(weapon)) && ((rule.isGuarding == nullptr) || rule.isGuarding(actor)) &&
           HitsFront(actor, attacker);
}

bool SamusDamageRules_RicochetsHit(const Actor& actor, const ColliderInfo& hurtboxInfo) {
    if (!CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_VALUE) {
        return false;
    }
    const DamageRule* rule = FindRule(actor);
    const std::optional<SamusWeapon> weapon = SamusDamageRules_GetWeapon(hurtboxInfo.acHit);
    if ((rule == nullptr) || !weapon.has_value()) {
        return false;
    }
    f32 multiplier = rule->multipliers[static_cast<size_t>(*weapon)];
    if (IsGuarding(actor, *rule, *weapon, *hurtboxInfo.acHit->actor)) {
        multiplier *= rule->guardMultiplier;
    }
    return multiplier <= 0.0f;
}

// Scales this frame's damage by the weapon and guard, ricocheting a fully guarded hit. Returns whether only uncharged
// beams got through, or nothing if no hit did.
[[nodiscard]] static std::optional<bool> ApplyArmor(Actor& actor, const DamageRule& rule,
                                                    std::span<Collider* const> hitHurtboxes) {
    bool anyHit = false;
    bool onlyUnchargedBeams = true;
    f32 multiplier = 0.0f;
    Vec3f hitPos = actor.focus.pos;
    for (Collider* hurtbox : hitHurtboxes) {
        SamusColliders_ForEachInfo(*hurtbox, [&](const ColliderInfo& info) {
            if (!(info.bumperFlags & BUMP_HIT)) {
                return;
            }
            anyHit = true;
            const std::optional<SamusWeapon> weapon = SamusDamageRules_GetWeapon(info.acHit);
            if (!weapon.has_value()) {
                onlyUnchargedBeams = false;
                multiplier = std::max(multiplier, 1.0f);
                return;
            }
            f32 weaponMultiplier = rule.multipliers[static_cast<size_t>(*weapon)];
            if (IsGuarding(actor, rule, *weapon, *info.acHit->actor)) {
                weaponMultiplier *= rule.guardMultiplier;
                hitPos = { static_cast<f32>(info.bumper.hitPos.x), static_cast<f32>(info.bumper.hitPos.y),
                           static_cast<f32>(info.bumper.hitPos.z) };
            }
            multiplier = std::max(multiplier, weaponMultiplier);
            onlyUnchargedBeams = onlyUnchargedBeams && (*weapon == SamusWeapon::Beam);
        });
    }
    if (!anyHit) {
        return std::nullopt;
    }
    if (multiplier <= 0.0f) {
        Ricochet(actor, hitHurtboxes, hitPos);
        return std::nullopt;
    }
    s32 damage = actor.colChkInfo.damage;
    if (damage > 0) {
        damage = std::max(1, static_cast<s32>(std::lround(damage * multiplier)));
    }
    actor.colChkInfo.damage = static_cast<u8>(std::min(damage, 0xFF));
    return onlyUnchargedBeams;
}

// Frozen enemies whose hits this frame already had their armor applied.
static std::vector<const Actor*> sArmoredWhileFrozen;
static u32 sArmoredWhileFrozenFrame = 0;

void SamusDamageRules_ApplyToFrozen(Actor& actor, std::span<Collider* const> hitHurtboxes) {
    if (!CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_VALUE) {
        return;
    }
    if (sArmoredWhileFrozenFrame != gPlayState->gameplayFrames) {
        sArmoredWhileFrozen.clear();
        sArmoredWhileFrozenFrame = gPlayState->gameplayFrames;
    }
    sArmoredWhileFrozen.push_back(&actor);
    DropStunOnlyHits(actor, hitHurtboxes);
    if (const DamageRule* rule = FindRule(actor)) {
        (void)ApplyArmor(actor, *rule, hitHurtboxes);
    }
}

void SamusDamageRules_Apply(Actor& actor, std::span<Collider* const> hitHurtboxes) {
    if (!CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_VALUE) {
        return;
    }
    if ((sArmoredWhileFrozenFrame == gPlayState->gameplayFrames) &&
        (std::find(sArmoredWhileFrozen.begin(), sArmoredWhileFrozen.end(), &actor) != sArmoredWhileFrozen.end())) {
        return;
    }
    DropStunOnlyHits(actor, hitHurtboxes);
    const DamageRule* rule = FindRule(actor);
    if (rule == nullptr) {
        return;
    }
    const std::optional<bool> onlyUnchargedBeams = ApplyArmor(actor, *rule, hitHurtboxes);
    if (!onlyUnchargedBeams.has_value() || (rule->poise == 0)) {
        return;
    }

    const s32 damage = actor.colChkInfo.damage;
    PoiseState& poise = sPoise[&actor];
    const u32 frame = gPlayState->gameplayFrames;
    if (frame - poise.lastHitFrame > POISE_RECOVERY_FRAMES) {
        poise.absorbedHits = 0;
    }
    poise.lastHitFrame = frame;
    const s32 total = std::min(damage + poise.storedDamage, 0xFF);
    if (*onlyUnchargedBeams && (damage > 0) && (total < actor.colChkInfo.health) &&
        (poise.absorbedHits < rule->poise)) {
        poise.absorbedHits++;
        poise.storedDamage = total;
        ClearHits(hitHurtboxes);
        actor.colChkInfo.damage = 0;
        actor.colChkInfo.damageEffect = 0;
        Actor_SetColorFilter(&actor, 0x4000, 255, 0, ABSORBED_FLASH_FRAMES);
        return;
    }
    poise.absorbedHits = 0;
    poise.storedDamage = 0;
    actor.colChkInfo.damage = static_cast<u8>(total);
}

// Enemies that block or dodge arrows and the hookshot (Stalfos, Wolfos, Lizalfos, Gerudo fighters, Dark Link) do the
// same for Samus's shots while they're in flight.
static void SeeShotsAsProjectiles(Actor* item, bool* should) {
    if ((item->id == SamusBeam_GetActorId()) && (item->speedXZ > 0.0f)) {
        *should = true;
    }
}

static void RegisterSamusDamageRules() {
    sPoise.clear();
    const bool active = CVAR_PLAYABLE_SAMUS_VALUE && CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_VALUE;
    COND_HOOK(OnActorDestroy, active, [](void* actor) { sPoise.erase(static_cast<const Actor*>(actor)); });
    COND_HOOK(OnSceneInit, active, [](int16_t) { sPoise.clear(); });
    COND_VB_SHOULD(VB_BE_INCOMING_PROJECTILE, active, { SeeShotsAsProjectiles(va_arg(args, Actor*), should); });
}

static RegisterShipInitFunc initFunc(RegisterSamusDamageRules,
                                     { CVAR_PLAYABLE_SAMUS_NAME, CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_NAME });
