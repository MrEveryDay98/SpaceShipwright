#include <array>
#include <cmath>
#include <optional>

#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusFirstPerson.h"
#include "soh/Enhancements/controls/Mouse.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ShipInit.hpp"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "variables.h"
extern PlayState* gPlayState;
s32 Attention_ActorOnScreen(PlayState* play, Actor* actor);
f32 Attention_WeightedDistToPlayerSq(Actor* actor, Player* player, s16 arg2);
u32 Attention_ActorIsInRange(Actor* actor, f32 arg1);
}

// Locked on, Z lets go instead of cycling targets, and a flick of the camera input moves the lock to the target that
// way. One flick is one switch: the input has to come back near center before the next.
static constexpr f32 FLICK_THRESHOLD = 50.0f;
static constexpr f32 REARM_THRESHOLD = 25.0f;
static constexpr s32 SWITCH_COOLDOWN_FRAMES = 10;
// Targets more than 60 degrees off the flick don't count; ones off-line count as up to twice as far.
static constexpr f32 MIN_ALIGNMENT = 0.5f;
static constexpr f32 MISALIGNMENT_PENALTY = 2.0f;
// Vanilla's lock-on search order: these first, the rest only when none of them fit.
static constexpr std::array<u8, 3> PRIMARY_CATEGORIES = { ACTORCAT_BOSS, ACTORCAT_ENEMY, ACTORCAT_BG };
static constexpr std::array<u8, 8> SECONDARY_CATEGORIES = { ACTORCAT_EXPLOSIVE, ACTORCAT_NPC,    ACTORCAT_ITEMACTION,
                                                            ACTORCAT_CHEST,     ACTORCAT_SWITCH, ACTORCAT_PROP,
                                                            ACTORCAT_MISC,      ACTORCAT_DOOR };

namespace {
// In screen directions: right and down, in stick units.
typedef struct ScreenVector {
    f32 right;
    f32 down;
} ScreenVector;
} // namespace

static bool sArmed = false;
static s32 sCooldown = 0;
static u32 sLastFrame = 0;

[[nodiscard]] static bool IsSamus(const Player& player) {
    return (player.actor.category == ACTORCAT_PLAYER) && PlayableSamus_UsesSamusSkeleton(player.skelAnime);
}

// Which way the input turns the view, under the same axis settings as the camera it drives.
[[nodiscard]] static ScreenVector CameraTurn(const Input& input) {
    const bool mirrored = CVarGetInteger(CVAR_ENHANCEMENT("MirroredWorld"), 0) != 0;
    if (SamusFirstPerson_IsEngaged()) {
        const bool invertedX = CVarGetInteger(CVAR_SETTING("Controls.InvertAimingXAxis"), 0) != 0;
        const f32 xSign = (invertedX != mirrored) ? -1.0f : 1.0f;
        const f32 ySign = CVarGetInteger(CVAR_SETTING("Controls.InvertAimingYAxis"), 1) ? 1.0f : -1.0f;
        return { input.cur.right_stick_x * xSign, input.cur.right_stick_y * ySign };
    }

    f32 camX = -input.cur.right_stick_x * 10.0f;
    f32 camY = input.cur.right_stick_y * 10.0f;
    Mouse_HandleThirdPerson(&camX, &camY);
    const bool invertedX = CVarGetInteger(CVAR_SETTING("FreeLook.InvertXAxis"), 0) != 0;
    const f32 xSign = (invertedX != mirrored) ? -1.0f : 1.0f;
    const f32 ySign = CVarGetInteger(CVAR_SETTING("FreeLook.InvertYAxis"), 1) ? 1.0f : -1.0f;
    return { -camX * xSign / 10.0f, camY * ySign / 10.0f };
}

[[nodiscard]] static bool CanSwitch(PlayState* play, const Player& player) {
    return (player.focusActor != nullptr) && (player.autoLockOnActor == nullptr) && (player.zTargetActiveTimer >= 5) &&
           ((player.stateFlags1 & PLAYER_STATE1_Z_TARGETING) != 0) &&
           !(player.stateFlags1 &
             (PLAYER_STATE1_TALKING | PLAYER_STATE1_DEAD | PLAYER_STATE1_IN_CUTSCENE | PLAYER_STATE1_FIRST_PERSON)) &&
           (player.csAction == 0) && (play->csCtx.state == CS_STATE_IDLE) && !Player_InCsMode(play);
}

// The same tests vanilla's lock-on search makes: in range, on screen and in sight.
[[nodiscard]] static bool IsLockOnCandidate(PlayState* play, Player& player, Actor& actor) {
    if ((actor.update == nullptr) || (&actor == &player.actor) || (&actor == player.focusActor) ||
        !CHECK_FLAG_ALL(actor.flags, ACTOR_FLAG_ATTENTION_ENABLED) || (actor.flags & ACTOR_FLAG_LOCK_ON_DISABLED)) {
        return false;
    }
    const f32 distSq = Attention_WeightedDistToPlayerSq(&actor, &player, player.actor.shape.rot.y);
    if (!Attention_ActorIsInRange(&actor, distSq) || !Attention_ActorOnScreen(play, &actor)) {
        return false;
    }
    Vec3f projected;
    f32 w;
    Actor_ProjectPos(play, &actor.focus.pos, &projected, &w);
    if (projected.z <= 0.0f) {
        return false;
    }
    Vec3f hitPos;
    CollisionPoly* poly;
    s32 bgId;
    return !BgCheck_CameraLineTest1(&play->colCtx, &player.actor.focus.pos, &actor.focus.pos, &hitPos, &poly, 1, 1, 1,
                                    1, &bgId) ||
           SurfaceType_IsIgnoredByProjectiles(&play->colCtx, poly, bgId);
}

