#include <algorithm>
#include <array>
#include <optional>
#include <unordered_map>

#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusAbilities.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusBossGohmaAttacks.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusContactDamage.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusDamageRules.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ShipInit.hpp"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "overlays/actors/ovl_Boss_Goma/z_boss_goma.h"
#include "overlays/actors/ovl_En_Goma/z_en_goma.h"
extern PlayState* gPlayState;
void BossGoma_FloorMain(BossGoma* gohma, PlayState* play);
void BossGoma_FloorIdle(BossGoma* gohma, PlayState* play);
void BossGoma_FloorStunned(BossGoma* gohma, PlayState* play);
void BossGoma_FloorDamaged(BossGoma* gohma, PlayState* play);
void BossGoma_UpdateMainEnvColor(BossGoma* gohma);
void BossGoma_UpdateEyeEnvColor(BossGoma* gohma);
void BossGoma_WallClimb(BossGoma* gohma, PlayState* play);
void BossGoma_CeilingMoveToCenter(BossGoma* gohma, PlayState* play);
void BossGoma_CeilingIdle(BossGoma* gohma, PlayState* play);
void BossGoma_CeilingPrepareSpawnGohmas(BossGoma* gohma, PlayState* play);
void EnGoma_EggFallToGround(EnGoma* egg, PlayState* play);
}

// Her eye's default state, in which it blinks; attacking, stunned or laying eggs, it stays open.
static constexpr s16 EYE_STATE_BLINKS = 0;
// While she walks or crawls, her eye opens for 24 frames and shuts for 16 (vanilla only blinks now and then).
static constexpr s16 EYE_CYCLE_FRAMES = 40;
static constexpr s16 EYE_OPEN_FRAMES = 24;
// Stuns, and the red-eyed wait before she lays eggs, last two thirds as long.
static constexpr f32 WINDOW_SCALE = 2.0f / 3.0f;
static constexpr s16 VANILLA_EGG_WINDUP_FRAMES = 70;
// It takes three uncharged shots into her open eye to stun her or knock her down; the first two only flash her red.
static constexpr s32 BEAM_HITS_TO_STUN = 3;
static constexpr s16 HIT_FLASH_FRAMES = 6;
// For 2.5 seconds after a stun ends, eye hits glance off, so she gets her turn to fight back. Her eye isn't red then.
static constexpr s16 STUN_IMMUNE_FRAMES = 75;
static constexpr s16 VISUAL_STATE_RED = 0;     // VISUALSTATE_RED
static constexpr s16 VISUAL_STATE_DEFAULT = 1; // VISUALSTATE_DEFAULT
// As the fight starts, four eggs drop from the ceiling around the middle of the room and hatch as they land.
static constexpr s16 OPENING_EGG_COUNT = 4;
static constexpr s16 CEILING_EGG_PARAMS = 9;
static constexpr Vec3f ROOM_CENTER = { -150.0f, -330.0f, -350.0f };
static constexpr f32 OPENING_EGG_RADIUS = 200.0f;
// Her stunned damage reads only the beam's sword flag (2 a shot, 4 charged), so beam power is applied to her health.
// At 50% power that's about 14 eye hits, 4 stuns at 3 to 4 hits each (vanilla health is 10).
static constexpr u8 HEALTH_AT_HALF_POWER = 28;
static constexpr u8 HEALTH_AT_FULL_POWER = 14;
static constexpr u8 HEALTH_AT_DOUBLE_POWER = 7;
// She climbs walls 1.5x as fast, her climbing animation sped up to match.
static constexpr f32 CLIMB_SPEED_SCALE = 1.5f;

struct GohmaState {
    BossGomaActionFunc previousFunc = nullptr;
    s16 previousFrames = 0;
    s16 eyeCycle = 0;
    s32 beamHits = 0;
    u32 lastHitFrame = 0;
    bool openingEggsDropped = false;
    s16 stunImmuneFrames = 0;
    std::array<f32, 3> mainColor{};
    std::array<f32, 3> eyeColor{};
};

static std::unordered_map<const Actor*, GohmaState> sStates;

[[nodiscard]] static bool IsActive() {
    return CVAR_PLAYABLE_SAMUS_VALUE && CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_VALUE;
}

[[nodiscard]] static std::optional<SamusWeapon> GetEyeHitWeapon(const BossGoma& gohma) {
    return SamusDamageRules_GetWeapon(gohma.collider.elements[0].info.acHit);
}

