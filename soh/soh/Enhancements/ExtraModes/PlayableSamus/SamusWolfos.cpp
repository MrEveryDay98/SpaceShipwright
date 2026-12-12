#include <algorithm>
#include <array>
#include <cmath>
#include <unordered_map>

#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusDamageRules.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusEnemyAi.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ShipInit.hpp"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "overlays/actors/ovl_En_Wf/z_en_wf.h"
extern PlayState* gPlayState;
void EnWf_SetupSomersaultAndAttack(EnWf* wolfos);
void EnWf_SetupSidestep(EnWf* wolfos, PlayState* play);
void EnWf_SetupSlash(EnWf* wolfos);
void EnWf_SetupWait(EnWf* wolfos);
void EnWf_SetupRunAtPlayer(EnWf* wolfos, PlayState* play);
void EnWf_SetupSearchForPlayer(EnWf* wolfos);
void EnWf_RecoilFromBlockedSlash(EnWf* wolfos, PlayState* play);
}

// A charged shot or a missile on its raised guard gets through, and the guard stays down this long. It never stuns.
static constexpr s16 GUARD_BREAK_FRAMES = 40;
// The pounce is its somersault attack, launched from farther away and steered at where Samus is heading.
static constexpr f32 POUNCE_MIN_DISTANCE = 160.0f;
static constexpr f32 POUNCE_MAX_DISTANCE = 300.0f;
static constexpr f32 POUNCE_CHANCE = 0.03f;
static constexpr s16 POUNCE_FACING = 0x2000;
static constexpr f32 MAX_POUNCE_HEIGHT = 60.0f;
static constexpr f32 POUNCE_LAUNCH_SPEED = 18.0f;
static constexpr f32 FLOOR_CHECK_STEP = 60.0f;
static constexpr f32 POUNCE_LANDING_GAP = 50.0f;
static constexpr f32 MIN_POUNCE_SPEED = 6.0f;
static constexpr f32 MAX_POUNCE_SPEED = 22.0f;
static constexpr f32 MAX_LEAD_FRAMES = 20.0f;
static constexpr s16 POUNCE_STEER = 0x800;
static constexpr s16 POUNCE_COOLDOWN_FRAMES = 70;
// Samus in the air within reach gets leapt at: it jumps high enough to meet her and aims to reach her at the top.
static constexpr f32 ANTI_AIR_MAX_DISTANCE = 300.0f;
static constexpr f32 ANTI_AIR_MAX_HEIGHT = 220.0f;
static constexpr f32 ANTI_AIR_CHANCE = 0.3f;
static constexpr f32 ANTI_AIR_BODY_HEIGHT = 25.0f;
static constexpr f32 MIN_ANTI_AIR_LAUNCH_SPEED = 12.0f;
static constexpr f32 MAX_ANTI_AIR_LAUNCH_SPEED = 30.0f;
static constexpr s16 ANTI_AIR_COOLDOWN_FRAMES = 30;
static constexpr f32 CIRCLE_SPEED_SCALE = 1.5f;
// It keeps pressing in: it barely pauses, circles only briefly, and darts sideways out of a charged shot's line.
static constexpr s32 MAX_WAIT_FRAMES = 2;
static constexpr s32 MIN_CIRCLE_FRAMES = 10;
static constexpr f32 CIRCLE_FRAMES_RANGE = 10.0f;
static constexpr f32 CHARGE_DODGE_DISTANCE = 450.0f;
static constexpr f32 CHARGE_DODGE_CHANCE = 0.08f;
static constexpr f32 CHARGE_DODGE_SPEED_SCALE = 2.0f;
static constexpr s16 CHARGE_DODGE_COOLDOWN_FRAMES = 40;
// Shot at from the front, it pushes in behind its raised guard and slashes once she's in reach, instead of standing
// still. Shot at from the side far off, it darts aside instead of backflipping away.
static constexpr f32 GUARD_ADVANCE_SPEED = 5.0f;
static constexpr s16 GUARD_ADVANCE_TURN = 0x800;
static constexpr f32 GUARD_SLASH_REACH = 100.0f;
static constexpr f32 GUARD_ADVANCE_FLOOR_CHECK = 60.0f;
static constexpr f32 KEEP_BACKFLIP_DISTANCE = 150.0f;
// Its legs run while its head and paws hold the guard, at the pace its own run plays (speed * 0.175 frames a frame).
static constexpr const char* RUN_ANIM = "__OTR__objects/object_wf/gWolfosRunningAnim";
static constexpr f32 RUN_FRAMES_PER_SPEED = 0.175f;
// Packmates circling her within this range go around opposite ways.
static constexpr f32 PACK_RANGE = 400.0f;
// Once, at a third of its health or less, it backs off, rears up and howls, and every other Wolfos in range rushes her.
static constexpr s32 HOWL_HEALTH_FRACTION = 2;
static constexpr f32 RETREAT_DISTANCE = 350.0f;
static constexpr f32 RETREAT_SPEED = 10.0f;
static constexpr s16 RETREAT_TURN = 0x1800;
// Its legs keep stepping while it turns on the spot.
static constexpr f32 RETREAT_TURN_LEG_SPEED = 4.0f;
static constexpr s16 RETREAT_MAX_FRAMES = 40;
static constexpr f32 RETREAT_CHECK_DISTANCE = 130.0f;
static constexpr f32 RETREAT_WALL_HEIGHT = 30.0f;
static constexpr std::array<s16, 7> RETREAT_OFFSETS = { 0, 0x2000, -0x2000, 0x4000, -0x4000, 0x6000, -0x6000 };
// The first frames of its rise-up-and-fall-over are the rear-up it appears with; it holds that pose to howl.
static constexpr const char* HOWL_ANIM = "__OTR__objects/object_wf/gWolfosRearingUpFallingOverAnim";
static constexpr f32 HOWL_PLAY_SPEED = 0.5f;
static constexpr f32 HOWL_POSE_FRAME = 7.0f;
static constexpr s16 HOWL_FRAMES = 34;
static constexpr s16 HOWL_TURN = 0x1000;
static constexpr f32 PACK_CALL_RANGE = 1000.0f;
static constexpr s16 RUSH_FRAMES = 80;
static constexpr f32 RUSH_SPEED = 13.0f;
static constexpr f32 RUSH_BRAKE_DISTANCE = 120.0f;
static constexpr s16 RUSH_FACING = 0x11C7;
// Vanilla claws are 15-unit spheres on the paws; while it slashes they grow and reach forward, and it lunges in.
static constexpr size_t CLAW_COUNT = 2;
static constexpr f32 CLAW_RADIUS = 30.0f;
static constexpr f32 CLAW_REACH = 30.0f;
static constexpr f32 LUNGE_STEP = 5.0f;
static constexpr f32 LUNGE_STOP_DISTANCE = 55.0f;
static constexpr s32 LUNGE_FIRST_FRAME = 6;
static constexpr s32 LUNGE_LAST_FRAME = 19;
// Its somersault spins like Samus's Screw Attack: its whole body cuts, for double its claw damage.
static constexpr f32 SCREW_HEIGHT = 25.0f;
static constexpr f32 SCREW_RADIUS = 40.0f;
static constexpr u8 SCREW_DAMAGE_SCALE = 2;
// Three red scratch trails follow the claw that's swinging.
static constexpr size_t RIBBON_COUNT = 3;
static constexpr f32 RIBBON_SPACING = 8.0f;
static constexpr f32 RIBBON_HALF_WIDTH = 2.5f;
static constexpr s16 RIBBON_FADE_FRAMES = 12;
static EffectBlureInit2 sClawRibbonInit = {
    0, 8, 0, { 255, 120, 90, 255 },  { 210, 20, 20, 220 },  { 255, 80, 60, 0 }, { 140, 0, 0, 0 }, 6,
    0, 2, 0, { 255, 255, 255, 255 }, { 255, 255, 255, 64 }, TRAIL_TYPE_REST,
};

