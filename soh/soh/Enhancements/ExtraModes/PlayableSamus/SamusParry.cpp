#include <algorithm>
#include <array>

#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/MorphBall.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusAbilities.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusDinsFire.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusParry.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ShipInit.hpp"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "variables.h"
#include "objects/gameplay_keep/gameplay_keep.h"
#include "overlays/actors/ovl_En_M_Fire1/z_en_m_fire1.h"
extern PlayState* gPlayState;
void func_80853080(Player* thisx, PlayState* play);
void Player_StartAnimMovement(PlayState* play, Player* thisx, s32 flags);
void Player_FinishAnimMovement(Player* thisx);
}

[[nodiscard]] static LinkAnimationHeader* KeepAnim(const char* anim) {
    return reinterpret_cast<LinkAnimationHeader*>(const_cast<char*>(anim));
}

// Same movement flags as the vanilla sword attacks.
static constexpr s32 SWING_ANIM_MOVEMENT = 0x209;
// The opening frames of the swing.
static constexpr s16 PARRY_WINDOW_FRAMES = 6;
// One swing every 0.8 seconds, so a returned energy ball can be volleyed back.
static constexpr s16 PARRY_SWING_FRAMES = 16;
static constexpr f32 PARRY_REACH = 22.0f;
static constexpr f32 PARRY_HALF_WIDTH = 28.0f;
static constexpr f32 PARRY_BOTTOM = 0.0f;
static constexpr f32 PARRY_TOP = 80.0f;
static constexpr u8 OKUTA_ROCK_PARAMS = 0x10;
static constexpr s16 STUN_MIN_RADIUS = 20;
static constexpr s16 STUN_MIN_HEIGHT = 40;

static constexpr u32 PARRY_BLOCKING_STATE1 =
    PLAYER_STATE1_HOOKSHOT_FALLING | PLAYER_STATE1_INPUT_DISABLED | PLAYER_STATE1_TALKING | PLAYER_STATE1_DEAD |
    PLAYER_STATE1_GETTING_ITEM | PLAYER_STATE1_CARRYING_ACTOR | PLAYER_STATE1_CHARGING_SPIN_ATTACK |
    PLAYER_STATE1_HANGING_OFF_LEDGE | PLAYER_STATE1_CLIMBING_LEDGE | PLAYER_STATE1_FIRST_PERSON |
    PLAYER_STATE1_CLIMBING_LADDER | PLAYER_STATE1_ON_HORSE | PLAYER_STATE1_DAMAGED | PLAYER_STATE1_IN_WATER |
    PLAYER_STATE1_IN_ITEM_CS | PLAYER_STATE1_IN_CUTSCENE;
static constexpr u32 PARRY_BLOCKING_STATE2 =
    PLAYER_STATE2_GRABBED_BY_ENEMY | PLAYER_STATE2_FROZEN | PLAYER_STATE2_CRAWLING | PLAYER_STATE2_OCARINA_PLAYING;

enum class ParryPhase { None, Swing };

static ParryPhase sPhase = ParryPhase::None;
static PlayerActionFunc sParryActionFunc = nullptr;
static s16 sParryAge = 0;
// Counts the open window plus one frame, so a projectile that bounced reads the parry shield when it reflects.
static s16 sShieldFrames = 0;
static bool sShieldOverridden = false;
static u8 sSavedShield = PLAYER_SHIELD_NONE;
static bool sWindowOpen = false;
static bool sStanceRaised = false;
static bool sStanceIsLens = false;
static u8 sStanceSavedShield = PLAYER_SHIELD_NONE;
static std::array<Vec3s, PLAYER_LIMB_BUF_COUNT> sNextKeyframe;

bool SamusParry_IsActive() {
    return sPhase != ParryPhase::None;
}

bool SamusParry_IsWindowOpen() {
    return sWindowOpen;
}

bool SamusParry_IsStanceRaised() {
    return sStanceRaised;
}

bool SamusParry_IsMirrorRaised() {
    return sStanceRaised && sStanceIsLens;
}

[[nodiscard]] static bool OwnsParryShield() {
    return CHECK_OWNED_EQUIP(EQUIP_TYPE_SHIELD, EQUIP_INV_SHIELD_DEKU) ||
           CHECK_OWNED_EQUIP(EQUIP_TYPE_SHIELD, EQUIP_INV_SHIELD_HYLIAN) ||
           CHECK_OWNED_EQUIP(EQUIP_TYPE_SHIELD, EQUIP_INV_SHIELD_MIRROR);
}

