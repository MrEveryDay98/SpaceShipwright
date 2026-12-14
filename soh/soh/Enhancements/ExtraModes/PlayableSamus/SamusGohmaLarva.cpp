#include <algorithm>
#include <cmath>
#include <unordered_map>

#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ShipInit.hpp"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "overlays/actors/ovl_En_Goma/z_en_goma.h"
extern PlayState* gPlayState;
void EnGoma_EggFallToGround(EnGoma* larva, PlayState* play);
void EnGoma_ChasePlayer(EnGoma* larva, PlayState* play);
void EnGoma_PrepareJump(EnGoma* larva, PlayState* play);
void EnGoma_Jump(EnGoma* larva, PlayState* play);
void EnGoma_SetupPrepareJump(EnGoma* larva);
}

// Eggs and larvae are params below 10; debris and Queen Gohma's limbs are 10 and up.
static constexpr s16 FIRST_NON_LARVA_PARAMS = 10;
// A landed egg wobbles 80 frames before it hatches.
static constexpr s16 EGG_HATCH_STATE = 3;
static constexpr s16 VANILLA_HATCH_FRAMES = 80;
static constexpr s16 HATCH_FRAMES = 53;
// It crouches (its eye glowing red) from farther than vanilla's 150, for 16 frames instead of 30, then leaps.
static constexpr f32 LEAP_RANGE = 220.0f;
static constexpr f32 LEAP_MAX_HEIGHT_DIFF = 80.0f;
static constexpr s16 LEAP_FACING = 0x2000;
static constexpr s16 VANILLA_CROUCH_FRAMES = 30;
static constexpr s16 CROUCH_FRAMES = 16;
// The leap is aimed to land where Samus will be. Vanilla's jump eases its speed up to 10 from rest, which covers
// about 10 a frame less 10, so the flight time follows from the distance and the launch speed from that.
static constexpr f32 LEAP_TOP_SPEED = 10.0f;
static constexpr f32 MIN_LEAP_FRAMES = 8.0f;
static constexpr f32 MAX_LEAP_FRAMES = 26.0f;
static constexpr f32 MIN_LEAP_VELOCITY = 6.0f;
static constexpr f32 MAX_LEAP_VELOCITY = 20.0f;
static constexpr f32 MAX_LEAD_DISTANCE = 120.0f;

namespace {

struct LarvaState {
    EnGomaActionFunc previousFunc = nullptr;
};

} // namespace

static std::unordered_map<const Actor*, LarvaState> sStates;

[[nodiscard]] static bool IsActive() {
    return CVAR_PLAYABLE_SAMUS_VALUE && CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_VALUE;
}

[[nodiscard]] static bool CanLeapFromChase(const EnGoma& larva, const Player& player) {
    const Actor& actor = larva.actor;
    return (actor.bgCheckFlags & BGCHECKFLAG_GROUND) && (actor.xzDistToPlayer <= LEAP_RANGE) &&
           (fabsf(player.actor.world.pos.y - actor.world.pos.y) < LEAP_MAX_HEIGHT_DIFF) &&
           (ABS(static_cast<s16>(actor.yawTowardsPlayer - actor.shape.rot.y)) < LEAP_FACING);
}

static void StartCrouch(EnGoma& larva) {
    larva.actionTimer = CROUCH_FRAMES;
    larva.skelanime.playSpeed = std::max(1.0f, larva.skelanime.endFrame / static_cast<f32>(CROUCH_FRAMES));
}

static void AimLeap(EnGoma& larva, const Player& player) {
    Actor& actor = larva.actor;
    if (actor.gravity >= 0.0f) {
        return;
    }
    Vec3f target = player.actor.world.pos;
    const f32 roughFrames = (Math_Vec3f_DistXZ(&actor.world.pos, &target) + LEAP_TOP_SPEED) / LEAP_TOP_SPEED;
    f32 leadX = (player.actor.world.pos.x - player.actor.prevPos.x) * roughFrames;
    f32 leadZ = (player.actor.world.pos.z - player.actor.prevPos.z) * roughFrames;
    const f32 lead = sqrtf(leadX * leadX + leadZ * leadZ);
    if (lead > MAX_LEAD_DISTANCE) {
        leadX *= MAX_LEAD_DISTANCE / lead;
        leadZ *= MAX_LEAD_DISTANCE / lead;
    }
    target.x += leadX;
    target.z += leadZ;
    const f32 frames = std::clamp((Math_Vec3f_DistXZ(&actor.world.pos, &target) + LEAP_TOP_SPEED) / LEAP_TOP_SPEED,
                                  MIN_LEAP_FRAMES, MAX_LEAP_FRAMES);
    const f32 rise = player.actor.floorHeight - actor.world.pos.y;
    actor.velocity.y =
        std::clamp(rise / frames - actor.gravity * (frames + 1.0f) * 0.5f, MIN_LEAP_VELOCITY, MAX_LEAP_VELOCITY);
    actor.world.rot.y = actor.shape.rot.y = Math_Vec3f_Yaw(&actor.world.pos, &target);
}

static void UpdateLarva(void* actorPtr) {
    EnGoma& larva = *static_cast<EnGoma*>(actorPtr);
    if (larva.actor.params >= FIRST_NON_LARVA_PARAMS) {
        return;
    }
    LarvaState& state = sStates[&larva.actor];
    const Player& player = *GET_PLAYER(gPlayState);
    const bool started = larva.actionFunc != state.previousFunc;

    if ((larva.actionFunc == EnGoma_EggFallToGround) && (larva.hatchState == EGG_HATCH_STATE) &&
        (larva.actionTimer == VANILLA_HATCH_FRAMES)) {
        larva.actionTimer = HATCH_FRAMES;
    } else if ((larva.actionFunc == EnGoma_ChasePlayer) && CanLeapFromChase(larva, player)) {
        EnGoma_SetupPrepareJump(&larva);
        StartCrouch(larva);
    } else if (started && (larva.actionFunc == EnGoma_PrepareJump) && (larva.actionTimer == VANILLA_CROUCH_FRAMES)) {
        StartCrouch(larva);
    } else if (started && (larva.actionFunc == EnGoma_Jump)) {
        AimLeap(larva, player);
    }
    state.previousFunc = larva.actionFunc;
}

static void RegisterSamusGohmaLarva() {
    const bool active = IsActive();
    sStates.clear();
    COND_ID_HOOK(OnActorUpdate, ACTOR_EN_GOMA, active, UpdateLarva);
    COND_ID_HOOK(OnActorDestroy, ACTOR_EN_GOMA, active,
                 [](void* actor) { sStates.erase(static_cast<const Actor*>(actor)); });
    COND_HOOK(OnSceneInit, active, [](int16_t) { sStates.clear(); });
}

static RegisterShipInitFunc initFunc(RegisterSamusGohmaLarva,
                                     { CVAR_PLAYABLE_SAMUS_NAME, CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_NAME });
