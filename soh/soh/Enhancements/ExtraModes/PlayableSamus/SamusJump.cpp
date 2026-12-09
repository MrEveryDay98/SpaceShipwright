#include <algorithm>
#include <array>
#include <cmath>
#include <utility>

#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/MetroidLarva.h"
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
#include "objects/gameplay_keep/gameplay_keep.h"
extern PlayState* gPlayState;
void Player_Action_8084411C(Player* thisx, PlayState* play);
void Player_Action_Idle(Player* thisx, PlayState* play);
}

// About 50 units high with the player's gravity of -1.
static constexpr f32 JUMP_VELOCITY = 10.0f;
// About 50 feet above where Samus left the ground.
static constexpr f32 MAX_SPACE_JUMP_HEIGHT = 500.0f;
// A space jump starts from around the top of the last jump until the fall gets fast.
static constexpr f32 SPACE_JUMP_WINDOW_TOP = 1.0f;
static constexpr f32 SPACE_JUMP_WINDOW_BOTTOM = -12.0f;
static constexpr f32 MIN_SPACE_JUMP_HEIGHT = 4.0f;
static constexpr f32 TARGETED_JUMP_SPEED = 6.0f;
static constexpr f32 TARGETED_BACK_JUMP_SPEED = 5.0f;
static constexpr f32 ROLL_START_FRAME = 2.0f;
static constexpr f32 ROLL_PLAY_SPEED = 1.5f;
static constexpr f32 ROLL_MORPH_FRAMES = 3.0f;
// The roll animation's curled-up pose, held while spinning.
static constexpr f32 ROLL_CURL_FRAME = 8.0f;
static constexpr s16 SPIN_SPEED = 0x4000;
static constexpr f32 STICK_MAX = 60.0f;
static constexpr f32 AIR_STEER_DEADZONE = 8.0f;
// While spinning, the left limbs copy the right ones so Samus curls up evenly.
static constexpr std::array<std::pair<s32, s32>, 6> MIRRORED_SPIN_LIMBS = { {
    { PLAYER_LIMB_L_THIGH, PLAYER_LIMB_R_THIGH },
    { PLAYER_LIMB_L_SHIN, PLAYER_LIMB_R_SHIN },
    { PLAYER_LIMB_L_FOOT, PLAYER_LIMB_R_FOOT },
    { PLAYER_LIMB_L_SHOULDER, PLAYER_LIMB_R_SHOULDER },
    { PLAYER_LIMB_L_FOREARM, PLAYER_LIMB_R_FOREARM },
    { PLAYER_LIMB_L_HAND, PLAYER_LIMB_R_HAND },
} };
static constexpr u32 FACING_LOCKED_STATE1 =
    PLAYER_STATE1_HOSTILE_LOCK_ON | PLAYER_STATE1_FRIENDLY_ACTOR_FOCUS | PLAYER_STATE1_PARALLEL;
// Negative so the midair action neither swaps in its falling animation nor plays the fall scream.
static constexpr s16 MIDAIR_KEEP_ANIMATION = -3;
static constexpr u32 BLOCKING_STATE1 = PLAYER_STATE1_CARRYING_ACTOR | PLAYER_STATE1_IN_WATER | PLAYER_STATE1_ON_HORSE |
                                       PLAYER_STATE1_IN_CUTSCENE | PLAYER_STATE1_HANGING_OFF_LEDGE |
                                       PLAYER_STATE1_CLIMBING_LADDER | PLAYER_STATE1_FIRST_PERSON;

static bool sJumping = false;
static bool sSpinning = false;
// A shot fired midair drops Samus into her falling pose and ends the space jump until she lands.
static bool sShotInAir = false;
// The A press that started the jump is still pressed on its first frame.
static bool sJumpJustStarted = false;
static s16 sSpinAngle = 0;
static s16 sSpinDirection = 1;
// Space jumps never take Samus higher than MAX_SPACE_JUMP_HEIGHT above where she left the ground.
static f32 sSpaceJumpCeilingY = 0.0f;
static bool sWasAirborne = false;
static f32 sAirSpeed = 0.0f;

