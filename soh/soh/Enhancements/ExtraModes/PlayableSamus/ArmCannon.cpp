#include <algorithm>
#include <optional>

#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/ArmCannon.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/MorphBall.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusAbilities.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusAudio.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusBeam.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusChargeOrb.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusDinsFire.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusFirstPerson.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusItems.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusMissiles.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusMoves.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusParry.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusPrismLens.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ShipInit.hpp"
#include "src/overlays/actors/ovl_Boss_Ganon2/z_boss_ganon2.h"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "variables.h"
#include "objects/gameplay_keep/gameplay_keep.h"
extern PlayState* gPlayState;
}

static constexpr u8 BEAM_COOLDOWN_FRAMES = 8;
static constexpr u8 MISSILE_COOLDOWN_FRAMES = 10;
static constexpr u8 BEAM_POSE_FRAMES = 12;
// How far the upper body leans to aim the cannon up or down at a target; the shot itself always flies straight at it.
static constexpr s16 MAX_AIM_LEAN = 0x2800;
static constexpr u8 CHARGE_ORB_DELAY_FRAMES = 8;
static constexpr u8 CHARGE_FULL_FRAMES = 40;
static constexpr s16 CHARGE_MAGIC_COST = 8;
static constexpr s16 LIGHT_BEAM_MAGIC_COST = 8;
// Every Light Beam shot is a short charge, so it can't be fired as fast as B is pressed.
static constexpr u8 LIGHT_CHARGE_FRAMES = 20;
static constexpr u8 MAGIC_STALL_FRAMES = 3;
static constexpr f32 CANNON_TIP_OFFSET = 12.0f;
static constexpr f32 AIM_DISTANCE = 3000.0f;
static constexpr u8 MODE_FLASH_FRAMES = 15;
static constexpr u8 MISSILE_SHOT_FLASH_FRAMES = 8;
static constexpr Color_RGB8 MODE_FLASH_TINT = { 90, 255, 90 };
static constexpr Color_RGB8 MODE_ACTIVE_TINT = { 140, 210, 255 };
static constexpr Color_RGB8 NO_TINT = { 255, 255, 255 };
static constexpr s16 GANON_FINAL_BLOW_CS_STATE = 6;
// The riding aim closes a share of the arm's miss each frame, up to about 45 degrees either way.
static constexpr s16 AIM_TRIM_RATE = 4;
static constexpr s16 MAX_AIM_TRIM = 0x2000;
static constexpr u32 BEAM_BLOCKING_STATE1 = PLAYER_STATE1_TALKING | PLAYER_STATE1_DEAD | PLAYER_STATE1_GETTING_ITEM |
                                            PLAYER_STATE1_CARRYING_ACTOR | PLAYER_STATE1_HANGING_OFF_LEDGE |
                                            PLAYER_STATE1_CLIMBING_LEDGE | PLAYER_STATE1_CLIMBING_LADDER |
                                            PLAYER_STATE1_IN_CUTSCENE;

static u8 sBeamCooldown = 0;
static u8 sBeamPoseTimer = 0;
enum class CannonMode : u8 {
    Beam,
    Missile,
    SuperMissile,
};

static u8 sChargeFrames = 0;
static bool sMagicSpent = false;
static CannonMode sMode = CannonMode::Beam;
static u8 sModeFlashFrames = 0;
static u8 sMissileShotFrames = 0;
static bool sCannonReady = false;
static std::optional<SamusShotType> sPendingShot;
static Vec3s sBeamPoseJoints[PLAYER_LIMB_BUF_COUNT];

static u8 sBeamPoseCopyMap[PLAYER_LIMB_MAX] = {
    false, // PLAYER_LIMB_NONE
    false, // PLAYER_LIMB_ROOT
    false, // PLAYER_LIMB_WAIST
    false, // PLAYER_LIMB_LOWER
    false, // PLAYER_LIMB_R_THIGH
    false, // PLAYER_LIMB_R_SHIN
    false, // PLAYER_LIMB_R_FOOT
    false, // PLAYER_LIMB_L_THIGH
    false, // PLAYER_LIMB_L_SHIN
    false, // PLAYER_LIMB_L_FOOT
    true,  // PLAYER_LIMB_UPPER
    true,  // PLAYER_LIMB_HEAD
    false, // PLAYER_LIMB_HAT
    false, // PLAYER_LIMB_COLLAR
    false, // PLAYER_LIMB_L_SHOULDER
    false, // PLAYER_LIMB_L_FOREARM
    false, // PLAYER_LIMB_L_HAND
    true,  // PLAYER_LIMB_R_SHOULDER
    true,  // PLAYER_LIMB_R_FOREARM
    true,  // PLAYER_LIMB_R_HAND
    false, // PLAYER_LIMB_SHEATH
    false  // PLAYER_LIMB_TORSO
};

[[nodiscard]] static bool LightBeamSelected() {
    return SamusAbilities_GetBeam() == SamusBeamKind::Light;
}

[[nodiscard]] static u8 FullChargeFrames() {
    return LightBeamSelected() ? LIGHT_CHARGE_FRAMES : CHARGE_FULL_FRAMES;
}

bool ArmCannon_IsCharging() {
    return sChargeFrames >= CHARGE_ORB_DELAY_FRAMES;
}