[[nodiscard]] static bool CanParry(const Player& player, PlayState* play) {
    return OwnsParryShield() && (player.actor.bgCheckFlags & BGCHECKFLAG_GROUND) &&
           !(player.stateFlags1 & PARRY_BLOCKING_STATE1) && !(player.stateFlags2 & PARRY_BLOCKING_STATE2) &&
           (player.csAction == 0) && (player.unk_6AD == 0) && (player.heldActor == nullptr) &&
           (play->msgCtx.msgMode == MSGMODE_NONE) && !Player_InCsMode(play) && !MorphBall_IsActive() &&
           !SamusDinsFire_IsActive();
}

[[nodiscard]] static bool MustStopParry(const Player& player, PlayState* play) {
    return (player.actionFunc != sParryActionFunc) || !(player.actor.bgCheckFlags & BGCHECKFLAG_GROUND) ||
           (player.stateFlags1 & PARRY_BLOCKING_STATE1) || (player.stateFlags2 & PARRY_BLOCKING_STATE2) ||
           (player.csAction != 0) || Player_InCsMode(play);
}

[[nodiscard]] static bool IsProjectile(const Actor& actor) {
    return (actor.id == ACTOR_EN_OKUTA) && (actor.params == OKUTA_ROCK_PARAMS);
}

// Projectiles reflect from their own update, which accepts the Deku Shield at either age.
static void RaiseParryShield(Player& player) {
    if (!sShieldOverridden) {
        sSavedShield = player.currentShield;
        sShieldOverridden = true;
    }
    player.currentShield = PLAYER_SHIELD_DEKU;

    const Vec3f& pos = player.actor.world.pos;
    Matrix_Push();
    Matrix_Translate(pos.x, pos.y, pos.z, MTXMODE_NEW);
    Matrix_RotateY(BINANG_TO_RAD(static_cast<s16>(player.actor.shape.rot.y + 0x8000)), MTXMODE_APPLY);
    Matrix_Get(&player.shieldMf);
    Matrix_Pop();
}

static void LowerParryShield(Player& player) {
    if (sShieldOverridden) {
        player.currentShield = sSavedShield;
        sShieldOverridden = false;
    }
}

[[nodiscard]] static bool CanRaiseStance(const Player& player) {
    return SamusAbilities_UsesStanceOnR() && OwnsParryShield() && !MorphBall_IsActive() &&
           (player.heldActor == nullptr);
}

// The vanilla stance needs a shield to hold; the crouch holds one whose collider SamusPrismLens switches off.
static void RaiseStance(Player& player) {
    sShieldFrames = 0;
    LowerParryShield(player);
    sStanceSavedShield = player.currentShield;
    sStanceIsLens = SamusAbilities_UsesPrismLens();
    player.currentShield = sStanceIsLens ? PLAYER_SHIELD_MIRROR : PLAYER_SHIELD_DEKU;
    sStanceRaised = true;
}

static void LowerStance(Player& player) {
    if (sStanceRaised) {
        player.currentShield = sStanceSavedShield;
        sStanceRaised = false;
    }
}

static void RegisterParryCollider(Player& player, PlayState* play) {
    const f32 forwardX = Math_SinS(player.actor.shape.rot.y);
    const f32 forwardZ = Math_CosS(player.actor.shape.rot.y);
    const Vec3f center = { player.actor.world.pos.x + forwardX * PARRY_REACH, player.actor.world.pos.y,
                           player.actor.world.pos.z + forwardZ * PARRY_REACH };
    const f32 sideX = forwardZ * PARRY_HALF_WIDTH;
    const f32 sideZ = -forwardX * PARRY_HALF_WIDTH;

    Vec3f leftBottom = { center.x - sideX, center.y + PARRY_BOTTOM, center.z - sideZ };
    Vec3f leftTop = { center.x - sideX, center.y + PARRY_TOP, center.z - sideZ };
    Vec3f rightBottom = { center.x + sideX, center.y + PARRY_BOTTOM, center.z + sideZ };
    Vec3f rightTop = { center.x + sideX, center.y + PARRY_TOP, center.z + sideZ };

    ColliderQuad& quad = player.shieldQuad;
    quad.base.colType = CHECK_OWNED_EQUIP(EQUIP_TYPE_SHIELD, EQUIP_INV_SHIELD_DEKU) &&
                                !CHECK_OWNED_EQUIP(EQUIP_TYPE_SHIELD, EQUIP_INV_SHIELD_HYLIAN) &&
                                !CHECK_OWNED_EQUIP(EQUIP_TYPE_SHIELD, EQUIP_INV_SHIELD_MIRROR)
                            ? COLTYPE_WOOD
                            : COLTYPE_METAL;
    Collider_SetQuadVertices(&quad, &leftBottom, &leftTop, &rightBottom, &rightTop);
    CollisionCheck_SetAC(play, &play->colChkCtx, &quad.base);
}

