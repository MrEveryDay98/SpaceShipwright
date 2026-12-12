#include <algorithm>
#include <optional>
#include <unordered_map>

#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusDamageRules.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ShipInit.hpp"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "overlays/actors/ovl_Boss_Goma/z_boss_goma.h"
extern PlayState* gPlayState;
void BossGoma_FloorMain(BossGoma* gohma, PlayState* play);
void BossGoma_FloorIdle(BossGoma* gohma, PlayState* play);
void BossGoma_FloorStunned(BossGoma* gohma, PlayState* play);
void BossGoma_FloorDamaged(BossGoma* gohma, PlayState* play);
void BossGoma_WallClimb(BossGoma* gohma, PlayState* play);
void BossGoma_CeilingMoveToCenter(BossGoma* gohma, PlayState* play);
void BossGoma_CeilingIdle(BossGoma* gohma, PlayState* play);
void BossGoma_CeilingPrepareSpawnGohmas(BossGoma* gohma, PlayState* play);
}

// Her eye's default state, in which it blinks; attacking, stunned or laying eggs, it stays open.
static constexpr s16 EYE_STATE_BLINKS = 0;
// While she walks or crawls, her eye opens for 24 frames and shuts for 16 (vanilla only blinks now and then).
static constexpr s16 EYE_CYCLE_FRAMES = 40;
static constexpr s16 EYE_OPEN_FRAMES = 24;
// Stuns, and the red-eyed wait before she lays eggs, last two thirds as long.
static constexpr f32 WINDOW_SCALE = 2.0f / 3.0f;
static constexpr s16 VANILLA_EGG_WINDUP_FRAMES = 70;
// Every third uncharged shot into her open eye takes one health, but never her last.
static constexpr s32 CHIP_HITS_PER_HEALTH = 3;
static constexpr u8 MIN_CHIPPED_HEALTH = 1;
static constexpr s16 CHIP_FLASH_FRAMES = 6;
// She climbs walls 1.5x as fast, her climbing animation sped up to match.
static constexpr f32 CLIMB_SPEED_SCALE = 1.5f;

struct GohmaState {
    BossGomaActionFunc previousFunc = nullptr;
    s16 previousFrames = 0;
    s16 eyeCycle = 0;
    s32 chipHits = 0;
    u32 lastChipFrame = 0;
};

static std::unordered_map<const Actor*, GohmaState> sStates;

[[nodiscard]] static bool IsActive() {
    return CVAR_PLAYABLE_SAMUS_VALUE && CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_VALUE;
}

[[nodiscard]] static std::optional<SamusWeapon> GetEyeHitWeapon(const BossGoma& gohma) {
    return SamusDamageRules_GetWeapon(gohma.collider.elements[0].info.acHit);
}

// An uncharged shot into the open eye wears her down without the stun or the fall.
static void ChipEye(BossGoma& gohma) {
    GohmaState& state = sStates[&gohma.actor];
    if (state.lastChipFrame == gPlayState->gameplayFrames) {
        return;
    }
    state.lastChipFrame = gPlayState->gameplayFrames;
    Actor_SetColorFilter(&gohma.actor, 0x4000, 255, 0, CHIP_FLASH_FRAMES);
    if (++state.chipHits < CHIP_HITS_PER_HEALTH) {
        return;
    }
    state.chipHits = 0;
    if (gohma.actor.colChkInfo.health > MIN_CHIPPED_HEALTH) {
        gohma.actor.colChkInfo.health--;
        Audio_PlayActorSound2(&gohma.actor, NA_SE_EN_GOMA_DAM1);
    }
}

static void OnCeilingEyeHit(va_list args, bool* should) {
    BossGoma& gohma = *va_arg(args, BossGoma*);
    if (*should && (GetEyeHitWeapon(gohma) == SamusWeapon::Beam)) {
        *should = false;
        ChipEye(gohma);
    }
}

static void OnFloorEyeHit(va_list args, bool* should) {
    BossGoma& gohma = *va_arg(args, BossGoma*);
    const std::optional<SamusWeapon> weapon = GetEyeHitWeapon(gohma);
    if (weapon == SamusWeapon::Beam) {
        *should = false;
        ChipEye(gohma);
    } else if ((weapon == SamusWeapon::ChargedBeam) || (weapon == SamusWeapon::Missile) ||
               (weapon == SamusWeapon::SuperMissile)) {
        *should = true;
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

static void UpdateGohma(void* actorPtr) {
    BossGoma& gohma = *static_cast<BossGoma*>(actorPtr);
    GohmaState& state = sStates[&gohma.actor];
    if (!gohma.disableGameplayLogic) {
        BlinkEye(gohma, state);
        ShortenWindows(gohma, state);
        ClimbFaster(gohma);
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
}

static RegisterShipInitFunc initFunc(RegisterSamusBossGohma,
                                     { CVAR_PLAYABLE_SAMUS_NAME, CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_NAME });
