#include <cmath>
#include <cstdlib>
#include <optional>
#include <unordered_map>

#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusColliders.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusDamageRules.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ShipInit.hpp"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "overlays/actors/ovl_En_Bom/z_en_bom.h"
#include "overlays/actors/ovl_En_Dodongo/z_en_dodongo.h"
extern PlayState* gPlayState;
void EnDodongo_SetupBreatheFire(EnDodongo* dodongo);
void EnDodongo_SetupSwallowBomb(EnDodongo* dodongo);
}

// Its action states, from z_en_dodongo.c.
enum DodongoActionState : s32 {
    DODONGO_BREATHE_FIRE = 3,
    DODONGO_WALK = 8,
};

// Vanilla engages while she's within 400 of its home, and breathes fire from 100; it breathes from 1.5x as far.
static constexpr f32 ENGAGE_DISTANCE = 400.0f;
static constexpr f32 BREATH_TRIGGER_DISTANCE = 150.0f;
static constexpr s16 BREATH_TRIGGER_YAW = 0x1388;
static constexpr f32 BREATH_TRIGGER_HEIGHT = 60.0f;
// A second step of vanilla's walking turn, so it turns twice as fast.
static constexpr s16 EXTRA_TURN_STEP = 0x1F4;
// Its breath animation's fire frames, played slower so the sweep can be read.
static constexpr f32 FIRE_FIRST_FRAME = 29.0f;
static constexpr f32 FIRE_LAST_FRAME = 43.0f;
static constexpr f32 FIRE_PLAY_SPEED = 0.7f;
// It winds up aimed to one side of her, then sweeps the flame across her to the other.
static constexpr s16 SWEEP_HALF_ANGLE = 0x1C00;
static constexpr s16 AIM_TURN_STEP = 0x3E8;
static constexpr s16 SWEEP_DRIFT_STEP = 0x100;
static constexpr f32 MIN_SIDESTEP_SPEED = 1.0f;
static constexpr f32 BREATH_REACH_SCALE = 1.5f;
// Vanilla's flame: spawned 35 up and 30 ahead, pushed forward 2.5 a frame.
static constexpr f32 FLAME_HEIGHT = 35.0f;
static constexpr f32 FLAME_FORWARD = 30.0f;
static constexpr f32 FLAME_ACCEL = 2.5f * BREATH_REACH_SCALE;
// While it breathes in, bombs ahead of it drift into its mouth; one there is swallowed.
static constexpr f32 INHALE_FIRST_FRAME = 2.0f;
static constexpr f32 INHALE_REACH = 150.0f;
static constexpr s16 INHALE_HALF_ANGLE = 0x2800;
static constexpr f32 INHALE_PULL_SPEED = 8.0f;
static constexpr f32 SWALLOW_REACH_XZ = 25.0f;
static constexpr f32 SWALLOW_REACH_Y = 20.0f;
static constexpr s16 MIN_SWALLOW_FUSE = 3;
// From this breath frame its mouth is open, and a missile from the front goes down its throat.
static constexpr f32 MOUTH_OPEN_FRAME = 26.0f;
static constexpr s16 MOUTH_HALF_ARC = 0x3000;

struct DodongoState {
    bool breathing = false;
    bool sweeping = false;
    s8 sweepDirection = 1;
    s16 sweepCenter = 0;
    bool extended = false;
    Vec3f drawnQuad[4] = {};
    Vec3f extendedQuad[4] = {};
};

static std::unordered_map<const Actor*, DodongoState> sStates;

[[nodiscard]] static bool IsActive() {
    return CVAR_PLAYABLE_SAMUS_VALUE && CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_VALUE;
}

[[nodiscard]] static Actor* GetMissile(const ColliderInfo& info) {
    if (!(info.bumperFlags & BUMP_HIT)) {
        return nullptr;
    }
    const std::optional<SamusWeapon> weapon = SamusDamageRules_GetWeapon(info.acHit);
    if ((weapon != SamusWeapon::Missile) && (weapon != SamusWeapon::SuperMissile)) {
        return nullptr;
    }
    Actor* missile = info.acHit->actor;
    return (missile->update != nullptr) ? missile : nullptr;
}

