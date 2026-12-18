#include <algorithm>
#include <cmath>
#include <optional>
#include <utility>

#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/MorphBall.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/MorphBallActor.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusReDead.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusAbilities.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusBombs.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusDinsFire.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusParry.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ShipInit.hpp"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "variables.h"
extern PlayState* gPlayState;
void func_80853080(Player* thisx, PlayState* play);
s32 Player_ActionHandler_2(Player* thisx, PlayState* play);
void Player_UseItem(PlayState* play, Player* thisx, s32 item);
}

static constexpr u8 MORPH_FRAMES = 5;
static constexpr u8 UNMORPH_FRAMES = 5;
static constexpr f32 STICK_MAX = 60.0f;
static constexpr f32 BALL_MAX_SPEED = 9.0f;
static constexpr f32 BALL_SPEED_CAP = 14.0f;
static constexpr f32 BALL_GROUND_ACCEL = 0.8f;
static constexpr f32 BALL_AIR_ACCEL = 0.8f;
static constexpr s16 BALL_AIR_TURN_STEP = 0x0C00;
static constexpr f32 BALL_COAST_DRAG = 0.97f;
static constexpr f32 BALL_COAST_DECEL = 0.12f;
static constexpr f32 BALL_SLOPE_ACCEL = 1.2f;
static constexpr f32 BALL_MIN_SLOPE = 0.25f;
static constexpr f32 BALL_WALL_RESTITUTION = 0.4f;
// Slower hits slide along the wall instead of bouncing off it again every frame.
static constexpr f32 BALL_WALL_BOUNCE_MIN_SPEED = 4.0f;
static constexpr f32 BALL_BOUNCE_MIN_SPEED = 6.0f;
static constexpr f32 BALL_BOUNCE_RESTITUTION = 0.35f;
static constexpr f32 BALL_GRAVITY = -1.0f;
static constexpr f32 BALL_MIN_VELOCITY_Y = -20.0f;
static constexpr f32 BALL_AIR_SPIN_DECAY = 0.99f;
static constexpr f32 BALL_MAX_ROLL_STEP = 50.0f;
static constexpr f32 BALL_STEEP_CARRY_FLAT = 0.3f;
// How much of the way to upright the band turns per unit rolled.
static constexpr f32 BALL_STABILIZE_PER_UNIT = 0.004f;
static constexpr f32 BALL_FACING_MIN_SPEED = 1.0f;
static constexpr s16 BALL_FACING_STEP = 0x1800;
static constexpr f32 BALL_BOMB_JUMP_VELOCITY = 9.5f;
// About 40 units high, under her standing jump's 50.
static constexpr f32 BALL_SPRING_JUMP_VELOCITY = 9.0f;
// Far enough behind a wall that its one-sided collision no longer pushes the ball back.
static constexpr f32 CRAWLSPACE_PASS_DEPTH = 8.0f;
// How long a new area has to let Samus roll on, such as the walk in through an entrance, before she stays standing.
static constexpr u8 RESUME_WINDOW_FRAMES = 90;

static constexpr u32 FORCE_UNMORPH_STATE1 = PLAYER_STATE1_TALKING | PLAYER_STATE1_DEAD | PLAYER_STATE1_GETTING_ITEM |
                                            PLAYER_STATE1_ON_HORSE | PLAYER_STATE1_IN_WATER | PLAYER_STATE1_IN_ITEM_CS |
                                            PLAYER_STATE1_IN_CUTSCENE;
static constexpr u32 FORCE_UNMORPH_STATE2 = PLAYER_STATE2_GRABBED_BY_ENEMY | PLAYER_STATE2_FROZEN;
static constexpr u32 MORPH_BLOCKING_STATE1 =
    FORCE_UNMORPH_STATE1 | PLAYER_STATE1_LOADING | PLAYER_STATE1_HOOKSHOT_FALLING | PLAYER_STATE1_INPUT_DISABLED |
    PLAYER_STATE1_READY_TO_FIRE | PLAYER_STATE1_CARRYING_ACTOR | PLAYER_STATE1_HANGING_OFF_LEDGE |
    PLAYER_STATE1_CLIMBING_LEDGE | PLAYER_STATE1_FIRST_PERSON | PLAYER_STATE1_CLIMBING_LADDER |
    PLAYER_STATE1_USING_BOOMERANG | PLAYER_STATE1_DAMAGED | PLAYER_STATE1_FLOOR_DISABLED;
