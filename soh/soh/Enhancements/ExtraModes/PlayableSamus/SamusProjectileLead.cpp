#include <algorithm>
#include <array>
#include <cmath>
#include <unordered_set>

#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/MorphBall.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ShipInit.hpp"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "overlays/actors/ovl_En_Clear_Tag/z_en_clear_tag.h"
extern PlayState* gPlayState;
}

// Enemy projectiles fly faster and, when fired at Samus, turn and tilt at launch toward where her chest will be. No
// homing after.
// Speed: it moves by speedXZ along world.rot.y. Velocity: it moves by its own velocity.
enum class Launch : u8 { Speed, Velocity };

struct ProjectileRule {
    s16 actorId;
    s16 params; // -1 for any
    Launch launch;
    f32 speedScale;
    f32 maxLeadFrames; // 0 for no lead
    bool (*firedByShooter)(Actor& projectile);
};

static constexpr s16 ANY_PARAMS = -1;
static constexpr s16 OKUTA_ROCK_PARAMS = 0x10;
static constexpr s16 MAD_SCRUB_NUT_PARAMS = 0;
static constexpr s16 HINT_SCRUB_NUT_PARAMS = 1;
static constexpr s16 BUSINESS_SCRUB_NUT_PARAMS = 2;
static constexpr f32 LEAD_SPEED_SCALE = 1.5f;
// Rando shop and hint scrubs only shoot faster, so their nuts stay easy to send back.
static constexpr f32 SCRUB_SPEED_SCALE = 1.2f;
static constexpr f32 MAX_LEAD_FRAMES = 20.0f;
// It leads only a shot already fired within this angle of her, so fans keep their spread.
static constexpr s16 AIM_TOLERANCE = 0x2000;
static constexpr s32 LEAD_ITERATIONS = 3;
// A longer step than this is a warp or void-out, not movement.
static constexpr f32 MAX_STEP = 100.0f;
// The steepest a flat shot is tilted, as vertical speed per unit of its horizontal speed.
static constexpr f32 MAX_CLIMB_RATIO = 1.5f;
// Anubis's fireball leaves from its head; the Dinolfos breath (SamusLizalfos.cpp) is the other source.
static constexpr f32 ANUBIS_HEAD_RANGE = 150.0f;

[[nodiscard]] static bool FiredByAnubis(Actor& fireball) {
    return Actor_FindNearby(gPlayState, &fireball, ACTOR_EN_ANUBICE, ACTORCAT_ENEMY, ANUBIS_HEAD_RANGE) != nullptr;
}

static constexpr std::array<ProjectileRule, 9> RULES = { {
    { ACTOR_EN_OKUTA, OKUTA_ROCK_PARAMS, Launch::Speed, LEAD_SPEED_SCALE, MAX_LEAD_FRAMES, nullptr },
    { ACTOR_EN_NUTSBALL, MAD_SCRUB_NUT_PARAMS, Launch::Speed, LEAD_SPEED_SCALE, MAX_LEAD_FRAMES, nullptr },
    { ACTOR_EN_NUTSBALL, HINT_SCRUB_NUT_PARAMS, Launch::Speed, SCRUB_SPEED_SCALE, 0.0f, nullptr },
    { ACTOR_EN_NUTSBALL, BUSINESS_SCRUB_NUT_PARAMS, Launch::Speed, SCRUB_SPEED_SCALE, 0.0f, nullptr },
    { ACTOR_EN_SKJNEEDLE, ANY_PARAMS, Launch::Speed, LEAD_SPEED_SCALE, MAX_LEAD_FRAMES, nullptr },
    { ACTOR_EN_ANUBICE_FIRE, ANY_PARAMS, Launch::Velocity, LEAD_SPEED_SCALE, MAX_LEAD_FRAMES, FiredByAnubis },
    { ACTOR_EN_CLEAR_TAG, CLEAR_TAG_LASER, Launch::Velocity, LEAD_SPEED_SCALE, MAX_LEAD_FRAMES, nullptr },
    { ACTOR_EN_YUKABYUN, ANY_PARAMS, Launch::Speed, LEAD_SPEED_SCALE, MAX_LEAD_FRAMES, nullptr },
    { ACTOR_EN_TUBO_TRAP, ANY_PARAMS, Launch::Speed, LEAD_SPEED_SCALE, MAX_LEAD_FRAMES, nullptr },
} };