f32 ArmCannon_GetChargeProgress() {
    if (!ArmCannon_IsCharging()) {
        return 0.0f;
    }
    return std::min(static_cast<f32>(sChargeFrames - CHARGE_ORB_DELAY_FRAMES) /
                        static_cast<f32>(FullChargeFrames() - CHARGE_ORB_DELAY_FRAMES),
                    1.0f);
}

Vec3f ArmCannon_GetCannonTip(const Player& player) {
    const Vec3f& hand = player.bodyPartsPos[PLAYER_BODYPART_R_HAND];
    const Vec3f& forearm = player.bodyPartsPos[PLAYER_BODYPART_R_FOREARM];
    const Vec3f dir = { hand.x - forearm.x, hand.y - forearm.y, hand.z - forearm.z };
    const f32 length = sqrtf(SQ(dir.x) + SQ(dir.y) + SQ(dir.z));

    if (length < 1.0f) {
        return hand;
    }

    const f32 scale = CANNON_TIP_OFFSET / length;
    return { hand.x + dir.x * scale, hand.y + dir.y * scale, hand.z + dir.z * scale };
}

// On horseback the game swaps B to the bow for the ride; Samus fires the cannon instead.
[[nodiscard]] static bool IsRidingWithBowOnB() {
    const Player* player = (gPlayState != nullptr) ? GET_PLAYER(gPlayState) : nullptr;
    return (player != nullptr) && (player->stateFlags1 & PLAYER_STATE1_ON_HORSE);
}

// The shooting galleries hand out the bow or slingshot, and horseback archery the bow; the cannon stands in for both,
// counting their shots.
[[nodiscard]] static bool InShootingGallery() {
    return (gPlayState != nullptr) && (gPlayState->shootingGalleryStatus != 0);
}

[[nodiscard]] static bool InHorsebackArchery() {
    return (gSaveContext.minigameState == 1) && IsRidingWithBowOnB();
}

[[nodiscard]] static bool InArcheryGame() {
    return InShootingGallery() || InHorsebackArchery();
}

// Spends one of the game's shots as an arrow would; false when none are left. The last gallery shot ends the round.
[[nodiscard]] static bool SpendArcheryShot() {
    const bool infinite = CVarGetInteger(CVAR_CHEAT("InfiniteAmmo"), 0) != 0;
    if (InShootingGallery()) {
        if (gPlayState->shootingGalleryStatus <= 1) {
            return false;
        }
        if (!infinite) {
            gPlayState->shootingGalleryStatus--;
        }
        if (gPlayState->shootingGalleryStatus == 1) {
            gPlayState->shootingGalleryStatus = -10;
        }
        return true;
    }
    if (gPlayState->interfaceCtx.hbaAmmo == 0) {
        return false;
    }
    if (!infinite) {
        gPlayState->interfaceCtx.hbaAmmo--;
    }
    return true;
}

bool ArmCannon_IsCannonOnB() {
    switch (gSaveContext.equips.buttonItems[0]) {
        case ITEM_NONE:
        case ITEM_SWORD_KOKIRI:
        case ITEM_SWORD_MASTER:
        case ITEM_SWORD_BGS:
        case ITEM_SWORD_KNIFE:
            return true;
        case ITEM_BOW:
            return IsRidingWithBowOnB() || InShootingGallery();
        case ITEM_SLINGSHOT:
            return InShootingGallery();
        default:
            return false;
    }
}

// Ganon's final blow takes a Master Sword swing, so B swings the sword while he waits for it.
[[nodiscard]] static bool IsGanonAwaitingFinalBlow() {
    const Actor* ganon = Actor_Find(&gPlayState->actorCtx, ACTOR_BOSS_GANON2, ACTORCAT_BOSS);
    return (ganon != nullptr) && (reinterpret_cast<const BossGanon2*>(ganon)->csState == GANON_FINAL_BLOW_CS_STATE);
}

// B swings a held Deku Stick instead (SwingStickWithB).
[[nodiscard]] static bool UsesArmCannonOnB(const Player& player) {
    return ArmCannon_IsCannonOnB() && PlayableSamus_UsesSamusSkeleton(player.skelAnime) &&
           !IsGanonAwaitingFinalBlow() && (player.heldItemAction != PLAYER_IA_DEKU_STICK);
}

[[nodiscard]] static bool CanFireBeam(Player* player) {
    return !(player->stateFlags1 & BEAM_BLOCKING_STATE1) && !(player->stateFlags2 & PLAYER_STATE2_CRAWLING) &&
           ((player->unk_6AD != 2) || ArmCannon_IsRidingAim(*player)) && !Player_InBlockingCsMode(gPlayState, player) &&
           !MorphBall_IsActive() && !SamusParry_IsActive() && !SamusDinsFire_IsActive();
}

// A randomizer seed may hand out the sword late, so missiles fire without one there; the beam still waits for it.
[[nodiscard]] static bool IsCannonOnline() {
    return SamusAbilities_HasArmCannon() || (IS_RANDO && (sMode != CannonMode::Beam));
}

[[nodiscard]] static bool CanUseArmCannon(Player* player) {
    // The riding view greys B out as the C-Up view does, but B is the trigger there.
    return ((gSaveContext.buttonStatus[0] != BTN_DISABLED) || ArmCannon_IsRidingAim(*player)) &&
           UsesArmCannonOnB(*player) && IsCannonOnline() && CanFireBeam(player);
}

