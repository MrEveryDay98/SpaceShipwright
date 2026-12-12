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
#include "overlays/actors/ovl_En_Wallmas/z_en_wallmas.h"
// Its header names a parameter `this`, which C++ reserves.
#define this thisx
#include "overlays/actors/ovl_En_Floormas/z_en_floormas.h"
#undef this
extern PlayState* gPlayState;
void EnWallmas_WaitToDrop(EnWallmas* wallmaster, PlayState* play);
void EnWallmas_Drop(EnWallmas* wallmaster, PlayState* play);
void EnFloormas_Stand(EnFloormas* floormaster, PlayState* play);
void EnFloormas_Land(EnFloormas* floormaster, PlayState* play);
void EnFloormas_Split(EnFloormas* floormaster, PlayState* play);
void EnFloormas_SmWalk(EnFloormas* floormaster, PlayState* play);
void EnFloormas_SmDecideAction(EnFloormas* floormaster, PlayState* play);
void EnFloormas_SmSlaveJumpAtMaster(EnFloormas* floormaster, PlayState* play);
void EnFloormas_JumpAtLink(EnFloormas* floormaster, PlayState* play);
void EnFloormas_GrabLink(EnFloormas* floormaster, PlayState* play);
void EnFloormas_Merge(EnFloormas* floormaster, PlayState* play);
void EnFloormas_SmWait(EnFloormas* floormaster, PlayState* play);
void EnFloormas_SmShrink(EnFloormas* floormaster, PlayState* play);
void EnFloormas_SetupJumpAtLink(EnFloormas* floormaster);
void EnFloormas_SetupSmDecideAction(EnFloormas* floormaster);
}

// A longer step than this is a warp or void-out, not movement.
static constexpr f32 MAX_STEP = 100.0f;
static constexpr f32 VELOCITY_SMOOTHING = 0.4f;

// Wallmaster: its shadow leads her by about the drop's flight time, shrinks before it drops, and drops 1.5x faster.
static constexpr f32 WALLMASTER_LEAD_FRAMES = 12.0f;
static constexpr f32 WALLMASTER_MAX_LEAD = 120.0f;
static constexpr f32 WALLMASTER_MAX_FLOOR_STEP = 20.0f;
static constexpr f32 WALLMASTER_WALL_CHECK_HEIGHT = 30.0f;
// The shadow shrinks from full to half over these frames, then it drops. Vanilla's shadow is full at timer 0 and gone
// at 80.
static constexpr s16 WALLMASTER_SHRINK_FRAMES = 8;
static constexpr s16 WALLMASTER_SHRINK_TIMER = 40;
static constexpr f32 WALLMASTER_DROP_SPEED_SCALE = 1.5f;
static constexpr f32 WALLMASTER_GRAVITY = -1.5f;
static constexpr f32 WALLMASTER_MIN_VELOCITY_Y = -20.0f;
// Vanilla grabs while the hand is between these heights above her feet (the top is her height plus this).
static constexpr f32 WALLMASTER_GRAB_BOTTOM = 5.0f;
static constexpr f32 WALLMASTER_GRAB_TOP = 10.0f;
static constexpr f32 WALLMASTER_GRAB_REACH = 30.0f;

