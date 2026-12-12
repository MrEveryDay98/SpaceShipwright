#include <cmath>
#include <cstdlib>
#include <optional>
#include <unordered_map>

#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusAbilities.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusBeam.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusDamageRules.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ShipInit.hpp"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "overlays/actors/ovl_En_Bigokuta/z_en_bigokuta.h"
extern PlayState* gPlayState;
// Circling the pool, and turning around to circle the other way, from z_en_bigokuta.c.
void func_809BDC08(EnBigokuta* octo, PlayState* play);
void func_809BDFC8(EnBigokuta* octo, PlayState* play);
}

static constexpr s16 OKUTA_ROCK_PARAMS = 0x10;
// Its turn around steps this much again each frame on top of vanilla's, and it loses patience twice as fast.
static constexpr s16 EXTRA_TURN_STEP = 0x800;
// Vanilla's test for losing sight of her: past the middle of the pool sideways, or ahead but off its nose while she
// looks away.
static constexpr f32 POOL_RADIUS = 263.0f;
static constexpr s16 SIGHT_ARC = 0x1B00;
static constexpr s16 SAMUS_FACING_ARC = 0x2000;
// A barrage starts as it turns around, except after ramming her. It spits rocks while it faces her, inside the arc the
// projectile lead accepts.
static constexpr s16 BARRAGE_SHOTS = 4;
static constexpr s16 BARRAGE_INTERVAL_FRAMES = 4;
static constexpr s16 BARRAGE_WINDOW_FRAMES = 30;
static constexpr s16 BARRAGE_COOLDOWN_FRAMES = 60;
static constexpr s16 BARRAGE_ARC = 0x1C00;
static constexpr f32 BARRAGE_MIN_DISTANCE = 180.0f;
// Clear of its own colliders, which reach 62 units ahead.
static constexpr f32 ROCK_FORWARD = 110.0f;
static constexpr f32 ROCK_HEIGHT = 45.0f;
// Its damage table only lets the Kokiri Sword, sticks and jump slashes hurt it.
static constexpr u8 BEAM_DAMAGE = 1;
static constexpr u8 CHARGED_BEAM_DAMAGE = 2;
static constexpr u8 MISSILE_DAMAGE = 1;
static constexpr u8 SUPER_MISSILE_DAMAGE = 2;
static constexpr u8 BACK_MISSILE_MULTIPLIER = 2;
// Its own code takes damage only while she's outside this arc of its front.
static constexpr s16 FRONT_ARC = 0x4000;

struct BigOctoState {
    EnBigokutaActionFunc lastAction = nullptr;
    bool turnAfterRam = false;
    s16 barrageFrames = 0;
    s16 shotsLeft = 0;
    s16 shotTimer = 0;
    s16 cooldown = 0;
};

static std::unordered_map<const Actor*, BigOctoState> sStates;

[[nodiscard]] static bool IsTougher() {
    return CVAR_PLAYABLE_SAMUS_VALUE && CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_VALUE;
}

[[nodiscard]] static u8 BeamDamage(SamusWeapon weapon, const Actor& shot) {
    if (weapon == SamusWeapon::ChargedBeam) {
        return CHARGED_BEAM_DAMAGE;
    }
    const bool doubled =
        (shot.params == SAMUS_SHOT_POWER_BEAM) && (SamusAbilities_GetSwordPower() == SamusSwordPower::BigSword);
    return doubled ? BEAM_DAMAGE * 2 : BEAM_DAMAGE;
}

// Gives Samus's hits on its weak point damage; its own code still takes it only from behind. Missiles that reach its
// back skip the explosive dive and deal double.
static void DamageWeakPoint(EnBigokuta& octo) {
    ColliderJntSph& weakPoint = octo.collider;
    if (!(weakPoint.base.acFlags & AC_HIT) || (weakPoint.count == 0)) {
        return;
    }
    const ColliderInfo& info = weakPoint.elements[0].info;
    const std::optional<SamusWeapon> weapon = SamusDamageRules_GetWeapon(info.acHit);
    if (!(info.bumperFlags & BUMP_HIT) || !weapon.has_value()) {
        return;
    }
    CollisionCheckInfo& colChk = octo.actor.colChkInfo;
    switch (*weapon) {
        case SamusWeapon::Beam:
        case SamusWeapon::ChargedBeam:
            if ((colChk.damage == 0) && (colChk.damageEffect == 0)) {
                colChk.damage = BeamDamage(*weapon, *info.acHit->actor);
            }
            break;
        case SamusWeapon::Missile:
        case SamusWeapon::SuperMissile:
            if (CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_VALUE && !Actor_IsFacingPlayer(&octo.actor, FRONT_ARC)) {
                const u8 damage = (*weapon == SamusWeapon::SuperMissile) ? SUPER_MISSILE_DAMAGE : MISSILE_DAMAGE;
                colChk.damage = damage * BACK_MISSILE_MULTIPLIER;
                colChk.damageEffect = 0;
            }
            break;
        default:
            break;
    }
}