enum class HowlPhase { None, Retreat, Howl, Done };

struct WolfosState {
    s32 previousAction = -1;
    s16 guardBroken = 0;
    s16 pounceCooldown = 0;
    s16 dodgeCooldown = 0;
    bool steeringPounce = false;
    bool antiAir = false;
    f32 runFrame = 0.0f;
    std::array<s32, RIBBON_COUNT> ribbons{};
    bool hasRibbons = false;
    bool wasSwiping = false;
    s16 ribbonFade = 0;
    bool screwing = false;
    u8 clawDamage = 0;
    std::array<Vec3f, CLAW_COUNT> lastClaws{};
    u8 maxHealth = 0;
    HowlPhase howl = HowlPhase::None;
    bool howlDriven = false;
    s16 howlTimer = 0;
    s16 retreatOffset = 0;
    f32 lastRunFrame = 0.0f;
    s16 rushTimer = 0;
    f32 rushSpeed = 0.0f;
    bool wake = false;
};

static std::unordered_map<const Actor*, WolfosState> sStates;

[[nodiscard]] static bool IsActive() {
    return CVAR_PLAYABLE_SAMUS_VALUE && CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_VALUE;
}

// Its head and chest spheres are the guard. Read before its update, which throws the bounced hit away.
static void BreakGuard(void* actorPtr, bool* result) {
    EnWf& wolfos = *static_cast<EnWf*>(actorPtr);
    ColliderJntSph& guard = wolfos.colliderSpheres;
    if (!*result || !IsActive() || !(guard.base.acFlags & AC_BOUNCED) || !SamusDamageRules_BreaksGuard(guard.base.ac) ||
        (wolfos.actor.colChkInfo.health == 0)) {
        return;
    }
    guard.base.acFlags &= ~(AC_ON | AC_HIT | AC_BOUNCED);
    sStates[&wolfos.actor].guardBroken = GUARD_BREAK_FRAMES;
}

static void UpdateGuardBreak(EnWf& wolfos, WolfosState& state) {
    if ((state.guardBroken != 0) && (DECR(state.guardBroken) == 0)) {
        wolfos.colliderSpheres.base.acFlags |= AC_ON;
    }
}

