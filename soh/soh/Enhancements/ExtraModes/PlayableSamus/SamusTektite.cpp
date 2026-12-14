#include <algorithm>
#include <cmath>
#include <optional>
#include <unordered_map>

#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ShipInit.hpp"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "overlays/actors/ovl_En_Tite/z_en_tite.h"
#include "objects/object_tite/object_tite.h"
extern PlayState* gPlayState;
void EnTite_SetupAttack(EnTite* tite);
void EnTite_Idle(EnTite* tite, PlayState* play);
void EnTite_Attack(EnTite* tite, PlayState* play);
void EnTite_TurnTowardPlayer(EnTite* tite, PlayState* play);
void EnTite_MoveTowardPlayer(EnTite* tite, PlayState* play);
}

// Attack states (EnTite::actionVar1 in EnTite_Attack) and flip state.
static constexpr s16 TEKTITE_BEGIN_LUNGE = 0;
static constexpr s16 TEKTITE_MID_LUNGE = 1;
static constexpr s16 TEKTITE_LANDED = 2;
static constexpr u8 TEKTITE_FLIPPED = 2;
// Its waits between hops (idle pause, lunge wind-up and landing, turning to face her) run 1.5x faster.
static constexpr f32 CHAIN_SCALE = 1.5f;
// Every hop and lunge is steered to land where Samus will be: her landing spot if she's in the air, otherwise ahead
// of her along her last step. Travel hops land short of her, in lunging range; lunges land on her.
static constexpr f32 MAX_LEAD_FRAMES = 20.0f;
static constexpr f32 MAX_LEAD_DISTANCE = 200.0f;
static constexpr f32 HOP_LANDING_GAP = 90.0f;
static constexpr f32 MAX_HOP_SPEED = 8.0f;
static constexpr f32 MAX_LUNGE_SPEED = 12.0f;
static constexpr s16 LEAP_STEER = 0x800;
// A landing must have floor (or, for a blue one, water) no more than this far below or above where it took off.
static constexpr f32 MAX_LANDING_DROP = 120.0f;
static constexpr f32 MAX_LANDING_CLIMB = 30.0f;
static constexpr f32 MAX_WADE_DEPTH = 20.0f;
static constexpr f32 LANDING_PROBE_HEIGHT = 100.0f;
// Samus in the air within reach gets leapt at in its lunge, launched to meet her at the top of the jump.
static constexpr f32 ANTI_AIR_MAX_DISTANCE = 300.0f;
static constexpr f32 ANTI_AIR_MAX_HEIGHT = 220.0f;
static constexpr f32 ANTI_AIR_MIN_HEIGHT = -20.0f;
static constexpr f32 ANTI_AIR_BODY_HEIGHT = 20.0f;
static constexpr f32 ANTI_AIR_CHANCE = 0.3f;
static constexpr f32 MIN_ANTI_AIR_LAUNCH_SPEED = 8.0f;
static constexpr f32 MAX_ANTI_AIR_LAUNCH_SPEED = 22.0f;
static constexpr f32 MAX_ANTI_AIR_SPEED = 16.0f;
static constexpr s16 ANTI_AIR_COOLDOWN_FRAMES = 45;
static constexpr f32 TEKTITE_GRAVITY = 1.0f;
// Blue ones skate toward her across water while they turn to face her, legs matched, and hop 1.5x farther off it.
static constexpr f32 SKATE_SPEED = 6.0f;
static constexpr f32 SKATE_STOP_DISTANCE = 150.0f;
static constexpr f32 SKATE_FRAMES_PER_UNIT = 0.15f;
static constexpr f32 SKATE_WALL_HEIGHT = 10.0f;
static constexpr f32 WATER_HOP_SCALE = 1.5f;

namespace {

enum class Leap : u8 { None, Hop, Lunge, AntiAir };

struct TektiteState {
    EnTiteActionFunc previousFunc = nullptr;
    s16 previousYaw = 0;
    bool wasOnSurface = true;
    f32 groundY = 0.0f;
    bool groundOnWater = false;
    Leap leap = Leap::None;
    bool fromWater = false;
    s16 antiAirCooldown = 0;
};

} // namespace

static std::unordered_map<const Actor*, TektiteState> sStates;

[[nodiscard]] static bool IsActive() {
    return CVAR_PLAYABLE_SAMUS_VALUE && CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_VALUE;
}

[[nodiscard]] static bool IsBlue(const EnTite& tite) {
    return tite.actor.params == TEKTITE_BLUE;
}

