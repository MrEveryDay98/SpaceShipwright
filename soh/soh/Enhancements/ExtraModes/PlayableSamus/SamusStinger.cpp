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
#include "overlays/actors/ovl_En_Eiyer/z_en_eiyer.h"
#include "overlays/actors/ovl_En_Weiyer/z_en_weiyer.h"
extern PlayState* gPlayState;
void EnEiyer_Glide(EnEiyer* stinger, PlayState* play);
void EnEiyer_StartAttack(EnEiyer* stinger, PlayState* play);
void EnEiyer_DiveAttack(EnEiyer* stinger, PlayState* play);
void EnEiyer_SetupStartAttack(EnEiyer* stinger);
void EnWeiyer_FreeSwim(EnWeiyer* stinger, PlayState* play);
void EnWeiyer_Attack(EnWeiyer* stinger, PlayState* play);
void EnWeiyer_OutOfWater(EnWeiyer* stinger, PlayState* play);
void EnWeiyer_SetupAttack(EnWeiyer* stinger);
}

// Dives move half a step more of their own velocity each frame, so they fly 1.5x as fast.
static constexpr f32 EXTRA_STEP = 0.5f;
static constexpr f32 SPEED_SCALE = 1.0f + EXTRA_STEP;
// The land Stinger dives within 180 instead of 120; the water one attacks within 600 and 375 up or down instead of
// 400 and 250.
static constexpr f32 LAND_DIVE_RANGE = 120.0f * SPEED_SCALE;
static constexpr f32 WATER_ATTACK_RANGE = 400.0f * SPEED_SCALE;
static constexpr f32 WATER_ATTACK_HEIGHT = 250.0f * SPEED_SCALE;
// Vanilla's water Stinger only attacks while she's no higher than this above the surface.
static constexpr f32 WATER_SURFACE_MARGIN = 20.0f;
// Both aim this far above her feet.
static constexpr f32 AIM_HEIGHT = 20.0f;
static constexpr f32 BODY_HEIGHT = 15.0f;
static constexpr f32 MAX_LEAD_FRAMES = 20.0f;
// A longer step than this is a warp or void-out, not movement.
static constexpr f32 MAX_STEP = 100.0f;
static constexpr f32 NO_CEILING = 1.0e9f;

static std::unordered_map<const Actor*, bool> sDiving;

[[nodiscard]] static bool IsActive() {
    return CVAR_PLAYABLE_SAMUS_VALUE && CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_VALUE;
}

// Where she'll be when the Stinger, closing at 1.5x its speed, reaches her.
[[nodiscard]] static Vec3f LeadTarget(Actor& stinger, Player& player) {
    Vec3f& pos = player.actor.world.pos;
    Vec3f step = { pos.x - player.actor.prevPos.x, 0.0f, pos.z - player.actor.prevPos.z };
    if ((SQ(step.x) + SQ(step.z)) > SQ(MAX_STEP)) {
        step = { 0.0f, 0.0f, 0.0f };
    }
    const f32 speed = std::max(stinger.speedXZ, 1.0f) * SPEED_SCALE;
    const f32 lead = std::min(Math_Vec3f_DistXYZ(&stinger.world.pos, &pos) / speed, MAX_LEAD_FRAMES);
    return { pos.x + step.x * lead, pos.y + AIM_HEIGHT, pos.z + step.z * lead };
}

// It steers by yawTowardsPlayer, so for this update that points where she'll be.
static void SteerToLead(Actor& stinger) {
    Vec3f target = LeadTarget(stinger, *GET_PLAYER(gPlayState));
    stinger.yawTowardsPlayer = Math_Vec3f_Yaw(&stinger.world.pos, &target);
}

static void RestoreYawToHer(Actor& stinger) {
    stinger.yawTowardsPlayer = Actor_WorldYawTowardActor(&stinger, &GET_PLAYER(gPlayState)->actor);
}

// Moves it on after its own update and wall checks, stopping short of walls and floors.
static void ExtraStep(Actor& stinger, ColliderCylinder& collider, f32 maxY) {
    Vec3f from = { stinger.world.pos.x, stinger.world.pos.y + BODY_HEIGHT, stinger.world.pos.z };
    Vec3f to = { from.x + stinger.velocity.x * EXTRA_STEP, from.y + stinger.velocity.y * EXTRA_STEP,
                 from.z + stinger.velocity.z * EXTRA_STEP };
    to.y = std::min(to.y, maxY + BODY_HEIGHT);
    Vec3f hit;
    CollisionPoly* poly;
    s32 bgId;
    if (BgCheck_EntityLineTest1(&gPlayState->colCtx, &from, &to, &hit, &poly, true, true, true, true, &bgId)) {
        return;
    }
    Vec3f delta = { to.x - from.x, to.y - from.y, to.z - from.z };
    Math_Vec3f_Sum(&stinger.world.pos, &delta, &stinger.world.pos);
    Math_Vec3f_Sum(&stinger.focus.pos, &delta, &stinger.focus.pos);
    Collider_UpdateCylinder(&stinger, &collider);
}

