#include <algorithm>
#include <cmath>
#include <unordered_map>

#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusDamageRules.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusEnemyAi.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ShipInit.hpp"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "overlays/actors/ovl_En_Test/z_en_test.h"
extern PlayState* gPlayState;
void EnTest_SetupJumpslash(EnTest* stalfos);
void EnTest_SetupWalkAndBlock(EnTest* stalfos);
void EnTest_SetupSlashDown(EnTest* stalfos);
void EnTest_SetupStopAndBlock(EnTest* stalfos);
void func_80860EC0(EnTest* stalfos);
}

// Stalfos states (EnTest::unk_7C8).
static constexpr u8 STALFOS_STATE_WAIT = 0x0;
static constexpr u8 STALFOS_STATE_RISE = 0x3;
static constexpr u8 STALFOS_STATE_IDLE = 0xA;
static constexpr u8 STALFOS_STATE_WALK_AND_BLOCK = 0xD;
static constexpr u8 STALFOS_STATE_TURN_IN_PLACE = 0xE;
static constexpr u8 STALFOS_STATE_CIRCLE_BEHIND = 0xF;
static constexpr u8 STALFOS_STATE_STOP_AND_BLOCK = 0x15;
static constexpr u8 STALFOS_STATE_IDLE_FROM_BLOCK = 0x16;
static constexpr u8 STALFOS_STATE_JUMPSLASH = 0x17;
static constexpr u8 STALFOS_STATE_SIDESTEP = 0x18;
// Vanilla jump slashes from 160 to 220 units; this one also leaps in from farther, aimed at where she is.
static constexpr f32 LONG_JUMPSLASH_MIN_DISTANCE = 220.0f;
static constexpr f32 LONG_JUMPSLASH_MAX_DISTANCE = 330.0f;
static constexpr f32 LONG_JUMPSLASH_CHANCE = 0.05f;
static constexpr s16 LONG_JUMPSLASH_FACING = 0x1000;
static constexpr f32 MAX_JUMPSLASH_HEIGHT = 80.0f;
static constexpr f32 JUMPSLASH_LANDING_GAP = 50.0f;
static constexpr f32 MIN_JUMPSLASH_SPEED = 8.0f;
static constexpr f32 MAX_JUMPSLASH_SPEED = 18.0f;
static constexpr s16 JUMPSLASH_STEER = 0x600;
static constexpr s16 GUARD_TURN = 0x600;
// Aimed at from within this range while standing or turning, it raises its shield and walks in behind it.
static constexpr f32 RAISE_SHIELD_DISTANCE = 600.0f;
// A charged shot or a missile on the raised shield knocks it aside for this long. It never stuns.
static constexpr s16 GUARD_BREAK_FRAMES = 40;
// Pairs: the flanker circles 160 from her at the circling state's top speed, then stops behind its shield and turns in
// before attacking.
static constexpr SamusFlankRules FLANK_RULES = { .radius = 160.0f, .speed = 6.0f, .turnInFrames = 12 };
// Positive speed in the circling state steps this far round from its facing.
static constexpr s16 CIRCLE_STEP_YAW = 0x3E80;
// The circling state's own timer is kept this high while it flanks, so it ends soon once the flank does.
static constexpr s32 CIRCLE_HOLD_FRAMES = 10;
static constexpr f32 FLANK_SLASH_DISTANCE = 110.0f;

[[nodiscard]] static bool IsActive() {
    return CVAR_PLAYABLE_SAMUS_VALUE && CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_VALUE;
}

static void TurnToward(EnTest& stalfos, s16 yaw, s16 step) {
    Math_SmoothStepToS(&stalfos.actor.shape.rot.y, yaw, 1, step, 0);
}

// Frames left with the shield knocked aside, by Stalfos.
static std::unordered_map<const Actor*, s16> sGuardBroken;
static std::unordered_map<const Actor*, SamusFlank> sFlanks;

[[nodiscard]] static bool IsFighting(const Actor& actor) {
    const u8 state = reinterpret_cast<const EnTest&>(actor).unk_7C8;
    return (actor.colChkInfo.health > 0) && (state != STALFOS_STATE_WAIT) && (state != STALFOS_STATE_RISE);
}

[[nodiscard]] static bool OtherIsFlanking(const Actor& stalfos) {
    return std::any_of(sFlanks.begin(), sFlanks.end(), [&stalfos](const auto& entry) {
        return (entry.first != &stalfos) && (entry.second.phase != SamusFlankPhase::None);
    });
}

// A Stalfos whose shield is knocked aside backs off to flank, and a partner that was flanking comes in instead.
static void RetreatToFlank(EnTest& stalfos) {
    SamusFlank& flank = sFlanks[&stalfos.actor];
    if (flank.phase != SamusFlankPhase::None) {
        return;
    }
    for (auto& [actor, other] : sFlanks) {
        if ((actor == &stalfos.actor) || (other.phase == SamusFlankPhase::None)) {
            continue;
        }
        EnTest& partner = *reinterpret_cast<EnTest*>(const_cast<Actor*>(actor));
        SamusEnemyAi_AbortFlank(other);
        if ((partner.unk_7C8 == STALFOS_STATE_CIRCLE_BEHIND) || (partner.unk_7C8 == STALFOS_STATE_STOP_AND_BLOCK)) {
            EnTest_SetupWalkAndBlock(&partner);
        }
    }
    SamusEnemyAi_RetreatToFlank(flank);
}