// A Deku Nut's flash, shrunk to the attacker's body so enemies around it aren't caught; the enemy's own damage table
// decides whether it's stunned.
static void StunAttacker(Actor& attacker, PlayState* play) {
    Vec3f pos = attacker.world.pos;
    iREG(50) = -1;
    Actor* flash = Actor_Spawn(&play->actorCtx, play, ACTOR_EN_M_FIRE1, pos.x, pos.y, pos.z, 0, 0, 0, 0);
    if (flash != nullptr) {
        Cylinder16& dim = reinterpret_cast<EnMFire1*>(flash)->collider.dim;
        dim.radius = std::max(attacker.colChkInfo.cylRadius, STUN_MIN_RADIUS);
        dim.height = std::max(attacker.colChkInfo.cylHeight, STUN_MIN_HEIGHT);
        dim.yShift = 0;
    }
    EffectSsStone1_Spawn(play, &pos, 0);
    SoundSource_PlaySfxAtFixedWorldPos(play, &pos, 20, NA_SE_IT_DEKU);
}

// The bounce was found by this frame's collision check, before this update.
static void HandleParriedHit(Player& player, PlayState* play) {
    if (!sShieldOverridden || !(player.shieldQuad.base.acFlags & AC_BOUNCED)) {
        return;
    }
    sShieldFrames = std::min<s16>(sShieldFrames, 1);
    Actor* attacker = player.shieldQuad.base.ac;
    if ((attacker != nullptr) && (attacker->category == ACTORCAT_ENEMY) && (attacker->update != nullptr) &&
        !IsProjectile(*attacker)) {
        StunAttacker(*attacker, play);
    }
}

static void StartParry(Player& player, PlayState* play) {
    func_80853080(&player, play);
    if (player.focusActor != nullptr) {
        player.actor.shape.rot.y = player.yaw = Actor_WorldYawTowardActor(&player.actor, player.focusActor);
    }
    LinkAnimationHeader* swing = KeepAnim(gPlayerAnim_link_fighter_normal_kiru_finsh);
    LinkAnimation_PlayOnceSetSpeed(play, &player.skelAnime, swing,
                                   static_cast<f32>(Animation_GetLastFrame(swing)) / PARRY_SWING_FRAMES);
    Player_StartAnimMovement(play, &player, SWING_ANIM_MOVEMENT);
    Player_PlaySfx(&player.actor, NA_SE_IT_SWORD_SWING_HARD);
    sParryActionFunc = player.actionFunc;
    sPhase = ParryPhase::Swing;
    sParryAge = 0;
    sShieldFrames = PARRY_WINDOW_FRAMES + 1;
}

static void StopParry() {
    sPhase = ParryPhase::None;
    sParryActionFunc = nullptr;
    sShieldFrames = std::min<s16>(sShieldFrames, 1);
}

// The swing is slowed to fit its cadence, and Link animations only show whole keyframes, so the pose is blended
// toward the next keyframe to keep the motion smooth.
static void BlendTowardNextKeyframe(PlayState* play, SkelAnime& skelAnime) {
    const s32 frame = static_cast<s32>(skelAnime.curFrame);
    const f32 weight = skelAnime.curFrame - frame;
    if ((weight <= 0.0f) || (frame + 1 > static_cast<s32>(skelAnime.endFrame))) {
        return;
    }
    AnimationContext_SetLoadFrame(play, static_cast<LinkAnimationHeader*>(skelAnime.animation), frame + 1,
                                  skelAnime.limbCount, sNextKeyframe.data());
    AnimationContext_SetInterp(play, skelAnime.limbCount, skelAnime.jointTable, sNextKeyframe.data(), weight);
}

