#include <algorithm>
#include <unordered_map>

#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ShipInit.hpp"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "overlays/actors/ovl_En_Vm/z_en_vm.h"
extern PlayState* gPlayState;
void EnVm_Attack(EnVm* beamos, PlayState* play);
}

// Twice vanilla's sight range. Its aim must also dip at least this far below level to spot her and to keep firing:
// vanilla's 0xE38 and 0xAAA with their slope halved, so on flat ground it reaches twice as far.
static constexpr f32 SIGHT_RANGE_SCALE = 2.0f;
static constexpr s16 SPOT_MIN_PITCH = 0x755;
static constexpr s16 FIRE_MIN_PITCH = 0x56D;
// Vanilla's height window and steepest aim.
static constexpr f32 SIGHT_MAX_ABOVE = 80.0f;
static constexpr f32 SIGHT_MAX_BELOW = -160.0f;
static constexpr s16 MAX_PITCH = 0x1B91;
// Firing, it tracks her this much more a frame on top of vanilla's lagging turn, and keeps firing while she's in sight.
static constexpr s16 TRACK_STEP = 0x300;
static constexpr s32 SIGHT_HOLD_FRAMES = 30;
// Vanilla fires for 300 frames after 5 to start up.
static constexpr s32 FIRING_TIMER_MAX = 300;
static constexpr f32 TARGET_HEIGHT = 20.0f;
// It only spots her inside vanilla's view cone, and sweeps that cone around 2.5x as fast as vanilla's 0x1F4 a frame.
static constexpr s16 SPOT_HALF_ARC = 0x2710;
static constexpr s16 VANILLA_SCAN_STEP = 0x1F4;
static constexpr f32 SCAN_SPEED_SCALE = 2.5f;
static constexpr s16 EXTRA_SCAN_STEP = static_cast<s16>(VANILLA_SCAN_STEP * (SCAN_SPEED_SCALE - 1.0f));

struct BeamosState {
    bool seesHer = false;
    bool scanned = false;
};

static std::unordered_map<const Actor*, BeamosState> sStates;

[[nodiscard]] static bool IsActive() {
    return CVAR_PLAYABLE_SAMUS_VALUE && CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_VALUE;
}

[[nodiscard]] static bool HasLineOfSight(const EnVm& beamos, const Player& player) {
    Vec3f eye = beamos.actor.focus.pos;
    Vec3f target = player.actor.world.pos;
    target.y += TARGET_HEIGHT;
    Vec3f hitPos;
    CollisionPoly* poly;
    s32 bgId;
    return !BgCheck_EntityLineTest1(&gPlayState->colCtx, &eye, &target, &hitPos, &poly, true, true, true, true, &bgId);
}

[[nodiscard]] static bool SeesHer(const EnVm& beamos) {
    auto state = sStates.find(&beamos.actor);
    return (state != sStates.end()) && state->second.seesHer;
}

[[nodiscard]] static bool IsFiring(const EnVm& beamos) {
    return (beamos.actionFunc == EnVm_Attack) && (beamos.timer > 0) && (beamos.timer <= FIRING_TIMER_MAX);
}

// In sight, it spots her from twice as far, but only once its sweeping head faces her.
[[nodiscard]] static bool SpotsHer(const EnVm& beamos, s16 pitch) {
    const Actor& actor = beamos.actor;
    const s16 headToHer = static_cast<s16>(actor.yawTowardsPlayer - beamos.headRotY - actor.shape.rot.y);
    return SeesHer(beamos) && (ABS(headToHer) <= SPOT_HALF_ARC) &&
           (actor.xzDistToPlayer <= beamos.beamSightRange * SIGHT_RANGE_SCALE) && (pitch >= SPOT_MIN_PITCH) &&
           (actor.yDistToPlayer <= SIGHT_MAX_ABOVE) && (actor.yDistToPlayer >= SIGHT_MAX_BELOW);
}

static void BeforeBeamosUpdate(void* actorPtr, bool* result) {
    EnVm& beamos = *static_cast<EnVm*>(actorPtr);
    BeamosState& state = sStates[&beamos.actor];
    state.seesHer = *result && (beamos.actor.colChkInfo.health != 0) && HasLineOfSight(beamos, *GET_PLAYER(gPlayState));
    state.scanned = false;
    if (state.seesHer && IsFiring(beamos) && (beamos.timer < SIGHT_HOLD_FRAMES)) {
        beamos.timer = SIGHT_HOLD_FRAMES;
    }
}

static void TrackWhileFiring(EnVm& beamos) {
    if (!IsFiring(beamos) || !SeesHer(beamos)) {
        return;
    }
    Player& player = *GET_PLAYER(gPlayState);
    const s16 pitch = std::min(Math_Vec3f_Pitch(&beamos.beamPos1, &player.actor.world.pos), MAX_PITCH);
    const s16 yaw = beamos.actor.yawTowardsPlayer;
    Math_ScaledStepToS(&beamos.headRotY, static_cast<s16>(yaw - beamos.actor.shape.rot.y), TRACK_STEP);
    Math_ScaledStepToS(&beamos.beamRot.y, yaw, TRACK_STEP);
    Math_ScaledStepToS(&beamos.beamRot.x, pitch, TRACK_STEP);
}

static void AfterBeamosUpdate(void* actorPtr) {
    EnVm& beamos = *static_cast<EnVm*>(actorPtr);
    auto state = sStates.find(&beamos.actor);
    if ((state != sStates.end()) && state->second.scanned) {
        beamos.headRotY -= EXTRA_SCAN_STEP;
    }
    TrackWhileFiring(beamos);
}

static void RegisterSamusBeamos() {
    const bool active = IsActive();
    sStates.clear();
    COND_ID_HOOK(ShouldActorUpdate, ACTOR_EN_VM, active, BeforeBeamosUpdate);
    COND_ID_HOOK(OnActorUpdate, ACTOR_EN_VM, active, AfterBeamosUpdate);
    COND_ID_HOOK(OnActorDestroy, ACTOR_EN_VM, active,
                 [](void* actor) { sStates.erase(static_cast<const Actor*>(actor)); });
    COND_HOOK(OnSceneInit, active, [](int16_t) { sStates.clear(); });
    COND_VB_SHOULD(VB_BEAMOS_SPOT_PLAYER, active, {
        const EnVm* beamos = va_arg(args, EnVm*);
        const s16 pitch = static_cast<s16>(va_arg(args, s32));
        *should = *should || SpotsHer(*beamos, pitch);
        // Not spotting her, vanilla turns its head one scan step.
        sStates[&beamos->actor].scanned = !*should;
    });
    // In sight, it keeps aiming and firing down to half vanilla's slope.
    COND_VB_SHOULD(VB_BEAMOS_STOP_LASER_AIMED_TOO_FLAT, active, {
        const EnVm* beamos = va_arg(args, EnVm*);
        *should = *should && (!SeesHer(*beamos) || (beamos->beamRot.x < FIRE_MIN_PITCH));
    });
}

static RegisterShipInitFunc initFunc(RegisterSamusBeamos,
                                     { CVAR_PLAYABLE_SAMUS_NAME, CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_NAME });