// Read before the Stalfos's update, which clears the bounce.
static void BreakGuard(void* actorPtr, bool* result) {
    EnTest& stalfos = *static_cast<EnTest*>(actorPtr);
    if (!*result || !IsActive() || !(stalfos.shieldCollider.base.acFlags & AC_BOUNCED) ||
        !SamusDamageRules_BreaksGuard(stalfos.shieldCollider.base.ac) || (stalfos.actor.colChkInfo.health == 0)) {
        return;
    }
    stalfos.shieldCollider.base.acFlags &= ~AC_ON;
    sGuardBroken[&stalfos.actor] = GUARD_BREAK_FRAMES;
    RetreatToFlank(stalfos);
}

static void UpdateGuardBreak(EnTest& stalfos) {
    auto it = sGuardBroken.find(&stalfos.actor);
    if ((it != sGuardBroken.end()) && (DECR(it->second) == 0)) {
        stalfos.shieldCollider.base.acFlags |= AC_ON;
        sGuardBroken.erase(it);
    }
}

static void RestoreAllGuards() {
    for (auto& [actor, frames] : sGuardBroken) {
        reinterpret_cast<EnTest*>(const_cast<Actor*>(actor))->shieldCollider.base.acFlags |= AC_ON;
    }
    sGuardBroken.clear();
}

// Lands JUMPSLASH_LANDING_GAP short of Samus, given its jump speed and gravity.
static void SteerJumpslash(EnTest& stalfos, Player& player) {
    Actor& actor = stalfos.actor;
    if (actor.bgCheckFlags & BGCHECKFLAG_GROUND) {
        return;
    }
    const s16 yaw = Actor_WorldYawTowardActor(&actor, &player.actor);
    Math_SmoothStepToS(&actor.world.rot.y, yaw, 1, JUMPSLASH_STEER, 0);
    actor.shape.rot.y = actor.world.rot.y;
    const f32 fall = -actor.gravity;
    const f32 height = std::max(actor.world.pos.y - actor.floorHeight, 0.0f);
    if (fall <= 0.0f) {
        return;
    }
    const f32 framesLeft = (actor.velocity.y + sqrtf(SQ(actor.velocity.y) + 2.0f * fall * height)) / fall;
    const f32 distance = Actor_WorldDistXZToActor(&actor, &player.actor) - JUMPSLASH_LANDING_GAP;
    actor.speedXZ = std::clamp(distance / std::max(framesLeft, 1.0f), MIN_JUMPSLASH_SPEED, MAX_JUMPSLASH_SPEED);
}

static void StartLongJumpslash(EnTest& stalfos, Player& player) {
    Actor& actor = stalfos.actor;
    const f32 distance = Actor_WorldDistXZToActor(&actor, &player.actor);
    if ((distance < LONG_JUMPSLASH_MIN_DISTANCE) || (distance > LONG_JUMPSLASH_MAX_DISTANCE) ||
        !Actor_IsFacingPlayer(&actor, LONG_JUMPSLASH_FACING) || (ABS(actor.yDistToPlayer) > MAX_JUMPSLASH_HEIGHT) ||
        (Rand_ZeroOne() >= LONG_JUMPSLASH_CHANCE)) {
        return;
    }
    EnTest_SetupJumpslash(&stalfos);
}

[[nodiscard]] static bool CanStartFlank(u8 state) {
    switch (state) {
        case STALFOS_STATE_IDLE:
        case STALFOS_STATE_WALK_AND_BLOCK:
        case STALFOS_STATE_TURN_IN_PLACE:
        case STALFOS_STATE_STOP_AND_BLOCK:
        case STALFOS_STATE_IDLE_FROM_BLOCK:
        case STALFOS_STATE_SIDESTEP:
            return true;
        default:
            return false;
    }
}

static void AttackFromFlank(EnTest& stalfos, Player& player, bool canLeap) {
    Actor& actor = stalfos.actor;
    const f32 distance = Actor_WorldDistXZToActor(&actor, &player.actor);
    actor.shape.rot.y = actor.world.rot.y = actor.yawTowardsPlayer;
    if (distance < FLANK_SLASH_DISTANCE) {
        EnTest_SetupSlashDown(&stalfos);
    } else if (canLeap && (distance <= LONG_JUMPSLASH_MAX_DISTANCE) &&
               (fabsf(actor.yDistToPlayer) <= MAX_JUMPSLASH_HEIGHT)) {
        EnTest_SetupJumpslash(&stalfos);
    } else {
        EnTest_SetupWalkAndBlock(&stalfos);
    }
}

