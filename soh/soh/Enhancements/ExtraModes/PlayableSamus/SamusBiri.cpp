#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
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
#include "overlays/actors/ovl_En_Bili/z_en_bili.h"
#include "overlays/actors/ovl_En_Vali/z_en_vali.h"
extern PlayState* gPlayState;
void EnBili_FloatIdle(EnBili* biri, PlayState* play);
void EnBili_ApproachPlayer(EnBili* biri, PlayState* play);
void EnBili_SetNewHomeHeight(EnBili* biri, PlayState* play);
void EnBili_Recoil(EnBili* biri, PlayState* play);
void EnVali_FloatIdle(EnVali* bari, PlayState* play);
void EnVali_Attacked(EnVali* bari, PlayState* play);
void EnVali_Retaliate(EnVali* bari, PlayState* play);
}

namespace {

struct ChargeCycle {
    s16 calmFrames;
    s16 chargedFrames;
    // Its sparks: how far from its center, and how far above it, they crackle.
    f32 sparkSpread;
    f32 sparkRise;
    s16 sparkScale;
};

struct JellyState {
    bool charged = false;
    s16 timer = 0;
    s16 windUp = 0;
    // Whether its hurtbox bounced hits in the collision check this frame's hits came from.
    bool guarded = false;
};

} // namespace

static constexpr ChargeCycle BIRI_CYCLE = { 50, 40, 5.0f, 2.5f, 15 };
static constexpr ChargeCycle BARI_CYCLE = { 60, 50, 12.0f, 10.0f, 17 };
// It charges only while she's this close; farther off it waits, calm, for her to come.
static constexpr f32 ENGAGE_RANGE = 400.0f;
// While she's closer than this to it charged, it winds up and arcs to her; at the strike she must still be in reach.
static constexpr f32 ZAP_RANGE = 150.0f;
static constexpr f32 ZAP_REACH = 175.0f;
static constexpr s16 WIND_UP_FRAMES = 12;
// Calm frames it keeps at least, after being busy (hurt, stunned, retreating) and after an arc.
static constexpr s16 MIN_CALM_FRAMES = 20;
// Vanilla's touch shock: half a heart, through the player's electrified hit.
static constexpr u8 ZAP_DAMAGE = 8;
static constexpr f32 ARC_SEGMENT_LENGTH = 22.0f;
static constexpr f32 ARC_JITTER = 10.0f;
static constexpr s32 MAX_ARC_SEGMENTS = 10;
static constexpr s16 ARC_LIFE = 7;
// A Bari dies and splits into its Biri this much faster, and they fly apart as much faster.
static constexpr f32 SPLIT_SPEED_SCALE = 1.5f;
static constexpr s16 VANILLA_FLY_APART_FRAMES = 25;
static constexpr s32 EXPLOSIVE_DAMAGE_INDEX = 3;

static constexpr Color_RGBA8 SPARK_PRIM = { 255, 255, 255, 255 };
static constexpr Color_RGBA8 SPARK_ENV = { 200, 255, 255, 255 };

static std::unordered_map<const Actor*, JellyState> sJellies;

// The arcs' hitboxes. They live for the whole run, so no collision check is ever left holding a freed one.
static std::array<ColliderCylinder, 4> sZapColliders;
static u32 sZapFrame = 0;
static size_t sZapsThisFrame = 0;

[[nodiscard]] static bool IsActive() {
    return CVAR_PLAYABLE_SAMUS_VALUE && CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_VALUE;
}

[[nodiscard]] static bool IsBiri(const Actor& actor) {
    return actor.id == ACTOR_EN_BILI;
}

[[nodiscard]] static const ChargeCycle& CycleFor(const Actor& actor) {
    return IsBiri(actor) ? BIRI_CYCLE : BARI_CYCLE;
}

[[nodiscard]] static ColliderCylinder& Hurtbox(Actor& actor) {
    return IsBiri(actor) ? reinterpret_cast<EnBili&>(actor).collider : reinterpret_cast<EnVali&>(actor).bodyCollider;
}

