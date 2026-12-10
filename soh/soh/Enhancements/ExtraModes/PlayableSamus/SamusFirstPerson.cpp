#include <algorithm>
#include <cmath>

#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/MorphBall.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusFirstPerson.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ShipInit.hpp"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "variables.h"
extern PlayState* gPlayState;
}

// With Allow Moving in First-Person on, C-Up switches Samus to a first-person view that stays on through normal play
// (moving, jumping, doors, lock-on); getting hit ends it, as in vanilla. Actions with their own camera (talking,
// climbing, chests, cutscenes, morph ball) show third person until they end. With the setting off, C-Up is vanilla.
static constexpr f32 EYE_HEIGHT = 56.0f;
static constexpr f32 EYE_MAX_STEP = 40.0f;
static constexpr s16 PITCH_LIMIT = 14000;
static constexpr f32 STICK_LOOK_SPEED = 1500.0f;
static constexpr u32 THIRD_PERSON_STATE1 =
    PLAYER_STATE1_TALKING | PLAYER_STATE1_DEAD | PLAYER_STATE1_GETTING_ITEM | PLAYER_STATE1_CARRYING_ACTOR |
    PLAYER_STATE1_HANGING_OFF_LEDGE | PLAYER_STATE1_CLIMBING_LEDGE | PLAYER_STATE1_CLIMBING_LADDER |
    PLAYER_STATE1_IN_CUTSCENE | PLAYER_STATE1_ON_HORSE | PLAYER_STATE1_FIRST_PERSON;
static constexpr u32 THIRD_PERSON_STATE2 =
    PLAYER_STATE2_CRAWLING | PLAYER_STATE2_GRABBING_DYNAPOLY | PLAYER_STATE2_OCARINA_PLAYING;

static bool sEnabled = false;
static bool sWasEngaged = false;
static s16 sLookPitch = 0;
static s16 sLookYaw = 0;
static f32 sEyeY = 0.0f;

[[nodiscard]] static bool UsesThirdPersonCamera(PlayState* play, const Player& player) {
    return (player.unk_6AD != 0) || (player.csAction != 0) || (player.stateFlags1 & THIRD_PERSON_STATE1) ||
           (player.stateFlags2 & THIRD_PERSON_STATE2) || (player.stateFlags3 & PLAYER_STATE3_FLYING_WITH_HOOKSHOT) ||
           MorphBall_IsActive() || (play->activeCamera != CAM_ID_MAIN) ||
           !Camera_CheckValidMode(Play_GetCamera(play, CAM_ID_MAIN), CAM_MODE_FIRST_PERSON);
}

bool SamusFirstPerson_IsEngaged() {
    if (!sEnabled || (gPlayState == nullptr)) {
        return false;
    }
    const Player* player = GET_PLAYER(gPlayState);
    return PlayableSamus_UsesSamusSkeleton(player->skelAnime) && !UsesThirdPersonCamera(gPlayState, *player);
}

s16 SamusFirstPerson_GetLookYaw() {
    return sLookYaw;
}

// C-Up stays Navi's while she has something to say, as in vanilla.
[[nodiscard]] static bool NaviOwnsCUp(const Player& player) {
    if (CVarGetInteger(CVAR_ENHANCEMENT("NaviOnL"), 0)) {
        return false;
    }
    const Actor* focus = player.focusActor;
    return (player.naviTextId != 0) ||
           ((focus != nullptr) &&
            (CHECK_FLAG_ALL(focus->flags, ACTOR_FLAG_ATTENTION_ENABLED | ACTOR_FLAG_TALK_WITH_C_UP) ||
             (focus->naviEnemyId != 0xFF)));
}

[[nodiscard]] static bool MovesInFirstPerson() {
    return CVarGetInteger(CVAR_SETTING("MoveInFirstPerson"), 0) != 0;
}

[[nodiscard]] static bool OwnsCUp(const Player& player) {
    return MovesInFirstPerson() && PlayableSamus_UsesSamusSkeleton(player.skelAnime) && !NaviOwnsCUp(player);
}

[[nodiscard]] static s32 StickLookStep(s8 stick) {
    return ((stick >= 0) ? 1 : -1) * static_cast<s32>((1.0f - Math_CosS(stick * 200)) * STICK_LOOK_SPEED);
}