[[nodiscard]] static bool IsOnSurface(const EnTite& tite) {
    return (tite.actor.bgCheckFlags & BGCHECKFLAG_GROUND) ||
           (IsBlue(tite) && (tite.actor.bgCheckFlags & BGCHECKFLAG_WATER));
}

[[nodiscard]] static bool IsAirborne(Player& player) {
    return !(player.actor.bgCheckFlags & BGCHECKFLAG_GROUND) &&
           !(player.stateFlags1 & (PLAYER_STATE1_HANGING_OFF_LEDGE | PLAYER_STATE1_CLIMBING_LEDGE |
                                   PLAYER_STATE1_CLIMBING_LADDER | PLAYER_STATE1_IN_WATER | PLAYER_STATE1_DEAD)) &&
           !(player.stateFlags2 & PLAYER_STATE2_UNDERWATER);
}

// Frames until something rising at velocityY, pulled down by fall, comes down by height.
[[nodiscard]] static f32 FramesToFall(f32 velocityY, f32 fall, f32 height) {
    return std::max((velocityY + sqrtf(std::max(SQ(velocityY) + 2.0f * fall * height, 0.0f))) / fall, 1.0f);
}

// Where Samus will be in `frames`, from her last step, or where she'll land if she's in the air and landingSpot is set.
[[nodiscard]] static Vec3f LeadSamus(Player& player, f32 frames, bool landingSpot) {
    const Actor& samus = player.actor;
    if (landingSpot && IsAirborne(player) && (samus.gravity < 0.0f)) {
        frames = FramesToFall(samus.velocity.y, -samus.gravity, samus.world.pos.y - samus.floorHeight);
    }
    const f32 lead = std::min(frames, MAX_LEAD_FRAMES);
    f32 dx = (samus.world.pos.x - samus.prevPos.x) * lead;
    f32 dz = (samus.world.pos.z - samus.prevPos.z) * lead;
    const f32 length = sqrtf(SQ(dx) + SQ(dz));
    if (length > MAX_LEAD_DISTANCE) {
        dx *= MAX_LEAD_DISTANCE / length;
        dz *= MAX_LEAD_DISTANCE / length;
    }
    return { samus.world.pos.x + dx, samus.world.pos.y, samus.world.pos.z + dz };
}

[[nodiscard]] static bool IsVoidOrExit(CollisionPoly* poly, s32 bgId) {
    if (poly == nullptr) {
        return false;
    }
    const u32 property = func_80041EA4(&gPlayState->colCtx, poly, bgId);
    return (property == FLOOR_PROPERTY_5) || (property == FLOOR_PROPERTY_12) ||
           (SurfaceType_GetSceneExitIndex(&gPlayState->colCtx, poly, bgId) != 0);
}

// The height it would land at here: floor (or water, for a blue one) near the height it took off from, not a void.
[[nodiscard]] static std::optional<f32> LandingHeight(const EnTite& tite, const Vec3f& point, f32 groundY) {
    Vec3f probe = { point.x, groundY + LANDING_PROBE_HEIGHT, point.z };
    CollisionPoly* poly = nullptr;
    s32 bgId = BGCHECK_SCENE;
    const f32 floor = BgCheck_EntityRaycastFloor3(&gPlayState->colCtx, &poly, &bgId, &probe);
    WaterBox* water = nullptr;
    f32 surface = 0.0f;
    f32 height = floor;
    if (WaterBox_GetSurface1(gPlayState, &gPlayState->colCtx, point.x, point.z, &surface, &water) &&
        (surface > floor)) {
        if (IsBlue(tite)) {
            height = surface;
        } else if (surface - floor > MAX_WADE_DEPTH) {
            return std::nullopt;
        }
    } else if ((floor <= BGCHECK_Y_MIN) || IsVoidOrExit(poly, bgId)) {
        return std::nullopt;
    }
    if ((height < groundY - MAX_LANDING_DROP) || (height > groundY + MAX_LANDING_CLIMB)) {
        return std::nullopt;
    }
    return height;
}

[[nodiscard]] static Vec3f ShortOf(Vec3f from, Vec3f to, f32 gap) {
    const f32 distance = Math_Vec3f_DistXZ(&from, &to);
    if (distance <= gap) {
        return from;
    }
    const f32 scale = (distance - gap) / distance;
    return { from.x + (to.x - from.x) * scale, to.y, from.z + (to.z - from.z) * scale };
}

// Its travel hop eases its speed by a tenth (at most 1) before moving, so it's set that much higher.
static void SetLeapSpeed(EnTite& tite, f32 speed) {
    if (tite.actionFunc == EnTite_MoveTowardPlayer) {
        speed = (speed > 9.0f) ? (speed + 1.0f) : (speed / 0.9f);
    }
    tite.actor.speedXZ = speed;
}