// Only while drifting about can it charge; hurt, stunned, frozen, climbing or dying, it's calm.
[[nodiscard]] static bool CanCharge(Actor& actor) {
    if ((actor.update == nullptr) || (actor.colChkInfo.health == 0)) {
        return false;
    }
    if (IsBiri(actor)) {
        const EnBiliActionFunc action = reinterpret_cast<EnBili&>(actor).actionFunc;
        return (action == EnBili_FloatIdle) || (action == EnBili_ApproachPlayer) ||
               (action == EnBili_SetNewHomeHeight) || (action == EnBili_Recoil);
    }
    return reinterpret_cast<EnVali&>(actor).actionFunc == EnVali_FloatIdle;
}

[[nodiscard]] static s16 RandomCalmFrames(const ChargeCycle& cycle) {
    return static_cast<s16>(cycle.calmFrames * (0.5f + Rand_ZeroOne() * 0.5f));
}

// The middle of her hurtbox, where an arc strikes.
[[nodiscard]] static Vec3f HurtboxCenter(const Player& player) {
    const Cylinder16& dim = player.cylinder.dim;
    return { static_cast<f32>(dim.pos.x), static_cast<f32>(dim.pos.y + dim.yShift) + dim.height * 0.5f,
             static_cast<f32>(dim.pos.z) };
}

[[nodiscard]] static bool HasLineOfSight(const Vec3f& from, const Vec3f& to) {
    Vec3f posA = from;
    Vec3f posB = to;
    Vec3f result;
    CollisionPoly* poly = nullptr;
    s32 bgId = 0;
    return !BgCheck_EntityLineTest1(&gPlayState->colCtx, &posA, &posB, &result, &poly, true, true, true, true, &bgId);
}

[[nodiscard]] static bool CanStrike(const Actor& actor, f32 reach) {
    const Player& player = *GET_PLAYER(gPlayState);
    if (Player_InCsMode(gPlayState) || (player.actor.colChkInfo.health == 0) ||
        (actor.xzDistToPlayer > reach + player.cylinder.dim.radius)) {
        return false;
    }
    Vec3f target = HurtboxCenter(player);
    Vec3f from = actor.world.pos;
    return (Math_Vec3f_DistXYZ(&from, &target) <= reach) && HasLineOfSight(from, target);
}

[[nodiscard]] static s16 RandomYaw() {
    return static_cast<s16>(static_cast<s32>(Rand_ZeroOne() * 0x10000));
}

static void SpawnSpark(const Vec3f& pos, s16 yaw, s16 scale, s16 life, s16 bolts) {
    Vec3f sparkPos = pos;
    Color_RGBA8 prim = SPARK_PRIM;
    Color_RGBA8 env = SPARK_ENV;
    EffectSsLightning_Spawn(gPlayState, &sparkPos, &prim, &env, scale, yaw, life, bolts);
}

// Vanilla's discharge sparks, around its body.
static void Crackle(const Actor& actor, s16 scale, s16 bolts) {
    const ChargeCycle& cycle = CycleFor(actor);
    Vec3f pos = actor.world.pos;
    pos.x += Rand_CenteredFloat(cycle.sparkSpread * 2.0f);
    pos.y += cycle.sparkRise + Rand_CenteredFloat(5.0f);
    pos.z += Rand_CenteredFloat(cycle.sparkSpread * 2.0f);
    SpawnSpark(pos, RandomYaw(), scale, 6, bolts);
}