// Floormaster minis move 1.5x faster and leap at her from range; the piece that was the big one charges her.
static constexpr f32 MINI_SCALE = 0.01f;
static constexpr f32 MINI_SPEED_SCALE = 1.5f;
static constexpr f32 MINI_WALK_SPEED = 5.0f * MINI_SPEED_SCALE;
static constexpr f32 MINI_WALK_ANIM_SPEED = 4.5f * MINI_SPEED_SCALE;
static constexpr f32 MINI_JUMP_ANIM_SPEED = 2.0f * MINI_SPEED_SCALE;
static constexpr f32 MINI_HOP_SPEED = 5.0f * MINI_SPEED_SCALE;
static constexpr s16 MINI_TURN_STEP = 0x38E;
static constexpr f32 VANILLA_JUMP_RANGE = 80.0f;
static constexpr f32 LEAP_RANGE = 200.0f;
static constexpr f32 LEAP_VELOCITY_Y = 8.0f;
// It reaches her this many frames into the leap, still above her waist on the way down.
static constexpr f32 LEAP_ARRIVE_FRAMES = 11.0f;
static constexpr f32 LEAP_CONTACT_DISTANCE = 20.0f;
static constexpr f32 LEAP_MAX_SPEED = 16.0f;
static constexpr f32 LEAP_MAX_LEAD = 100.0f;
static constexpr s16 LEAP_STEER_STEP = 0x200;
static constexpr f32 LEAP_MAX_FLOOR_STEP = 50.0f;
static constexpr f32 LEAP_WALL_CHECK_HEIGHT = 20.0f;
static constexpr s16 LEAP_COOLDOWN_FRAMES = 40;
static constexpr f32 LEAP_FRAME = 20.0f;
// Regrowing: vanilla grows 0.0005 a frame toward 0.007 (one piece still coming) or 0.01.
static constexpr f32 MERGE_EXTRA_GROWTH = 0.00025f;
static constexpr f32 MERGE_PARTIAL_SCALE = 0.007f;
static constexpr f32 CYLINDER_RADIUS = 25.0f;
static constexpr f32 CYLINDER_HEIGHT = 40.0f;
static constexpr s16 MERGE_SLAVE_PARAMS = 0x20;
static constexpr s16 BIG_PARAMS = 0;

struct WallmasterState {
    Vec3f velocity = { 0.0f, 0.0f, 0.0f };
    Vec3f lead = { 0.0f, 0.0f, 0.0f };
    f32 leadFloorY = 0.0f;
    CollisionPoly* leadFloorPoly = nullptr;
    s16 shrinkFrame = 0;
    bool waiting = false;
    bool fastDrop = false;
};

struct FloormasterState {
    EnFloormasActionFunc prevAction = nullptr;
    s16 prevParams = -1;
    s16 leapCooldown = 0;
    bool longLeap = false;
    bool charging = false;
};

static std::unordered_map<const Actor*, WallmasterState> sWallmasters;
static std::unordered_map<const Actor*, FloormasterState> sFloormasters;

[[nodiscard]] static bool IsActive() {
    return CVAR_PLAYABLE_SAMUS_VALUE && CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_VALUE;
}

[[nodiscard]] static bool IsOddFrame() {
    return (gPlayState->gameplayFrames & 1) != 0;
}

[[nodiscard]] static Vec3f GetStep(const Player& player) {
    Vec3f step = { player.actor.world.pos.x - player.actor.prevPos.x, 0.0f,
                   player.actor.world.pos.z - player.actor.prevPos.z };
    if (SQ(step.x) + SQ(step.z) > SQ(MAX_STEP)) {
        return { 0.0f, 0.0f, 0.0f };
    }
    return step;
}

[[nodiscard]] static Vec3f CapLead(Vec3f lead, f32 maxLead) {
    const f32 length = sqrtf(SQ(lead.x) + SQ(lead.z));
    if (length > maxLead) {
        lead.x *= maxLead / length;
        lead.z *= maxLead / length;
    }
    return lead;
}

[[nodiscard]] static bool IsWallBetween(const Vec3f& from, const Vec3f& to, f32 height) {
    Vec3f fromHigh = { from.x, from.y + height, from.z };
    Vec3f toHigh = { to.x, to.y + height, to.z };
    Vec3f hitPos;
    CollisionPoly* poly;
    return BgCheck_AnyLineTest1(&gPlayState->colCtx, &fromHigh, &toHigh, &hitPos, &poly, true);
}

[[nodiscard]] static f32 FloorBelow(const Vec3f& pos, f32 probeHeight, CollisionPoly** poly) {
    Vec3f probe = { pos.x, pos.y + probeHeight, pos.z };
    return BgCheck_EntityRaycastFloor1(&gPlayState->colCtx, poly, &probe);
}