// The point under the first-person crosshair: the first wall along the camera's view, or far ahead.
[[nodiscard]] static Vec3f CrosshairTarget() {
    const Camera* camera = GET_ACTIVE_CAM(gPlayState);
    Vec3f eye = camera->eye;
    Vec3f dir = { camera->at.x - eye.x, camera->at.y - eye.y, camera->at.z - eye.z };
    const f32 length = std::max(sqrtf(SQ(dir.x) + SQ(dir.y) + SQ(dir.z)), 1.0f);
    Vec3f far = { eye.x + dir.x * AIM_DISTANCE / length, eye.y + dir.y * AIM_DISTANCE / length,
                  eye.z + dir.z * AIM_DISTANCE / length };
    Vec3f hit;
    CollisionPoly* poly;
    s32 bgId;
    if (BgCheck_EntityLineTest1(&gPlayState->colCtx, &eye, &far, &hit, &poly, true, true, true, true, &bgId)) {
        return hit;
    }
    return far;
}

static void FireShot(Player* player, SamusShotType type) {
    Vec3f origin = ArmCannon_GetCannonTip(*player);
    if ((type == SAMUS_SHOT_MISSILE) || (type == SAMUS_SHOT_SUPER_MISSILE)) {
        sMissileShotFrames = MISSILE_SHOT_FLASH_FRAMES;
    }
    s16 pitch = 0;
    s16 yaw = player->actor.shape.rot.y;

    if ((player->unk_6AD == 1) || SamusFirstPerson_IsEngaged() || ArmCannon_IsRidingAim(*player)) {
        Vec3f target = CrosshairTarget();
        pitch = Math_Vec3f_Pitch(&origin, &target);
        yaw = Math_Vec3f_Yaw(&origin, &target);
    } else if ((player->focusActor != nullptr) &&
               (player->stateFlags1 &
                (PLAYER_STATE1_HOSTILE_LOCK_ON | PLAYER_STATE1_FRIENDLY_ACTOR_FOCUS | PLAYER_STATE1_ON_HORSE))) {
        pitch = Math_Vec3f_Pitch(&origin, &player->focusActor->focus.pos);
        yaw = Math_Vec3f_Yaw(&origin, &player->focusActor->focus.pos);
    } else if (SamusPrismLens_IsStanceRaised()) {
        // In R's stance the stick aims the cannon, and the shot leaves down its barrel.
        Vec3f forearm = player->bodyPartsPos[PLAYER_BODYPART_R_FOREARM];
        Vec3f hand = player->bodyPartsPos[PLAYER_BODYPART_R_HAND];
        pitch = Math_Vec3f_Pitch(&forearm, &hand);
        yaw = Math_Vec3f_Yaw(&forearm, &hand);
    }

    if (Actor_Spawn(&gPlayState->actorCtx, gPlayState, SamusBeam_GetActorId(), origin.x, origin.y, origin.z, pitch, yaw,
                    0, type) == nullptr) {
        return;
    }

    switch (type) {
        case SAMUS_SHOT_CHARGED_ICE_BEAM:
            if (SamusAudio_Play(SamusSfx::ChargedIceShot)) {
                break;
            }
            [[fallthrough]];
        case SAMUS_SHOT_CHARGED_BEAM:
        case SAMUS_SHOT_CHARGED_FIRE_BEAM:
            if (!SamusAudio_Play(SamusSfx::ChargedShot)) {
                Audio_PlayActorSound2(&player->actor, NA_SE_IT_MAGIC_ARROW_SHOT);
            }
            break;
        case SAMUS_SHOT_MISSILE:
        case SAMUS_SHOT_SUPER_MISSILE:
            if (!SamusAudio_Play(SamusSfx::MissileShot)) {
                Audio_PlayActorSound2(&player->actor, NA_SE_IT_SLING_SHOT);
            }
            break;
        case SAMUS_SHOT_ICE_BEAM:
            if (SamusAudio_Play(SamusSfx::IceBeamShot)) {
                break;
            }
            [[fallthrough]];
        default:
            if (!SamusAudio_Play(SamusSfx::BeamShot)) {
                Audio_PlayActorSound2(&player->actor, NA_SE_IT_ARROW_SHOT);
            }
            break;
    }

    sBeamPoseTimer = BEAM_POSE_FRAMES;
}

// A lowered arm is raised this frame and drawn in the aiming pose before the shot leaves the cannon tip.
static void RequestShot(Player* player, SamusShotType type, bool armRaised) {
    sBeamCooldown = ((type == SAMUS_SHOT_MISSILE) || (type == SAMUS_SHOT_SUPER_MISSILE)) ? MISSILE_COOLDOWN_FRAMES
                                                                                         : BEAM_COOLDOWN_FRAMES;
    sBeamPoseTimer = BEAM_POSE_FRAMES;
    SamusJump_OnShot(*player);

    if (armRaised || (player->unk_6AD == 1) || SamusFirstPerson_IsEngaged() || ArmCannon_IsRidingAim(*player)) {
        FireShot(player, type);
    } else {
        sPendingShot = type;
    }
}