[[nodiscard]] static Actor* FindMissileInMouth(EnDodongo& dodongo) {
    Actor* found = nullptr;
    for (Collider* collider : { &dodongo.colliderHard.base, &dodongo.colliderBody.base }) {
        if (!(collider->acFlags & AC_HIT)) {
            continue;
        }
        SamusColliders_ForEachInfo(*collider, [&](const ColliderInfo& info) {
            Actor* missile = GetMissile(info);
            if ((found != nullptr) || (missile == nullptr)) {
                return;
            }
            const s16 offStraightOn =
                static_cast<s16>(missile->world.rot.y - (dodongo.actor.shape.rot.y + static_cast<s16>(0x8000)));
            if (std::abs(offStraightOn) <= MOUTH_HALF_ARC) {
                found = missile;
            }
        });
    }
    return found;
}

static void ClearHits(EnDodongo& dodongo) {
    for (Collider* collider : { &dodongo.colliderHard.base, &dodongo.colliderBody.base }) {
        collider->acFlags &= ~(AC_HIT | AC_BOUNCED);
        SamusColliders_ForEachInfo(*collider, [](ColliderInfo& info) { info.bumperFlags &= ~BUMP_HIT; });
    }
    dodongo.actor.colChkInfo.damage = 0;
    dodongo.actor.colChkInfo.damageEffect = 0;
}

// A missile into its open mouth is swallowed like a bomb, before its update sees the hit.
static void BeforeDodongoUpdate(void* actorPtr, bool* result) {
    EnDodongo& dodongo = *static_cast<EnDodongo*>(actorPtr);
    if (!*result || (dodongo.actionState != DODONGO_BREATHE_FIRE) || (dodongo.skelAnime.curFrame < MOUTH_OPEN_FRAME) ||
        (dodongo.actor.child != nullptr) || (dodongo.actor.parent != nullptr)) {
        return;
    }
    Actor* missile = FindMissileInMouth(dodongo);
    if (missile == nullptr) {
        return;
    }
    ClearHits(dodongo);
    Actor_Kill(missile);
    EnDodongo_SetupSwallowBomb(&dodongo);
}

static void UpdateWalk(EnDodongo& dodongo, Player& player) {
    Actor& actor = dodongo.actor;
    if (Math_Vec3f_DistXZ(&actor.home.pos, &player.actor.world.pos) >= ENGAGE_DISTANCE) {
        return;
    }
    Math_SmoothStepToS(&actor.world.rot.y, actor.yawTowardsPlayer, 1, EXTRA_TURN_STEP, 0);
    actor.shape.rot.y = actor.world.rot.y;
    const s16 yawDiff = static_cast<s16>(actor.yawTowardsPlayer - actor.shape.rot.y);
    if ((actor.xzDistToPlayer < BREATH_TRIGGER_DISTANCE) && (std::abs(yawDiff) < BREATH_TRIGGER_YAW) &&
        (actor.yDistToPlayer < BREATH_TRIGGER_HEIGHT)) {
        EnDodongo_SetupBreatheFire(&dodongo);
    }
}

// The sweep starts on the side she's moving away from and follows her; standing still, it alternates.
[[nodiscard]] static s8 ChooseSweepDirection(const EnDodongo& dodongo, const Player& player, s8 previous) {
    const s16 yaw = dodongo.actor.yawTowardsPlayer;
    const f32 sideways = player.actor.velocity.x * Math_CosS(yaw) - player.actor.velocity.z * Math_SinS(yaw);
    if (fabsf(sideways) < MIN_SIDESTEP_SPEED) {
        return static_cast<s8>(-previous);
    }
    return (sideways > 0.0f) ? 1 : -1;
}

[[nodiscard]] static bool QuadEquals(const Vec3f* a, const Vec3f* b) {
    for (s32 i = 0; i < 4; i++) {
        if ((a[i].x != b[i].x) || (a[i].y != b[i].y) || (a[i].z != b[i].z)) {
            return false;
        }
    }
    return true;
}