// Directions are angles seen from the camera, relative to the current target.
template <size_t N>
[[nodiscard]] static std::optional<Actor*>
FindTargetToward(PlayState* play, Player& player, const std::array<u8, N>& categories, const ScreenVector& flick) {
    Vec3f eye = play->view.eye;
    const s16 baseYaw = Math_Vec3f_Yaw(&eye, &player.focusActor->focus.pos);
    const s16 basePitch = Math_Vec3f_Pitch(&eye, &player.focusActor->focus.pos);
    const f32 flickLength = sqrtf((flick.right * flick.right) + (flick.down * flick.down));

    std::optional<Actor*> best;
    f32 bestScore = 0.0f;
    for (const u8 category : categories) {
        for (Actor* actor = play->actorCtx.actorLists[category].head; actor != nullptr; actor = actor->next) {
            if (!IsLockOnCandidate(play, player, *actor)) {
                continue;
            }
            const f32 right = -static_cast<f32>(static_cast<s16>(Math_Vec3f_Yaw(&eye, &actor->focus.pos) - baseYaw));
            const f32 down = static_cast<f32>(static_cast<s16>(Math_Vec3f_Pitch(&eye, &actor->focus.pos) - basePitch));
            const f32 offset = sqrtf((right * right) + (down * down));
            if (offset < 1.0f) {
                continue;
            }
            const f32 alignment = ((right * flick.right) + (down * flick.down)) / (offset * flickLength);
            if (alignment < MIN_ALIGNMENT) {
                continue;
            }
            const f32 score = offset * (1.0f + (MISALIGNMENT_PENALTY * (1.0f - alignment)));
            if (!best.has_value() || (score < bestScore)) {
                best = actor;
                bestScore = score;
            }
        }
    }
    return best;
}

// Takes the lock the way vanilla's Z press does.
static void LockOn(Player& player, Actor& actor) {
    player.focusActor = &actor;
    player.zTargetActiveTimer = 15;
    player.stateFlags2 &= ~(PLAYER_STATE2_CAN_ACCEPT_TALK_OFFER | PLAYER_STATE2_NAVI_ALERT);
}

// Vanilla clears the lock-on state only on the ground, so a lock or parallel view begun in a jump kept its camera
// until she landed. Once the lock has ended, it's cleared in the air too, leaving the jump and fall flags.
static void EndAirborneLockOn(Player& player) {
    if (!IsSamus(player) || (player.actor.bgCheckFlags & BGCHECKFLAG_GROUND) || (player.focusActor != nullptr) ||
        (player.autoLockOnActor != nullptr) || (player.zTargetActiveTimer != 0)) {
        return;
    }
    player.stateFlags1 &= ~(PLAYER_STATE1_Z_TARGETING | PLAYER_STATE1_FRIENDLY_ACTOR_FOCUS | PLAYER_STATE1_PARALLEL |
                            PLAYER_STATE1_LOCK_ON_FORCED_TO_RELEASE);
}

static void UpdateTargetSwitch() {
    if ((gPlayState == nullptr) || (gPlayState->gameplayFrames == sLastFrame)) {
        return;
    }
    sLastFrame = gPlayState->gameplayFrames;
    Player& player = *GET_PLAYER(gPlayState);
    EndAirborneLockOn(player);
    if (sCooldown > 0) {
        sCooldown--;
    }

    const ScreenVector flick = CameraTurn(gPlayState->state.input[0]);
    const f32 length = sqrtf((flick.right * flick.right) + (flick.down * flick.down));
    if (length < REARM_THRESHOLD) {
        sArmed = true;
        return;
    }
    if (length < FLICK_THRESHOLD) {
        return;
    }
    const bool canSwitch = sArmed && (sCooldown == 0) && IsSamus(player) && CanSwitch(gPlayState, player);
    sArmed = false;
    if (!canSwitch) {
        return;
    }

    std::optional<Actor*> next = FindTargetToward(gPlayState, player, PRIMARY_CATEGORIES, flick);
    if (!next.has_value()) {
        next = FindTargetToward(gPlayState, player, SECONDARY_CATEGORIES, flick);
    }
    if (next.has_value()) {
        LockOn(player, **next);
        sCooldown = SWITCH_COOLDOWN_FRAMES;
    }
}

static void RegisterSamusTargeting() {
    sArmed = false;
    sCooldown = 0;
    COND_HOOK(OnPlayerUpdate, CVAR_PLAYABLE_SAMUS_VALUE, UpdateTargetSwitch);
    COND_VB_SHOULD(VB_TOGGLE_Z_TARGET_SWITCH_TARGETS, CVAR_PLAYABLE_SAMUS_VALUE, {
        const Player* player = static_cast<Player*>(va_arg(args, void*));
        if (IsSamus(*player) && (player->focusActor != nullptr)) {
            *should = false;
        }
    });
}

static RegisterShipInitFunc initFunc(RegisterSamusTargeting, { CVAR_PLAYABLE_SAMUS_NAME });