static void ExtendClaws(EnWf& wolfos, Player& player) {
    Actor& actor = wolfos.actor;
    const f32 forwardX = Math_SinS(actor.shape.rot.y);
    const f32 forwardZ = Math_CosS(actor.shape.rot.y);
    const s32 frame = static_cast<s32>(wolfos.skelAnime.curFrame);
    f32 lunge = 0.0f;
    if ((frame >= LUNGE_FIRST_FRAME) && (frame <= LUNGE_LAST_FRAME) &&
        Actor_TestFloorInDirection(&actor, gPlayState, LUNGE_STEP * 4.0f, actor.shape.rot.y)) {
        lunge = std::clamp(Actor_WorldDistXZToActor(&actor, &player.actor) - LUNGE_STOP_DISTANCE, 0.0f, LUNGE_STEP);
        actor.world.pos.x += forwardX * lunge;
        actor.world.pos.z += forwardZ * lunge;
    }
    // The spheres were placed by last frame's draw, so they also move with this frame's lunge.
    for (size_t i = 0; i < CLAW_COUNT; i++) {
        Sphere16& sphere = wolfos.colliderSpheres.elements[i].dim.worldSphere;
        sphere.center.x += static_cast<s16>(forwardX * (CLAW_REACH + lunge));
        sphere.center.z += static_cast<s16>(forwardZ * (CLAW_REACH + lunge));
        sphere.radius = static_cast<s16>(CLAW_RADIUS);
    }
}

static void ReleaseRibbons(WolfosState& state) {
    if (!state.hasRibbons) {
        return;
    }
    for (const s32 ribbon : state.ribbons) {
        Effect_Delete(gPlayState, ribbon);
    }
    state.hasRibbons = false;
}

[[nodiscard]] static Vec3f ToVec3f(const Vec3s& v) {
    return { static_cast<f32>(v.x), static_cast<f32>(v.y), static_cast<f32>(v.z) };
}

// The ribbons stand apart vertically for a slash and sideways for the somersault, across each swing's path.
static void UpdateRibbons(EnWf& wolfos, WolfosState& state, bool attacking, bool swiping, const Vec3f& spread) {
    if (attacking && !state.hasRibbons) {
        for (s32& ribbon : state.ribbons) {
            Effect_Add(gPlayState, &ribbon, EFFECT_BLURE2, 0, 0, &sClawRibbonInit);
        }
        state.hasRibbons = true;
        state.wasSwiping = false;
    }
    if (!state.hasRibbons) {
        return;
    }
    if (!attacking) {
        if ((state.ribbonFade == 0) || (DECR(state.ribbonFade) == 0)) {
            ReleaseRibbons(state);
        }
        return;
    }
    state.ribbonFade = RIBBON_FADE_FRAMES;

    std::array<Vec3f, CLAW_COUNT> claws;
    size_t swinging = 0;
    f32 farthest = -1.0f;
    for (size_t i = 0; i < CLAW_COUNT; i++) {
        claws[i] = ToVec3f(wolfos.colliderSpheres.elements[i].dim.worldSphere.center);
        const f32 moved = Math_Vec3f_DistXYZ(&claws[i], &state.lastClaws[i]);
        if (moved > farthest) {
            farthest = moved;
            swinging = i;
        }
    }
    state.lastClaws = claws;

    for (size_t i = 0; i < RIBBON_COUNT; i++) {
        auto* trail = static_cast<EffectBlure*>(Effect_GetByIndex(state.ribbons[i]));
        if (trail == nullptr) {
            continue;
        }
        if (!swiping) {
            if (state.wasSwiping) {
                EffectBlure_AddSpace(trail);
            }
            continue;
        }
        const f32 offset = (static_cast<f32>(i) - 1.0f) * RIBBON_SPACING;
        Vec3f p1 = claws[swinging];
        Vec3f p2 = claws[swinging];
        const f32 low = offset - RIBBON_HALF_WIDTH;
        const f32 high = offset + RIBBON_HALF_WIDTH;
        p1 = { p1.x + spread.x * low, p1.y + spread.y * low, p1.z + spread.z * low };
        p2 = { p2.x + spread.x * high, p2.y + spread.y * high, p2.z + spread.z * high };
        EffectBlure_AddVertex(trail, &p1, &p2);
    }
    state.wasSwiping = swiping;
}

static void StartScrew(EnWf& wolfos, WolfosState& state) {
    if (state.screwing) {
        return;
    }
    state.screwing = true;
    state.clawDamage = wolfos.colliderSpheres.elements[0].info.toucher.damage;
    for (size_t i = 0; i < CLAW_COUNT; i++) {
        wolfos.colliderSpheres.elements[i].info.toucher.damage = state.clawDamage * SCREW_DAMAGE_SCALE;
    }
}

static void EndScrew(EnWf& wolfos, WolfosState& state) {
    if (!state.screwing) {
        return;
    }
    state.screwing = false;
    for (size_t i = 0; i < CLAW_COUNT; i++) {
        wolfos.colliderSpheres.elements[i].info.toucher.damage = state.clawDamage;
    }
}