// A chain of lightning bolts along the line, each turned on screen to meet the next, as vanilla's branching bolts do.
static void DrawArc(const Vec3f& from, const Vec3f& to) {
    const s16 camYaw = Camera_GetInputDirYaw(GET_ACTIVE_CAM(gPlayState));
    const f32 rightX = -Math_CosS(camYaw);
    const f32 rightZ = Math_SinS(camYaw);
    Vec3f start = from;
    Vec3f end = to;
    const f32 length = Math_Vec3f_DistXYZ(&start, &end);
    const s32 segments = std::clamp(static_cast<s32>(std::ceil(length / ARC_SEGMENT_LENGTH)), 2, MAX_ARC_SEGMENTS);

    Vec3f point = from;
    for (s32 i = 1; i <= segments; i++) {
        const f32 t = static_cast<f32>(i) / segments;
        Vec3f next = { from.x + (to.x - from.x) * t, from.y + (to.y - from.y) * t, from.z + (to.z - from.z) * t };
        if (i < segments) {
            next.x += Rand_CenteredFloat(ARC_JITTER);
            next.y += Rand_CenteredFloat(ARC_JITTER);
            next.z += Rand_CenteredFloat(ARC_JITTER);
        }
        const f32 across = (next.x - point.x) * rightX + (next.z - point.z) * rightZ;
        const f32 up = next.y - point.y;
        const f32 screenLength = std::sqrt(across * across + up * up);
        if (screenLength >= 1.0f) {
            const s16 angle = static_cast<s16>(static_cast<s32>(std::atan2(up, across) * (0x8000 / M_PI)));
            const s16 scale = static_cast<s16>(std::max(1.0f, screenLength / 0.8f));
            SpawnSpark(point, static_cast<s16>(angle + 0x4000), scale, ARC_LIFE, 0);
        }
        point = next;
    }
    for (s32 i = 0; i < 3; i++) {
        SpawnSpark(to, RandomYaw(), 12, 6, 1);
    }
}

// Strikes her with vanilla's touch shock: a hitbox on her that carries the electric effect, so the player's own hit
// handling shocks her and Enemy Tuning scales the damage.
static void Zap(Actor& actor) {
    const u32 frame = gPlayState->gameplayFrames;
    if (sZapFrame != frame) {
        sZapFrame = frame;
        sZapsThisFrame = 0;
    }
    const Player& player = *GET_PLAYER(gPlayState);
    DrawArc(actor.world.pos, HurtboxCenter(player));
    Audio_PlayActorSound2(&actor, NA_SE_EN_BALINADE_THUNDER);
    if (sZapsThisFrame >= sZapColliders.size()) {
        return;
    }
    static ColliderCylinderInit sZapInit = {
        { COLTYPE_NONE, AT_ON | AT_TYPE_ENEMY, AC_NONE, OC1_NONE, OC2_NONE, COLSHAPE_CYLINDER },
        { ELEMTYPE_UNK0,
          { 0xFFCFFFFF, HIT_SPECIAL_EFFECT_ELECTRIC, ZAP_DAMAGE },
          { 0, 0, 0 },
          TOUCH_ON | TOUCH_SFX_NONE,
          BUMP_NONE,
          OCELEM_NONE },
        { 0, 0, 0, { 0, 0, 0 } },
    };
    ColliderCylinder& zap = sZapColliders[sZapsThisFrame++];
    Collider_InitCylinder(gPlayState, &zap);
    Collider_SetCylinder(gPlayState, &zap, &actor, &sZapInit);
    zap.dim = player.cylinder.dim;
    zap.dim.radius += 10;
    zap.dim.height += 20;
    zap.dim.yShift -= 10;
    CollisionCheck_SetAT(gPlayState, &gPlayState->colChkCtx, &zap.base);
}

// While charged, its hurtbox bounces hits without a hitmark; they're sorted before its update.
static void SetGuarded(Actor& actor, JellyState& state, bool guarded) {
    ColliderCylinder& hurtbox = Hurtbox(actor);
    state.guarded = guarded;
    if (guarded) {
        hurtbox.base.acFlags |= AC_HARD;
        hurtbox.info.bumperFlags |= BUMP_NO_HITMARK;
    } else {
        hurtbox.base.acFlags &= ~AC_HARD;
        hurtbox.info.bumperFlags &= ~BUMP_NO_HITMARK;
    }
}

// A Bari flickers as in vanilla's discharge, whose timer only its draw reads while it floats; other actions keep it.
static void SetFlicker(Actor& actor, bool lit) {
    if (!IsBiri(actor) && (reinterpret_cast<EnVali&>(actor).actionFunc == EnVali_FloatIdle)) {
        reinterpret_cast<EnVali&>(actor).lightningTimer = lit ? 1 : 0;
    }
}

static void EndCharge(Actor& actor, JellyState& state, s16 calmFrames) {
    state.charged = false;
    state.windUp = 0;
    state.timer = calmFrames;
    SetFlicker(actor, false);
}

