#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <optional>
#include <unordered_map>

#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusAudio.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusColliders.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusDamageRules.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusEnemyBlast.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ShipInit.hpp"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "overlays/actors/ovl_En_Bom/z_en_bom.h"
#include "overlays/actors/ovl_En_Dodongo/z_en_dodongo.h"
#include "overlays/effects/ovl_Effect_Ss_HitMark/z_eff_ss_hitmark.h"
#include "objects/object_dodongo/object_dodongo.h"
extern PlayState* gPlayState;
void EnDodongo_SetupWalk(EnDodongo* dodongo);
void EnDodongo_SetupBreatheFire(EnDodongo* dodongo);
void EnDodongo_SetupSwallowBomb(EnDodongo* dodongo);
void EnDodongo_SweepTail(EnDodongo* dodongo, PlayState* play);
}

// Its action states, from z_en_dodongo.c.
enum DodongoActionState : s32 {
    DODONGO_SWEEP_TAIL = 0,
    DODONGO_BREATHE_FIRE = 3,
    DODONGO_IDLE = 4,
    DODONGO_WALK = 8,
};

// Vanilla engages while she's within 400 of its home, and breathes fire from 100; it breathes from 1.5x as far.
static constexpr f32 ENGAGE_DISTANCE = 400.0f;
static constexpr f32 BREATH_TRIGGER_DISTANCE = 150.0f;
static constexpr s16 BREATH_TRIGGER_YAW = 0x1388;
static constexpr f32 BREATH_TRIGGER_HEIGHT = 60.0f;
// A second step of vanilla's walking turn, so it turns twice as fast.
static constexpr s16 EXTRA_TURN_STEP = 0x1F4;
// Vanilla idles 30 to 80 frames before walking, and 10 to 30 after each breath, wherever she is; engaged, only this
// long.
static constexpr s16 ENGAGED_IDLE_FRAMES = 6;
// Vanilla only swipes its tail when hurt with her behind it, and hits glance off it here; it swipes when she's close
// beside or behind it instead.
static constexpr f32 TAIL_SWIPE_DISTANCE = 120.0f;
static constexpr s16 TAIL_SWIPE_MIN_YAW = 0x4000;
// Vanilla's swipe, from EnDodongo_SweepTail.
static constexpr f32 TAIL_SWIPE_ANIM_SPEED = 2.0f;
static constexpr s16 TAIL_SWIPE_FRAMES = 18;
static constexpr u32 TAIL_DMG_FLAGS = 0xFFCFFFFF;
static constexpr u8 TAIL_DAMAGE = 8;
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
// Vanilla's hitbox is a thin quad on its head bone, set in its draw a frame late and wobbling apart from the sweep.
// This sheet follows the flame instead: out to where its particles (8 frames of life) have reached, widening as they
// grow, at her height within the flame's band so she's hit standing or as a ball.
static constexpr s16 FLAME_LIFE = 8;
static constexpr f32 FLAME_NEAR_HALF_WIDTH = 12.0f;
static constexpr f32 FLAME_FAR_HALF_WIDTH = 40.0f;
static constexpr f32 FLAME_BAND_BOTTOM = 0.0f;
static constexpr f32 FLAME_BAND_TOP = 70.0f;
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

namespace {

struct DodongoState {
    bool breathing = false;
    bool sweeping = false;
    s8 sweepDirection = 1;
    s16 sweepCenter = 0;
    s16 fireFrames = 0;
};

} // namespace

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
[[nodiscard]] static bool SwallowMissile(EnDodongo& dodongo) {
    if ((dodongo.actionState != DODONGO_BREATHE_FIRE) || (dodongo.skelAnime.curFrame < MOUTH_OPEN_FRAME) ||
        (dodongo.actor.child != nullptr) || (dodongo.actor.parent != nullptr)) {
        return false;
    }
    Actor* missile = FindMissileInMouth(dodongo);
    if (missile == nullptr) {
        return false;
    }
    ClearHits(dodongo);
    Actor_Kill(missile);
    EnDodongo_SetupSwallowBomb(&dodongo);
    return true;
}