// Both claw spheres wrap its body while it flips, and they hit whatever they touch.
static void ApplyScrewHitbox(EnWf& wolfos) {
    const Vec3f center = { wolfos.actor.world.pos.x, wolfos.actor.world.pos.y + SCREW_HEIGHT,
                           wolfos.actor.world.pos.z };
    for (size_t i = 0; i < CLAW_COUNT; i++) {
        Sphere16& sphere = wolfos.colliderSpheres.elements[i].dim.worldSphere;
        sphere.center = { static_cast<s16>(center.x), static_cast<s16>(center.y), static_cast<s16>(center.z) };
        sphere.radius = static_cast<s16>(SCREW_RADIUS);
    }
    wolfos.colliderSpheres.base.atFlags &= ~AT_BOUNCED;
    CollisionCheck_SetAT(gPlayState, &gPlayState->colChkCtx, &wolfos.colliderSpheres.base);
}

[[nodiscard]] static bool HasFloorToward(Actor& actor, s16 yaw, f32 distance) {
    for (f32 step = FLOOR_CHECK_STEP; step < distance; step += FLOOR_CHECK_STEP) {
        if (!Actor_TestFloorInDirection(&actor, gPlayState, step, yaw)) {
            return false;
        }
    }
    return true;
}

[[nodiscard]] static bool TryPounce(EnWf& wolfos, Player& player, f32 chance) {
    Actor& actor = wolfos.actor;
    const f32 distance = Actor_WorldDistXZToActor(&actor, &player.actor);
    const s16 yaw = Actor_WorldYawTowardActor(&actor, &player.actor);
    if ((distance < POUNCE_MIN_DISTANCE) || (distance > POUNCE_MAX_DISTANCE) ||
        (ABS(static_cast<s16>(yaw - actor.shape.rot.y)) > POUNCE_FACING) ||
        (fabsf(player.actor.world.pos.y - actor.world.pos.y) > MAX_POUNCE_HEIGHT) || (Rand_ZeroOne() >= chance) ||
        !HasFloorToward(actor, yaw, distance)) {
        return false;
    }
    actor.shape.rot.y = actor.world.rot.y = yaw;
    EnWf_SetupSomersaultAndAttack(&wolfos);
    actor.velocity.y = POUNCE_LAUNCH_SPEED;
    return true;
}

[[nodiscard]] static bool IsAirborne(const Player& player) {
    return !(player.actor.bgCheckFlags & BGCHECKFLAG_GROUND) &&
           !(player.stateFlags1 & (PLAYER_STATE1_HANGING_OFF_LEDGE | PLAYER_STATE1_CLIMBING_LEDGE |
                                   PLAYER_STATE1_CLIMBING_LADDER | PLAYER_STATE1_IN_WATER | PLAYER_STATE1_DEAD)) &&
           !(player.stateFlags2 & PLAYER_STATE2_UNDERWATER);
}

[[nodiscard]] static bool TryAntiAir(EnWf& wolfos, Player& player) {
    Actor& actor = wolfos.actor;
    const f32 distance = Actor_WorldDistXZToActor(&actor, &player.actor);
    const f32 rise = player.actor.world.pos.y - actor.world.pos.y - ANTI_AIR_BODY_HEIGHT;
    const s16 yaw = Actor_WorldYawTowardActor(&actor, &player.actor);
    if (!IsAirborne(player) || (distance > ANTI_AIR_MAX_DISTANCE) || (rise > ANTI_AIR_MAX_HEIGHT) ||
        (actor.gravity >= 0.0f) || (Rand_ZeroOne() >= ANTI_AIR_CHANCE) || !HasFloorToward(actor, yaw, distance)) {
        return false;
    }
    actor.shape.rot.y = actor.world.rot.y = yaw;
    EnWf_SetupSomersaultAndAttack(&wolfos);
    actor.velocity.y = std::clamp(sqrtf(2.0f * -actor.gravity * std::max(rise, 0.0f)), MIN_ANTI_AIR_LAUNCH_SPEED,
                                  MAX_ANTI_AIR_LAUNCH_SPEED);
    return true;
}

// Lands POUNCE_LANDING_GAP short of where Samus will be, from her movement this frame. Leaping at her in the air, it
// aims to be on her at the top of its jump instead.
static void SteerPounce(EnWf& wolfos, WolfosState& state, Player& player) {
    Actor& actor = wolfos.actor;
    if (actor.bgCheckFlags & BGCHECKFLAG_GROUND) {
        if (actor.velocity.y <= 0.0f) {
            actor.speedXZ = 0.0f;
            state.steeringPounce = false;
        }
        return;
    }
    const f32 fall = -actor.gravity;
    if (fall <= 0.0f) {
        return;
    }
    const f32 height = std::max(actor.world.pos.y - actor.floorHeight, 0.0f);
    const f32 framesLeft =
        std::max((actor.velocity.y + sqrtf(SQ(actor.velocity.y) + 2.0f * fall * height)) / fall, 1.0f);
    const f32 framesToReach =
        (state.antiAir && (actor.velocity.y > 0.0f)) ? std::max(actor.velocity.y / fall, 1.0f) : framesLeft;
    const f32 lead = std::min(framesToReach, MAX_LEAD_FRAMES);
    Vec3f target = player.actor.world.pos;
    target.x += (player.actor.world.pos.x - player.actor.prevPos.x) * lead;
    target.z += (player.actor.world.pos.z - player.actor.prevPos.z) * lead;
    Math_SmoothStepToS(&actor.world.rot.y, Actor_WorldYawTowardPoint(&actor, &target), 1, POUNCE_STEER, 0);
    const f32 distance = Actor_WorldDistXZToPoint(&actor, &target) - (state.antiAir ? 0.0f : POUNCE_LANDING_GAP);
    actor.speedXZ = std::clamp(distance / framesToReach, state.antiAir ? 0.0f : MIN_POUNCE_SPEED, MAX_POUNCE_SPEED);
}