static constexpr u32 MORPH_BLOCKING_STATE2 =
    FORCE_UNMORPH_STATE2 | PLAYER_STATE2_CRAWLING | PLAYER_STATE2_OCARINA_PLAYING | PLAYER_STATE2_DIVING;

struct Quaternion {
    f32 w;
    f32 x;
    f32 y;
    f32 z;
};

static MorphBallView sView;
static u8 sPhaseTimer = 0;
static Vec3f sVelocity = { 0.0f, 0.0f, 0.0f };
static f32 sAppliedSpeed = 0.0f;
static Vec3f sLastCarry = { 0.0f, 0.0f, 0.0f };
static s16 sAppliedYaw = 0;
static f32 sImpactVelocityY = 0.0f;
static bool sWasGrounded = true;
static s32 sGroundFloorProperty = 0;
static Vec3f sPrevPos = { 0.0f, 0.0f, 0.0f };
static Vec3f sSpinAxis = { 1.0f, 0.0f, 0.0f };
static f32 sSpinAngle = 0.0f;
static Quaternion sOrientation = { 1.0f, 0.0f, 0.0f, 0.0f };
static ActorShadowFunc sSavedShadowDraw = nullptr;
// Frames left to roll back into the ball after a loading zone, once Samus is free to; 0 when there's nothing to resume.
static u8 sResumeFrames = 0;
static std::optional<Vec3f> sHoldAt;
static bool sGripped = false;
// The Plasma Lasso, once caught, or a weapon held ready (the grapple, the bow) stays in her hand and blocks the ball,
// so the morph button puts it away and the ball starts once it's gone, within this many frames.
static constexpr u8 PUT_AWAY_FRAMES = 15;
static u8 sMorphAfterPutAwayFrames = 0;

[[nodiscard]] static bool HoldsLasso(const Player& player) {
    return (player.heldItemAction == PLAYER_IA_BOOMERANG) && (player.stateFlags1 & PLAYER_STATE1_USING_BOOMERANG) &&
           !(player.stateFlags1 & PLAYER_STATE1_BOOMERANG_THROWN);
}

// The grapple stays out in her hand after a shot, its hook kept as her held actor.
[[nodiscard]] static bool HoldsItemToPutAway(Player& player) {
    return HoldsLasso(player) || (player.stateFlags1 & PLAYER_STATE1_READY_TO_FIRE) || Player_HoldsHookshot(&player) ||
           ((player.heldActor != nullptr) && (player.heldActor->id == ACTOR_EN_ARROW));
}
static f32 sSavedShadowScale = 0.0f;

bool MorphBall_IsActive() {
    return sView.phase != MorphBallPhase::Off;
}

void MorphBall_HoldAt(const Vec3f& center) {
    sHoldAt = center;
}

void MorphBall_GripAt(const Vec3f& center) {
    sHoldAt = center;
    sGripped = true;
}

const MorphBallView& MorphBall_GetView() {
    return sView;
}

[[nodiscard]] static Quaternion Quaternion_Multiply(const Quaternion& a, const Quaternion& b) {
    return { a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z, a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
             a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x, a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w };
}

[[nodiscard]] static Quaternion Quaternion_FromAxisAngle(const Vec3f& axis, f32 angle) {
    const f32 s = sinf(angle * 0.5f);
    return { cosf(angle * 0.5f), axis.x * s, axis.y * s, axis.z * s };
}

static void Quaternion_Normalize(Quaternion& q) {
    const f32 length = sqrtf(q.w * q.w + q.x * q.x + q.y * q.y + q.z * q.z);
    if (length > 0.0f) {
        q.w /= length;
        q.x /= length;
        q.y /= length;
        q.z /= length;
    }
}

// Where the ball's X axis, the one through its band, points.
[[nodiscard]] static Vec3f Quaternion_BandAxis(const Quaternion& q) {
    return { 1.0f - 2.0f * (q.y * q.y + q.z * q.z), 2.0f * (q.x * q.y + q.w * q.z), 2.0f * (q.x * q.z - q.w * q.y) };
}

[[nodiscard]] static Vec3f Quaternion_UpAxis(const Quaternion& q) {
    return { 2.0f * (q.x * q.y - q.w * q.z), 1.0f - 2.0f * (q.x * q.x + q.z * q.z), 2.0f * (q.y * q.z + q.w * q.x) };
}

