#include <algorithm>
#include <cmath>
#include <unordered_map>

#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusBeam.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ShipInit.hpp"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "overlays/actors/ovl_En_Test/z_en_test.h"
extern PlayState* gPlayState;
void EnTest_SetupJumpslash(EnTest* stalfos);
}

// Stalfos states (EnTest::unk_7C8).
static constexpr u8 STALFOS_STATE_IDLE = 0xA;
static constexpr u8 STALFOS_STATE_WALK_AND_BLOCK = 0xD;
static constexpr u8 STALFOS_STATE_STOP_AND_BLOCK = 0x15;
static constexpr u8 STALFOS_STATE_JUMPSLASH = 0x17;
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
// A charged shot or a missile on the raised shield knocks it aside for this long. It never stuns.
static constexpr s16 GUARD_BREAK_FRAMES = 40;

[[nodiscard]] static bool IsActive() {
    return CVAR_PLAYABLE_SAMUS_VALUE && CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_VALUE;
}

[[nodiscard]] static bool BreaksGuard(const Actor* attacker) {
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

static void TurnToward(EnTest& stalfos, s16 yaw, s16 step) {
    Math_SmoothStepToS(&stalfos.actor.shape.rot.y, yaw, 1, step, 0);
}

// Frames left with the shield knocked aside, by Stalfos.
static std::unordered_map<const Actor*, s16> sGuardBroken;

// Read before the Stalfos's update, which clears the bounce.
static void BreakGuard(void* actorPtr, bool* result) {
    EnTest& stalfos = *static_cast<EnTest*>(actorPtr);
    if (!*result || !IsActive() || !(stalfos.shieldCollider.base.acFlags & AC_BOUNCED) ||
        !BreaksGuard(stalfos.shieldCollider.base.ac) || (stalfos.actor.colChkInfo.health == 0)) {
        return;
    }
    stalfos.shieldCollider.base.acFlags &= ~AC_ON;
    sGuardBroken[&stalfos.actor] = GUARD_BREAK_FRAMES;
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
    COND_ID_HOOK(ShouldActorUpdate, ACTOR_EN_TEST, active, BreakGuard);
    COND_ID_HOOK(OnActorUpdate, ACTOR_EN_TEST, active, UpdateStalfos);
    COND_ID_HOOK(OnActorDestroy, ACTOR_EN_TEST, active,
                 [](void* actor) { sGuardBroken.erase(static_cast<const Actor*>(actor)); });
    COND_HOOK(OnSceneInit, active, [](int16_t) { sGuardBroken.clear(); });
}

static RegisterShipInitFunc initFunc(RegisterSamusStalfos,
                                     { CVAR_PLAYABLE_SAMUS_NAME, CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_NAME });