static std::unordered_set<const Actor*> sLaunched;

[[nodiscard]] static bool IsActive() {
    return CVAR_PLAYABLE_SAMUS_VALUE && CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_VALUE;
}

[[nodiscard]] static const ProjectileRule* FindRule(const Actor& actor) {
    for (const ProjectileRule& rule : RULES) {
        if ((rule.actorId == actor.id) && ((rule.params == ANY_PARAMS) || (rule.params == actor.params))) {
            return &rule;
        }
    }
    return nullptr;
}

[[nodiscard]] static bool HasLaunched(const Actor& actor, Launch launch) {
    if (launch == Launch::Speed) {
        return actor.speedXZ > 0.0f;
    }
    return (actor.velocity.x != 0.0f) || (actor.velocity.z != 0.0f);
}

[[nodiscard]] static s16 YawTo(const Vec3f& from, f32 x, f32 z) {
    return RADF_TO_BINANG(Math_FAtan2F(x - from.x, z - from.z));
}

// Her chest, or the morph ball's center, above her feet.
[[nodiscard]] static f32 ChestHeight(const Player& player) {
    if (MorphBall_IsActive()) {
        return MorphBall_GetView().center.y - player.actor.world.pos.y;
    }
    return ((player.bodyPartsPos[PLAYER_BODYPART_WAIST].y + player.bodyPartsPos[PLAYER_BODYPART_COLLAR].y) * 0.5f) -
           player.actor.world.pos.y;
}

struct Aim {
    Vec3f target;
    f32 frames;
};

// Where her chest will be when a shot at this speed reaches her, at most maxLeadFrames ahead: her last step carried on,
// and in the air her fall too, never below her floor. Speed is horizontal, or along the whole path when alongPath.
[[nodiscard]] static Aim PredictSamus(const Vec3f& from, const Player& player, f32 speed, f32 maxLeadFrames,
                                      bool alongPath) {
    const Vec3f& pos = player.actor.world.pos;
    Vec3f step = { pos.x - player.actor.prevPos.x, pos.y - player.actor.prevPos.y, pos.z - player.actor.prevPos.z };
    if ((SQ(step.x) + SQ(step.y) + SQ(step.z)) > SQ(MAX_STEP)) {
        step = { 0.0f, 0.0f, 0.0f };
    }
    const bool airborne = !(player.actor.bgCheckFlags & BGCHECKFLAG_GROUND);
    const f32 chest = ChestHeight(player);
    Aim aim = { { pos.x, pos.y + chest, pos.z }, 0.0f };
    for (s32 i = 0; i < LEAD_ITERATIONS; i++) {
        const f32 lead = std::min(aim.frames, maxLeadFrames);
        f32 y = pos.y;
        if (airborne) {
            y = std::max(pos.y + (step.y * lead) + (0.5f * player.actor.gravity * SQ(lead)), player.actor.floorHeight);
        }
        aim.target = { pos.x + step.x * lead, y + chest, pos.z + step.z * lead };
        const f32 dx = aim.target.x - from.x;
        const f32 dy = aim.target.y - from.y;
        const f32 dz = aim.target.z - from.z;
        aim.frames = sqrtf(SQ(dx) + SQ(dz) + (alongPath ? SQ(dy) : 0.0f)) / speed;
    }
    return aim;
}