// The orientation as Y, Z and X angles: frame interpolation blends angles smoothly, while blending two matrices a
// fast roll apart shrinks the ball between frames.
static void SetViewAngles(const Quaternion& q) {
    const Vec3f band = Quaternion_BandAxis(q);
    const Vec3f up = Quaternion_UpAxis(q);
    const f32 yaw = atan2f(-band.z, band.x);
    const f32 tilt = asinf(std::clamp(band.y, -1.0f, 1.0f));
    const f32 upX = up.x * cosf(yaw) - up.z * sinf(yaw);
    const f32 upZ = up.x * sinf(yaw) + up.z * cosf(yaw);
    sView.yaw = yaw;
    sView.tilt = tilt;
    sView.roll = atan2f(upZ, up.y * cosf(tilt) - upX * sinf(tilt));
}

[[nodiscard]] static f32 HorizontalSpeed(const Vec3f& v) {
    return sqrtf(v.x * v.x + v.z * v.z);
}

[[nodiscard]] static bool IsGrounded(const Player& player) {
    return player.actor.bgCheckFlags & BGCHECKFLAG_GROUND;
}

// Held in an enemy's grip, she can still curl up into the ball.
[[nodiscard]] static bool CanMorph(const Player& player, PlayState* play, bool gripped) {
    const u32 blockingState2 =
        gripped ? (MORPH_BLOCKING_STATE2 & ~PLAYER_STATE2_GRABBED_BY_ENEMY) : MORPH_BLOCKING_STATE2;
    return SamusAbilities_IsOn(SamusAbility::MorphBall) && (gripped || IsGrounded(player)) &&
           !(player.stateFlags1 & MORPH_BLOCKING_STATE1) && !(player.stateFlags2 & blockingState2) &&
           (player.csAction == 0) && (player.unk_6AD == 0) && (player.meleeWeaponState == 0) &&
           (player.heldActor == nullptr) && (play->msgCtx.msgMode == MSGMODE_NONE) && !Player_InCsMode(play) &&
           !SamusParry_IsActive() && !SamusDinsFire_IsActive();
}

[[nodiscard]] static bool MustUnmorph(const Player& player, PlayState* play, bool gripped) {
    const u32 forceState2 = gripped ? (FORCE_UNMORPH_STATE2 & ~PLAYER_STATE2_GRABBED_BY_ENEMY) : FORCE_UNMORPH_STATE2;
    return (player.stateFlags1 & FORCE_UNMORPH_STATE1) || (player.stateFlags2 & forceState2) ||
           (player.csAction != 0) || (play->msgCtx.msgMode != MSGMODE_NONE) || (gSaveContext.health <= 0);
}

[[nodiscard]] static bool HasRoomToStand(Player& player, PlayState* play) {
    Vec3f pos = player.actor.world.pos;
    CollisionPoly* poly;
    s32 bgId;
    f32 ceilingY;

    return !BgCheck_EntityCheckCeiling(&play->colCtx, &ceilingY, &pos, player.ageProperties->ceilingCheckHeight, &poly,
                                       &bgId, &player.actor);
}

static void UpdateView(const Player& player) {
    sView.center = player.actor.world.pos;
    sView.center.y += MORPH_BALL_RADIUS;
    sView.velocity = sVelocity;
    SetViewAngles(sOrientation);
    switch (sView.phase) {
        case MorphBallPhase::Morphing:
            sView.transition = static_cast<f32>(sPhaseTimer) / MORPH_FRAMES;
            break;
        case MorphBallPhase::Unmorphing:
            sView.transition = static_cast<f32>(sPhaseTimer) / UNMORPH_FRAMES;
            break;
        default:
            sView.transition = 0.0f;
            break;
    }
}

// The skeleton isn't drawn, so its body parts are pinned to the ball for the collider, targeting and effects.
static void PinPlayerToBall(Player& player) {
    const Vec3f& pos = player.actor.world.pos;

    for (Vec3f& part : player.bodyPartsPos) {
        part = sView.center;
    }
    player.bodyPartsPos[PLAYER_BODYPART_L_FOOT].y = pos.y;
    player.bodyPartsPos[PLAYER_BODYPART_R_FOOT].y = pos.y;
    player.bodyPartsPos[PLAYER_BODYPART_HEAD].y = pos.y + 2.0f * MORPH_BALL_RADIUS - 10.0f;
    player.actor.focus.pos = sView.center;

    player.stateFlags2 |= PLAYER_STATE2_DISABLE_DRAW;
    // Keeps the vanilla fall handler from switching to its own falling action while the ball is airborne.
    player.stateFlags3 |= PLAYER_STATE3_MIDAIR;
    player.actor.gravity = BALL_GRAVITY;
    player.actor.minVelocityY = BALL_MIN_VELOCITY_Y;
}

