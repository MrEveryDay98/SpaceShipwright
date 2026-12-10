#include <algorithm>

#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/MorphBall.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusAbilities.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusAudio.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusMoves.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ShipInit.hpp"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "variables.h"
extern PlayState* gPlayState;
void Player_Action_Roll(Player* thisx, PlayState* play);
void Player_Action_Idle(Player* thisx, PlayState* play);
}

// Running flat out in a straight line for about 2 seconds starts the boost, which ramps up to twice the run speed.
static constexpr s32 CHARGE_FRAMES = 40;
static constexpr s32 RAMP_FRAMES = 10;
static constexpr f32 BOOST_SPEED_FACTOR = 2.0f;
static constexpr f32 MIN_RUN_FRACTION = 0.85f;
static constexpr f32 MIN_STICK = 48.0f;
static constexpr s16 MAX_TURN_PER_FRAME = 0x600;
// Landing from a boosted jump may slow her for a moment; the boost doesn't need the run speed during this.
static constexpr s32 LANDING_GRACE_FRAMES = 10;
// The roll eases its speed down by this much a frame toward its own, slower target.
static constexpr f32 ROLL_SLOWDOWN = 1.5f;
static constexpr u32 BLOCKING_STATE1 = PLAYER_STATE1_IN_WATER | PLAYER_STATE1_ON_HORSE | PLAYER_STATE1_CARRYING_ACTOR |
                                       PLAYER_STATE1_HOSTILE_LOCK_ON | PLAYER_STATE1_FRIENDLY_ACTOR_FOCUS |
                                       PLAYER_STATE1_PARALLEL | PLAYER_STATE1_FIRST_PERSON | PLAYER_STATE1_IN_CUTSCENE;

static s32 sRunFrames = 0;
static s16 sLastYaw = 0;
static bool sBoostedInAir = false;
static s32 sLandingGraceFrames = 0;
static bool sWasRolling = false;

bool SamusSpeedBooster_IsBoosting() {
    return sRunFrames >= CHARGE_FRAMES;
}

f32 SamusSpeedBooster_SpeedFactor() {
    if (!SamusSpeedBooster_IsBoosting()) {
        return 1.0f;
    }
    const f32 ramp = std::min(static_cast<f32>(sRunFrames - CHARGE_FRAMES) / RAMP_FRAMES, 1.0f);
    return 1.0f + (BOOST_SPEED_FACTOR - 1.0f) * ramp;
}

// Stick held near full in a straight line, with nothing that stops the boost, on the ground or in the air.
[[nodiscard]] static bool IsHoldingCourse(const Player& player) {
    f32 stickMagnitude;
    s16 stickAngle;
    func_80077D10(&stickMagnitude, &stickAngle, &gPlayState->state.input[0]);

    return PlayableSamus_UsesSamusSkeleton(player.skelAnime) && SamusAbilities_IsOn(SamusAbility::SpeedBooster) &&
           !MorphBall_IsActive() && !(player.stateFlags1 & BLOCKING_STATE1) &&
           (gPlayState->msgCtx.msgMode == MSGMODE_NONE) && (stickMagnitude >= MIN_STICK) &&
           (ABS(static_cast<s16>(player.yaw - sLastYaw)) <= MAX_TURN_PER_FRAME);
}

[[nodiscard]] static bool IsRunningFlatOut(const Player& player) {
    return IsHoldingCourse(player) && (player.actor.bgCheckFlags & BGCHECKFLAG_GROUND) &&
           (player.linearVelocity >= MIN_RUN_FRACTION * (R_RUN_SPEED_LIMIT / 100.0f));
}

[[nodiscard]] static bool IsRolling(const Player& player) {
    return (player.actionFunc == Player_Action_Roll) && !player.av2.bonked;
}

// A boost carries through a jump or a fall, a landing roll and on into the run after landing, unless something
// interrupts it.
[[nodiscard]] static bool KeepsBoost(const Player& player) {
    const bool bonked = (player.actionFunc == Player_Action_Roll) && player.av2.bonked;
    if (!SamusSpeedBooster_IsBoosting() || !IsHoldingCourse(player) || bonked) {
        return false;
    }
    return !(player.actor.bgCheckFlags & BGCHECKFLAG_GROUND) || IsRolling(player) || (sLandingGraceFrames > 0);
}