// Steers a hop or lunge in the air each frame so it comes down where she'll be, and a leap at her so it meets her at
// the top. With no safe landing ahead it drops where it is. Returns whether it will make it there.
static bool SteerLeap(EnTite& tite, TektiteState& state, Player& player) {
    Actor& actor = tite.actor;
    if (IsOnSurface(tite) && (actor.velocity.y <= 0.0f)) {
        actor.speedXZ = 0.0f;
        state.leap = Leap::None;
        return false;
    }
    const f32 fall = -actor.gravity;
    if (fall <= 0.0f) {
        return false;
    }
    const bool rising = (state.leap == Leap::AntiAir) && (actor.velocity.y > 0.0f);
    f32 frames = rising ? std::max(actor.velocity.y / fall, 1.0f)
                        : FramesToFall(actor.velocity.y, fall, actor.world.pos.y - state.groundY);
    Vec3f landing = LeadSamus(player, frames, !rising);
    if (!rising) {
        const f32 gap = (state.leap == Leap::Hop) ? HOP_LANDING_GAP : 0.0f;
        std::optional<f32> height;
        for (const Vec3f& aim : { landing, player.actor.world.pos }) {
            landing = ShortOf(actor.world.pos, aim, gap);
            height = LandingHeight(tite, landing, state.groundY);
            if (height.has_value()) {
                break;
            }
        }
        if (!height.has_value()) {
            SetLeapSpeed(tite, 0.0f);
            return false;
        }
        frames = FramesToFall(actor.velocity.y, fall, actor.world.pos.y - *height);
    }
    Math_SmoothStepToS(&actor.world.rot.y, Actor_WorldYawTowardPoint(&actor, &landing), 1, LEAP_STEER, 0);
    if (state.leap != Leap::Hop) {
        actor.shape.rot.y = actor.world.rot.y;
    }
    f32 maxSpeed = MAX_LUNGE_SPEED;
    if (state.leap == Leap::AntiAir) {
        maxSpeed = MAX_ANTI_AIR_SPEED;
    } else if (state.leap == Leap::Hop) {
        maxSpeed = state.fromWater ? MAX_HOP_SPEED * WATER_HOP_SCALE : MAX_HOP_SPEED;
    }
    const f32 speed = Actor_WorldDistXZToPoint(&actor, &landing) / frames;
    SetLeapSpeed(tite, std::min(speed, maxSpeed));
    return speed <= maxSpeed;
}

// Turns whatever it's doing into its lunge, launched to meet her in the air. It needs a safe landing under her.
// takingOff: it already jumped this frame, with its own sound.
[[nodiscard]] static bool TryAntiAir(EnTite& tite, TektiteState& state, Player& player, bool takingOff) {
    Actor& actor = tite.actor;
    const f32 distance = Actor_WorldDistXZToActor(&actor, &player.actor);
    f32 rise = player.actor.world.pos.y - state.groundY - ANTI_AIR_BODY_HEIGHT;
    if ((state.antiAirCooldown != 0) || (tite.flipState == TEKTITE_FLIPPED) || !IsAirborne(player) ||
        (distance > ANTI_AIR_MAX_DISTANCE) || (rise > ANTI_AIR_MAX_HEIGHT) || (rise < ANTI_AIR_MIN_HEIGHT) ||
        !LandingHeight(tite, player.actor.world.pos, state.groundY).has_value()) {
        return false;
    }
    // Aims at the height she'll be at when it gets there, from her vertical speed.
    const f32 reachFrames = sqrtf(2.0f * std::max(rise, 0.0f) / TEKTITE_GRAVITY);
    rise += player.actor.velocity.y * reachFrames + 0.5f * player.actor.gravity * SQ(reachFrames);
    const f32 launchSpeed = std::clamp(sqrtf(2.0f * TEKTITE_GRAVITY * std::max(rise, 0.0f)), MIN_ANTI_AIR_LAUNCH_SPEED,
                                       MAX_ANTI_AIR_LAUNCH_SPEED);
    const f32 apexFrames = launchSpeed / TEKTITE_GRAVITY;
    Vec3f target = LeadSamus(player, apexFrames, false);

    const bool onWater = IsBlue(tite) && (actor.bgCheckFlags & BGCHECKFLAG_WATER);
    EnTite_SetupAttack(&tite);
    tite.actionVar1 = TEKTITE_MID_LUNGE;
    tite.actionVar2 = 0;
    Animation_PlayOnce(&tite.skelAnime, reinterpret_cast<AnimationHeader*>(const_cast<char*>(object_tite_Anim_0004F8)));
    if (onWater) {
        actor.world.pos.y += actor.yDistToWater;
        Audio_PlayActorSound2(&actor, NA_SE_EN_TEKU_JUMP_WATER);
    } else if (!takingOff) {
        Audio_PlayActorSound2(&actor, NA_SE_EN_STAL_JUMP);
    }
    actor.shape.rot.y = actor.world.rot.y = Actor_WorldYawTowardPoint(&actor, &target);
    actor.velocity.y = launchSpeed;
    actor.gravity = -TEKTITE_GRAVITY;
    actor.speedXZ = std::min(Actor_WorldDistXZToPoint(&actor, &target) / apexFrames, MAX_ANTI_AIR_SPEED);
    actor.flags |= ACTOR_FLAG_SFX_FOR_PLAYER_BODY_HIT;
    tite.collider.base.atFlags &= ~AT_HIT;
    state.leap = Leap::AntiAir;
    state.antiAirCooldown = ANTI_AIR_COOLDOWN_FRAMES;
    return true;
}