static void ApplyVelocity(Player& player) {
    const f32 speed = HorizontalSpeed(sVelocity);

    if (speed > 0.01f) {
        player.linearVelocity = speed;
        player.yaw = Math_Atan2S(sVelocity.z, sVelocity.x);
    } else {
        player.linearVelocity = 0.0f;
    }
    if (speed > BALL_FACING_MIN_SPEED) {
        Math_ScaledStepToS(&player.actor.shape.rot.y, player.yaw, BALL_FACING_STEP);
    }

    sAppliedSpeed = player.linearVelocity;
    sAppliedYaw = player.yaw;
}

// Like Metroid Prime's ball, rolling slowly turns the band upright and in line with the way the ball rolls.
static void StabilizeBand(const Vec3f& rollAxis, f32 distance) {
    const Vec3f band = Quaternion_BandAxis(sOrientation);
    f32 dot = band.x * rollAxis.x + band.y * rollAxis.y + band.z * rollAxis.z;
    const f32 sign = (dot < 0.0f) ? -1.0f : 1.0f;
    const Vec3f target = { rollAxis.x * sign, rollAxis.y * sign, rollAxis.z * sign };
    dot *= sign;

    Vec3f turnAxis = { band.y * target.z - band.z * target.y, band.z * target.x - band.x * target.z,
                       band.x * target.y - band.y * target.x };
    const f32 length = sqrtf(turnAxis.x * turnAxis.x + turnAxis.y * turnAxis.y + turnAxis.z * turnAxis.z);
    if (length < 0.0001f) {
        return;
    }
    turnAxis = { turnAxis.x / length, turnAxis.y / length, turnAxis.z / length };
    const f32 angle = atan2f(length, dot) * std::min(distance * BALL_STABILIZE_PER_UNIT, 1.0f);
    sOrientation = Quaternion_Multiply(Quaternion_FromAxisAngle(turnAxis, angle), sOrientation);
    Quaternion_Normalize(sOrientation);
}

static void UpdateRoll(const Player& player, bool grounded) {
    const Vec3f& pos = player.actor.world.pos;
    const f32 dx = pos.x - sPrevPos.x;
    const f32 dz = pos.z - sPrevPos.z;
    const f32 distance = sqrtf(dx * dx + dz * dz);

    if (grounded) {
        if ((distance > 0.001f) && (distance < BALL_MAX_ROLL_STEP)) {
            sSpinAxis = { dz / distance, 0.0f, -dx / distance };
            sSpinAngle = distance / MORPH_BALL_RADIUS;
        } else {
            sSpinAngle = 0.0f;
        }
    } else {
        sSpinAngle *= BALL_AIR_SPIN_DECAY;
    }

    if (sSpinAngle > 0.0f) {
        sOrientation = Quaternion_Multiply(Quaternion_FromAxisAngle(sSpinAxis, sSpinAngle), sOrientation);
        Quaternion_Normalize(sOrientation);
        if (grounded) {
            StabilizeBand(sSpinAxis, distance);
        }
    }
    sPrevPos = pos;
}

// Crawlspace openings are closed by walls Link only crawls through, so the ball hops just behind them.
[[nodiscard]] static bool PassThroughCrawlspaceWall(Player& player, PlayState* play) {
    Actor& actor = player.actor;
    if (!(actor.bgCheckFlags & BGCHECKFLAG_WALL) || (actor.wallPoly == nullptr) ||
        !(SurfaceType_GetWallFlags(&play->colCtx, actor.wallPoly, actor.wallBgId) & WALL_FLAG_CRAWLSPACE)) {
        return false;
    }

    const CollisionPoly& wall = *actor.wallPoly;
    const f32 nx = COLPOLY_GET_NORMAL(wall.normal.x);
    const f32 ny = COLPOLY_GET_NORMAL(wall.normal.y);
    const f32 nz = COLPOLY_GET_NORMAL(wall.normal.z);
    const f32 normalXZ = sqrtf(nx * nx + nz * nz);
    if ((normalXZ < 0.01f) || (sVelocity.x * nx + sVelocity.z * nz >= 0.0f)) {
        return false;
    }

    const f32 planeDist = Math3D_DistPlaneToPos(nx, ny, nz, wall.dist, &actor.world.pos);
    const f32 step = (planeDist + CRAWLSPACE_PASS_DEPTH) / (normalXZ * normalXZ);
    actor.world.pos.x -= nx * step;
    actor.world.pos.z -= nz * step;
    actor.prevPos = actor.world.pos;
    sPrevPos = actor.world.pos;
    return true;
}