// Where the shadow goes: ahead of her by where she's heading, shortened until there's floor at her level and no wall.
static void UpdateWallmasterLead(WallmasterState& state, const Player& player) {
    const Vec3f step = GetStep(player);
    state.velocity.x += (step.x - state.velocity.x) * VELOCITY_SMOOTHING;
    state.velocity.z += (step.z - state.velocity.z) * VELOCITY_SMOOTHING;
    const Vec3f fullLead =
        CapLead({ state.velocity.x * WALLMASTER_LEAD_FRAMES, 0.0f, state.velocity.z * WALLMASTER_LEAD_FRAMES },
                WALLMASTER_MAX_LEAD);
    const Vec3f& her = player.actor.world.pos;
    for (const f32 fraction : { 1.0f, 0.5f }) {
        const Vec3f spot = { her.x + fullLead.x * fraction, her.y, her.z + fullLead.z * fraction };
        CollisionPoly* poly = nullptr;
        const f32 floorY = FloorBelow(spot, WALLMASTER_MAX_FLOOR_STEP * 2.0f, &poly);
        if ((poly != nullptr) && (fabsf(floorY - player.actor.floorHeight) <= WALLMASTER_MAX_FLOOR_STEP) &&
            !IsWallBetween(her, spot, WALLMASTER_WALL_CHECK_HEIGHT)) {
            state.lead = { fullLead.x * fraction, 0.0f, fullLead.z * fraction };
            state.leadFloorY = floorY;
            state.leadFloorPoly = poly;
            return;
        }
    }
    state.lead = { 0.0f, 0.0f, 0.0f };
    state.leadFloorY = player.actor.floorHeight;
    state.leadFloorPoly = player.actor.floorPoly;
}

static void ApplyWallmasterLead(EnWallmas& wallmaster, const WallmasterState& state) {
    Actor& actor = wallmaster.actor;
    actor.world.pos.x += state.lead.x;
    actor.world.pos.z += state.lead.z;
    actor.floorHeight = state.leadFloorY;
    actor.floorPoly = state.leadFloorPoly;
}

// Vanilla drops when its timer runs out; once it's about to, the timer is held so the shadow shrinks first.
static void ShrinkBeforeDrop(EnWallmas& wallmaster, WallmasterState& state) {
    if (wallmaster.timer == 0x82) {
        state.shrinkFrame = 0;
        return;
    }
    if ((state.shrinkFrame == 0) && (wallmaster.timer != 1)) {
        return;
    }
    state.shrinkFrame++;
    if (state.shrinkFrame <= WALLMASTER_SHRINK_FRAMES) {
        wallmaster.timer = static_cast<s16>(1 + WALLMASTER_SHRINK_TIMER * state.shrinkFrame / WALLMASTER_SHRINK_FRAMES);
    } else {
        wallmaster.timer = 1;
    }
}

static void StartFastDrop(EnWallmas& wallmaster, WallmasterState& state) {
    Actor& actor = wallmaster.actor;
    ApplyWallmasterLead(wallmaster, state);
    wallmaster.yTarget = state.leadFloorY;
    actor.gravity = WALLMASTER_GRAVITY * SQ(WALLMASTER_DROP_SPEED_SCALE);
    actor.minVelocityY = WALLMASTER_MIN_VELOCITY_Y * WALLMASTER_DROP_SPEED_SCALE;
    state.fastDrop = true;
}

static void EndFastDrop(EnWallmas& wallmaster, WallmasterState& state) {
    if (!state.fastDrop) {
        return;
    }
    wallmaster.actor.gravity = WALLMASTER_GRAVITY;
    wallmaster.actor.minVelocityY = WALLMASTER_MIN_VELOCITY_Y;
    state.fastDrop = false;
}