// Circles in its vanilla circle-behind state (sidestep animation at its speed), stops behind its raised shield, which
// the guard turn below points at her, then slashes, jump slashes or advances.
static void UpdateFlank(EnTest& stalfos, Player& player, bool canLeap) {
    Actor& actor = stalfos.actor;
    SamusFlank& flank = sFlanks[&actor];
    const u8 state = stalfos.unk_7C8;
    const bool holding = (flank.phase == SamusFlankPhase::Circle) ? (state == STALFOS_STATE_CIRCLE_BEHIND)
                                                                  : (state == STALFOS_STATE_STOP_AND_BLOCK);
    switch (SamusEnemyAi_UpdateFlank(actor, flank, FLANK_RULES, holding, CanStartFlank(state), OtherIsFlanking(actor),
                                     IsFighting)) {
        case SamusFlankOrder::StartCircle:
            func_80860EC0(&stalfos);
            [[fallthrough]];
        case SamusFlankOrder::Circle:
            // Takes back the circling state's own pull toward 80-110 units; the flank keeps its own distance.
            actor.world.pos.x -= Math_SinS(actor.shape.rot.y) * stalfos.unk_7EC;
            actor.world.pos.z -= Math_CosS(actor.shape.rot.y) * stalfos.unk_7EC;
            stalfos.unk_7EC = 0.0f;
            stalfos.timer = std::max(stalfos.timer, CIRCLE_HOLD_FRAMES);
            SamusEnemyAi_SteerFlank(actor, flank, actor.shape.rot.y + CIRCLE_STEP_YAW);
            break;
        case SamusFlankOrder::StartTurnIn:
            EnTest_SetupStopAndBlock(&stalfos);
            Audio_PlayActorSound2(&actor, NA_SE_EN_STAL_WARAU);
            [[fallthrough]];
        case SamusFlankOrder::TurnIn:
            stalfos.timer = std::max(stalfos.timer, 2);
            break;
        case SamusFlankOrder::Attack:
            AttackFromFlank(stalfos, player, canLeap);
            break;
        case SamusFlankOrder::Abort:
            if (state == STALFOS_STATE_CIRCLE_BEHIND) {
                stalfos.timer = 0;
            }
            break;
        default:
            break;
    }
}

static void RaiseShieldWhenAimedAt(EnTest& stalfos, Player& player) {
    const u8 state = stalfos.unk_7C8;
    if (((state != STALFOS_STATE_IDLE) && (state != STALFOS_STATE_TURN_IN_PLACE) &&
         (state != STALFOS_STATE_IDLE_FROM_BLOCK)) ||
        (sFlanks[&stalfos.actor].phase != SamusFlankPhase::None) ||
        (stalfos.actor.xzDistToPlayer > RAISE_SHIELD_DISTANCE) || !SamusEnemyAi_IsAimedAt(stalfos.actor, player)) {
        return;
    }
    EnTest_SetupWalkAndBlock(&stalfos);
}

static void UpdateStalfos(void* actorPtr) {
    EnTest& stalfos = *static_cast<EnTest*>(actorPtr);
    UpdateGuardBreak(stalfos);
    if (!IsActive() || (stalfos.actor.update == nullptr) || (stalfos.actor.colChkInfo.health == 0) ||
        Player_InBlockingCsMode(gPlayState, GET_PLAYER(gPlayState))) {
        return;
    }
    Player& player = *GET_PLAYER(gPlayState);
    // Ceiling Stalfos fight on platforms, which a long leap could carry them off.
    const bool canLeap = stalfos.actor.params != STALFOS_TYPE_CEILING;
    UpdateFlank(stalfos, player, canLeap);
    RaiseShieldWhenAimedAt(stalfos, player);
    switch (stalfos.unk_7C8) {
        case STALFOS_STATE_IDLE:
        case STALFOS_STATE_WALK_AND_BLOCK:
            if (canLeap) {
                StartLongJumpslash(stalfos, player);
            }
            break;
        case STALFOS_STATE_STOP_AND_BLOCK:
            TurnToward(stalfos, stalfos.actor.yawTowardsPlayer, GUARD_TURN);
            stalfos.actor.world.rot.y = stalfos.actor.shape.rot.y;
            break;
        case STALFOS_STATE_JUMPSLASH:
            if (canLeap) {
                SteerJumpslash(stalfos, player);
            }
            break;
        default:
            break;
    }
}

static void RegisterSamusStalfos() {
    const bool active = IsActive();
    // Stalfos still in the scene get their shields back when this turns off.
    RestoreAllGuards();
    sFlanks.clear();
    COND_ID_HOOK(ShouldActorUpdate, ACTOR_EN_TEST, active, BreakGuard);
    COND_ID_HOOK(OnActorUpdate, ACTOR_EN_TEST, active, UpdateStalfos);
    COND_ID_HOOK(OnActorDestroy, ACTOR_EN_TEST, active, [](void* actor) {
        sGuardBroken.erase(static_cast<const Actor*>(actor));
        sFlanks.erase(static_cast<const Actor*>(actor));
    });
    COND_HOOK(OnSceneInit, active, [](int16_t) {
        sGuardBroken.clear();
        sFlanks.clear();
    });
}

static RegisterShipInitFunc initFunc(RegisterSamusStalfos,
                                     { CVAR_PLAYABLE_SAMUS_NAME, CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_NAME });