// In the air the ball turns toward the stick without losing speed, so a jump can change direction freely.
static void SteerInAir(f32 targetSpeed, s16 inputYaw) {
    f32 speed = HorizontalSpeed(sVelocity);
    s16 yaw = (speed > 0.01f) ? Math_Atan2S(sVelocity.z, sVelocity.x) : inputYaw;
    Math_ScaledStepToS(&yaw, inputYaw, BALL_AIR_TURN_STEP);
    if (speed < targetSpeed) {
        Math_StepToF(&speed, targetSpeed, BALL_AIR_ACCEL);
    }
    sVelocity.x = speed * Math_SinS(yaw);
    sVelocity.z = speed * Math_CosS(yaw);
}

// The ball skips the player's action handlers, so pickups that offer an item are taken here.
[[nodiscard]] static bool TakeOfferedItem(Player& player, PlayState* play) {
    if (player.getItemId <= GI_NONE) {
        return false;
    }
    Player_ActionHandler_2(&player, play);
    return player.stateFlags1 & PLAYER_STATE1_GETTING_ITEM;
}

static void UpdatePhysics(Player& player, PlayState* play, const Input& input) {
    Actor& actor = player.actor;
    const bool grounded = IsGrounded(player);

    // Something else changed the speed (damage knockback, a ledge stop), so take it over.
    if ((fabsf(player.linearVelocity - sAppliedSpeed) > 0.01f) || (player.yaw != sAppliedYaw)) {
        sVelocity = { player.linearVelocity * Math_SinS(player.yaw), 0.0f,
                      player.linearVelocity * Math_CosS(player.yaw) };
    }

    // Edges Link can't walk off stop the ball too.
    if (!grounded && sWasGrounded && (sGroundFloorProperty == FLOOR_PROPERTY_7)) {
        actor.world.pos.x = actor.prevPos.x;
        actor.world.pos.z = actor.prevPos.z;
        actor.velocity.y = 0.0f;
        sVelocity = { 0.0f, 0.0f, 0.0f };
    }

    const bool passedCrawlspace = PassThroughCrawlspaceWall(player, play);

    if ((actor.bgCheckFlags & BGCHECKFLAG_GROUND_TOUCH) && (sImpactVelocityY < -BALL_BOUNCE_MIN_SPEED)) {
        actor.velocity.y = -sImpactVelocityY * BALL_BOUNCE_RESTITUTION;
        Player_PlaySfx(&player.actor, NA_SE_EV_BOMB_BOUND);
    }

    if (SamusBombs_ConsumeBombJump(play, sView.center)) {
        actor.velocity.y = BALL_BOMB_JUMP_VELOCITY;
    }

    // Spring ball: A hops the ball off the ground.
    if (grounded && (sView.phase == MorphBallPhase::Rolling) && SamusAbilities_IsOn(SamusAbility::SpringBall) &&
        CHECK_BTN_ALL(input.press.button, BTN_A) && (play->msgCtx.msgMode == MSGMODE_NONE)) {
        actor.velocity.y = BALL_SPRING_JUMP_VELOCITY;
        Player_PlaySfx(&player.actor, NA_SE_PL_JUMP);
    }

    if ((actor.bgCheckFlags & BGCHECKFLAG_WALL) && !passedCrawlspace) {
        const f32 normalX = Math_SinS(actor.wallYaw);
        const f32 normalZ = Math_CosS(actor.wallYaw);
        const f32 into = sVelocity.x * normalX + sVelocity.z * normalZ;
        if (into < 0.0f) {
            const f32 restitution = (into < -BALL_WALL_BOUNCE_MIN_SPEED) ? BALL_WALL_RESTITUTION : 0.0f;
            sVelocity.x -= (1.0f + restitution) * into * normalX;
            sVelocity.z -= (1.0f + restitution) * into * normalZ;
        }
    }

    f32 stickMagnitude;
    s16 stickAngle;
    func_80077D10(&stickMagnitude, &stickAngle, const_cast<Input*>(&input));

    if (stickMagnitude > 0.0f) {
        const s16 inputYaw = Camera_GetInputDirYaw(GET_ACTIVE_CAM(play)) + stickAngle;
        const f32 targetSpeed =
            BALL_MAX_SPEED * SamusReDead_BallSpeedScale() * std::min(stickMagnitude / STICK_MAX, 1.0f);
        if (grounded) {
            f32 deltaX = targetSpeed * Math_SinS(inputYaw) - sVelocity.x;
            f32 deltaZ = targetSpeed * Math_CosS(inputYaw) - sVelocity.z;
            const f32 delta = sqrtf(deltaX * deltaX + deltaZ * deltaZ);
            if (delta > BALL_GROUND_ACCEL) {
                deltaX *= BALL_GROUND_ACCEL / delta;
                deltaZ *= BALL_GROUND_ACCEL / delta;
            }
            sVelocity.x += deltaX;
            sVelocity.z += deltaZ;
        } else {
            SteerInAir(targetSpeed, inputYaw);
        }
    } else if (grounded) {
        const f32 speed = HorizontalSpeed(sVelocity);
        const f32 coastSpeed = std::max(speed * BALL_COAST_DRAG - BALL_COAST_DECEL, 0.0f);
        if (speed > 0.0f) {
            sVelocity.x *= coastSpeed / speed;
            sVelocity.z *= coastSpeed / speed;
        }
    }

    if (grounded && (actor.floorPoly != nullptr)) {
        const f32 slopeX = COLPOLY_GET_NORMAL(actor.floorPoly->normal.x);
        const f32 slopeZ = COLPOLY_GET_NORMAL(actor.floorPoly->normal.z);
        if (sqrtf(slopeX * slopeX + slopeZ * slopeZ) > BALL_MIN_SLOPE) {
            sVelocity.x += slopeX * BALL_SLOPE_ACCEL;
            sVelocity.z += slopeZ * BALL_SLOPE_ACCEL;
        }
    }

    const f32 speed = HorizontalSpeed(sVelocity);
    const f32 speedCap = BALL_SPEED_CAP * SamusReDead_BallSpeedScale();
    if (speed > speedCap) {
        sVelocity.x *= speedCap / speed;
        sVelocity.z *= speedCap / speed;
    }

    ApplyVelocity(player);
    UpdateRoll(player, grounded);

    sImpactVelocityY = actor.velocity.y + actor.gravity;
    sWasGrounded = grounded;
    if (grounded) {
        sGroundFloorProperty = player.floorProperty;
    }
}