// The damage table entry a hit that got through the bounce deals; a super missile deals four explosions.
static void SetTableDamage(Actor& actor, const ColliderInfo& info) {
    const DamageTable* table = actor.colChkInfo.damageTable;
    const u32 dmgFlags = info.acHitInfo->toucher.dmgFlags;
    if ((table == nullptr) || (dmgFlags == 0)) {
        return;
    }
    const bool superMissile = SamusDamageRules_GetWeapon(info.acHit) == SamusWeapon::SuperMissile;
    const s32 index = superMissile ? EXPLOSIVE_DAMAGE_INDEX : (31 - std::countl_zero(dmgFlags));
    const u8 entry = table->table[index];
    const s32 damage = (entry & 0xF) * (superMissile ? SAMUS_SUPER_MISSILE_DAMAGE_MULTIPLIER : 1);
    actor.colChkInfo.damage = static_cast<u8>(std::min(damage, 0xFF));
    actor.colChkInfo.damageEffect = entry >> 4;
}

static void Fizzle(Actor& actor, const ColliderInfo& info) {
    const Vec3f hitPos = { static_cast<f32>(info.bumper.hitPos.x), static_cast<f32>(info.bumper.hitPos.y),
                           static_cast<f32>(info.bumper.hitPos.z) };
    for (s32 i = 0; i < 3; i++) {
        SpawnSpark(hitPos, RandomYaw(), 10, 5, 1);
    }
    if (!SamusAudio_Play(SamusSfx::DudShot)) {
        Audio_PlayActorSound2(&actor, NA_SE_EN_BALINADE_BL_SPARK);
    }
}

// Her beams fizzle on it while charged; missiles, bombs and anything else get through with their table damage.
static void SortHits(Actor& actor, const JellyState& state) {
    ColliderCylinder& hurtbox = Hurtbox(actor);
    if (!state.guarded) {
        return;
    }
    ColliderInfo& info = hurtbox.info;
    const bool hit = (hurtbox.base.acFlags & AC_HIT) && (info.bumperFlags & BUMP_HIT) && (info.acHitInfo != nullptr);
    hurtbox.base.acFlags &= ~AC_BOUNCED;
    if (!hit) {
        return;
    }
    const std::optional<SamusWeapon> weapon = SamusDamageRules_GetWeapon(info.acHit);
    if ((weapon == SamusWeapon::Beam) || (weapon == SamusWeapon::ChargedBeam)) {
        hurtbox.base.acFlags &= ~AC_HIT;
        info.bumperFlags &= ~BUMP_HIT;
        actor.colChkInfo.damage = 0;
        actor.colChkInfo.damageEffect = 0;
        Fizzle(actor, info);
    } else {
        SetTableDamage(actor, info);
    }
}

static void BeforeJellyUpdate(void* actorPtr, bool* result) {
    Actor& actor = *static_cast<Actor*>(actorPtr);
    if (!*result) {
        return;
    }
    if (auto it = sJellies.find(&actor); it != sJellies.end()) {
        SortHits(actor, it->second);
    }
}

static void UpdateCharge(Actor& actor, JellyState& state) {
    const ChargeCycle& cycle = CycleFor(actor);
    if (!CanCharge(actor)) {
        if (state.charged) {
            EndCharge(actor, state, MIN_CALM_FRAMES);
        }
        state.timer = std::max(state.timer, MIN_CALM_FRAMES);
        return;
    }
    const bool engaged = actor.xzDistToPlayer <= ENGAGE_RANGE;

    if (!state.charged) {
        if (state.timer > 0) {
            state.timer--;
        } else if (engaged) {
            state.charged = true;
            state.timer = cycle.chargedFrames;
        } else {
            state.timer = RandomCalmFrames(cycle);
        }
        return;
    }

    if (state.windUp > 0) {
        state.windUp--;
        Crackle(actor, 20, 2);
        if (state.windUp & 1) {
            Actor_SetColorFilter(&actor, -0x8000, 255, 0x2000, 1);
        }
        if (state.windUp == 0) {
            if (CanStrike(actor, ZAP_REACH)) {
                Zap(actor);
            } else {
                for (s32 i = 0; i < 4; i++) {
                    Crackle(actor, 20, 1);
                }
            }
            EndCharge(actor, state, cycle.calmFrames);
            return;
        }
    } else if (!engaged || (--state.timer <= 0)) {
        EndCharge(actor, state, cycle.calmFrames);
        return;
    } else if (CanStrike(actor, ZAP_RANGE)) {
        state.windUp = WIND_UP_FRAMES;
        Audio_PlayActorSound2(&actor, NA_SE_EN_BALINADE_BL_SPARK);
    } else if ((gPlayState->gameplayFrames & 1) == 0) {
        Crackle(actor, cycle.sparkScale, 1);
    }
    SetFlicker(actor, gPlayState->gameplayFrames & 1);
    Actor_PlaySfx_Flagged(&actor, NA_SE_EN_BIRI_SPARK - SFX_FLAG);
}