// Its draw sets the flame quad from the breath's root; this stretches it 1.5x from there, from the quad as last drawn.
static void ExtendBreath(EnDodongo& dodongo, DodongoState& state) {
    Vec3f* quad = dodongo.colliderAT.dim.quad;
    if (!state.extended || !QuadEquals(quad, state.extendedQuad)) {
        for (s32 i = 0; i < 4; i++) {
            state.drawnQuad[i] = quad[i];
        }
    }
    const Vec3f& root = state.drawnQuad[2];
    Vec3f extended[4];
    for (s32 i = 0; i < 4; i++) {
        const Vec3f& drawn = state.drawnQuad[i];
        extended[i] = { root.x + (drawn.x - root.x) * BREATH_REACH_SCALE,
                        root.y + (drawn.y - root.y) * BREATH_REACH_SCALE,
                        root.z + (drawn.z - root.z) * BREATH_REACH_SCALE };
    }
    Collider_SetQuadVertices(&dodongo.colliderAT, &extended[0], &extended[1], &extended[2], &extended[3]);
    for (s32 i = 0; i < 4; i++) {
        state.extendedQuad[i] = quad[i];
    }
    state.extended = true;
}

// A longer flame alongside vanilla's, reaching as far as the stretched quad.
static void SpawnLongFlame(const EnDodongo& dodongo, f32 frame) {
    const s16 fireFrame = static_cast<s16>(frame - FIRE_FIRST_FRAME);
    const s16 yaw = dodongo.actor.world.rot.y;
    Vec3f pos = { dodongo.actor.world.pos.x + Math_SinS(yaw) * FLAME_FORWARD, dodongo.actor.world.pos.y + FLAME_HEIGHT,
                  dodongo.actor.world.pos.z + Math_CosS(yaw) * FLAME_FORWARD };
    Vec3f velocity = { 0.0f, 0.0f, 0.0f };
    Vec3f accel = { Math_SinS(yaw) * FLAME_ACCEL, 0.0f, Math_CosS(yaw) * FLAME_ACCEL };
    EffectSsDFire_SpawnFixedScale(gPlayState, &pos, &velocity, &accel, 255 - fireFrame * 10, fireFrame + 3);
}

[[nodiscard]] static bool IsLooseBomb(const Actor& actor) {
    return (actor.id == ACTOR_EN_BOM) && (actor.params == BOMB_BODY) && (actor.parent == nullptr) &&
           (actor.update != nullptr);
}

static void InhaleBombs(EnDodongo& dodongo) {
    for (Actor* bomb = gPlayState->actorCtx.actorLists[ACTORCAT_EXPLOSIVE].head; bomb != nullptr; bomb = bomb->next) {
        if (!IsLooseBomb(*bomb)) {
            continue;
        }
        const f32 distance = Math_Vec3f_DistXYZ(&bomb->world.pos, &dodongo.mouthPos);
        const s16 yawFromDodongo = Math_Vec3f_Yaw(&dodongo.actor.world.pos, &bomb->world.pos);
        if ((distance > INHALE_REACH) || (distance <= 0.0f) ||
            (std::abs(static_cast<s16>(yawFromDodongo - dodongo.actor.shape.rot.y)) > INHALE_HALF_ANGLE)) {
            continue;
        }
        const f32 step = std::fmin(INHALE_PULL_SPEED, distance) / distance;
        const Vec3f pull = { (dodongo.mouthPos.x - bomb->world.pos.x) * step,
                             (dodongo.mouthPos.y - bomb->world.pos.y) * step,
                             (dodongo.mouthPos.z - bomb->world.pos.z) * step };
        // Samus bombs hang at their home, so it moves too.
        for (Vec3f* pos : { &bomb->world.pos, &bomb->home.pos }) {
            pos->x += pull.x;
            pos->y += pull.y;
            pos->z += pull.z;
        }
    }
}