static void BeforeLandStingerUpdate(void* actorPtr, bool* result) {
    EnEiyer& stinger = *static_cast<EnEiyer*>(actorPtr);
    if (*result && (stinger.actionFunc == EnEiyer_StartAttack)) {
        SteerToLead(stinger.actor);
    }
}

// Re-aims the dive's pitch and heading at where she'll be; vanilla aimed at where she was.
static void AimDive(EnEiyer& stinger) {
    Actor& actor = stinger.actor;
    Vec3f target = LeadTarget(actor, *GET_PLAYER(gPlayState));
    const s16 pitch = Actor_WorldPitchTowardPoint(&actor, &target);
    actor.world.rot.y = actor.shape.rot.y = Actor_WorldYawTowardPoint(&actor, &target);
    actor.shape.rot.x = pitch;
    actor.world.rot.x = static_cast<s16>(-pitch);
}

static void UpdateLandStinger(void* actorPtr) {
    EnEiyer& stinger = *static_cast<EnEiyer*>(actorPtr);
    Actor& actor = stinger.actor;
    RestoreYawToHer(actor);
    if ((stinger.actionFunc == EnEiyer_Glide) && (stinger.timer == 0) && (actor.yDistToPlayer < 0.0f) &&
        (actor.xzDistToPlayer < LAND_DIVE_RANGE)) {
        EnEiyer_SetupStartAttack(&stinger);
    }
    bool& diving = sDiving[&actor];
    const bool nowDiving = stinger.actionFunc == EnEiyer_DiveAttack;
    if (nowDiving && !diving) {
        AimDive(stinger);
    }
    diving = nowDiving;
    if ((stinger.actionFunc == EnEiyer_StartAttack) || nowDiving) {
        ExtraStep(actor, stinger.collider, NO_CEILING);
    }
}

static void BeforeWaterStingerUpdate(void* actorPtr, bool* result) {
    EnWeiyer& stinger = *static_cast<EnWeiyer*>(actorPtr);
    if (*result && ((stinger.actionFunc == EnWeiyer_Attack) || (stinger.actionFunc == EnWeiyer_OutOfWater))) {
        SteerToLead(stinger.actor);
    }
}

static void UpdateWaterStinger(void* actorPtr) {
    EnWeiyer& stinger = *static_cast<EnWeiyer*>(actorPtr);
    Actor& actor = stinger.actor;
    Player& player = *GET_PLAYER(gPlayState);
    RestoreYawToHer(actor);
    if ((stinger.actionFunc == EnWeiyer_FreeSwim) && (actor.world.pos.y <= actor.home.pos.y) &&
        (actor.xzDistToPlayer < WATER_ATTACK_RANGE) && (fabsf(actor.yDistToPlayer) < WATER_ATTACK_HEIGHT) &&
        (player.actor.world.pos.y < (actor.home.pos.y + WATER_SURFACE_MARGIN))) {
        EnWeiyer_SetupAttack(&stinger);
    }
    if (stinger.actionFunc == EnWeiyer_Attack) {
        // Under water it stays below the surface, as vanilla keeps it.
        ExtraStep(actor, stinger.collider, actor.home.pos.y);
    } else if (stinger.actionFunc == EnWeiyer_OutOfWater) {
        ExtraStep(actor, stinger.collider, NO_CEILING);
    }
}

static void RegisterSamusStinger() {
    const bool active = IsActive();
    sDiving.clear();
    COND_ID_HOOK(ShouldActorUpdate, ACTOR_EN_EIYER, active, BeforeLandStingerUpdate);
    COND_ID_HOOK(OnActorUpdate, ACTOR_EN_EIYER, active, UpdateLandStinger);
    COND_ID_HOOK(OnActorDestroy, ACTOR_EN_EIYER, active,
                 [](void* actor) { sDiving.erase(static_cast<const Actor*>(actor)); });
    COND_ID_HOOK(ShouldActorUpdate, ACTOR_EN_WEIYER, active, BeforeWaterStingerUpdate);
    COND_ID_HOOK(OnActorUpdate, ACTOR_EN_WEIYER, active, UpdateWaterStinger);
    COND_HOOK(OnSceneInit, active, [](int16_t) { sDiving.clear(); });
}

static RegisterShipInitFunc initFunc(RegisterSamusStinger,
                                     { CVAR_PLAYABLE_SAMUS_NAME, CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_NAME });