// Returns false once the swing has finished and Samus is back to idle.
[[nodiscard]] static bool StepParry(Player& player, PlayState* play) {
    player.linearVelocity = 0.0f;
    if (!LinkAnimation_Update(play, &player.skelAnime)) {
        BlendTowardNextKeyframe(play, player.skelAnime);
        return true;
    }
    Player_FinishAnimMovement(&player);
    StopParry();
    func_80853080(&player, play);
    return false;
}

static void UpdateParryShield(Player& player, PlayState* play) {
    sWindowOpen = sShieldFrames > 1;
    if (sShieldFrames <= 0) {
        LowerParryShield(player);
        return;
    }
    RaiseParryShield(player);
    if (sWindowOpen) {
        RegisterParryCollider(player, play);
    }
    sShieldFrames--;
}

static void UpdateParry(va_list args, bool* should) {
    Player& player = *va_arg(args, Player*);
    Input& input = *va_arg(args, Input*);
    PlayState* play = gPlayState;

    if (player.actor.id != ACTOR_PLAYER) {
        return;
    }

    if (!PlayableSamus_UsesSamusSkeleton(player.skelAnime)) {
        StopParry();
        sShieldFrames = 0;
        sWindowOpen = false;
        LowerParryShield(player);
        LowerStance(player);
        return;
    }

    const bool parryPressed = CHECK_BTN_ALL(input.press.button, BTN_R);
    const bool shieldHeld = CHECK_BTN_ALL(input.cur.button, BTN_R);

    HandleParriedHit(player, play);

    if (sStanceRaised && (!shieldHeld || !CanRaiseStance(player))) {
        LowerStance(player);
    }

    if (SamusParry_IsActive() && MustStopParry(player, play)) {
        StopParry();
    }

    if (SamusParry_IsActive() && parryPressed && (sParryAge >= PARRY_SWING_FRAMES)) {
        Player_FinishAnimMovement(&player);
        StopParry();
    }

    if (SamusParry_IsActive()) {
        sParryAge++;
        if (StepParry(player, play)) {
            *should = false;
        }
    } else if (CanRaiseStance(player)) {
        if (shieldHeld && !sStanceRaised) {
            RaiseStance(player);
        }
    } else if (parryPressed && CanParry(player, play)) {
        StartParry(player, play);
        *should = false;
    }

    if (!sStanceRaised) {
        input.cur.button &= static_cast<u16>(~BTN_R);
        input.press.button &= static_cast<u16>(~BTN_R);
    }
    UpdateParryShield(player, play);
}

static void ResetParry() {
    sPhase = ParryPhase::None;
    sParryActionFunc = nullptr;
    sParryAge = 0;
    sShieldFrames = 0;
    sShieldOverridden = false;
    sWindowOpen = false;
    sStanceRaised = false;
}

static void RegisterSamusParry() {
    ResetParry();
    COND_VB_SHOULD(VB_EXECUTE_PLAYER_ACTION_FUNC, CVAR_PLAYABLE_SAMUS_VALUE, { UpdateParry(args, should); });
    COND_VB_SHOULD(VB_PLAYER_RECOIL_FROM_BLOCKED_HIT, CVAR_PLAYABLE_SAMUS_VALUE, {
        if (SamusParry_IsActive() && sShieldOverridden) {
            *should = false;
        }
    });
    COND_VB_SHOULD(VB_MIRRAY_REFLECT_OFF_SHIELD, CVAR_PLAYABLE_SAMUS_VALUE, {
        if (PlayableSamus_UsesSamusSkeleton(GET_PLAYER(gPlayState)->skelAnime) && !SamusParry_IsMirrorRaised()) {
            *should = false;
        }
    });
    COND_ID_HOOK(OnActorInit, ACTOR_PLAYER, CVAR_PLAYABLE_SAMUS_VALUE, [](void*) { ResetParry(); });
}

static RegisterShipInitFunc initFunc(RegisterSamusParry, { CVAR_PLAYABLE_SAMUS_NAME });