// Returns whether this uncharged shot into the open eye is the one that stuns her.
[[nodiscard]] static bool CountBeamHit(BossGoma& gohma) {
    GohmaState& state = sStates[&gohma.actor];
    if (state.lastHitFrame == gPlayState->gameplayFrames) {
        return false;
    }
    state.lastHitFrame = gPlayState->gameplayFrames;
    if (++state.beamHits < BEAM_HITS_TO_STUN) {
        Actor_SetColorFilter(&gohma.actor, 0x4000, 255, 0, HIT_FLASH_FRAMES);
        Audio_PlayActorSound2(&gohma.actor, NA_SE_EN_GOMA_DAM1);
        return false;
    }
    state.beamHits = 0;
    return true;
}

// Returns whether the hit glanced off because she was stunned too recently.
[[nodiscard]] static bool GlancesOff(BossGoma& gohma) {
    if (sStates[&gohma.actor].stunImmuneFrames == 0) {
        return false;
    }
    Audio_PlayActorSound2(&gohma.actor, NA_SE_IT_SHIELD_REFLECT_SW);
    return true;
}

static void OnCeilingEyeHit(va_list args, bool* should) {
    BossGoma& gohma = *va_arg(args, BossGoma*);
    if (!*should && !SamusBossGohmaAttacks_IsStalkingOnCeiling(gohma)) {
        return;
    }
    if (GlancesOff(gohma)) {
        *should = false;
        return;
    }
    *should = (GetEyeHitWeapon(gohma) == SamusWeapon::Beam) ? CountBeamHit(gohma) : true;
}

static void OnFloorEyeHit(va_list args, bool* should) {
    BossGoma& gohma = *va_arg(args, BossGoma*);
    const std::optional<SamusWeapon> weapon = GetEyeHitWeapon(gohma);
    if (weapon.has_value() && GlancesOff(gohma)) {
        *should = false;
    } else if (weapon == SamusWeapon::Beam) {
        *should = CountBeamHit(gohma);
    } else if ((weapon == SamusWeapon::ChargedBeam) || (weapon == SamusWeapon::Missile) ||
               (weapon == SamusWeapon::SuperMissile)) {
        sStates[&gohma.actor].beamHits = 0;
        *should = true;
    }
}

[[nodiscard]] static u8 StartingHealth() {
    switch (SamusAbilities_GetSwordPower()) {
        case SamusSwordPower::MasterSword:
            return HEALTH_AT_FULL_POWER;
        case SamusSwordPower::BigSword:
            return HEALTH_AT_DOUBLE_POWER;
        default:
            return HEALTH_AT_HALF_POWER;
    }
}

static void DropOpeningEggs() {
    for (s16 i = 0; i < OPENING_EGG_COUNT; i++) {
        const s16 angle = static_cast<s16>(0x2000 + i * (0x10000 / OPENING_EGG_COUNT));
        Actor* egg = Actor_Spawn(
            &gPlayState->actorCtx, gPlayState, ACTOR_EN_GOMA, ROOM_CENTER.x + Math_SinS(angle) * OPENING_EGG_RADIUS,
            ROOM_CENTER.y, ROOM_CENTER.z + Math_CosS(angle) * OPENING_EGG_RADIUS, 0, angle, 0, CEILING_EGG_PARAMS);
        if (egg != nullptr) {
            reinterpret_cast<EnGoma*>(egg)->actionFunc = EnGoma_EggFallToGround;
        }
    }
}

[[nodiscard]] static bool Blinks(const BossGoma& gohma) {
    return (gohma.eyeState == EYE_STATE_BLINKS) &&
           ((gohma.actionFunc == BossGoma_FloorMain) || (gohma.actionFunc == BossGoma_FloorIdle) ||
            (gohma.actionFunc == BossGoma_CeilingMoveToCenter) || (gohma.actionFunc == BossGoma_CeilingIdle));
}

static void BlinkEye(BossGoma& gohma, GohmaState& state) {
    if (!Blinks(gohma)) {
        state.eyeCycle = 0;
        return;
    }
    state.eyeCycle = static_cast<s16>((state.eyeCycle + 1) % EYE_CYCLE_FRAMES);
    if (state.eyeCycle >= EYE_OPEN_FRAMES) {
        gohma.eyeClosedTimer = std::max<s16>(gohma.eyeClosedTimer, EYE_CYCLE_FRAMES - state.eyeCycle);
    }
}

[[nodiscard]] static s16 Shortened(s16 frames) {
    return static_cast<s16>(frames * WINDOW_SCALE);
}

