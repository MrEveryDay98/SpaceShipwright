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
#include "overlays/actors/ovl_En_Skj/z_en_skj.h"
extern PlayState* gPlayState;
s32 EnSkj_ShootNeedle(EnSkj* skullKid, PlayState* play);
void EnSkj_Backflip(EnSkj* skullKid);
void EnSkj_Fight(EnSkj* skullKid, PlayState* play);
void EnSkj_WaitToShootNeedle(EnSkj* skullKid, PlayState* play);
}

// Types 0 to 2 are the Saria's Song and ocarina game Skull Kids; the stump ones turn into props.
static constexpr s16 LAST_FRIENDLY_TYPE = 2;
// Each needle it shoots comes with one on either side; their speed and lead are in SamusProjectileLead.cpp.
static constexpr s16 FAN_SPREAD = 0x900;
// While she's this close, it hops backward (vanilla's backflip, without the fade) if there's floor to land on.
static constexpr f32 KEEP_DISTANCE = 180.0f;
static constexpr s16 HOP_COOLDOWN_FRAMES = 40;
// The backflip's 8 up and 8 back under gravity 1 carry it about 128.
static constexpr f32 HOP_DISTANCE = 130.0f;
static constexpr f32 MAX_LANDING_STEP = 40.0f;
static constexpr f32 WALL_CHECK_HEIGHT = 20.0f;
// Landing from a hop, it shoots this soon.
static constexpr s16 HOP_SHOT_DELAY = 10;

struct SkullKidState {
    u8 lastNeedles = 0;
    bool hopping = false;
    s16 hopCooldown = 0;
};

static std::unordered_map<const Actor*, SkullKidState> sStates;

[[nodiscard]] static bool IsActive() {
    return CVAR_PLAYABLE_SAMUS_VALUE && CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_VALUE;
}

[[nodiscard]] static bool IsHostile(const EnSkj& skullKid) {
    return (skullKid.actor.params > LAST_FRIENDLY_TYPE) && (skullKid.actor.category == ACTORCAT_ENEMY) &&
           (skullKid.actor.update != nullptr) && (skullKid.actor.colChkInfo.health > 0);
}

static void ShootFan(EnSkj& skullKid) {
    const s16 yaw = skullKid.actor.shape.rot.y;
    for (const s16 spread : { FAN_SPREAD, static_cast<s16>(-FAN_SPREAD) }) {
        skullKid.actor.shape.rot.y = static_cast<s16>(yaw + spread);
        EnSkj_ShootNeedle(&skullKid, gPlayState);
    }
    skullKid.actor.shape.rot.y = yaw;
}

[[nodiscard]] static bool CanHopBack(const EnSkj& skullKid) {
    const Actor& actor = skullKid.actor;
    const s16 back = static_cast<s16>(actor.world.rot.y + 0x8000);
    Vec3f from = { actor.world.pos.x, actor.world.pos.y + WALL_CHECK_HEIGHT, actor.world.pos.z };
    Vec3f to = { actor.world.pos.x + Math_SinS(back) * HOP_DISTANCE, from.y,
                 actor.world.pos.z + Math_CosS(back) * HOP_DISTANCE };
    Vec3f hitPos;
    CollisionPoly* poly;
    if (BgCheck_AnyLineTest1(&gPlayState->colCtx, &from, &to, &hitPos, &poly, true)) {
        return false;
    }
    Vec3f probe = { to.x, actor.world.pos.y + MAX_LANDING_STEP, to.z };
    const f32 floorY = BgCheck_EntityRaycastFloor1(&gPlayState->colCtx, &poly, &probe);
    return fabsf(floorY - actor.world.pos.y) <= MAX_LANDING_STEP;
}

static void KeepDistance(EnSkj& skullKid, SkullKidState& state) {
    if (state.hopCooldown > 0) {
        state.hopCooldown--;
    }
    if (skullKid.actionFunc != EnSkj_Fight) {
        return;
    }
    if (state.hopping) {
        state.hopping = false;
        skullKid.needleShootTimer = std::min(skullKid.needleShootTimer, HOP_SHOT_DELAY);
    }
    if ((skullKid.actor.xzDistToPlayer >= KEEP_DISTANCE) || (state.hopCooldown > 0) ||
        (skullKid.needleShootTimer == 0) || !CanHopBack(skullKid)) {
        return;
    }
    skullKid.backflipFlag = 0;
    EnSkj_Backflip(&skullKid);
    state.hopping = true;
    state.hopCooldown = HOP_COOLDOWN_FRAMES;
}

static void UpdateSkullKid(void* actorPtr) {
    EnSkj& skullKid = *static_cast<EnSkj*>(actorPtr);
    if (!IsHostile(skullKid)) {
        return;
    }
    SkullKidState& state = sStates[&skullKid.actor];
    if ((skullKid.actionFunc == EnSkj_WaitToShootNeedle) && (skullKid.needlesToShoot < state.lastNeedles)) {
        ShootFan(skullKid);
    }
    state.lastNeedles = skullKid.needlesToShoot;
    if (!Player_InBlockingCsMode(gPlayState, GET_PLAYER(gPlayState))) {
        KeepDistance(skullKid, state);
    }
}

static void RegisterSamusSkullKid() {
    const bool active = IsActive();
    sStates.clear();
    COND_ID_HOOK(OnActorUpdate, ACTOR_EN_SKJ, active, UpdateSkullKid);
    COND_ID_HOOK(OnActorDestroy, ACTOR_EN_SKJ, active,
                 [](void* actor) { sStates.erase(static_cast<const Actor*>(actor)); });
    COND_HOOK(OnSceneInit, active, [](int16_t) { sStates.clear(); });
}

static RegisterShipInitFunc initFunc(RegisterSamusSkullKid,
                                     { CVAR_PLAYABLE_SAMUS_NAME, CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_NAME });