// The charged Ice and Fire shots need Nayru's Love and Din's Fire; without them a charge fires the plain charged beam.
// On the ground, Din's Fire turns the charged Fire shot into a fire burst instead.
[[nodiscard]] static SamusShotType BeamShot(bool charged) {
    switch (SamusAbilities_GetBeam()) {
        case SamusBeamKind::Ice:
            if (!charged) {
                return SAMUS_SHOT_ICE_BEAM;
            }
            return (INV_CONTENT(ITEM_NAYRUS_LOVE) == ITEM_NAYRUS_LOVE) ? SAMUS_SHOT_CHARGED_ICE_BEAM
                                                                       : SAMUS_SHOT_CHARGED_BEAM;
        case SamusBeamKind::Fire:
            if (!charged) {
                return SAMUS_SHOT_FIRE_BEAM;
            }
            return (INV_CONTENT(ITEM_DINS_FIRE) == ITEM_DINS_FIRE) ? SAMUS_SHOT_CHARGED_FIRE_BEAM
                                                                   : SAMUS_SHOT_CHARGED_BEAM;
        case SamusBeamKind::Light:
            return SAMUS_SHOT_LIGHT_BEAM;
        default:
            return charged ? SAMUS_SHOT_CHARGED_BEAM : SAMUS_SHOT_POWER_BEAM;
    }
}

SamusBeamKind ArmCannon_GetChargedShotBeam() {
    switch (BeamShot(true)) {
        case SAMUS_SHOT_CHARGED_ICE_BEAM:
            return SamusBeamKind::Ice;
        case SAMUS_SHOT_CHARGED_FIRE_BEAM:
            return SamusBeamKind::Fire;
        case SAMUS_SHOT_LIGHT_BEAM:
            return SamusBeamKind::Light;
        default:
            return SamusBeamKind::Power;
    }
}

bool ArmCannon_SpendMagic(s16 cost) {
    if (!gSaveContext.isMagicAcquired) {
        Sfx_PlaySfxCentered(NA_SE_SY_ERROR);
        return false;
    }
    if (!Magic_RequestChange(gPlayState, cost, MAGIC_CONSUME_NOW)) {
        return false;
    }
    sMagicSpent = true;
    return true;
}

// The plain charged beam is free; the elemental charges and the Light Beam cost magic.
[[nodiscard]] static bool IsChargeFree() {
    return BeamShot(true) == SAMUS_SHOT_CHARGED_BEAM;
}

[[nodiscard]] static bool CanAffordCharge() {
    if (IsChargeFree()) {
        return true;
    }
    return (gSaveContext.magicState == MAGIC_STATE_IDLE) && (gSaveContext.magic >= CHARGE_MAGIC_COST);
}

// A Light Beam let go before it's charged sputters out of the cannon.
static void FizzleLightBeam(Player* player) {
    static constexpr s32 FIZZLE_SPARKS = 6;
    Vec3f tip = ArmCannon_GetCannonTip(*player);
    Vec3f accel = { 0.0f, -0.3f, 0.0f };
    Color_RGBA8 primColor = { 255, 255, 220, 255 };
    Color_RGBA8 envColor = { 255, 200, 60, 255 };
    for (s32 i = 0; i < FIZZLE_SPARKS; i++) {
        Vec3f velocity = { Rand_CenteredFloat(3.0f), Rand_ZeroFloat(2.0f), Rand_CenteredFloat(3.0f) };
        EffectSsKiraKira_SpawnDispersed(gPlayState, &tip, &velocity, &accel, &primColor, &envColor, 800, 8);
    }
    if (!SamusAudio_Play(SamusSfx::DudShot)) {
        Audio_PlayActorSound2(&player->actor, NA_SE_IT_SHIELD_REFLECT_SW);
    }
}

static void PressFire(Player* player, bool armRaised) {
    // The archery games' targets take arrows, which the plain beam counts as.
    if (InArcheryGame()) {
        sBeamCooldown = BEAM_COOLDOWN_FRAMES;
        if (SpendArcheryShot()) {
            RequestShot(player, SAMUS_SHOT_POWER_BEAM, armRaised);
        }
        return;
    }
    if (sMode == CannonMode::Beam) {
        // The Light Beam fires when its charge is released.
        if (!LightBeamSelected()) {
            RequestShot(player, BeamShot(false), armRaised);
        } else if (!CanAffordCharge()) {
            Sfx_PlaySfxCentered(NA_SE_SY_ERROR);
        }
        return;
    }

    const bool super = sMode == CannonMode::SuperMissile;
    if (!SamusMissiles_Consume(super ? SAMUS_SUPER_MISSILE_COST : 1)) {
        sBeamCooldown = MISSILE_COOLDOWN_FRAMES;
        Sfx_PlaySfxCentered(NA_SE_SY_ERROR);
        return;
    }
    RequestShot(player, super ? SAMUS_SHOT_SUPER_MISSILE : SAMUS_SHOT_MISSILE, armRaised);
}

static void ReleaseCharge(Player* player, bool armRaised) {
    const SamusShotType shot = BeamShot(true);
    if ((shot == SAMUS_SHOT_CHARGED_FIRE_BEAM) && SamusDinsFire_TryStart(*player, gPlayState)) {
        sBeamPoseTimer = 0;
        return;
    }
    if (IsChargeFree() ||
        ArmCannon_SpendMagic((shot == SAMUS_SHOT_LIGHT_BEAM) ? LIGHT_BEAM_MAGIC_COST : CHARGE_MAGIC_COST)) {
        RequestShot(player, shot, armRaised);
    }
}

static void ResetCharge(Player* player) {
    if (sChargeFrames != 0) {
        func_800F4254(&player->actor.projectedPos, 0);
        SamusAudio_StopLoop(SamusLoop::Charge);
    }
    sChargeFrames = 0;
}