// A stun starts on entering it from anything but the damage flinch, or when a new hit restarts its timer.
static void ShortenWindows(BossGoma& gohma, const GohmaState& state) {
    const bool started = gohma.actionFunc != state.previousFunc;
    if ((gohma.actionFunc == BossGoma_FloorStunned) && ((started && (state.previousFunc != BossGoma_FloorDamaged)) ||
                                                        (gohma.framesUntilNextAction > state.previousFrames))) {
        gohma.framesUntilNextAction = Shortened(gohma.framesUntilNextAction);
    } else if (started && (gohma.actionFunc == BossGoma_CeilingPrepareSpawnGohmas) &&
               (gohma.framesUntilNextAction == VANILLA_EGG_WINDUP_FRAMES)) {
        gohma.framesUntilNextAction = Shortened(VANILLA_EGG_WINDUP_FRAMES);
    }
}

static void ClimbFaster(BossGoma& gohma) {
    if (gohma.actionFunc != BossGoma_WallClimb) {
        return;
    }
    gohma.actor.world.pos.y += gohma.actor.velocity.y * (CLIMB_SPEED_SCALE - 1.0f);
    gohma.skelanime.playSpeed = CLIMB_SPEED_SCALE;
}

[[nodiscard]] static bool IsStunned(BossGomaActionFunc func) {
    return (func == BossGoma_FloorStunned) || (func == BossGoma_FloorDamaged);
}

static void UpdateStunImmunity(const BossGoma& gohma, GohmaState& state) {
    if (IsStunned(state.previousFunc) && !IsStunned(gohma.actionFunc)) {
        state.stunImmuneFrames = STUN_IMMUNE_FRAMES;
    } else if (state.stunImmuneFrames > 0) {
        state.stunImmuneFrames--;
    }
}

// Her colors already stepped toward red this frame, so they step again from last frame's toward her normal look.
static void HideRedWhileImmune(BossGoma& gohma, GohmaState& state) {
    if ((state.stunImmuneFrames > 0) && (gohma.visualState == VISUAL_STATE_RED)) {
        std::copy(state.mainColor.begin(), state.mainColor.end(), gohma.mainEnvColor);
        std::copy(state.eyeColor.begin(), state.eyeColor.end(), gohma.eyeEnvColor);
        gohma.visualState = VISUAL_STATE_DEFAULT;
        BossGoma_UpdateMainEnvColor(&gohma);
        BossGoma_UpdateEyeEnvColor(&gohma);
    }
    std::copy(std::begin(gohma.mainEnvColor), std::end(gohma.mainEnvColor), state.mainColor.begin());
    std::copy(std::begin(gohma.eyeEnvColor), std::end(gohma.eyeEnvColor), state.eyeColor.begin());
}

// Vanilla turns her attack colliders off while she's down; Samus's contact damage follows suit.
[[nodiscard]] static bool IsHarmlessWhileDown(const Actor& actor) {
    return IsStunned(reinterpret_cast<const BossGoma&>(actor).actionFunc);
}

static void UpdateGohma(void* actorPtr) {
    BossGoma& gohma = *static_cast<BossGoma*>(actorPtr);
    GohmaState& state = sStates[&gohma.actor];
    if (!gohma.disableGameplayLogic) {
        if (!state.openingEggsDropped) {
            state.openingEggsDropped = true;
            gohma.actor.colChkInfo.health = StartingHealth();
            DropOpeningEggs();
        }
        BlinkEye(gohma, state);
        ShortenWindows(gohma, state);
        ClimbFaster(gohma);
        UpdateStunImmunity(gohma, state);
        HideRedWhileImmune(gohma, state);
    }
    state.previousFunc = gohma.actionFunc;
    state.previousFrames = gohma.framesUntilNextAction;
}

static void RegisterSamusBossGohma() {
    const bool active = IsActive();
    sStates.clear();
    COND_ID_HOOK(OnActorUpdate, ACTOR_BOSS_GOMA, active, UpdateGohma);
    COND_ID_HOOK(OnActorDestroy, ACTOR_BOSS_GOMA, active,
                 [](void* actor) { sStates.erase(static_cast<const Actor*>(actor)); });
    COND_HOOK(OnSceneInit, active, [](int16_t) { sStates.clear(); });
    COND_VB_SHOULD(VB_GOHMA_FALL_FROM_CEILING_ON_EYE_HIT, active, { OnCeilingEyeHit(args, should); });
    COND_VB_SHOULD(VB_GOHMA_BE_STUNNED_BY_EYE_HIT, active, { OnFloorEyeHit(args, should); });
    SamusContactDamage_SetHarmlessCheck(ACTOR_BOSS_GOMA, CVAR_PLAYABLE_SAMUS_VALUE ? IsHarmlessWhileDown : nullptr);
}

static RegisterShipInitFunc initFunc(RegisterSamusBossGohma,
                                     { CVAR_PLAYABLE_SAMUS_NAME, CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_NAME });