// Vanilla grabs when the falling hand is within her height over her; the faster fall must not step past that window.
static void KeepGrabWindow(EnWallmas& wallmaster, const Player& player) {
    Actor& actor = wallmaster.actor;
    const Vec3f& her = player.actor.world.pos;
    if (Math_Vec3f_DistXZ(&actor.world.pos, const_cast<Vec3f*>(&her)) >= WALLMASTER_GRAB_REACH) {
        return;
    }
    const f32 top = her.y + player.cylinder.dim.height + WALLMASTER_GRAB_TOP;
    const f32 bottom = her.y + WALLMASTER_GRAB_BOTTOM;
    const f32 nextVelocity = std::max(actor.velocity.y + actor.gravity, actor.minVelocityY);
    if ((actor.world.pos.y > top) && (actor.world.pos.y + nextVelocity <= bottom)) {
        actor.world.pos.y = top - 1.0f;
    }
}

static void UpdateWallmaster(void* actorPtr) {
    EnWallmas& wallmaster = *static_cast<EnWallmas*>(actorPtr);
    if (wallmaster.actor.params == WMT_SHADOWTAG) {
        return;
    }
    WallmasterState& state = sWallmasters[&wallmaster.actor];
    const Player& player = *GET_PLAYER(gPlayState);
    if (wallmaster.actionFunc == EnWallmas_WaitToDrop) {
        UpdateWallmasterLead(state, player);
        ApplyWallmasterLead(wallmaster, state);
        ShrinkBeforeDrop(wallmaster, state);
        state.waiting = true;
        return;
    }
    state.shrinkFrame = 0;
    if (wallmaster.actionFunc == EnWallmas_Drop) {
        if (state.waiting) {
            UpdateWallmasterLead(state, player);
            StartFastDrop(wallmaster, state);
        }
        state.waiting = false;
        KeepGrabWindow(wallmaster, player);
        return;
    }
    state.waiting = false;
    EndFastDrop(wallmaster, state);
}

[[nodiscard]] static bool IsMini(const EnFloormas& floormaster) {
    return floormaster.actor.scale.x < MINI_SCALE;
}

// A long leap needs her on about its floor, floor along the way and no wall between.
[[nodiscard]] static bool CanLeapAt(const EnFloormas& floormaster, const Player& player) {
    const Actor& actor = floormaster.actor;
    const Vec3f& her = player.actor.world.pos;
    if (fabsf(her.y - actor.world.pos.y) > LEAP_MAX_FLOOR_STEP) {
        return false;
    }
    for (const f32 fraction : { 0.5f, 1.0f }) {
        const Vec3f spot = { actor.world.pos.x + (her.x - actor.world.pos.x) * fraction, actor.world.pos.y,
                             actor.world.pos.z + (her.z - actor.world.pos.z) * fraction };
        CollisionPoly* poly = nullptr;
        const f32 floorY = FloorBelow(spot, LEAP_MAX_FLOOR_STEP, &poly);
        if ((poly == nullptr) || (fabsf(floorY - actor.floorHeight) > LEAP_MAX_FLOOR_STEP)) {
            return false;
        }
    }
    return !IsWallBetween(actor.world.pos, her, LEAP_WALL_CHECK_HEIGHT);
}

// Launches at where she'll be when it comes down on her.
static void LaunchLeap(EnFloormas& floormaster, const Player& player) {
    Actor& actor = floormaster.actor;
    const Vec3f step = GetStep(player);
    const Vec3f lead = CapLead({ step.x * LEAP_ARRIVE_FRAMES, 0.0f, step.z * LEAP_ARRIVE_FRAMES }, LEAP_MAX_LEAD);
    Vec3f target = { player.actor.world.pos.x + lead.x, player.actor.world.pos.y, player.actor.world.pos.z + lead.z };
    if (IsWallBetween(player.actor.world.pos, target, LEAP_WALL_CHECK_HEIGHT)) {
        target = player.actor.world.pos;
    }
    const f32 distance = Math_Vec3f_DistXZ(&actor.world.pos, &target);
    actor.shape.rot.y = actor.world.rot.y = Math_Vec3f_Yaw(&actor.world.pos, &target);
    actor.speedXZ = std::clamp((distance - LEAP_CONTACT_DISTANCE) / LEAP_ARRIVE_FRAMES, MINI_HOP_SPEED, LEAP_MAX_SPEED);
    actor.velocity.y = LEAP_VELOCITY_Y;
}

