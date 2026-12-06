#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/MorphBall.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusAudio.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ShipInit.hpp"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "variables.h"
#include "objects/gameplay_keep/gameplay_keep.h"
extern PlayState* gPlayState;
void Player_Action_8084411C(Player* thisx, PlayState* play);
}

// About 50 units high with the player's gravity of -1.
static constexpr f32 JUMP_VELOCITY = 10.0f;
static constexpr f32 TARGETED_JUMP_SPEED = 6.0f;
static constexpr f32 TARGETED_BACK_JUMP_SPEED = 5.0f;
static constexpr f32 ROLL_START_FRAME = 2.0f;
static constexpr f32 ROLL_PLAY_SPEED = 1.5f;
static constexpr f32 ROLL_MORPH_FRAMES = 3.0f;
// The roll animation's curled-up pose, held while spinning.
static constexpr f32 ROLL_CURL_FRAME = 8.0f;
static constexpr s16 SPIN_SPEED = 0x2000;
// Negative so the midair action neither swaps in its falling animation nor plays the fall scream.
static constexpr s16 MIDAIR_KEEP_ANIMATION = -3;
static constexpr u32 BLOCKING_STATE1 = PLAYER_STATE1_CARRYING_ACTOR | PLAYER_STATE1_IN_WATER | PLAYER_STATE1_ON_HORSE |
                                       PLAYER_STATE1_IN_CUTSCENE | PLAYER_STATE1_HANGING_OFF_LEDGE |
                                       PLAYER_STATE1_CLIMBING_LADDER | PLAYER_STATE1_FIRST_PERSON;

static bool sJumping = false;
static s16 sSpinAngle = 0;
static s16 sSpinDirection = 1;

[[nodiscard]] static LinkAnimationHeader* RollAnimation() {
    return reinterpret_cast<LinkAnimationHeader*>(const_cast<char*>(gPlayerAnim_link_normal_landing_roll));
}

[[nodiscard]] static bool CanJump(const Player& player) {
    return PlayableSamus_UsesSamusSkeleton(player.skelAnime) && !MorphBall_IsActive() &&
           (player.actor.bgCheckFlags & BGCHECKFLAG_GROUND) && !(player.stateFlags1 & BLOCKING_STATE1);
}

static void StartJump(Player& player, PlayState* play, s16 yaw, f32 speed, s16 spinDirection) {
    LinkAnimationHeader* roll = RollAnimation();

    func_80838940(&player, nullptr, JUMP_VELOCITY, play, 0);
    LinkAnimation_Change(play, &player.skelAnime, roll, ROLL_PLAY_SPEED, ROLL_START_FRAME, Animation_GetLastFrame(roll),
                         ANIMMODE_ONCE, ROLL_MORPH_FRAMES);
    player.av2.actionVar2 = MIDAIR_KEEP_ANIMATION;
    player.stateFlags2 &= ~PLAYER_STATE2_HOPPING;
    player.yaw = yaw;
    player.linearVelocity = speed;

    sJumping = true;
    sSpinAngle = 0;
    sSpinDirection = spinDirection;
}

static void EndJump(Player& player) {
    sJumping = false;
    player.unk_6C2 = 0;
    SamusAudio_StopLoop(SamusLoop::Spin);
}

static void JumpInsteadOfRoll(va_list args, bool* should) {
    Player& player = *va_arg(args, Player*);
    PlayState* play = va_arg(args, PlayState*);

    if (CanJump(player)) {
        *should = false;
        StartJump(player, play, player.yaw, player.linearVelocity, 1);
    }
}

// Aimed relative to the target, while Samus keeps facing it.
static void JumpInsteadOfHop(va_list args, bool* should) {
    Player& player = *va_arg(args, Player*);
    PlayState* play = va_arg(args, PlayState*);
    const s32 stickDirection = va_arg(args, s32);

    if (!CanJump(player)) {
        return;
    }

    *should = false;
    if (stickDirection == PLAYER_STICK_DIR_NONE) {
        StartJump(player, play, player.actor.shape.rot.y, 0.0f, 1);
        return;
    }

    const bool backward = (stickDirection == PLAYER_STICK_DIR_BACKWARD);
    const s16 yaw = static_cast<s16>(player.actor.shape.rot.y + (stickDirection << 14));
    StartJump(player, play, yaw, backward ? TARGETED_BACK_JUMP_SPEED : TARGETED_JUMP_SPEED, backward ? -1 : 1);
}