static void AdvanceBehindGuard(EnWf& wolfos, WolfosState& state, Player& player) {
    Actor& actor = wolfos.actor;
    const s16 yaw = Actor_WorldYawTowardActor(&actor, &player.actor);
    Math_SmoothStepToS(&actor.shape.rot.y, yaw, 1, GUARD_ADVANCE_TURN, 0);
    actor.world.rot.y = actor.shape.rot.y;
    if ((Actor_WorldDistXZToActor(&actor, &player.actor) <= GUARD_SLASH_REACH) &&
        (fabsf(player.actor.world.pos.y - actor.world.pos.y) < MAX_POUNCE_HEIGHT)) {
        EnWf_SetupSlash(&wolfos);
        return;
    }
    actor.speedXZ = HasFloorToward(actor, actor.world.rot.y, GUARD_ADVANCE_FLOOR_CHECK) ? GUARD_ADVANCE_SPEED : 0.0f;
    if (actor.speedXZ > 0.0f) {
        SamusEnemyAi_PoseLimbsFromAnimation(
            wolfos.skelAnime, RUN_ANIM, state.runFrame, actor.speedXZ * RUN_FRAMES_PER_SPEED,
            { WOLFOS_LIMB_BACK_LEFT_THIGH, WOLFOS_LIMB_BACK_LEFT_SHIN, WOLFOS_LIMB_BACK_LEFT_PASTERN,
              WOLFOS_LIMB_BACK_LEFT_PAW, WOLFOS_LIMB_BACK_RIGHT_THIGH, WOLFOS_LIMB_BACK_RIGHT_SHIN,
              WOLFOS_LIMB_BACK_RIGHT_PASTERN, WOLFOS_LIMB_BACK_RIGHT_PAW });
    }
}

// Circles 1.5x faster, the other way round from any packmate already circling her.
static void StartCircling(EnWf& wolfos, Player& player) {
    wolfos.actor.speedXZ *= CIRCLE_SPEED_SCALE;
    for (Actor* other = gPlayState->actorCtx.actorLists[ACTORCAT_ENEMY].head; other != nullptr; other = other->next) {
        if ((other == &wolfos.actor) || (other->id != ACTOR_EN_WF) || (other->update == nullptr)) {
            continue;
        }
        const EnWf& packmate = *reinterpret_cast<const EnWf*>(other);
        if ((packmate.action == WOLFOS_ACTION_RUN_AROUND_PLAYER) &&
            (Actor_WorldDistXZToActor(other, &player.actor) < PACK_RANGE) &&
            ((packmate.runAngle > 0) == (wolfos.runAngle > 0))) {
            wolfos.runAngle = -wolfos.runAngle;
            return;
        }
    }
}

[[nodiscard]] static AnimationHeader* Anim(const char* path) {
    return reinterpret_cast<AnimationHeader*>(const_cast<char*>(path));
}

[[nodiscard]] static bool CanBreakOff(const EnWf& wolfos) {
    if (!(wolfos.actor.bgCheckFlags & BGCHECKFLAG_GROUND)) {
        return false;
    }
    switch (wolfos.action) {
        case WOLFOS_ACTION_WAIT:
        case WOLFOS_ACTION_RUN_AT_PLAYER:
        case WOLFOS_ACTION_SEARCH_FOR_PLAYER:
        case WOLFOS_ACTION_RUN_AROUND_PLAYER:
        case WOLFOS_ACTION_SIDESTEP:
        case WOLFOS_ACTION_BLOCKING:
            return true;
        default:
            return false;
    }
}

// Its recoil only plays its animation until that ends, so a looping one keeps it there while this drives it. It takes
// hits as usual meanwhile, and a flinch ends it.
static void DriveWith(EnWf& wolfos, WolfosState& state, const char* animation, f32 playSpeed) {
    Animation_Change(&wolfos.skelAnime, Anim(animation), playSpeed, 0.0f, Animation_GetLastFrame(Anim(animation)),
                     ANIMMODE_LOOP_INTERP, -4.0f);
    wolfos.action = WOLFOS_ACTION_RECOIL_FROM_BLOCKED_SLASH;
    wolfos.actionFunc = EnWf_RecoilFromBlockedSlash;
    wolfos.slashStatus = 0;
    state.howlDriven = true;
}

[[nodiscard]] static bool IsDriven(const EnWf& wolfos, WolfosState& state) {
    if (wolfos.action != WOLFOS_ACTION_RECOIL_FROM_BLOCKED_SLASH) {
        state.howlDriven = false;
    }
    return state.howlDriven;
}