[[nodiscard]] static bool HasLostSamus(EnBigokuta& octo) {
    Player& player = *GET_PLAYER(gPlayState);
    Vec3f local;
    Actor_WorldToActorCoords(&octo.actor, &local, &player.actor.world.pos);
    return (fabsf(local.x) > POOL_RADIUS) || ((local.z > 0.0f) && !Actor_IsFacingPlayer(&octo.actor, SIGHT_ARC) &&
                                              !Player_IsFacingActor(&octo.actor, SAMUS_FACING_ARC, gPlayState));
}

static void BeforeBigOctoUpdate(void* actorPtr, bool* result) {
    EnBigokuta& octo = *static_cast<EnBigokuta*>(actorPtr);
    if (!*result) {
        return;
    }
    DamageWeakPoint(octo);
    if (!IsTougher() || (octo.actor.colChkInfo.health == 0)) {
        return;
    }
    if ((octo.actionFunc == func_809BDFC8) && (octo.unk_196 == 0)) {
        Math_ScaledStepToS(&octo.actor.shape.rot.y, octo.actor.world.rot.x, EXTRA_TURN_STEP);
    } else if ((octo.actionFunc == func_809BDC08) && (octo.unk_196 > 1) && HasLostSamus(octo)) {
        octo.unk_196--;
    }
}

static void SpitRock(EnBigokuta& octo, const Vec3f& from) {
    if (Actor_Spawn(&gPlayState->actorCtx, gPlayState, ACTOR_EN_OKUTA, from.x, from.y, from.z, 0,
                    octo.actor.shape.rot.y, 0, OKUTA_ROCK_PARAMS) != nullptr) {
        Audio_PlayActorSound2(&octo.actor, NA_SE_EN_NUTS_THROW);
    }
}

static void UpdateBarrage(EnBigokuta& octo, BigOctoState& state) {
    state.barrageFrames--;
    if (state.shotTimer > 0) {
        state.shotTimer--;
    }
    Actor& actor = octo.actor;
    const s16 yaw = actor.shape.rot.y;
    Vec3f from = { actor.world.pos.x + (Math_SinS(yaw) * ROCK_FORWARD), actor.world.pos.y + ROCK_HEIGHT,
                   actor.world.pos.z + (Math_CosS(yaw) * ROCK_FORWARD) };
    const s16 yawToSamus = Math_Vec3f_Yaw(&from, &GET_PLAYER(gPlayState)->actor.world.pos);
    if ((state.shotTimer == 0) && (actor.xzDistToPlayer > BARRAGE_MIN_DISTANCE) &&
        (std::abs(static_cast<s16>(yawToSamus - yaw)) <= BARRAGE_ARC)) {
        SpitRock(octo, from);
        state.shotsLeft--;
        state.shotTimer = BARRAGE_INTERVAL_FRAMES;
    }
    if ((state.shotsLeft == 0) || (state.barrageFrames == 0)) {
        state.barrageFrames = 0;
        state.cooldown = BARRAGE_COOLDOWN_FRAMES;
    }
}

static void UpdateBigOcto(void* actorPtr) {
    EnBigokuta& octo = *static_cast<EnBigokuta*>(actorPtr);
    BigOctoState& state = sStates[&octo.actor];
    const bool entered = octo.actionFunc != state.lastAction;
    state.lastAction = octo.actionFunc;
    if (state.cooldown > 0) {
        state.cooldown--;
    }
    const bool turning = octo.actionFunc == func_809BDFC8;
    if ((octo.actor.colChkInfo.health == 0) || (!turning && (octo.actionFunc != func_809BDC08))) {
        state.barrageFrames = 0;
        return;
    }
    if (turning && entered) {
        state.turnAfterRam = octo.unk_196 > 0;
    }
    if (turning && (octo.unk_196 == 0) && !state.turnAfterRam && (state.barrageFrames == 0) && (state.cooldown == 0)) {
        state.barrageFrames = BARRAGE_WINDOW_FRAMES;
        state.shotsLeft = BARRAGE_SHOTS;
        state.shotTimer = 0;
        Audio_PlayActorSound2(&octo.actor, NA_SE_EN_DAIOCTA_VOICE);
    }
    if (state.barrageFrames > 0) {
        UpdateBarrage(octo, state);
    }
}

static void RegisterSamusBigOcto() {
    const bool samus = CVAR_PLAYABLE_SAMUS_VALUE;
    const bool tougher = IsTougher();
    sStates.clear();
    COND_ID_HOOK(ShouldActorUpdate, ACTOR_EN_BIGOKUTA, samus, BeforeBigOctoUpdate);
    COND_ID_HOOK(OnActorUpdate, ACTOR_EN_BIGOKUTA, tougher, UpdateBigOcto);
    COND_ID_HOOK(OnActorDestroy, ACTOR_EN_BIGOKUTA, tougher,
                 [](void* actor) { sStates.erase(static_cast<const Actor*>(actor)); });
    COND_HOOK(OnSceneInit, tougher, [](int16_t) { sStates.clear(); });
}

static RegisterShipInitFunc initFunc(RegisterSamusBigOcto,
                                     { CVAR_PLAYABLE_SAMUS_NAME, CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_NAME });