// Carried along a path, as when something swallows it, it rolls the way it's carried, up and down as well as across.
// Too steep to tell which way it rolls across, it keeps turning about the same axis, the other way if it turns back.
static void RollAlongPath(const Vec3f& pos) {
    const Vec3f move = { pos.x - sPrevPos.x, pos.y - sPrevPos.y, pos.z - sPrevPos.z };
    const f32 distance = sqrtf(move.x * move.x + move.y * move.y + move.z * move.z);
    sPrevPos = pos;
    if ((distance < 0.001f) || (distance >= BALL_MAX_ROLL_STEP)) {
        sSpinAngle = 0.0f;
        return;
    }
    const f32 flat = sqrtf(move.x * move.x + move.z * move.z);
    if (flat > BALL_STEEP_CARRY_FLAT * distance) {
        sSpinAxis = { move.z / flat, 0.0f, -move.x / flat };
    } else if ((move.x * sLastCarry.x + move.y * sLastCarry.y + move.z * sLastCarry.z) < 0.0f) {
        sSpinAxis = { -sSpinAxis.x, -sSpinAxis.y, -sSpinAxis.z };
    }
    sLastCarry = move;
    sSpinAngle = distance / MORPH_BALL_RADIUS;
    sOrientation = Quaternion_Multiply(Quaternion_FromAxisAngle(sSpinAxis, sSpinAngle), sOrientation);
    Quaternion_Normalize(sOrientation);
}

static void HoldInPlace(Player& player, PlayState* play, const Vec3f& center) {
    player.actor.world.pos = { center.x, center.y - MORPH_BALL_RADIUS, center.z };
    RollAlongPath(player.actor.world.pos);
    player.actor.velocity = { 0.0f, 0.0f, 0.0f };
    player.linearVelocity = 0.0f;
    sVelocity = { 0.0f, 0.0f, 0.0f };
    sAppliedSpeed = 0.0f;
    sAppliedYaw = player.yaw;
    sImpactVelocityY = 0.0f;
    (void)SamusBombs_ConsumeBombJump(play, sView.center);
}