// Vanilla only swallows bombs while idle or walking, and only right at its mouth; it also does while breathing.
[[nodiscard]] static bool SwallowBombAtMouth(EnDodongo& dodongo) {
    if ((dodongo.actor.child != nullptr) || (dodongo.actor.parent != nullptr)) {
        return false;
    }
    for (Actor* bomb = gPlayState->actorCtx.actorLists[ACTORCAT_EXPLOSIVE].head; bomb != nullptr; bomb = bomb->next) {
        if (!IsLooseBomb(*bomb) || (reinterpret_cast<EnBom*>(bomb)->timer < MIN_SWALLOW_FUSE)) {
            continue;
        }
        if ((fabsf(bomb->world.pos.x - dodongo.mouthPos.x) < SWALLOW_REACH_XZ) &&
            (fabsf(bomb->world.pos.y - dodongo.mouthPos.y) < SWALLOW_REACH_Y) &&
            (fabsf(bomb->world.pos.z - dodongo.mouthPos.z) < SWALLOW_REACH_XZ)) {
            dodongo.actor.child = bomb;
            bomb->parent = &dodongo.actor;
            EnDodongo_SetupSwallowBomb(&dodongo);
            return true;
        }
    }
    return false;
}

static void UpdateBreath(EnDodongo& dodongo, DodongoState& state, Player& player) {
    Actor& actor = dodongo.actor;
    const f32 frame = dodongo.skelAnime.curFrame;
    if (!state.breathing) {
        state.breathing = true;
        state.sweeping = false;
        state.sweepDirection = ChooseSweepDirection(dodongo, player, state.sweepDirection);
    }
    if (frame < FIRE_FIRST_FRAME) {
        const s16 aim = static_cast<s16>(actor.yawTowardsPlayer - state.sweepDirection * SWEEP_HALF_ANGLE);
        Math_ScaledStepToS(&actor.world.rot.y, aim, AIM_TURN_STEP);
        if (frame >= INHALE_FIRST_FRAME) {
            InhaleBombs(dodongo);
        }
    } else if (frame <= FIRE_LAST_FRAME) {
        if (!state.sweeping) {
            state.sweeping = true;
            state.sweepCenter = static_cast<s16>(actor.world.rot.y + state.sweepDirection * SWEEP_HALF_ANGLE);
        }
        Math_ScaledStepToS(&state.sweepCenter, actor.yawTowardsPlayer, SWEEP_DRIFT_STEP);
        const f32 progress = (frame - FIRE_FIRST_FRAME) / (FIRE_LAST_FRAME - FIRE_FIRST_FRAME);
        const f32 offset = -cosf(progress * static_cast<f32>(M_PI)) * SWEEP_HALF_ANGLE * state.sweepDirection;
        actor.world.rot.y = static_cast<s16>(state.sweepCenter + static_cast<s16>(offset));
    }
    actor.shape.rot.y = actor.world.rot.y;
    dodongo.skelAnime.playSpeed =
        ((frame >= FIRE_FIRST_FRAME - 1.0f) && (frame < FIRE_LAST_FRAME)) ? FIRE_PLAY_SPEED : 1.0f;
    if ((FIRE_FIRST_FRAME < frame) && (frame < FIRE_LAST_FRAME)) {
        ExtendBreath(dodongo, state);
        SpawnLongFlame(dodongo, frame);
    }
    if (SwallowBombAtMouth(dodongo)) {
        state.breathing = false;
    }
}

static void UpdateDodongo(void* actorPtr) {
    EnDodongo& dodongo = *static_cast<EnDodongo*>(actorPtr);
    DodongoState& state = sStates[&dodongo.actor];
    Player& player = *GET_PLAYER(gPlayState);
    if (dodongo.actionState == DODONGO_BREATHE_FIRE) {
        UpdateBreath(dodongo, state, player);
        return;
    }
    state.breathing = false;
    if (dodongo.actionState == DODONGO_WALK) {
        UpdateWalk(dodongo, player);
    }
}

static void RegisterSamusDodongo() {
    const bool active = IsActive();
    sStates.clear();
    COND_ID_HOOK(ShouldActorUpdate, ACTOR_EN_DODONGO, active, BeforeDodongoUpdate);
    COND_ID_HOOK(OnActorUpdate, ACTOR_EN_DODONGO, active, UpdateDodongo);
    COND_ID_HOOK(OnActorDestroy, ACTOR_EN_DODONGO, active,
                 [](void* actor) { sStates.erase(static_cast<const Actor*>(actor)); });
    COND_HOOK(OnSceneInit, active, [](int16_t) { sStates.clear(); });
}

static RegisterShipInitFunc initFunc(RegisterSamusDodongo,
                                     { CVAR_PLAYABLE_SAMUS_NAME, CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_NAME });