static void UpdateCharge(Player* player, const Input& input, bool armRaised) {
    // The Light Beam charges without the Charge Beam.
    if ((sMode != CannonMode::Beam) || (!SamusAbilities_IsOn(SamusAbility::ChargeBeam) && !LightBeamSelected()) ||
        !CHECK_BTN_ALL(input.cur.button, BTN_B) || !CanAffordCharge()) {
        // A charge let go early fires the beam's normal shot, once the orb shows (a tap already fired one on press).
        const bool released = !CHECK_BTN_ALL(input.cur.button, BTN_B);
        if (sChargeFrames >= FullChargeFrames()) {
            ReleaseCharge(player, armRaised);
        } else if ((sMode == CannonMode::Beam) && (sChargeFrames != 0)) {
            if (LightBeamSelected()) {
                FizzleLightBeam(player);
            } else if (released && ArmCannon_IsCharging()) {
                RequestShot(player, BeamShot(false), armRaised);
            }
        }
        ResetCharge(player);
        return;
    }

    sChargeFrames = std::min<u8>(sChargeFrames + 1, FullChargeFrames());
    if (!ArmCannon_IsCharging()) {
        return;
    }

    if ((sChargeFrames == CHARGE_ORB_DELAY_FRAMES) &&
        (Actor_Find(&gPlayState->actorCtx, SamusChargeOrb_GetActorId(), ACTORCAT_ITEMACTION) == nullptr)) {
        const Vec3f tip = ArmCannon_GetCannonTip(*player);
        Actor_Spawn(&gPlayState->actorCtx, gPlayState, SamusChargeOrb_GetActorId(), tip.x, tip.y, tip.z, 0, 0, 0, 0);
    }

    if (!SamusAudio_SustainLoop(SamusLoop::Charge, SamusSfx::ChargeStart, SamusSfx::ChargeLoop)) {
        func_800F4254(&player->actor.projectedPos, (sChargeFrames >= FullChargeFrames()) ? 2 : 1);
    }
    sBeamPoseTimer = BEAM_POSE_FRAMES;
}

[[nodiscard]] static u8 ModeItem(CannonMode mode) {
    return (mode == CannonMode::SuperMissile) ? SAMUS_ITEM_SUPER_MISSILE : SAMUS_ITEM_MISSILE;
}

[[nodiscard]] static bool IsOnCButton(u8 item) {
    for (size_t button = 1; button <= 3; button++) {
        if (gSaveContext.equips.buttonItems[button] == item) {
            return true;
        }
    }
    return false;
}

ArmCannonMissileMode ArmCannon_GetMissileMode() {
    if (!sCannonReady) {
        return ArmCannonMissileMode::None;
    }
    switch (sMode) {
        case CannonMode::Missile:
            return ArmCannonMissileMode::Missile;
        case CannonMode::SuperMissile:
            return ArmCannonMissileMode::SuperMissile;
        default:
            return ArmCannonMissileMode::None;
    }
}

f32 ArmCannon_GetMissileShotFlash() {
    return static_cast<f32>(sMissileShotFrames) / MISSILE_SHOT_FLASH_FRAMES;
}

bool ArmCannon_IsActiveModeItem(u8 item) {
    return (sMode != CannonMode::Beam) && (item == ModeItem(sMode));
}

// The active missile item's icon flashes green, then stays light blue.
Color_RGB8 ArmCannon_GetButtonTint(u8 item) {
    if (!ArmCannon_IsActiveModeItem(item)) {
        return NO_TINT;
    }
    const f32 flash = static_cast<f32>(sModeFlashFrames) / MODE_FLASH_FRAMES;
    auto blend = [flash](u8 from, u8 to) { return static_cast<u8>(to + (from - to) * flash); };
    return { blend(MODE_FLASH_TINT.r, MODE_ACTIVE_TINT.r), blend(MODE_FLASH_TINT.g, MODE_ACTIVE_TINT.g),
             blend(MODE_FLASH_TINT.b, MODE_ACTIVE_TINT.b) };
}

// Pressing a missile item's C button switches B to it, and pressing it again goes back to the beam.
static void ToggleMode(CannonMode mode) {
    sMode = (sMode == mode) ? CannonMode::Beam : mode;
    sModeFlashFrames = (sMode == CannonMode::Beam) ? 0 : MODE_FLASH_FRAMES;
    ResetCharge(GET_PLAYER(gPlayState));
    if (!SamusAudio_Play(SamusSfx::MissileSelect)) {
        Audio_PlaySfxGeneral((sMode != CannonMode::Beam) ? NA_SE_SY_CAMERA_ZOOM_UP : NA_SE_SY_CAMERA_ZOOM_DOWN,
                             &gSfxDefaultPos, 4, &gSfxDefaultFreqAndVolScale, &gSfxDefaultFreqAndVolScale,
                             &gSfxDefaultReverb);
    }
}