// Only what it swallows hurts it; everything else glances off its hide.
static void ShrugOffHits(EnDodongo& dodongo) {
    if (!(dodongo.colliderBody.base.acFlags & AC_HIT) || (dodongo.colliderHard.base.acFlags & AC_BOUNCED)) {
        return;
    }
    Vec3f hitPos = dodongo.actor.focus.pos;
    SamusColliders_ForEachInfo(dodongo.colliderBody.base, [&hitPos](const ColliderInfo& info) {
        if (info.bumperFlags & BUMP_HIT) {
            hitPos = { static_cast<f32>(info.bumper.hitPos.x), static_cast<f32>(info.bumper.hitPos.y),
                       static_cast<f32>(info.bumper.hitPos.z) };
        }
    });
    ClearHits(dodongo);
    EffectSsHitMark_SpawnFixedScale(gPlayState, EFFECT_HITMARK_METAL, &hitPos);
    if (!SamusAudio_Play(SamusSfx::DudShot)) {
        Audio_PlayActorSound2(&dodongo.actor, NA_SE_IT_SHIELD_REFLECT_SW);
    }
}

static void BeforeDodongoUpdate(void* actorPtr, bool* result) {
    EnDodongo& dodongo = *static_cast<EnDodongo*>(actorPtr);
    if (*result && !SwallowMissile(dodongo)) {
        ShrugOffHits(dodongo);
    }
}

[[nodiscard]] static bool IsEngaged(const EnDodongo& dodongo, const Player& player) {
    Vec3f home = dodongo.actor.home.pos;
    Vec3f pos = player.actor.world.pos;
    return Math_Vec3f_DistXZ(&home, &pos) < ENGAGE_DISTANCE;
}

[[nodiscard]] static bool CanSwipeTail(const EnDodongo& dodongo) {
    const Actor& actor = dodongo.actor;
    const s16 yawDiff = static_cast<s16>(actor.yawTowardsPlayer - actor.shape.rot.y);
    return (actor.xzDistToPlayer < TAIL_SWIPE_DISTANCE) && (std::abs(yawDiff) >= TAIL_SWIPE_MIN_YAW) &&
           (fabsf(actor.yDistToPlayer) < BREATH_TRIGGER_HEIGHT);
}

// Vanilla's swipe without the hurt flinch before it: it spins its tail around at her, then turns to breathe fire.
static void StartTailSwipe(EnDodongo& dodongo) {
    Actor& actor = dodongo.actor;
    const s16 yawDiff = static_cast<s16>(actor.yawTowardsPlayer - actor.shape.rot.y);
    dodongo.tailSwipeSpeed = static_cast<s16>((0xFFFF - std::abs(yawDiff)) / 0xF);
    const char* animation = gDodongoSweepTailRightAnim;
    if (yawDiff >= 0) {
        dodongo.tailSwipeSpeed = static_cast<s16>(-dodongo.tailSwipeSpeed);
        animation = gDodongoSweepTailLeftAnim;
    }
    dodongo.actionState = DODONGO_SWEEP_TAIL;
    dodongo.actionFunc = EnDodongo_SweepTail;
    actor.speedXZ = 0.0f;
    Audio_PlayActorSound2(&actor, NA_SE_EN_DODO_J_TAIL);
    Animation_PlayOnceSetSpeed(&dodongo.skelAnime, reinterpret_cast<AnimationHeader*>(const_cast<char*>(animation)),
                               TAIL_SWIPE_ANIM_SPEED);
    dodongo.timer = TAIL_SWIPE_FRAMES;
    dodongo.colliderBody.base.atFlags = AT_ON | AT_TYPE_ENEMY;
    for (s32 i = 1; i <= 2; i++) {
        ColliderInfo& tail = dodongo.sphElements[i].info;
        tail.toucherFlags = TOUCH_ON | TOUCH_SFX_WOOD;
        tail.toucher.dmgFlags = TAIL_DMG_FLAGS;
        tail.toucher.damage = TAIL_DAMAGE;
    }
}

