#include <algorithm>

#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/MorphBall.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusAbilities.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusMoves.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ShipInit.hpp"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "variables.h"
extern PlayState* gPlayState;
}

// Running flat out in a straight line for about 2 seconds starts the boost, which ramps up to twice the run speed.
static constexpr s32 CHARGE_FRAMES = 40;
static constexpr s32 RAMP_FRAMES = 10;
static constexpr f32 BOOST_SPEED_FACTOR = 2.0f;
static constexpr f32 MIN_RUN_FRACTION = 0.85f;
static constexpr f32 MIN_STICK = 48.0f;
static constexpr s16 MAX_TURN_PER_FRAME = 0x600;
static constexpr u32 BLOCKING_STATE1 = PLAYER_STATE1_IN_WATER | PLAYER_STATE1_ON_HORSE | PLAYER_STATE1_CARRYING_ACTOR |
                                       PLAYER_STATE1_HOSTILE_LOCK_ON | PLAYER_STATE1_FRIENDLY_ACTOR_FOCUS |
                                       PLAYER_STATE1_PARALLEL | PLAYER_STATE1_FIRST_PERSON | PLAYER_STATE1_IN_CUTSCENE;

static s32 sRunFrames = 0;
static s16 sLastYaw = 0;

bool SamusSpeedBooster_IsBoosting() {
    return sRunFrames >= CHARGE_FRAMES;
}

[[nodiscard]] static bool IsRunningFlatOut(const Player& player) {
    f32 stickMagnitude;
    s16 stickAngle;
    func_80077D10(&stickMagnitude, &stickAngle, &gPlayState->state.input[0]);

    return PlayableSamus_UsesSamusSkeleton(player.skelAnime) && SamusAbilities_IsOn(SamusAbility::SpeedBooster) &&
           !MorphBall_IsActive() && (player.actor.bgCheckFlags & BGCHECKFLAG_GROUND) &&
           !(player.stateFlags1 & BLOCKING_STATE1) && (gPlayState->msgCtx.msgMode == MSGMODE_NONE) &&
           (stickMagnitude >= MIN_STICK) &&
           (player.linearVelocity >= MIN_RUN_FRACTION * (R_RUN_SPEED_LIMIT / 100.0f)) &&
           (ABS(static_cast<s16>(player.yaw - sLastYaw)) <= MAX_TURN_PER_FRAME);
}

static void UpdateSpeedBooster() {
    const Player& player = *GET_PLAYER(gPlayState);

    if (IsRunningFlatOut(player)) {
        sRunFrames = std::min(sRunFrames + 1, CHARGE_FRAMES + RAMP_FRAMES);
        if (sRunFrames == CHARGE_FRAMES) {
            Audio_PlayActorSound2(const_cast<Actor*>(&player.actor), NA_SE_IT_ROLLING_CUT_LV1);
        }
    } else {
        sRunFrames = 0;
    }
    sLastYaw = player.yaw;
}

static void BoostRunSpeed(va_list args) {
    [[maybe_unused]] Player* player = va_arg(args, Player*);
    f32* speedTarget = va_arg(args, f32*);

    if (SamusSpeedBooster_IsBoosting()) {
        const f32 ramp = std::min(static_cast<f32>(sRunFrames - CHARGE_FRAMES) / RAMP_FRAMES, 1.0f);
        *speedTarget *= 1.0f + (BOOST_SPEED_FACTOR - 1.0f) * ramp;
    }
}

static void RegisterSamusSpeedBooster() {
    sRunFrames = 0;
    COND_HOOK(OnPlayerUpdate, CVAR_PLAYABLE_SAMUS_VALUE, UpdateSpeedBooster);
    COND_VB_SHOULD(VB_PLAYER_MODIFY_RUN_SPEED, CVAR_PLAYABLE_SAMUS_VALUE, { BoostRunSpeed(args); });
    COND_ID_HOOK(OnActorInit, ACTOR_PLAYER, CVAR_PLAYABLE_SAMUS_VALUE, [](void* actor) { sRunFrames = 0; });
}

static RegisterShipInitFunc initFunc(RegisterSamusSpeedBooster, { CVAR_PLAYABLE_SAMUS_NAME });