// Same feel and settings as the vanilla right-stick aiming.
static void UpdateLook(const Player& player, const Input& input) {
    if (player.focusActor != nullptr) {
        Vec3f eye = { player.actor.world.pos.x, sEyeY, player.actor.world.pos.z };
        Vec3f target = player.focusActor->focus.pos;
        Math_SmoothStepToS(&sLookYaw, Math_Vec3f_Yaw(&eye, &target), 3, 4000, 50);
        Math_SmoothStepToS(&sLookPitch, Math_Vec3f_Pitch(&eye, &target), 3, 4000, 50);
        return;
    }

    const bool mirrored = CVarGetInteger(CVAR_ENHANCEMENT("MirroredWorld"), 0) != 0;
    const bool invertedX = CVarGetInteger(CVAR_SETTING("Controls.InvertAimingXAxis"), 0) != 0;
    const s32 invertX = (invertedX != mirrored) ? -1 : 1;
    const s32 invertY = CVarGetInteger(CVAR_SETTING("Controls.InvertAimingYAxis"), 1) ? 1 : -1;
    const f32 sensX = CVarGetFloat(CVAR_SETTING("FirstPersonCameraSensitivity.X"), 1.0f);
    const f32 sensY = CVarGetFloat(CVAR_SETTING("FirstPersonCameraSensitivity.Y"), 1.0f);

    f32 pitchStep = StickLookStep(input.rel.right_stick_y) * invertY * sensY;
    f32 yawStep = -StickLookStep(input.rel.right_stick_x) * invertX * sensX;
    if (fabsf(input.cur.gyro_x) > 0.01f) {
        pitchStep -= input.cur.gyro_x * 750.0f;
    }
    if (fabsf(input.cur.gyro_y) > 0.01f) {
        yawStep += input.cur.gyro_y * 750.0f * invertX;
    }

    sLookPitch = static_cast<s16>(CLAMP(sLookPitch + static_cast<s32>(pitchStep), -PITCH_LIMIT, PITCH_LIMIT));
    sLookYaw = static_cast<s16>(sLookYaw + static_cast<s32>(yawStep));
}

// The camera follows the player's focus, so it's held at a steady eye height facing the look direction.
static void UpdateFirstPerson() {
    Player* player = GET_PLAYER(gPlayState);
    const Input& input = gPlayState->state.input[0];

    if (!PlayableSamus_UsesSamusSkeleton(player->skelAnime) || !MovesInFirstPerson()) {
        sEnabled = false;
        sWasEngaged = false;
        return;
    }

    if (player->stateFlags1 & PLAYER_STATE1_DAMAGED) {
        sEnabled = false;
    }

    if (CHECK_BTN_ALL(input.press.button, BTN_CUP) && OwnsCUp(*player) && (player->csAction == 0) &&
        (gPlayState->msgCtx.msgMode == MSGMODE_NONE)) {
        sEnabled = !sEnabled;
        Sfx_PlaySfxCentered(sEnabled ? NA_SE_SY_CAMERA_ZOOM_UP : NA_SE_SY_CAMERA_ZOOM_DOWN);
    }

    if (!SamusFirstPerson_IsEngaged()) {
        sWasEngaged = false;
        return;
    }

    const f32 eyeTarget = player->actor.world.pos.y + EYE_HEIGHT;
    if (!sWasEngaged) {
        sLookYaw = player->actor.shape.rot.y;
        sLookPitch = 0;
        sEyeY = eyeTarget;
        sWasEngaged = true;
    }
    Math_StepToF(&sEyeY, eyeTarget, std::max(EYE_MAX_STEP, fabsf(player->actor.velocity.y) + 5.0f));

    UpdateLook(*player, input);
    player->actor.focus.pos = { player->actor.world.pos.x, sEyeY, player->actor.world.pos.z };
    player->actor.focus.rot = { sLookPitch, sLookYaw, 0 };
}

static void SuppressVanillaFirstPerson(va_list args) {
    const Player* player = static_cast<Player*>(va_arg(args, void*));
    Input* input = static_cast<Input*>(va_arg(args, void*));

    if (OwnsCUp(*player)) {
        input->cur.button &= static_cast<u16>(~BTN_CUP);
        input->press.button &= static_cast<u16>(~BTN_CUP);
    }
}

static void RequestFirstPersonCamera(va_list args) {
    [[maybe_unused]] void* player = va_arg(args, void*);
    s32* camMode = va_arg(args, s32*);

    if (SamusFirstPerson_IsEngaged()) {
        *camMode = CAM_MODE_FIRST_PERSON;
    }
}

// The hidden body is drawn facing the look direction, so the cannon arm and its tip line up with the view.
static void FaceBodyToLook(void* refActor, [[maybe_unused]] bool* result) {
    const Actor* actor = static_cast<Actor*>(refActor);
    if ((actor->id == ACTOR_PLAYER) && SamusFirstPerson_IsEngaged()) {
        Matrix_RotateY(BINANG_TO_RAD(static_cast<s16>(sLookYaw - actor->shape.rot.y)), MTXMODE_APPLY);
    }
}

static void RegisterSamusFirstPerson() {
    sEnabled = false;
    sWasEngaged = false;
    COND_HOOK(OnPlayerUpdate, CVAR_PLAYABLE_SAMUS_VALUE, UpdateFirstPerson);
    COND_HOOK(ShouldActorDraw, CVAR_PLAYABLE_SAMUS_VALUE, FaceBodyToLook);
    COND_VB_SHOULD(VB_EXECUTE_PLAYER_ACTION_FUNC, CVAR_PLAYABLE_SAMUS_VALUE, { SuppressVanillaFirstPerson(args); });
    COND_VB_SHOULD(VB_PLAYER_REQUEST_CAMERA_MODE, CVAR_PLAYABLE_SAMUS_VALUE, { RequestFirstPersonCamera(args); });
}

static RegisterShipInitFunc initFunc(RegisterSamusFirstPerson, { CVAR_PLAYABLE_SAMUS_NAME });