// A dying Bari's last discharge and retaliation run faster, so it splits sooner.
static void HurrySplit(EnVali& bari) {
    if (bari.actor.colChkInfo.health != 0) {
        return;
    }
    if ((bari.actionFunc == EnVali_Attacked) && (bari.lightningTimer > 1) && (gPlayState->gameplayFrames & 1)) {
        bari.lightningTimer--;
    } else if (bari.actionFunc == EnVali_Retaliate) {
        bari.skelAnime.playSpeed = SPLIT_SPEED_SCALE;
    }
}

static void UpdateJelly(void* actorPtr) {
    Actor& actor = *static_cast<Actor*>(actorPtr);
    auto [it, added] = sJellies.try_emplace(&actor);
    JellyState& state = it->second;
    if (added) {
        state.timer = RandomCalmFrames(CycleFor(actor));
    }
    if (!IsBiri(actor)) {
        HurrySplit(reinterpret_cast<EnVali&>(actor));
    }
    UpdateCharge(actor, state);
    SetGuarded(actor, state, state.charged && (actor.update != nullptr));
}

// The Biri a dying Bari splits into fly apart faster, covering the same ground.
static void HurryFlyApart(void* actorPtr) {
    EnBili& biri = *static_cast<EnBili*>(actorPtr);
    if (biri.actor.params == EN_BILI_TYPE_VALI_SPAWNED) {
        biri.timer = static_cast<s16>(VANILLA_FLY_APART_FRAMES / SPLIT_SPEED_SCALE);
        biri.actor.speedXZ *= SPLIT_SPEED_SCALE;
    }
}

static void ForgetJelly(void* actor) {
    sJellies.erase(static_cast<const Actor*>(actor));
}

// Jellies already in the scene drop their charge when the changes turn off.
static void CalmLiveJellies() {
    if (gPlayState == nullptr) {
        return;
    }
    for (Actor* actor = gPlayState->actorCtx.actorLists[ACTORCAT_ENEMY].head; actor != nullptr; actor = actor->next) {
        if ((actor->id == ACTOR_EN_BILI) || (actor->id == ACTOR_EN_VALI)) {
            JellyState state;
            SetGuarded(*actor, state, false);
            SetFlicker(*actor, false);
        }
    }
}

static void RegisterSamusBiri() {
    const bool active = IsActive();
    CalmLiveJellies();
    sJellies.clear();
    COND_ID_HOOK(ShouldActorUpdate, ACTOR_EN_BILI, active, BeforeJellyUpdate);
    COND_ID_HOOK(OnActorUpdate, ACTOR_EN_BILI, active, UpdateJelly);
    COND_ID_HOOK(OnActorDestroy, ACTOR_EN_BILI, active, ForgetJelly);
    COND_ID_HOOK(OnActorInit, ACTOR_EN_BILI, active, HurryFlyApart);
    COND_ID_HOOK(ShouldActorUpdate, ACTOR_EN_VALI, active, BeforeJellyUpdate);
    COND_ID_HOOK(OnActorUpdate, ACTOR_EN_VALI, active, UpdateJelly);
    COND_ID_HOOK(OnActorDestroy, ACTOR_EN_VALI, active, ForgetJelly);
    COND_HOOK(OnSceneInit, active, [](int16_t) { sJellies.clear(); });
}

static RegisterShipInitFunc initFunc(RegisterSamusBiri,
                                     { CVAR_PLAYABLE_SAMUS_NAME, CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_NAME });