[[nodiscard]] static bool IsRetreatClear(Actor& actor, s16 yaw) {
    if (!HasFloorToward(actor, yaw, RETREAT_CHECK_DISTANCE)) {
        return false;
    }
    Vec3f from = { actor.world.pos.x, actor.world.pos.y + RETREAT_WALL_HEIGHT, actor.world.pos.z };
    Vec3f to = { from.x + Math_SinS(yaw) * RETREAT_CHECK_DISTANCE, from.y,
                 from.z + Math_CosS(yaw) * RETREAT_CHECK_DISTANCE };
    Vec3f hit;
    CollisionPoly* poly;
    s32 bgId;
    return !BgCheck_EntityLineTest1(&gPlayState->colCtx, &from, &to, &hit, &poly, true, false, false, true, &bgId);
}

// Every other living Wolfos in range, even one still hidden, rushes her for a while.
static void CallPack(EnWf& howler) {
    for (Actor* other = gPlayState->actorCtx.actorLists[ACTORCAT_ENEMY].head; other != nullptr; other = other->next) {
        if ((other == &howler.actor) || (other->id != ACTOR_EN_WF) || (other->update == nullptr) ||
            (other->colChkInfo.health == 0) || (Actor_WorldDistXYZToActor(&howler.actor, other) > PACK_CALL_RANGE)) {
            continue;
        }
        WolfosState& packmate = sStates[other];
        if ((packmate.howl == HowlPhase::Retreat) || (packmate.howl == HowlPhase::Howl)) {
            continue;
        }
        packmate.rushTimer = RUSH_FRAMES;
        packmate.pounceCooldown = 0;
        packmate.wake = reinterpret_cast<const EnWf*>(other)->action == WOLFOS_ACTION_WAIT_TO_APPEAR;
    }
}

// A hidden packmate rises as if she'd come near.
static void WakeOnHowl(void* actorPtr, bool* result) {
    auto it = sStates.find(static_cast<const Actor*>(actorPtr));
    if (!*result || !IsActive() || (it == sStates.end()) || !it->second.wake) {
        return;
    }
    it->second.wake = false;
    EnWf& wolfos = *static_cast<EnWf*>(actorPtr);
    if (wolfos.action == WOLFOS_ACTION_WAIT_TO_APPEAR) {
        wolfos.actor.xzDistToPlayer = 0.0f;
    }
}

static void StartRetreat(EnWf& wolfos, WolfosState& state) {
    if (state.howl == HowlPhase::None) {
        state.howl = HowlPhase::Retreat;
        state.howlTimer = RETREAT_MAX_FRAMES;
        state.retreatOffset = 0;
    }
    wolfos.actor.speedXZ = 0.0f;
    DriveWith(wolfos, state, RUN_ANIM, 0.0f);
    state.lastRunFrame = 0.0f;
}

static void StartHowl(EnWf& wolfos, WolfosState& state) {
    state.howl = HowlPhase::Howl;
    state.howlTimer = HOWL_FRAMES;
    wolfos.actor.speedXZ = 0.0f;
    DriveWith(wolfos, state, HOWL_ANIM, HOWL_PLAY_SPEED);
    Audio_PlayActorSound2(&wolfos.actor, NA_SE_EN_WOLFOS_APPEAR);
    CallPack(wolfos);
}

// Runs away from her, veering round walls and drops, until it's far enough, out of time or cornered.
static void Retreat(EnWf& wolfos, WolfosState& state, Player& player) {
    Actor& actor = wolfos.actor;
    SkelAnime& skelAnime = wolfos.skelAnime;
    if (skelAnime.curFrame < state.lastRunFrame) {
        Audio_PlayActorSound2(&actor, NA_SE_EN_WOLFOS_WALK);
        Actor_SpawnFloorDustRing(gPlayState, &actor, &actor.world.pos, 20.0f, 3, 3.0f, 50, 50, true);
    }
    state.lastRunFrame = skelAnime.curFrame;
    if ((Actor_WorldDistXZToActor(&actor, &player.actor) >= RETREAT_DISTANCE) || (DECR(state.howlTimer) == 0)) {
        StartHowl(wolfos, state);
        return;
    }
    const s16 away = Actor_WorldYawTowardActor(&player.actor, &actor);
    bool clear = IsRetreatClear(actor, static_cast<s16>(away + state.retreatOffset));
    for (size_t i = 0; !clear && (i < RETREAT_OFFSETS.size()); i++) {
        clear = IsRetreatClear(actor, static_cast<s16>(away + RETREAT_OFFSETS[i]));
        if (clear) {
            state.retreatOffset = RETREAT_OFFSETS[i];
        }
    }
    if (!clear) {
        StartHowl(wolfos, state);
        return;
    }
    const s16 yaw = static_cast<s16>(away + state.retreatOffset);
    Math_SmoothStepToS(&actor.shape.rot.y, yaw, 1, RETREAT_TURN, 0);
    actor.world.rot.y = actor.shape.rot.y;
    actor.speedXZ = RETREAT_SPEED * std::max(Math_CosS(static_cast<s16>(actor.shape.rot.y - yaw)), 0.0f);
    skelAnime.playSpeed = std::max(actor.speedXZ, RETREAT_TURN_LEG_SPEED) * RUN_FRAMES_PER_SPEED;
}