[[nodiscard]] static LinkAnimationHeader* RollAnimation() {
    return reinterpret_cast<LinkAnimationHeader*>(const_cast<char*>(gPlayerAnim_link_normal_landing_roll));
}

[[nodiscard]] static LinkAnimationHeader* FallAnimation() {
    return reinterpret_cast<LinkAnimationHeader*>(const_cast<char*>(gPlayerAnim_link_normal_landing));
}

[[nodiscard]] static bool IsHeldByMetroid(const Player& player) {
    return PlayableSamus_UsesSamusSkeleton(player.skelAnime) && (MetroidLarva_LatchedCount(gPlayState) > 0);
}

[[nodiscard]] static bool CanJump(const Player& player) {
    return PlayableSamus_UsesSamusSkeleton(player.skelAnime) && !MorphBall_IsActive() &&
           (player.actor.bgCheckFlags & BGCHECKFLAG_GROUND) && !(player.stateFlags1 & BLOCKING_STATE1) &&
           !IsHeldByMetroid(player);
}

[[nodiscard]] static f32 Gravity(const Player& player) {
    return std::max(fabsf(player.actor.gravity), 0.1f);
}

// Speed drops by gravity each frame before Samus moves.
[[nodiscard]] static f32 SpeedForHeight(f32 height, f32 gravity) {
    return (gravity + sqrtf(gravity * gravity + 8.0f * gravity * height)) / 2.0f;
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
    sSpinning = false;
    sShotInAir = false;
    sJumpJustStarted = true;
    sSpinAngle = 0;
    sSpinDirection = spinDirection;
    sSpaceJumpCeilingY = player.actor.world.pos.y + MAX_SPACE_JUMP_HEIGHT;
}

bool SamusJump_IsScrewAttacking() {
    return sJumping && sSpinning && SamusAbilities_IsOn(SamusAbility::ScrewAttack);
}

// Each press of A sets the jump's direction once: where the stick points, relative to the camera, at up to running
// speed, or the boosted speed in a speed boost. A neutral stick keeps the current motion.
static void AimJump(Player& player) {
    f32 stickMagnitude;
    s16 stickAngle;
    func_80077D10(&stickMagnitude, &stickAngle, &gPlayState->state.input[0]);
    if (stickMagnitude < AIR_STEER_DEADZONE) {
        return;
    }

    player.yaw = static_cast<s16>(Camera_GetInputDirYaw(GET_ACTIVE_CAM(gPlayState)) + stickAngle);
    player.linearVelocity =
        (R_RUN_SPEED_LIMIT / 100.0f) * SamusSpeedBooster_SpeedFactor() * std::min(stickMagnitude / STICK_MAX, 1.0f);
    if (!(player.stateFlags1 & FACING_LOCKED_STATE1)) {
        player.actor.shape.rot.y = player.yaw;
    }
}

// Space jump: A while falling from the top of a jump jumps again, up to the ceiling.
[[nodiscard]] static bool UpdateSpaceJump(Player& player) {
    const f32 fallSpeed = player.actor.velocity.y;
    if ((fallSpeed > SPACE_JUMP_WINDOW_TOP) || (fallSpeed < SPACE_JUMP_WINDOW_BOTTOM) || sShotInAir ||
        !SamusAbilities_IsOn(SamusAbility::SpaceJump) ||
        !CHECK_BTN_ALL(gPlayState->state.input[0].press.button, BTN_A) ||
        (gPlayState->msgCtx.msgMode != MSGMODE_NONE)) {
        return false;
    }

    const f32 room = sSpaceJumpCeilingY - player.actor.world.pos.y;
    if (room < MIN_SPACE_JUMP_HEIGHT) {
        return false;
    }
    player.actor.velocity.y = std::min(JUMP_VELOCITY, SpeedForHeight(room, Gravity(player)));
    player.fallStartHeight = static_cast<s16>(player.actor.world.pos.y);
    Player_PlaySfx(&player.actor, NA_SE_PL_JUMP);
    return true;
}