// Pressing a beam's C button switches B to that beam, or back to the Power Beam if it's already firing it. In missile
// mode it goes back to firing that beam.
static void SelectBeam(SamusBeamKind beam) {
    if (!SamusAbilities_OwnsBeam(beam)) {
        Sfx_PlaySfxCentered(NA_SE_SY_ERROR);
        return;
    }
    if (sMode == CannonMode::Beam) {
        SamusAbilities_ToggleBeam(beam);
    } else {
        SamusAbilities_SetBeam(beam);
    }
    sMode = CannonMode::Beam;
    sModeFlashFrames = 0;
    ResetCharge(GET_PLAYER(gPlayState));
    Audio_PlaySfxGeneral(NA_SE_SY_CAMERA_ZOOM_DOWN, &gSfxDefaultPos, 4, &gSfxDefaultFreqAndVolScale,
                         &gSfxDefaultFreqAndVolScale, &gSfxDefaultReverb);
}

static void UseCannonItem(va_list args, bool* should) {
    const s32 item = va_arg(args, s32);

    if (const std::optional<SamusBeamKind> beam = SamusItems_Beam(item)) {
        SelectBeam(*beam);
        *should = false;
    } else if (item == SAMUS_ITEM_MISSILE) {
        ToggleMode(CannonMode::Missile);
        *should = false;
    } else if (item == SAMUS_ITEM_SUPER_MISSILE) {
        ToggleMode(CannonMode::SuperMissile);
        *should = false;
    }
}

static void ApplyBeamPose(Player* player) {
    AnimationContext_SetLoadFrame(gPlayState, (LinkAnimationHeader*)gPlayerAnim_link_hook_wait, 0,
                                  player->skelAnime.limbCount, sBeamPoseJoints);
    AnimationContext_SetCopyTrue(gPlayState, player->skelAnime.limbCount, player->skelAnime.jointTable, sBeamPoseJoints,
                                 sBeamPoseCopyMap);
}

void ArmCannon_ApplyAimPose(Player* player) {
    ApplyBeamPose(player);
}

// In first person the whole upper body follows the view, so the raised cannon points where the camera looks.
static void AimUpperBodyAtFocus(Player* player, s16 bodyYaw) {
    player->upperLimbRot.x = player->actor.focus.rot.x;
    player->upperLimbRot.y = player->actor.focus.rot.y - bodyYaw;
    player->headLimbRot.x = 0;
    player->headLimbRot.y = 0;
    player->unk_6AE_rotFlags |= UNK6AE_ROT_UPPER_X | UNK6AE_ROT_UPPER_Y;
}

// Riding, the upper body turns to where the aiming camera looks, so the cannon points at the crosshair. The camera sits
// off to one side and the aiming pose holds the arm at an angle, so the turn is trimmed each frame by how far the arm,
// as last drawn, points off the crosshair. The riding view also twists the torso for the bow, which the cannon doesn't
// want.
static s16 sRidingAimYawTrim = 0;
static s16 sRidingAimPitchTrim = 0;

static void AimUpperBodyAtCamera(Player* player) {
    const Camera* camera = GET_ACTIVE_CAM(gPlayState);
    Vec3f eye = camera->eye;
    Vec3f at = camera->at;
    Vec3f forearm = player->bodyPartsPos[PLAYER_BODYPART_R_FOREARM];
    Vec3f hand = player->bodyPartsPos[PLAYER_BODYPART_R_HAND];
    Vec3f target = CrosshairTarget();
    const s16 yawError = static_cast<s16>(Math_Vec3f_Yaw(&hand, &target) - Math_Vec3f_Yaw(&forearm, &hand));
    const s16 pitchError = static_cast<s16>(Math_Vec3f_Pitch(&hand, &target) - Math_Vec3f_Pitch(&forearm, &hand));
    sRidingAimYawTrim =
        std::clamp<s16>(static_cast<s16>(sRidingAimYawTrim + yawError / AIM_TRIM_RATE), -MAX_AIM_TRIM, MAX_AIM_TRIM);
    sRidingAimPitchTrim = std::clamp<s16>(static_cast<s16>(sRidingAimPitchTrim + pitchError / AIM_TRIM_RATE),
                                          -MAX_AIM_TRIM, MAX_AIM_TRIM);
    player->upperLimbRot.x = static_cast<s16>(Math_Vec3f_Pitch(&eye, &at) + sRidingAimPitchTrim);
    player->upperLimbRot.y =
        static_cast<s16>(Math_Vec3f_Yaw(&eye, &at) - player->actor.shape.rot.y + sRidingAimYawTrim);
    player->upperLimbYawSecondary = 0;
    player->headLimbRot.x = 0;
    player->headLimbRot.y = 0;
    player->unk_6AE_rotFlags |= UNK6AE_ROT_UPPER_X | UNK6AE_ROT_UPPER_Y;
}

// Locked on, the upper body leans so the raised cannon points along the shot, up or down at the target.
static void AimUpperBodyAtTarget(Player* player) {
    if ((player->focusActor == nullptr) ||
        !(player->stateFlags1 & (PLAYER_STATE1_HOSTILE_LOCK_ON | PLAYER_STATE1_FRIENDLY_ACTOR_FOCUS))) {
        return;
    }
    Vec3f from = ArmCannon_GetCannonTip(*player);
    from.x = player->actor.world.pos.x;
    from.z = player->actor.world.pos.z;
    const s16 pitch = Math_Vec3f_Pitch(&from, &player->focusActor->focus.pos);
    player->upperLimbRot.x = std::clamp<s16>(pitch, -MAX_AIM_LEAN, MAX_AIM_LEAN);
    player->unk_6AE_rotFlags |= UNK6AE_ROT_UPPER_X;
}