static void UpdateJump(EnFloormas& floormaster, FloormasterState& state, const Player& player) {
    Actor& actor = floormaster.actor;
    SkelAnime& skelAnime = floormaster.skelAnime;
    if (Animation_OnFrame(&skelAnime, LEAP_FRAME)) {
        if (state.longLeap) {
            LaunchLeap(floormaster, player);
        } else {
            actor.speedXZ = MINI_HOP_SPEED;
        }
    } else if (state.longLeap && (skelAnime.curFrame > LEAP_FRAME) && !(actor.bgCheckFlags & BGCHECKFLAG_GROUND)) {
        Math_ScaledStepToS(&actor.shape.rot.y, actor.yawTowardsPlayer, LEAP_STEER_STEP);
    }
    skelAnime.playSpeed = MINI_JUMP_ANIM_SPEED;
}

static void TryLongLeap(EnFloormas& floormaster, FloormasterState& state, const Player& player) {
    const Actor& actor = floormaster.actor;
    if ((state.leapCooldown > 0) || (actor.xzDistToPlayer < VANILLA_JUMP_RANGE) ||
        (actor.xzDistToPlayer >= LEAP_RANGE) || Player_InBlockingCsMode(gPlayState, const_cast<Player*>(&player)) ||
        !CanLeapAt(floormaster, player)) {
        return;
    }
    EnFloormas_SetupJumpAtLink(&floormaster);
    floormaster.skelAnime.playSpeed = MINI_JUMP_ANIM_SPEED;
    state.longLeap = true;
}

// Regrowing runs 1.5x: vanilla's growth step plus half again, toward the size vanilla is growing to.
static void GrowFaster(EnFloormas& floormaster) {
    Actor& actor = floormaster.actor;
    s32 coming = 0;
    if (floormaster.smActionTimer != 0) {
        for (Actor* piece : { actor.parent, actor.child }) {
            const EnFloormasActionFunc action =
                (piece != nullptr) ? reinterpret_cast<EnFloormas*>(piece)->actionFunc : EnFloormas_SmWait;
            if ((action != EnFloormas_SmWait) && (action != EnFloormas_SmShrink)) {
                coming++;
            }
        }
    }
    if (coming > 1) {
        return;
    }
    Math_StepToF(&actor.scale.x, (coming == 1) ? MERGE_PARTIAL_SCALE : MINI_SCALE, MERGE_EXTRA_GROWTH);
    actor.scale.y = actor.scale.z = actor.scale.x;
    floormaster.collider.dim.radius = static_cast<s16>(CYLINDER_RADIUS * 100.0f * actor.scale.x);
    floormaster.collider.dim.height = static_cast<s16>(CYLINDER_HEIGHT * 100.0f * actor.scale.x);
    floormaster.skelAnime.playSpeed = MINI_SPEED_SCALE;
}