static void StopSpin(Player& player) {
    sSpinning = false;
    player.unk_6C2 = 0;
    SamusAudio_StopLoop(SamusLoop::Spin);
}

// Drops Samus into her falling pose for the rest of the jump. Checks the action too: on the landing frame the jump is
// only noticed ending after other player hooks run.
static void FallForRestOfJump(Player& player) {
    if (!sJumping || sShotInAir || (player.actionFunc != Player_Action_8084411C) ||
        (player.actor.bgCheckFlags & BGCHECKFLAG_GROUND)) {
        return;
    }

    sShotInAir = true;
    StopSpin(player);
    LinkAnimation_Change(gPlayState, &player.skelAnime, FallAnimation(), 1.0f, 0.0f, 0.0f, ANIMMODE_ONCE, 4.0f);
    // Tells the midair action the falling animation is already set.
    player.av2.actionVar2 = -1;
}

void SamusJump_OnShot(Player& player) {
    FallForRestOfJump(player);
}

// A Metroid's weight stops Samus moving through the air: she drops straight down.
static void FallWhileHeld() {
    Player& player = *GET_PLAYER(gPlayState);
    if ((player.actor.bgCheckFlags & BGCHECKFLAG_GROUND) || (player.actionFunc != Player_Action_8084411C) ||
        !IsHeldByMetroid(player)) {
        return;
    }

    FallForRestOfJump(player);
    player.linearVelocity = 0.0f;
    player.actor.speedXZ = 0.0f;
    player.actor.velocity.y = std::min(player.actor.velocity.y, 0.0f);
}

static void MirrorSpinPose(void* actor, bool* result) {
    if (!sSpinning) {
        return;
    }

    Vec3s* joints = static_cast<Player*>(actor)->skelAnime.jointTable;
    for (const auto& [left, right] : MIRRORED_SPIN_LIMBS) {
        joints[left] = joints[right];
    }
}

static void EndJump(Player& player) {
    sJumping = false;
    sShotInAir = false;
    StopSpin(player);
}

// Held by a Metroid, A does nothing rather than rolling.
static void JumpInsteadOfRoll(va_list args, bool* should) {
    Player& player = *va_arg(args, Player*);
    PlayState* play = va_arg(args, PlayState*);

    if (IsHeldByMetroid(player)) {
        *should = false;
    } else if (CanJump(player)) {
        *should = false;
        StartJump(player, play, player.yaw, player.linearVelocity, 1);
    }
}