// Rears up toward her and holds it, then fights on.
static void Howl(EnWf& wolfos, WolfosState& state) {
    Actor& actor = wolfos.actor;
    actor.speedXZ = 0.0f;
    Math_SmoothStepToS(&actor.shape.rot.y, actor.yawTowardsPlayer, 1, HOWL_TURN, 0);
    actor.world.rot.y = actor.shape.rot.y;
    if (wolfos.skelAnime.curFrame >= HOWL_POSE_FRAME) {
        wolfos.skelAnime.curFrame = HOWL_POSE_FRAME;
        wolfos.skelAnime.playSpeed = 0.0f;
    }
    if (DECR(state.howlTimer) == 0) {
        state.howl = HowlPhase::Done;
        state.howlDriven = false;
        EnWf_SetupWait(&wolfos);
    }
}

// True while it's backing off or howling, which replaces its usual fighting.
[[nodiscard]] static bool UpdateHowl(EnWf& wolfos, WolfosState& state, Player& player) {
    const bool driven = IsDriven(wolfos, state);
    switch (state.howl) {
        case HowlPhase::None:
            if ((wolfos.actor.colChkInfo.health * HOWL_HEALTH_FRACTION > state.maxHealth) || !CanBreakOff(wolfos)) {
                return false;
            }
            StartRetreat(wolfos, state);
            return true;
        case HowlPhase::Retreat:
            if (driven) {
                Retreat(wolfos, state, player);
                return true;
            }
            // Knocked out of its retreat by a hit, it picks it back up once it's on its feet.
            if (!CanBreakOff(wolfos)) {
                return false;
            }
            StartRetreat(wolfos, state);
            return true;
        case HowlPhase::Howl:
            if (!driven) {
                state.howl = HowlPhase::Done;
                return false;
            }
            Howl(wolfos, state);
            return state.howl == HowlPhase::Howl;
        default:
            return false;
    }
}

// Called by a howl, it runs straight at her instead of circling.
static void ChargeIn(EnWf& wolfos) {
    if (Actor_IsFacingPlayer(&wolfos.actor, RUSH_FACING)) {
        EnWf_SetupRunAtPlayer(&wolfos, gPlayState);
    } else {
        EnWf_SetupSearchForPlayer(&wolfos);
    }
}

// Vanilla eases its run back to 8 after moving, so its legs played slower than it moved: they catch up here.
static void RunFaster(EnWf& wolfos, WolfosState& state, bool started) {
    Actor& actor = wolfos.actor;
    if ((actor.speedXZ <= 0.0f) || (actor.xzDistToPlayer <= RUSH_BRAKE_DISTANCE)) {
        state.rushSpeed = 0.0f;
        return;
    }
    SkelAnime& skelAnime = wolfos.skelAnime;
    if (!started && (state.rushSpeed > actor.speedXZ)) {
        skelAnime.curFrame += (state.rushSpeed - actor.speedXZ) * RUN_FRAMES_PER_SPEED;
        if (skelAnime.curFrame >= skelAnime.animLength) {
            skelAnime.curFrame -= skelAnime.animLength;
        }
    }
    actor.speedXZ = state.rushSpeed = RUSH_SPEED;
}