static void EnsureBallActor(const Player& player, PlayState* play) {
    if (Actor_Find(&play->actorCtx, MorphBallActor_GetActorId(), ACTORCAT_ITEMACTION) == nullptr) {
        Actor_Spawn(&play->actorCtx, play, MorphBallActor_GetActorId(), player.actor.world.pos.x,
                    player.actor.world.pos.y, player.actor.world.pos.z, 0, 0, 0, 0);
    }
}

static void StartMorph(Player& player, PlayState* play, bool silent) {
    sView.phase = MorphBallPhase::Morphing;
    sPhaseTimer = 0;
    sVelocity = { player.linearVelocity * Math_SinS(player.yaw), 0.0f, player.linearVelocity * Math_CosS(player.yaw) };
    sAppliedSpeed = player.linearVelocity;
    sAppliedYaw = player.yaw;
    sImpactVelocityY = 0.0f;
    sWasGrounded = true;
    sGroundFloorProperty = player.floorProperty;
    sPrevPos = player.actor.world.pos;
    sSpinAngle = 0.0f;
    sOrientation =
        Quaternion_FromAxisAngle({ 0.0f, 1.0f, 0.0f }, static_cast<f32>(BINANG_TO_RAD(player.actor.shape.rot.y)));

    sSavedShadowDraw = player.actor.shape.shadowDraw;
    sSavedShadowScale = player.actor.shape.shadowScale;
    // The ball actor draws the shadow, under the ball rather than wherever the hidden player's floor is.
    player.actor.shape.shadowDraw = nullptr;

    EnsureBallActor(player, play);
    if (!silent) {
        Player_PlaySfx(&player.actor, NA_SE_PL_CHANGE_ARMS);
        Player_PlaySfx(&player.actor, NA_SE_IT_SWORD_REFLECT_MG);
    }
}

// Arriving through an entrance, the player walks in as a cutscene; a ball that left the last area rolls in instead,
// from the first frame. A real cutscene, the water or a horse leave her standing.
[[nodiscard]] static bool CanRollIn(const Player& player, PlayState* play) {
    constexpr u32 blocking = (FORCE_UNMORPH_STATE1 & ~PLAYER_STATE1_IN_CUTSCENE) | PLAYER_STATE1_LOADING;
    return SamusAbilities_IsOn(SamusAbility::MorphBall) && !(player.stateFlags1 & blocking) &&
           !(player.stateFlags2 & FORCE_UNMORPH_STATE2) && (player.csAction == 0) &&
           (play->csCtx.state == CS_STATE_IDLE) && (play->msgCtx.msgMode == MSGMODE_NONE) && (gSaveContext.health > 0);
}

static void StartUnmorph(Player& player) {
    sView.phase = MorphBallPhase::Unmorphing;
    sPhaseTimer = 0;
    Player_PlaySfx(&player.actor, NA_SE_PL_CHANGE_ARMS);
}

static void EndMorphBall(Player& player, PlayState* play, bool standUp) {
    sView.phase = MorphBallPhase::Off;
    player.stateFlags2 &= ~PLAYER_STATE2_DISABLE_DRAW;
    player.stateFlags3 &= ~PLAYER_STATE3_MIDAIR;
    if (sSavedShadowDraw != nullptr) {
        player.actor.shape.shadowDraw = sSavedShadowDraw;
        player.actor.shape.shadowScale = sSavedShadowScale;
        sSavedShadowDraw = nullptr;
    }

    // She stands up still moving the way the ball rolled, and the idle action slows her down, or she runs on.
    if (standUp) {
        const f32 speed = player.linearVelocity;
        if (speed > BALL_FACING_MIN_SPEED) {
            player.actor.shape.rot.y = player.yaw;
        }
        func_80853080(&player, play);
        player.linearVelocity = speed;
        Player_PlaySfx(&player.actor, NA_SE_IT_SWORD_REFLECT_MG);
    }
}