// Aimed relative to the target, while Samus keeps facing it.
static void JumpInsteadOfHop(va_list args, bool* should) {
    Player& player = *va_arg(args, Player*);
    PlayState* play = va_arg(args, PlayState*);
    const s32 stickDirection = va_arg(args, s32);

    if (IsHeldByMetroid(player)) {
        *should = false;
        return;
    }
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

// A hookshot pull can leave her just short of a ledge, so she still catches it then.
static void BlockLedgeGrabUnlessHookshotted(va_list args, bool* should) {
    const Player& player = *va_arg(args, Player*);

    if (PlayableSamus_UsesSamusSkeleton(player.skelAnime) && !(player.stateFlags1 & PLAYER_STATE1_HOOKSHOT_FALLING)) {
        *should = false;
    }
}

// She can't jump while carrying something or walking underwater in the Iron Boots, so she still hops up low ledges.
static void BlockLowLedgeHopWhenJumpable(va_list args, bool* should) {
    const Player& player = *va_arg(args, Player*);
    const bool ironBootsUnderwater =
        (player.currentBoots == PLAYER_BOOTS_IRON) && (player.stateFlags1 & PLAYER_STATE1_IN_WATER);

    if (PlayableSamus_UsesSamusSkeleton(player.skelAnime) && !(player.stateFlags1 & PLAYER_STATE1_CARRYING_ACTOR) &&
        !ironBootsUnderwater) {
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
        (player.skelAnime.animation != (sShotInAir ? FallAnimation() : RollAnimation())) ||
        (player.actor.bgCheckFlags & BGCHECKFLAG_GROUND)) {
        EndJump(player);
        return;
    }

    // Targeted jumps already start aimed relative to the target.
    if (!IsHeldByMetroid(player)) {
        if (sJumpJustStarted ? !(player.stateFlags1 & FACING_LOCKED_STATE1) : UpdateSpaceJump(player)) {
            AimJump(player);
        }
    }
    sJumpJustStarted = false;

    if (sShotInAir || (player.skelAnime.curFrame < ROLL_CURL_FRAME)) {
        return;
    }

    sSpinning = true;
    player.skelAnime.curFrame = ROLL_CURL_FRAME;
    player.skelAnime.playSpeed = 0.0f;
    sSpinAngle = static_cast<s16>(sSpinAngle + SPIN_SPEED * sSpinDirection);
    player.unk_6C2 = (sSpinAngle != 0) ? sSpinAngle : 1;
    if (SamusJump_IsScrewAttacking()) {
        SamusAudio_SustainLoop(SamusLoop::Spin, SamusSfx::ScrewAttackStart, SamusSfx::ScrewAttackLoop);
    } else {
        SamusAudio_SustainLoop(SamusLoop::Spin, SamusSfx::Flip, SamusSfx::Flip);
    }
}

// Landing drops the player into the idle action, which slows her before she runs again. With the stick held she keeps
// her air speed instead, topped up by the idle action's next slowdown so the run starts at full speed.
static void KeepSpeedOnLanding() {
    Player& player = *GET_PLAYER(gPlayState);
    if (!PlayableSamus_UsesSamusSkeleton(player.skelAnime) || MorphBall_IsActive()) {
        sWasAirborne = false;
        return;
    }

    if (!(player.actor.bgCheckFlags & BGCHECKFLAG_GROUND)) {
        sWasAirborne = player.actionFunc == Player_Action_8084411C;
        sAirSpeed = player.linearVelocity;
        return;
    }
    if (!sWasAirborne) {
        return;
    }
    sWasAirborne = false;

    f32 stickMagnitude;
    s16 stickAngle;
    func_80077D10(&stickMagnitude, &stickAngle, &gPlayState->state.input[0]);
    if ((player.actionFunc != Player_Action_Idle) || (stickMagnitude < AIR_STEER_DEADZONE) || IsHeldByMetroid(player)) {
        return;
    }
    player.linearVelocity = std::max(player.linearVelocity, sAirSpeed + REG(43) / 100.0f);
}

static void ResetJump(void* actor) {
    sJumping = false;
    sSpinning = false;
    sShotInAir = false;
    sWasAirborne = false;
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
                   { BlockLedgeGrabUnlessHookshotted(args, should); });
    COND_VB_SHOULD(VB_PLAYER_HOP_ONTO_LOW_LEDGE, CVAR_PLAYABLE_SAMUS_VALUE,
                   { BlockLowLedgeHopWhenJumpable(args, should); });
    COND_VB_SHOULD(VB_PLAYER_CLIMB_ONTO_LEDGE, CVAR_PLAYABLE_SAMUS_VALUE, { BlockLedgeClimbOnLand(args, should); });
    COND_VB_SHOULD(VB_PLAYER_STEER_IN_MIDAIR, CVAR_PLAYABLE_SAMUS_VALUE, {
        if (sJumping) {
            *should = false;
        }
    });
    COND_HOOK(OnPlayerUpdate, CVAR_PLAYABLE_SAMUS_VALUE, UpdateSpin);
    COND_HOOK(OnPlayerUpdate, CVAR_PLAYABLE_SAMUS_VALUE, FallWhileHeld);
    COND_HOOK(OnPlayerUpdate, CVAR_PLAYABLE_SAMUS_VALUE, KeepSpeedOnLanding);
    COND_ID_HOOK(OnActorInit, ACTOR_PLAYER, CVAR_PLAYABLE_SAMUS_VALUE, ResetJump);
    COND_ID_HOOK(ShouldActorDraw, ACTOR_PLAYER, CVAR_PLAYABLE_SAMUS_VALUE, MirrorSpinPose);
}

static RegisterShipInitFunc initFunc(RegisterSamusJump, { CVAR_PLAYABLE_SAMUS_NAME });