static void UpdateWolfos(void* actorPtr) {
    EnWf& wolfos = *static_cast<EnWf*>(actorPtr);
    WolfosState& state = sStates[&wolfos.actor];
    UpdateGuardBreak(wolfos, state);
    Player& player = *GET_PLAYER(gPlayState);
    const bool slashing = IsActive() && (wolfos.action == WOLFOS_ACTION_SLASH);
    const bool flipping = IsActive() && (wolfos.action == WOLFOS_ACTION_TURN_TOWARDS_PLAYER) &&
                          !(wolfos.actor.bgCheckFlags & BGCHECKFLAG_GROUND) && (wolfos.actor.colChkInfo.health > 0);
    if (slashing) {
        ExtendClaws(wolfos, player);
        UpdateRibbons(wolfos, state, true, wolfos.slashStatus > 0, { 0.0f, 1.0f, 0.0f });
    } else if (flipping) {
        StartScrew(wolfos, state);
        // The ribbons follow the claws as drawn, before they're wrapped round its body.
        const Vec3f sideways = { Math_CosS(wolfos.actor.shape.rot.y), 0.0f, -Math_SinS(wolfos.actor.shape.rot.y) };
        UpdateRibbons(wolfos, state, true, true, sideways);
        ApplyScrewHitbox(wolfos);
    } else {
        UpdateRibbons(wolfos, state, false, false, { 0.0f, 1.0f, 0.0f });
    }
    if (!flipping) {
        EndScrew(wolfos, state);
    }
    if (!IsActive() || (wolfos.actor.update == nullptr) || (wolfos.actor.colChkInfo.health == 0)) {
        return;
    }
    state.maxHealth = std::max(state.maxHealth, wolfos.actor.colChkInfo.health);
    if (Player_InBlockingCsMode(gPlayState, &player)) {
        if (IsDriven(wolfos, state) && (state.howl == HowlPhase::Retreat)) {
            wolfos.actor.speedXZ = 0.0f;
            wolfos.skelAnime.playSpeed = 0.0f;
        }
        return;
    }
    DECR(state.pounceCooldown);
    DECR(state.dodgeCooldown);
    if (UpdateHowl(wolfos, state, player)) {
        state.previousAction = wolfos.action;
        state.steeringPounce = false;
        return;
    }
    const bool rushing = state.rushTimer > 0;
    if (wolfos.action >= WOLFOS_ACTION_WAIT) {
        DECR(state.rushTimer);
    }
    const bool started = wolfos.action != state.previousAction;
    state.previousAction = wolfos.action;

    switch (wolfos.action) {
        case WOLFOS_ACTION_TURN_TOWARDS_PLAYER:
            if (state.steeringPounce) {
                SteerPounce(wolfos, state, player);
            }
            return;
        case WOLFOS_ACTION_RUN_AROUND_PLAYER:
            if (started && rushing) {
                ChargeIn(wolfos);
                state.previousAction = wolfos.action;
            } else if (started) {
                StartCircling(wolfos, player);
                wolfos.actionTimer = std::min(
                    wolfos.actionTimer, MIN_CIRCLE_FRAMES + static_cast<s32>(Rand_ZeroOne() * CIRCLE_FRAMES_RANGE));
            }
            break;
        case WOLFOS_ACTION_WAIT:
            if (started) {
                wolfos.actionTimer = std::min(wolfos.actionTimer, MAX_WAIT_FRAMES);
            }
            break;
        case WOLFOS_ACTION_RUN_AT_PLAYER:
            if (rushing) {
                RunFaster(wolfos, state, started);
            }
            break;
        case WOLFOS_ACTION_SEARCH_FOR_PLAYER:
            break;
        case WOLFOS_ACTION_BLOCKING:
            AdvanceBehindGuard(wolfos, state, player);
            if (wolfos.action != WOLFOS_ACTION_BLOCKING) {
                state.previousAction = wolfos.action;
                state.steeringPounce = false;
                return;
            }
            break;
        case WOLFOS_ACTION_BACKFLIP_AWAY:
            if (started && (wolfos.actor.xzDistToPlayer > KEEP_BACKFLIP_DISTANCE)) {
                EnWf_SetupSidestep(&wolfos, gPlayState);
                wolfos.actor.speedXZ *= CHARGE_DODGE_SPEED_SCALE;
                state.previousAction = wolfos.action;
            }
            state.steeringPounce = false;
            return;
        default:
            state.steeringPounce = false;
            return;
    }
    state.steeringPounce = false;
    if ((state.dodgeCooldown == 0) && SamusEnemyAi_SeesChargeAimed(wolfos.actor, player, CHARGE_DODGE_DISTANCE) &&
        (Rand_ZeroOne() < CHARGE_DODGE_CHANCE)) {
        EnWf_SetupSidestep(&wolfos, gPlayState);
        wolfos.actor.speedXZ *= CHARGE_DODGE_SPEED_SCALE;
        state.dodgeCooldown = CHARGE_DODGE_COOLDOWN_FRAMES;
        state.previousAction = wolfos.action;
    } else if ((state.pounceCooldown <= POUNCE_COOLDOWN_FRAMES - ANTI_AIR_COOLDOWN_FRAMES) &&
               TryAntiAir(wolfos, player)) {
        state.pounceCooldown = POUNCE_COOLDOWN_FRAMES;
        state.steeringPounce = true;
        state.antiAir = true;
        state.previousAction = wolfos.action;
    } else if ((state.pounceCooldown == 0) && TryPounce(wolfos, player, rushing ? 1.0f : POUNCE_CHANCE)) {
        state.pounceCooldown = POUNCE_COOLDOWN_FRAMES;
        state.steeringPounce = true;
        state.antiAir = false;
        state.previousAction = wolfos.action;
    }
}

static void RestoreAllGuards() {
    for (auto& [actor, state] : sStates) {
        ReleaseRibbons(state);
        EnWf& wolfos = *reinterpret_cast<EnWf*>(const_cast<Actor*>(actor));
        EndScrew(wolfos, state);
        if (state.guardBroken != 0) {
            wolfos.colliderSpheres.base.acFlags |= AC_ON;
        }
        if (IsDriven(wolfos, state)) {
            EnWf_SetupWait(&wolfos);
        }
    }
    sStates.clear();
}

static void RegisterSamusWolfos() {
    const bool active = IsActive();
    // Wolfos still in the scene get their guards back when this turns off.
    RestoreAllGuards();
    COND_ID_HOOK(ShouldActorUpdate, ACTOR_EN_WF, active, BreakGuard);
    COND_ID_HOOK(ShouldActorUpdate, ACTOR_EN_WF, active, WakeOnHowl);
    COND_ID_HOOK(OnActorUpdate, ACTOR_EN_WF, active, UpdateWolfos);
    // No back weak spot: hits from behind or on the tail do normal damage.
    COND_VB_SHOULD(VB_WOLFOS_TAKE_QUADRUPLE_DAMAGE_FROM_BEHIND, active, { *should = false; });
    COND_ID_HOOK(OnActorDestroy, ACTOR_EN_WF, active, [](void* actor) {
        auto it = sStates.find(static_cast<const Actor*>(actor));
        if (it != sStates.end()) {
            ReleaseRibbons(it->second);
            sStates.erase(it);
        }
    });
    COND_HOOK(OnSceneInit, active, [](int16_t) { sStates.clear(); });
}

static RegisterShipInitFunc initFunc(RegisterSamusWolfos,
                                     { CVAR_PLAYABLE_SAMUS_NAME, CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_NAME });