// The landing roll keeps the boosted speed, topped up by the next frame's slowdown: the roll's own, or the idle
// action's that it ends in before she runs again.
static void BoostRoll(Player& player) {
    const bool rolling = IsRolling(player);
    if (SamusSpeedBooster_IsBoosting()) {
        const f32 boostedSpeed = (R_RUN_SPEED_LIMIT / 100.0f) * SamusSpeedBooster_SpeedFactor();
        if (rolling) {
            player.linearVelocity = std::max(player.linearVelocity, boostedSpeed + ROLL_SLOWDOWN);
        } else if (sWasRolling && (player.actionFunc == Player_Action_Idle)) {
            player.linearVelocity = std::max(player.linearVelocity, boostedSpeed + REG(43) / 100.0f);
        }
    }
    sWasRolling = rolling;
}

static void UpdateSpeedBooster() {
    Player& player = *GET_PLAYER(gPlayState);
    const bool grounded = (player.actor.bgCheckFlags & BGCHECKFLAG_GROUND) && !IsRolling(player);

    if (grounded && sBoostedInAir) {
        sLandingGraceFrames = LANDING_GRACE_FRAMES;
    }

    if (KeepsBoost(player)) {
        sBoostedInAir = !grounded;
    } else if (IsRunningFlatOut(player)) {
        sRunFrames = std::min(sRunFrames + 1, CHARGE_FRAMES + RAMP_FRAMES);
        if ((sRunFrames == CHARGE_FRAMES) &&
            !SamusAudio_SustainLoop(SamusLoop::SpeedBooster, SamusSfx::SpeedBoosterStart, SamusSfx::SpeedBoosterLoop)) {
            Audio_PlayActorSound2(const_cast<Actor*>(&player.actor), NA_SE_IT_ROLLING_CUT_LV1);
        }
        sBoostedInAir = false;
    } else {
        sRunFrames = 0;
        sBoostedInAir = false;
        sLandingGraceFrames = 0;
    }

    if (grounded && (sLandingGraceFrames > 0)) {
        sLandingGraceFrames--;
    }
    // Super Metroid's speed booster sound: its rise as the boost starts, then its hum for as long as it lasts.
    if (SamusSpeedBooster_IsBoosting()) {
        SamusAudio_SustainLoop(SamusLoop::SpeedBooster, SamusSfx::SpeedBoosterStart, SamusSfx::SpeedBoosterLoop);
    } else {
        SamusAudio_StopLoop(SamusLoop::SpeedBooster);
    }
    sLastYaw = player.yaw;
    BoostRoll(player);
}

static void BoostRunSpeed(va_list args) {
    [[maybe_unused]] Player* player = va_arg(args, Player*);
    f32* speedTarget = va_arg(args, f32*);

    *speedTarget *= SamusSpeedBooster_SpeedFactor();
}

static void RegisterSamusSpeedBooster() {
    sRunFrames = 0;
    sBoostedInAir = false;
    sLandingGraceFrames = 0;
    COND_HOOK(OnPlayerUpdate, CVAR_PLAYABLE_SAMUS_VALUE, UpdateSpeedBooster);
    COND_VB_SHOULD(VB_PLAYER_MODIFY_RUN_SPEED, CVAR_PLAYABLE_SAMUS_VALUE, { BoostRunSpeed(args); });
    COND_ID_HOOK(OnActorInit, ACTOR_PLAYER, CVAR_PLAYABLE_SAMUS_VALUE, [](void* actor) {
        sRunFrames = 0;
        sBoostedInAir = false;
        sLandingGraceFrames = 0;
        sWasRolling = false;
    });
}

static RegisterShipInitFunc initFunc(RegisterSamusSpeedBooster, { CVAR_PLAYABLE_SAMUS_NAME });