static void UpdateWalk(EnDodongo& dodongo, Player& player) {
    Actor& actor = dodongo.actor;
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

static void SetFlameSheet(EnDodongo& dodongo, DodongoState& state, const Player& player) {
    const Actor& actor = dodongo.actor;
    state.fireFrames = std::min(static_cast<s16>(state.fireFrames + 1), FLAME_LIFE);
    const f32 grown = static_cast<f32>(state.fireFrames) / FLAME_LIFE;
    const f32 farDistance = FLAME_FORWARD + FLAME_ACCEL * state.fireFrames * (state.fireFrames + 1) / 2.0f;
    const f32 farHalfWidth = FLAME_NEAR_HALF_WIDTH + (FLAME_FAR_HALF_WIDTH - FLAME_NEAR_HALF_WIDTH) * grown;
    const Cylinder16& her = player.cylinder.dim;
    const f32 herMiddle = player.actor.world.pos.y + her.yShift + her.height / 2.0f;
    const f32 y = std::clamp(herMiddle, actor.world.pos.y + FLAME_BAND_BOTTOM, actor.world.pos.y + FLAME_BAND_TOP);
    const f32 forwardX = Math_SinS(actor.world.rot.y);
    const f32 forwardZ = Math_CosS(actor.world.rot.y);
    const auto point = [&](f32 distance, f32 side) {
        return Vec3f{ actor.world.pos.x + forwardX * distance + forwardZ * side, y,
                      actor.world.pos.z + forwardZ * distance - forwardX * side };
    };
    // Its triangles are (2, 3, 1) and (2, 1, 0), so the corners go 2, 3, 1, 0 around the edge.
    Vec3f nearRight = point(FLAME_FORWARD, FLAME_NEAR_HALF_WIDTH);
    Vec3f farRight = point(farDistance, farHalfWidth);
    Vec3f nearLeft = point(FLAME_FORWARD, -FLAME_NEAR_HALF_WIDTH);
    Vec3f farLeft = point(farDistance, -farHalfWidth);
    Collider_SetQuadVertices(&dodongo.colliderAT, &nearRight, &farRight, &nearLeft, &farLeft);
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
        state.fireFrames = 0;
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
        SetFlameSheet(dodongo, state, player);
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
    if (((dodongo.actionState != DODONGO_IDLE) && (dodongo.actionState != DODONGO_WALK)) ||
        !IsEngaged(dodongo, player)) {
        return;
    }
    if (CanSwipeTail(dodongo)) {
        StartTailSwipe(dodongo);
        return;
    }
    if (dodongo.actionState == DODONGO_IDLE) {
        dodongo.timer = std::min(dodongo.timer, ENGAGED_IDLE_FRAMES);
        if (dodongo.timer == 0) {
            EnDodongo_SetupWalk(&dodongo);
        }
    }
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
    // Its death blast keeps vanilla's reach (about 140) and costs four energy tanks; the timer counts down to its drop.
    COND_VB_SHOULD(VB_SPAWN_DODONGO_DEATH_BOMB, active, {
        EnDodongo& dodongo = *va_arg(args, EnDodongo*);
        SamusEnemyBlast_Spawn(gPlayState, dodongo.actor.world.pos, SamusEnemyBlastKind::Dodongo);
        dodongo.timer = 8;
        *should = false;
    });
    // Actors load their models by path, so a Dodongo placed where its object isn't loaded still shows its breath.
    COND_VB_SHOULD(VB_SPAWN_DODONGO_FIRE, CVAR_PLAYABLE_SAMUS_VALUE, { *should = true; });
    COND_VB_SHOULD(VB_DRAW_DODONGO_FIRE, CVAR_PLAYABLE_SAMUS_VALUE, { *should = true; });
}

static RegisterShipInitFunc initFunc(RegisterSamusDodongo,
                                     { CVAR_PLAYABLE_SAMUS_NAME, CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_NAME });