static void UpdateMorphBall(va_list args, bool* should) {
    Player& player = *va_arg(args, Player*);
    const Input& input = *va_arg(args, Input*);
    PlayState* play = gPlayState;

    if (player.actor.id != ACTOR_PLAYER) {
        return;
    }
    const std::optional<Vec3f> holdAt = std::exchange(sHoldAt, std::nullopt);
    const bool gripped = std::exchange(sGripped, false) && holdAt.has_value();

    if (!PlayableSamus_UsesSamusSkeleton(player.skelAnime)) {
        if (MorphBall_IsActive()) {
            EndMorphBall(player, play, false);
        }
        return;
    }

    const bool togglePressed = CHECK_BTN_ALL(input.press.button, BTN_DDOWN);

    if (!MorphBall_IsActive()) {
        if ((sResumeFrames > 0) && CanRollIn(player, play)) {
            sResumeFrames = 0;
            player.stateFlags1 &= ~PLAYER_STATE1_IN_CUTSCENE;
            StartMorph(player, play, true);
            sView.phase = MorphBallPhase::Rolling;
        } else {
            if (sResumeFrames > 0) {
                sResumeFrames--;
            }
            if (togglePressed && HoldsItemToPutAway(player)) {
                Player_UseItem(play, &player, ITEM_NONE);
                sMorphAfterPutAwayFrames = PUT_AWAY_FRAMES;
            }
            const bool wantsMorph = togglePressed || (sMorphAfterPutAwayFrames > 0);
            DECR(sMorphAfterPutAwayFrames);
            if (!wantsMorph || !CanMorph(player, play, gripped)) {
                return;
            }
            sMorphAfterPutAwayFrames = 0;
            StartMorph(player, play, false);
        }
    } else if (MustUnmorph(player, play, gripped) && !(player.stateFlags1 & PLAYER_STATE1_LOADING)) {
        // Taking a loading zone counts as a cutscene; the ball rolls on through it into the next area.
        EndMorphBall(player, play, false);
        return;
    }

    *should = false;

    switch (sView.phase) {
        case MorphBallPhase::Morphing:
            if (++sPhaseTimer >= MORPH_FRAMES) {
                sView.phase = MorphBallPhase::Rolling;
            }
            break;
        case MorphBallPhase::Rolling:
            if (TakeOfferedItem(player, play)) {
                EndMorphBall(player, play, false);
                return;
            }
            if (togglePressed && !holdAt.has_value()) {
                if (HasRoomToStand(player, play)) {
                    StartUnmorph(player);
                } else {
                    Sfx_PlaySfxCentered(NA_SE_SY_ERROR);
                }
            } else {
                SamusBombs_UpdateDropButton(player, play);
            }
            break;
        case MorphBallPhase::Unmorphing:
            if (++sPhaseTimer >= UNMORPH_FRAMES) {
                UpdatePhysics(player, play, input);
                EndMorphBall(player, play, true);
                UpdateView(player);
                return;
            }
            break;
        default:
            break;
    }

    const bool held = holdAt.has_value() && ((sView.phase == MorphBallPhase::Rolling) ||
                                             (gripped && (sView.phase == MorphBallPhase::Morphing)));
    if (held) {
        HoldInPlace(player, play, *holdAt);
    } else {
        UpdatePhysics(player, play, input);
    }
    UpdateView(player);
    sView.lowCeiling = !HasRoomToStand(player, play);
    PinPlayerToBall(player);
    if (held) {
        player.actor.gravity = 0.0f;
    }
    EnsureBallActor(player, play);
}

static void UseCrawlCollision(bool* should) {
    if (MorphBall_IsActive()) {
        *should = true;
    }
}

// A new area starts Samus standing; if she left the last one rolling, she rolls on here.
static void ResetMorphBall(void* actor) {
    sResumeFrames = (sView.phase == MorphBallPhase::Off) ? 0 : RESUME_WINDOW_FRAMES;
    sView.phase = MorphBallPhase::Off;
    sSavedShadowDraw = nullptr;
}

static void RegisterMorphBall() {
    if (MorphBall_IsActive() && (gPlayState != nullptr)) {
        EndMorphBall(*GET_PLAYER(gPlayState), gPlayState, true);
    }

    COND_VB_SHOULD(VB_EXECUTE_PLAYER_ACTION_FUNC, CVAR_PLAYABLE_SAMUS_VALUE, { UpdateMorphBall(args, should); });
    COND_VB_SHOULD(VB_PLAYER_USE_CRAWL_COLLISION, CVAR_PLAYABLE_SAMUS_VALUE, { UseCrawlCollision(should); });
    COND_ID_HOOK(OnActorInit, ACTOR_PLAYER, CVAR_PLAYABLE_SAMUS_VALUE, ResetMorphBall);
    COND_HOOK(OnLoadGame, CVAR_PLAYABLE_SAMUS_VALUE, [](int32_t) {
        sView.phase = MorphBallPhase::Off;
        sResumeFrames = 0;
    });
}

static RegisterShipInitFunc initFunc(RegisterMorphBall, { CVAR_PLAYABLE_SAMUS_NAME });