[[nodiscard]] static bool CanLeapFromHere(const EnTite& tite) {
    if (!IsOnSurface(tite) || (tite.actor.velocity.y > 0.0f)) {
        return false;
    }
    const EnTiteActionFunc func = tite.actionFunc;
    return (func == EnTite_Idle) || (func == EnTite_TurnTowardPlayer) ||
           ((func == EnTite_Attack) &&
            ((tite.actionVar1 == TEKTITE_BEGIN_LUNGE) || (tite.actionVar1 == TEKTITE_LANDED)));
}

static void WrapFrame(SkelAnime& skelAnime) {
    if (skelAnime.animLength <= 0.0f) {
        return;
    }
    skelAnime.curFrame = fmodf(skelAnime.curFrame, skelAnime.animLength);
    if (skelAnime.curFrame < 0.0f) {
        skelAnime.curFrame += skelAnime.animLength;
    }
}

// Adds half again to the turn it just made toward her, never past facing her, and plays its legs to match.
static void TurnFaster(EnTite& tite, s16 previousYaw) {
    Actor& actor = tite.actor;
    const s16 toward = actor.yawTowardsPlayer;
    const s16 turned = static_cast<s16>(actor.world.rot.y - previousYaw);
    const s32 offBefore = std::abs(static_cast<s16>(toward - previousYaw));
    const s32 offAfter = std::abs(static_cast<s16>(toward - actor.world.rot.y));
    if ((turned == 0) || (offAfter >= offBefore)) {
        return;
    }
    const f32 extra = turned * (CHAIN_SCALE - 1.0f);
    actor.world.rot.y = (std::fabs(extra) >= offAfter) ? toward : static_cast<s16>(actor.world.rot.y + extra);
    actor.shape.rot.y = actor.world.rot.y;
    tite.skelAnime.curFrame += tite.skelAnime.playSpeed * (CHAIN_SCALE - 1.0f);
    WrapFrame(tite.skelAnime);
}

[[nodiscard]] static bool IsWater(f32 x, f32 z) {
    Vec3f probe = { x, 0.0f, z };
    WaterBox* water = nullptr;
    f32 surface = 0.0f;
    if (!WaterBox_GetSurface1(gPlayState, &gPlayState->colCtx, x, z, &surface, &water)) {
        return false;
    }
    probe.y = surface;
    CollisionPoly* poly = nullptr;
    s32 bgId = BGCHECK_SCENE;
    return BgCheck_EntityRaycastFloor3(&gPlayState->colCtx, &poly, &bgId, &probe) < surface;
}

// A blue one turning on the water glides the way it faces, faster the more it faces her, and stays on the water.
static void Skate(EnTite& tite) {
    Actor& actor = tite.actor;
    if (!IsBlue(tite) || !(actor.bgCheckFlags & BGCHECKFLAG_WATER) || (actor.xzDistToPlayer <= SKATE_STOP_DISTANCE)) {
        return;
    }
    const f32 speed =
        SKATE_SPEED * std::max(Math_CosS(static_cast<s16>(actor.world.rot.y - actor.yawTowardsPlayer)), 0.0f);
    if (speed <= 0.0f) {
        return;
    }
    Vec3f from = { actor.world.pos.x, actor.world.pos.y + SKATE_WALL_HEIGHT, actor.world.pos.z };
    Vec3f to = { from.x + Math_SinS(actor.world.rot.y) * speed, from.y, from.z + Math_CosS(actor.world.rot.y) * speed };
    Vec3f hit;
    CollisionPoly* poly = nullptr;
    s32 bgId = BGCHECK_SCENE;
    if (!IsWater(to.x, to.z) ||
        BgCheck_EntityLineTest1(&gPlayState->colCtx, &from, &to, &hit, &poly, true, false, false, true, &bgId)) {
        return;
    }
    actor.world.pos.x = to.x;
    actor.world.pos.z = to.z;
    tite.skelAnime.curFrame += speed * SKATE_FRAMES_PER_UNIT * ((tite.skelAnime.playSpeed < 0.0f) ? -1.0f : 1.0f);
    WrapFrame(tite.skelAnime);
}