// Samus never jumps off, hangs from or climbs onto ledges; she jumps up and falls down.
static void BlockLedgeMove(va_list args, bool* should) {
    const Player& player = *va_arg(args, Player*);

    if (PlayableSamus_UsesSamusSkeleton(player.skelAnime)) {
        *should = false;
    }
}

// She can't jump while swimming, so she still climbs out of water.
static void BlockLedgeClimbOnLand(va_list args, bool* should) {
    const Player& player = *va_arg(args, Player*);

    if (PlayableSamus_UsesSamusSkeleton(player.skelAnime) && !(player.stateFlags1 & PLAYER_STATE1_IN_WATER)) {
        *should = false;
    }
}

// Holds the curled-up roll frame and somersaults Samus about her waist until she lands.
static void UpdateSpin() {
    if (!sJumping) {
        return;
    }

    Player& player = *GET_PLAYER(gPlayState);
    if (!PlayableSamus_UsesSamusSkeleton(player.skelAnime) || (player.actionFunc != Player_Action_8084411C) ||
        (player.skelAnime.animation != RollAnimation()) || (player.actor.bgCheckFlags & BGCHECKFLAG_GROUND)) {
        EndJump(player);
        return;
    }

    if (player.skelAnime.curFrame < ROLL_CURL_FRAME) {
        return;
    }

    player.skelAnime.curFrame = ROLL_CURL_FRAME;
    player.skelAnime.playSpeed = 0.0f;
    sSpinAngle = static_cast<s16>(sSpinAngle + SPIN_SPEED * sSpinDirection);
    player.unk_6C2 = (sSpinAngle != 0) ? sSpinAngle : 1;
    SamusAudio_SustainLoop(SamusLoop::Spin, SamusSfx::Flip, SamusSfx::Flip);
}

static void ResetJump(void* actor) {
    sJumping = false;
    SamusAudio_StopLoop(SamusLoop::Spin);
}

static void RegisterSamusJump() {
    if (!CVAR_PLAYABLE_SAMUS_VALUE && sJumping && (gPlayState != nullptr)) {
        EndJump(*GET_PLAYER(gPlayState));
    }

    COND_VB_SHOULD(VB_PLAYER_ROLL_OR_TOGGLE_NAVI, CVAR_PLAYABLE_SAMUS_VALUE, { JumpInsteadOfRoll(args, should); });
    COND_VB_SHOULD(VB_PLAYER_HOP_OR_ROLL_WHILE_TARGETING, CVAR_PLAYABLE_SAMUS_VALUE,
                   { JumpInsteadOfHop(args, should); });
    COND_VB_SHOULD(VB_PLAYER_JUMP_OFF_LEDGE, CVAR_PLAYABLE_SAMUS_VALUE, { BlockLedgeMove(args, should); });
    COND_VB_SHOULD(VB_PLAYER_HANG_FROM_LEDGE_AFTER_WALKING_OFF, CVAR_PLAYABLE_SAMUS_VALUE,
                   { BlockLedgeMove(args, should); });
    COND_VB_SHOULD(VB_PLAYER_HANG_FROM_LEDGE_WHILE_FALLING, CVAR_PLAYABLE_SAMUS_VALUE,
                   { BlockLedgeMove(args, should); });
    COND_VB_SHOULD(VB_PLAYER_HOP_ONTO_LOW_LEDGE, CVAR_PLAYABLE_SAMUS_VALUE, { BlockLedgeMove(args, should); });
    COND_VB_SHOULD(VB_PLAYER_CLIMB_ONTO_LEDGE, CVAR_PLAYABLE_SAMUS_VALUE, { BlockLedgeClimbOnLand(args, should); });
    COND_HOOK(OnPlayerUpdate, CVAR_PLAYABLE_SAMUS_VALUE, UpdateSpin);
    COND_ID_HOOK(OnActorInit, ACTOR_PLAYER, CVAR_PLAYABLE_SAMUS_VALUE, ResetJump);
}

static RegisterShipInitFunc initFunc(RegisterSamusJump, { CVAR_PLAYABLE_SAMUS_NAME });