static void UpdateMini(EnFloormas& floormaster, FloormasterState& state, const Player& player) {
    Actor& actor = floormaster.actor;
    SkelAnime& skelAnime = floormaster.skelAnime;
    const EnFloormasActionFunc action = floormaster.actionFunc;
    const bool entered = (action != state.prevAction);

    if (action == EnFloormas_Split) {
        if (entered && !(actor.bgCheckFlags & BGCHECKFLAG_GROUND)) {
            // The piece that was the big one hops straight at her and goes for her on landing.
            if (state.prevParams == BIG_PARAMS) {
                actor.shape.rot.y = actor.world.rot.y = actor.yawTowardsPlayer;
                state.charging = true;
            }
            actor.speedXZ *= MINI_SPEED_SCALE;
        }
        skelAnime.playSpeed = MINI_SPEED_SCALE;
    } else if (action == EnFloormas_Stand) {
        skelAnime.playSpeed = MINI_SPEED_SCALE;
    } else if (action == EnFloormas_SmWalk) {
        if (state.charging) {
            state.charging = false;
            EnFloormas_SetupSmDecideAction(&floormaster);
        } else if (IsOddFrame() && (floormaster.smActionTimer > 1)) {
            floormaster.smActionTimer--;
        }
    } else if (action == EnFloormas_Land) {
        skelAnime.playSpeed = MINI_SPEED_SCALE;
        if (IsOddFrame() && (floormaster.actionTimer > 1)) {
            floormaster.actionTimer--;
        }
    } else if (action == EnFloormas_SmSlaveJumpAtMaster) {
        skelAnime.playSpeed = MINI_JUMP_ANIM_SPEED;
    } else if (action == EnFloormas_Merge) {
        GrowFaster(floormaster);
    }

    if ((floormaster.actionFunc == EnFloormas_SmWalk) || (floormaster.actionFunc == EnFloormas_SmDecideAction)) {
        actor.speedXZ = MINI_WALK_SPEED;
        skelAnime.playSpeed = MINI_WALK_ANIM_SPEED;
        if ((floormaster.actionFunc == EnFloormas_SmDecideAction) && (actor.params != MERGE_SLAVE_PARAMS)) {
            Math_ScaledStepToS(&actor.shape.rot.y, actor.yawTowardsPlayer, MINI_TURN_STEP);
            TryLongLeap(floormaster, state, player);
        }
    }

    if (floormaster.actionFunc == EnFloormas_JumpAtLink) {
        if (action == EnFloormas_JumpAtLink) {
            UpdateJump(floormaster, state, player);
        }
    } else if (state.longLeap) {
        state.longLeap = false;
        if (floormaster.actionFunc != EnFloormas_GrabLink) {
            state.leapCooldown = LEAP_COOLDOWN_FRAMES;
        }
    }
}

static void UpdateFloormaster(void* actorPtr) {
    EnFloormas& floormaster = *static_cast<EnFloormas*>(actorPtr);
    FloormasterState& state = sFloormasters[&floormaster.actor];
    const Player& player = *GET_PLAYER(gPlayState);
    if (state.leapCooldown > 0) {
        state.leapCooldown--;
    }
    if ((IsMini(floormaster) && (floormaster.actionFunc != EnFloormas_SmWait)) ||
        (floormaster.actionFunc == EnFloormas_Merge)) {
        UpdateMini(floormaster, state, player);
    } else {
        state.longLeap = false;
        state.charging = false;
    }
    state.prevAction = floormaster.actionFunc;
    state.prevParams = floormaster.actor.params;
}

static void RestoreAll() {
    for (auto& [actor, state] : sWallmasters) {
        EndFastDrop(*reinterpret_cast<EnWallmas*>(const_cast<Actor*>(actor)), state);
    }
    sWallmasters.clear();
    sFloormasters.clear();
}

static void RegisterSamusWallmaster() {
    const bool active = IsActive();
    RestoreAll();
    COND_ID_HOOK(OnActorUpdate, ACTOR_EN_WALLMAS, active, UpdateWallmaster);
    COND_ID_HOOK(OnActorUpdate, ACTOR_EN_FLOORMAS, active, UpdateFloormaster);
    COND_ID_HOOK(OnActorDestroy, ACTOR_EN_WALLMAS, active,
                 [](void* actor) { sWallmasters.erase(static_cast<const Actor*>(actor)); });
    COND_ID_HOOK(OnActorDestroy, ACTOR_EN_FLOORMAS, active,
                 [](void* actor) { sFloormasters.erase(static_cast<const Actor*>(actor)); });
    COND_HOOK(OnSceneInit, active, [](int16_t) {
        sWallmasters.clear();
        sFloormasters.clear();
    });
}

static RegisterShipInitFunc initFunc(RegisterSamusWallmaster,
                                     { CVAR_PLAYABLE_SAMUS_NAME, CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_NAME });