// Magic stays in its spent state until the spell ends, as the magic arrows end theirs when they're destroyed.
// A refill during consumption (e.g. the Infinite Magic cheat) keeps the meter from ever reaching its target.
static void ReleaseSpentMagic() {
    static s16 sLastMagic = 0;
    static u8 sStalledFrames = 0;
    const s16 lastMagic = sLastMagic;
    sLastMagic = gSaveContext.magic;

    if (!sMagicSpent) {
        return;
    }
    if ((gSaveContext.magicState == MAGIC_STATE_CONSUME) && (gSaveContext.magic >= lastMagic)) {
        sStalledFrames++;
    } else {
        sStalledFrames = 0;
    }
    if ((gSaveContext.magicState == MAGIC_STATE_METER_FLASH_1) || (sStalledFrames >= MAGIC_STALL_FRAMES)) {
        sStalledFrames = 0;
        Magic_Reset(gPlayState);
        sMagicSpent = false;
    } else if (gSaveContext.magicState == MAGIC_STATE_IDLE) {
        sMagicSpent = false;
    }
}

static void PutSwordOnB(u16 equipValue, u8 item) {
    Inventory_ChangeEquipment(EQUIP_TYPE_SWORD, equipValue);
    gSaveContext.equips.buttonItems[0] = item;
    Flags_UnsetInfTable(INFTABLE_SWORDLESS);
    Interface_LoadItemIcon1(gPlayState, 0);
}

// Vanilla leaves the Kokiri Sword for the player to equip, but Samus absorbs it into the cannon, so it goes on B as
// equipping it from the pause menu would. The B icon and the game re-enabling B after climbing both expect a sword
// there.
static void PutKokiriSwordOnB(const Player& player) {
    if (!PlayableSamus_UsesSamusSkeleton(player.skelAnime) || (gSaveContext.equips.buttonItems[0] != ITEM_NONE) ||
        !Flags_GetInfTable(INFTABLE_SWORDLESS) || !CHECK_OWNED_EQUIP(EQUIP_TYPE_SWORD, EQUIP_INV_SWORD_KOKIRI)) {
        return;
    }
    PutSwordOnB(EQUIP_VALUE_SWORD_KOKIRI, ITEM_SWORD_KOKIRI);
}

// Vanilla puts the Master Sword on B as Ganon knocks it away; Samus parries that blow, so it goes there for the final
// one instead.
static void PutMasterSwordOnB(const Player& player) {
    if (!PlayableSamus_UsesSamusSkeleton(player.skelAnime) || !IsGanonAwaitingFinalBlow() ||
        (gSaveContext.equips.buttonItems[0] == ITEM_SWORD_MASTER) ||
        !CHECK_OWNED_EQUIP(EQUIP_TYPE_SWORD, EQUIP_INV_SWORD_MASTER)) {
        return;
    }
    PutSwordOnB(EQUIP_VALUE_SWORD_MASTER, ITEM_SWORD_MASTER);
}

// Climbing, crawling and swimming disable B, and the game only re-enables it with a sword there. A randomizer save can
// fire without one: missiles need no sword, and a child can own just the Master Sword.
static void ReenableEmptyB(bool* should) {
    const u8 status = gSaveContext.buttonStatus[0];
    if ((gSaveContext.equips.buttonItems[0] != ITEM_NONE) || ((status != BTN_ENABLED) && (status != BTN_DISABLED)) ||
        !PlayableSamus_UsesSamusSkeleton(GET_PLAYER(gPlayState)->skelAnime)) {
        return;
    }
    // Neither status is a stashed item, so there's nothing to put back on B.
    *should = false;
    if ((status == BTN_DISABLED) && (gPlayState->interfaceCtx.restrictions.bButton == 0)) {
        gSaveContext.buttonStatus[0] = BTN_ENABLED;
        gSaveContext.hudVisibilityMode = 0;
        Interface_ChangeHudVisibilityMode(50);
    }
}

bool ArmCannon_IsRidingAim(const Player& player) {
    return (player.stateFlags1 & PLAYER_STATE1_ON_HORSE) && (player.stateFlags1 & PLAYER_STATE1_FIRST_PERSON) &&
           (player.unk_6AD == 2) && UsesArmCannonOnB(player);
}

// Riding, B first brings up the first-person view the bow aims from, unless Samus is locked on; there B fires at the
// crosshair. The game's own riding view ends it on A or a lock-on.
[[nodiscard]] static bool StartRidingAim(Player* player) {
    // Any Z-targeting counts, parallel included: the riding view closes itself under it, so B would never fire.
    const bool lockedOn = (player->focusActor != nullptr) ||
                          (player->stateFlags1 & (PLAYER_STATE1_HOSTILE_LOCK_ON | PLAYER_STATE1_FRIENDLY_ACTOR_FOCUS |
                                                  PLAYER_STATE1_PARALLEL));
    if (!(player->stateFlags1 & PLAYER_STATE1_ON_HORSE) || (player->stateFlags1 & PLAYER_STATE1_FIRST_PERSON) ||
        lockedOn) {
        return false;
    }
    player->stateFlags1 |= PLAYER_STATE1_FIRST_PERSON;
    player->unk_6AD = 2;
    return true;
}