static void UpdateTektite(void* actorPtr) {
    EnTite& tite = *static_cast<EnTite*>(actorPtr);
    Actor& actor = tite.actor;
    auto [it, created] = sStates.try_emplace(&actor);
    TektiteState& state = it->second;
    if (created) {
        state.groundY = actor.world.pos.y;
        state.previousYaw = actor.world.rot.y;
    }
    Player& player = *GET_PLAYER(gPlayState);
    if (!IsActive() || (actor.update == nullptr) || (actor.colChkInfo.health == 0) ||
        Player_InBlockingCsMode(gPlayState, &player)) {
        state.leap = Leap::None;
        state.previousFunc = tite.actionFunc;
        state.previousYaw = actor.world.rot.y;
        return;
    }
    DECR(state.antiAirCooldown);
    const EnTiteActionFunc func = tite.actionFunc;
    const bool started = func != state.previousFunc;
    const bool onSurface = IsOnSurface(tite);

    // A hop or lunge that just took off.
    if (state.wasOnSurface && !onSurface && (actor.velocity.y > 0.0f) && (state.leap == Leap::None)) {
        if (func == EnTite_MoveTowardPlayer) {
            state.leap = Leap::Hop;
        } else if ((func == EnTite_Attack) && (tite.actionVar1 == TEKTITE_MID_LUNGE)) {
            state.leap = Leap::Lunge;
        }
        if (state.leap != Leap::None) {
            state.fromWater = state.groundOnWater;
            // A travel hop that lands in lunging range of her is its last, so it lunges next instead of hopping on.
            if (!TryAntiAir(tite, state, player, true) && SteerLeap(tite, state, player) && (state.leap == Leap::Hop)) {
                tite.actionVar2 = 0;
            }
        }
    } else if (((state.leap == Leap::Hop) && (func == EnTite_MoveTowardPlayer)) ||
               ((state.leap != Leap::None) && (func == EnTite_Attack) && (tite.actionVar1 == TEKTITE_MID_LUNGE))) {
        (void)SteerLeap(tite, state, player);
    } else {
        state.leap = Leap::None;
        if (CanLeapFromHere(tite) && (Rand_ZeroOne() < ANTI_AIR_CHANCE)) {
            (void)TryAntiAir(tite, state, player, false);
        }
    }

    if (tite.actionFunc == EnTite_Idle) {
        if (started) {
            tite.actionVar1 = static_cast<s16>(tite.actionVar1 / CHAIN_SCALE);
        }
    } else if (tite.actionFunc == EnTite_Attack) {
        if ((tite.actionVar1 == TEKTITE_BEGIN_LUNGE) || (tite.actionVar1 == TEKTITE_LANDED)) {
            tite.skelAnime.playSpeed = CHAIN_SCALE;
        }
    } else if (tite.actionFunc == EnTite_TurnTowardPlayer) {
        if (!started) {
            TurnFaster(tite, state.previousYaw);
        }
        Skate(tite);
    }

    if (IsOnSurface(tite) && (actor.velocity.y <= 0.0f)) {
        state.groundY = actor.world.pos.y;
        state.groundOnWater = IsBlue(tite) && (actor.bgCheckFlags & BGCHECKFLAG_WATER);
        state.wasOnSurface = true;
    } else {
        state.wasOnSurface = false;
    }
    state.previousFunc = tite.actionFunc;
    state.previousYaw = actor.world.rot.y;
}

static void RegisterSamusTektite() {
    const bool active = IsActive();
    sStates.clear();
    COND_ID_HOOK(OnActorUpdate, ACTOR_EN_TITE, active, UpdateTektite);
    COND_ID_HOOK(OnActorDestroy, ACTOR_EN_TITE, active,
                 [](void* actor) { sStates.erase(static_cast<const Actor*>(actor)); });
    COND_HOOK(OnSceneInit, active, [](int16_t) { sStates.clear(); });
}

static RegisterShipInitFunc initFunc(RegisterSamusTektite,
                                     { CVAR_PLAYABLE_SAMUS_NAME, CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_NAME });