static void LaunchBySpeed(Actor& actor, const ProjectileRule& rule, const Player& player) {
    actor.speedXZ *= rule.speedScale;
    const Vec3f& from = actor.world.pos;
    const Vec3f& samus = player.actor.world.pos;
    const s16 yawToSamus = YawTo(from, samus.x, samus.z);
    if (ABS(static_cast<s16>(actor.world.rot.y - yawToSamus)) > AIM_TOLERANCE) {
        return;
    }
    const Aim aim = PredictSamus(from, player, actor.speedXZ, rule.maxLeadFrames, false);
    const s16 turn = static_cast<s16>(YawTo(from, aim.target.x, aim.target.z) - yawToSamus);
    actor.world.rot.y += turn;
    actor.shape.rot.y += turn;
    const f32 climb = (aim.target.y - from.y) / std::max(aim.frames, 1.0f);
    const f32 maxClimb = actor.speedXZ * MAX_CLIMB_RATIO;
    actor.velocity.y = std::clamp(climb, -maxClimb, maxClimb);
}

// Turns its velocity by the lead and tilts it straight at her chest there, at its scaled speed.
static void LaunchByVelocity(Actor& actor, const ProjectileRule& rule, const Player& player) {
    Vec3f& velocity = actor.velocity;
    const f32 speed = sqrtf(SQ(velocity.x) + SQ(velocity.y) + SQ(velocity.z)) * rule.speedScale;
    const Vec3f& from = actor.world.pos;
    const Vec3f& samus = player.actor.world.pos;
    const s16 yaw = RADF_TO_BINANG(Math_FAtan2F(velocity.x, velocity.z));
    const s16 yawToSamus = YawTo(from, samus.x, samus.z);
    if (ABS(static_cast<s16>(yaw - yawToSamus)) > AIM_TOLERANCE) {
        const f32 scale = speed / std::max(sqrtf(SQ(velocity.x) + SQ(velocity.y) + SQ(velocity.z)), 0.001f);
        velocity.x *= scale;
        velocity.y *= scale;
        velocity.z *= scale;
        return;
    }
    const Aim aim = PredictSamus(from, player, speed, rule.maxLeadFrames, true);
    const s16 turn = static_cast<s16>(YawTo(from, aim.target.x, aim.target.z) - yawToSamus);
    const s16 newYaw = static_cast<s16>(yaw + turn);
    const f32 horizontalRange = sqrtf(SQ(aim.target.x - from.x) + SQ(aim.target.z - from.z));
    const f32 pitch = Math_FAtan2F(aim.target.y - from.y, horizontalRange);
    const f32 horizontal = speed * cosf(pitch);
    velocity.x = Math_SinS(newYaw) * horizontal;
    velocity.y = speed * sinf(pitch);
    velocity.z = Math_CosS(newYaw) * horizontal;
    actor.shape.rot.y += turn;
    actor.shape.rot.x = static_cast<s16>(-RADF_TO_BINANG(pitch));
}

// Runs after its update, the first frame it moves; the spawning enemy has set its aim by then.
static void UpdateProjectile(void* actorPtr) {
    Actor& actor = *static_cast<Actor*>(actorPtr);
    const ProjectileRule* rule = FindRule(actor);
    if ((rule == nullptr) || (actor.update == nullptr) || sLaunched.contains(&actor) ||
        !HasLaunched(actor, rule->launch)) {
        return;
    }
    sLaunched.insert(&actor);
    if ((rule->firedByShooter != nullptr) && !rule->firedByShooter(actor)) {
        return;
    }
    const Player& player = *GET_PLAYER(gPlayState);
    if (rule->launch == Launch::Speed) {
        LaunchBySpeed(actor, *rule, player);
    } else {
        LaunchByVelocity(actor, *rule, player);
    }
}

static void RegisterSamusProjectileLead() {
    const bool active = IsActive();
    sLaunched.clear();
    COND_HOOK(OnActorUpdate, active, UpdateProjectile);
    COND_HOOK(OnActorDestroy, active, [](void* actor) { sLaunched.erase(static_cast<const Actor*>(actor)); });
    COND_HOOK(OnSceneInit, active, [](int16_t) { sLaunched.clear(); });
}

static RegisterShipInitFunc initFunc(RegisterSamusProjectileLead,
                                     { CVAR_PLAYABLE_SAMUS_NAME, CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_NAME });