static void UpdateArmCannon() {
    Player* player = GET_PLAYER(gPlayState);
    const Input& input = gPlayState->state.input[0];

    PutKokiriSwordOnB(*player);
    PutMasterSwordOnB(*player);

    DECR(sBeamCooldown);
    DECR(sModeFlashFrames);
    DECR(sMissileShotFrames);
    ReleaseSpentMagic();
    sCannonReady = false;

    if ((player->unk_6AD == 2) && Player_HoldsHookshot(player) && PlayableSamus_UsesSamusSkeleton(player->skelAnime)) {
        ApplyBeamPose(player);
        AimUpperBodyAtFocus(player, player->actor.shape.rot.y);
    }

    if (!CanUseArmCannon(player)) {
        ResetCharge(player);
        sBeamPoseTimer = 0;
        if (sPendingShot == SAMUS_SHOT_MISSILE) {
            SamusMissiles_Add(1);
        } else if (sPendingShot == SAMUS_SHOT_SUPER_MISSILE) {
            SamusMissiles_Add(SAMUS_SUPER_MISSILE_COST);
        }
        sPendingShot.reset();
        return;
    }

    if (sPendingShot.has_value()) {
        FireShot(player, *sPendingShot);
        sPendingShot.reset();
    }
    sCannonReady = true;

    const bool armRaised = (sBeamPoseTimer != 0) || SamusPrismLens_IsStanceRaised();

    if ((sMode != CannonMode::Beam) && !IsOnCButton(ModeItem(sMode))) {
        sMode = CannonMode::Beam;
    }

    if ((sBeamCooldown == 0) && CHECK_BTN_ALL(input.press.button, BTN_B) && !StartRidingAim(player)) {
        PressFire(player, armRaised);
    }

    if (InArcheryGame()) {
        ResetCharge(player);
    } else {
        UpdateCharge(player, input, armRaised);
    }

    const bool samusView = SamusFirstPerson_IsEngaged();
    const bool firstPerson = (player->unk_6AD == 1) || samusView || ArmCannon_IsRidingAim(*player);
    if ((DECR(sBeamPoseTimer) != 0) || firstPerson) {
        ApplyBeamPose(player);
    }
    if (ArmCannon_IsRidingAim(*player)) {
        AimUpperBodyAtCamera(player);
        return;
    }
    sRidingAimYawTrim = 0;
    sRidingAimPitchTrim = 0;
    if (firstPerson) {
        AimUpperBodyAtFocus(player, samusView ? SamusFirstPerson_GetLookYaw() : player->actor.shape.rot.y);
    } else if (sBeamPoseTimer != 0) {
        AimUpperBodyAtTarget(player);
    }
}

static void SuppressArmCannonButtons(va_list args) {
    const Player* player = static_cast<Player*>(va_arg(args, void*));
    Input* input = static_cast<Input*>(va_arg(args, void*));

    if (UsesArmCannonOnB(*player)) {
        input->cur.button &= static_cast<u16>(~BTN_B);
        input->press.button &= static_cast<u16>(~BTN_B);
    }
}

// Link swings a held stick with its own C button and B draws his sword; Samus's sword never shows, so B swings the
// stick too.
static void SwingStickWithB(va_list args) {
    const s32 button = *va_arg(args, s32*);
    const Player& player = *va_arg(args, Player*);
    s32* item = va_arg(args, s32*);

    if ((button == 0) && (player.heldItemAction == PLAYER_IA_DEKU_STICK) &&
        PlayableSamus_UsesSamusSkeleton(player.skelAnime)) {
        *item = ITEM_STICK;
    }
}

static void RegisterArmCannon() {
    sBeamCooldown = 0;
    sBeamPoseTimer = 0;
    sChargeFrames = 0;
    sMagicSpent = false;
    sMode = CannonMode::Beam;
    sModeFlashFrames = 0;
    sMissileShotFrames = 0;
    sCannonReady = false;
    sPendingShot.reset();
    SamusAudio_StopAll();
    COND_HOOK(OnPlayerUpdate, CVAR_PLAYABLE_SAMUS_VALUE, UpdateArmCannon);
    // The riding camera only aims with the bow's view; the cannon's aim asks for it too.
    COND_VB_SHOULD(VB_CHANGE_AIMING_CAMERA, CVAR_PLAYABLE_SAMUS_VALUE, {
        va_arg(args, s8*);
        s32* camMode = va_arg(args, s32*);
        if ((gPlayState != nullptr) && ArmCannon_IsRidingAim(*GET_PLAYER(gPlayState))) {
            *camMode = CAM_MODE_AIM_ADULT;
        }
    });
    COND_VB_SHOULD(VB_EXECUTE_PLAYER_ACTION_FUNC, CVAR_PLAYABLE_SAMUS_VALUE, { SuppressArmCannonButtons(args); });
    COND_VB_SHOULD(VB_OVERRIDE_BUTTON_ITEM_USED, CVAR_PLAYABLE_SAMUS_VALUE, { SwingStickWithB(args); });
    COND_VB_SHOULD(VB_CHANGE_HELD_ITEM_AND_USE_ITEM, CVAR_PLAYABLE_SAMUS_VALUE, { UseCannonItem(args, should); });
    COND_VB_SHOULD(VB_TEMP_B_SHOULD_RESTORE, CVAR_PLAYABLE_SAMUS_VALUE, { ReenableEmptyB(should); });
}

static RegisterShipInitFunc initFunc(RegisterArmCannon, { CVAR_PLAYABLE_SAMUS_NAME });
