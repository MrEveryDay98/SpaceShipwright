#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <optional>
#include <unordered_map>

#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusDamageRules.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ShipInit.hpp"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "overlays/actors/ovl_Boss_Dodongo/z_boss_dodongo.h"
extern PlayState* gPlayState;
void BossDodongo_Inhale(BossDodongo* dodongo, PlayState* play);
void BossDodongo_BlowFire(BossDodongo* dodongo, PlayState* play);
void BossDodongo_Roll(BossDodongo* dodongo, PlayState* play);
void BossDodongo_SetupExplode(BossDodongo* dodongo);
}

// The corners he walks and rolls between, from z_boss_dodongo.c; his fire turns along the edges between them.
static constexpr Vec3f CORNERS[] = {
    { -1390.0f, 0.0f, -3804.0f },
    { -1390.0f, 0.0f, -2804.0f },
    { -390.0f, 0.0f, -2804.0f },
    { -390.0f, 0.0f, -3804.0f },
};
static constexpr Vec3f ARENA_CENTER = { -890.0f, 0.0f, -3304.0f };
// He rolls 1.3x as fast, spinning to match.
static constexpr f32 ROLL_SPEED_SCALE = 1.3f;
static constexpr s16 VANILLA_ROLL_SPIN_STEP = 2000;
// His breath animation's fire frames, played slower so the sweep can be read.
static constexpr f32 FIRE_FIRST_FRAME = 17.0f;
static constexpr f32 FIRE_LAST_FRAME = 35.0f;
static constexpr f32 FIRE_PLAY_SPEED = 0.75f;
// He winds up aimed to one side of her, then sweeps the flame across her to the other. The aim stays within 0x1800
// of the edge he stands on, and the flame within 0x0C00 of it toward the wall, so it never crosses the arena's
// bounds sideways, where his fire turns along the next edge.
static constexpr s16 SWEEP_HALF_ANGLE = 0x1000;
static constexpr s16 MAX_AIM_OFFSET = 0x1800;
static constexpr s16 MAX_OUTWARD_OFFSET = 0x0C00;
static constexpr s16 AIM_TURN_STEP = 0x400;
static constexpr s16 SWEEP_DRIFT_STEP = 0x100;
static constexpr f32 MIN_SIDESTEP_SPEED = 1.0f;
// While he breathes in (his own bomb check's frames), a missile from the front that bursts at his mouth is swallowed.
static constexpr s16 SWALLOW_FIRST_INHALE_FRAME = 21;
static constexpr s16 SWALLOW_LAST_INHALE_FRAME = 81;
static constexpr f32 MOUTH_REACH = 150.0f;
static constexpr s16 MOUTH_HALF_ARC = 0x3000;

struct DodongoState {
    bool breathing = false;
    s8 sweepDirection = 1;
    s8 outwardSign = 1;
    s16 edgeYaw = 0;
    s16 sweepCenter = 0;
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

[[nodiscard]] static Actor* FindMissileInMouth(BossDodongo& dodongo) {
    for (s32 i = 0; i < dodongo.collider.count; i++) {
        Actor* missile = GetMissile(dodongo.collider.elements[i].info);
        if (missile == nullptr) {
            continue;
        }
        const s16 offStraightOn =
            static_cast<s16>(missile->world.rot.y - (dodongo.actor.shape.rot.y + static_cast<s16>(0x8000)));
        if ((std::abs(offStraightOn) <= MOUTH_HALF_ARC) &&
            (Math_Vec3f_DistXYZ(&missile->world.pos, &dodongo.mouthPos) <= MOUTH_REACH)) {
            return missile;
        }
    }
    return nullptr;
}

static void ClearHits(BossDodongo& dodongo) {
    dodongo.collider.base.acFlags &= ~AC_HIT;
    for (s32 i = 0; i < dodongo.collider.count; i++) {
        dodongo.collider.elements[i].info.bumperFlags &= ~BUMP_HIT;
    }
}

// Its update runs the inhale's frame count and timer one step on, so this checks the frame about to be played.
static void SwallowMissile(BossDodongo& dodongo) {
    const s16 inhaleFrame = static_cast<s16>(dodongo.unk_1AC + 1);
    if ((dodongo.actionFunc != BossDodongo_Inhale) || (dodongo.unk_1DA <= 1) ||
        (inhaleFrame < SWALLOW_FIRST_INHALE_FRAME) || (inhaleFrame > SWALLOW_LAST_INHALE_FRAME)) {
        return;
    }
    Actor* missile = FindMissileInMouth(dodongo);
    if (missile == nullptr) {
        return;
    }
    ClearHits(dodongo);
    Actor_Kill(missile);
    Audio_PlayActorSound2(&dodongo.actor, NA_SE_EN_DODO_K_DRINK);
    BossDodongo_SetupExplode(&dodongo);
}

[[nodiscard]] static s16 SnapToEdge(s16 yaw) {
    return static_cast<s16>((static_cast<u16>(yaw) + 0x2000) & 0xC000);
}

// Which way from the edge points at the wall rather than the lava pit.
[[nodiscard]] static s8 GetOutwardSign(const Actor& actor, s16 edgeYaw) {
    Vec3f pos = actor.world.pos;
    Vec3f center = ARENA_CENTER;
    const s16 towardCenter = static_cast<s16>(Math_Vec3f_Yaw(&pos, &center) - edgeYaw);
    return (towardCenter > 0) ? -1 : 1;
}

[[nodiscard]] static s16 LimitOutward(s16 yaw, const DodongoState& state) {
    const s16 offset = static_cast<s16>(yaw - state.edgeYaw);
    if (offset * state.outwardSign > MAX_OUTWARD_OFFSET) {
        return static_cast<s16>(state.edgeYaw + state.outwardSign * MAX_OUTWARD_OFFSET);
    }
    return yaw;
}

[[nodiscard]] static s16 GetAimCenter(const Actor& actor, const DodongoState& state) {
    const s16 offset = static_cast<s16>(actor.yawTowardsPlayer - state.edgeYaw);
    return static_cast<s16>(state.edgeYaw + std::clamp<s16>(offset, -MAX_AIM_OFFSET, MAX_AIM_OFFSET));
}

// The sweep starts on the side she's moving away from and follows her; standing still, it alternates.
[[nodiscard]] static s8 ChooseSweepDirection(const Actor& actor, const Player& player, s8 previous) {
    const s16 yaw = actor.yawTowardsPlayer;
    const f32 sideways = player.actor.velocity.x * Math_CosS(yaw) - player.actor.velocity.z * Math_SinS(yaw);
    if (fabsf(sideways) < MIN_SIDESTEP_SPEED) {
        return static_cast<s8>(-previous);
    }
    return (sideways > 0.0f) ? 1 : -1;
}

// Runs before its update, so the flame spawned this frame leaves along the swept heading.
static void SweepBreath(BossDodongo& dodongo, DodongoState& state, const Player& player) {
    Actor& actor = dodongo.actor;
    if (!state.breathing) {
        state.breathing = true;
        state.edgeYaw = SnapToEdge(actor.world.rot.y);
        state.outwardSign = GetOutwardSign(actor, state.edgeYaw);
        state.sweepDirection = ChooseSweepDirection(actor, player, state.sweepDirection);
        state.sweepCenter = GetAimCenter(actor, state);
    }
    const f32 updateRate = R_UPDATE_RATE * 0.5f;
    const f32 curFrame = dodongo.skelAnime.curFrame;
    dodongo.skelAnime.playSpeed =
        ((curFrame >= FIRE_FIRST_FRAME - updateRate) && (curFrame < FIRE_LAST_FRAME)) ? FIRE_PLAY_SPEED : 1.0f;
    const f32 frame = curFrame + dodongo.skelAnime.playSpeed * updateRate;
    if (frame <= FIRE_FIRST_FRAME) {
        state.sweepCenter = GetAimCenter(actor, state);
        const s16 aim = static_cast<s16>(state.sweepCenter - state.sweepDirection * SWEEP_HALF_ANGLE);
        Math_ScaledStepToS(&actor.world.rot.y, LimitOutward(aim, state), AIM_TURN_STEP);
    } else if (frame < FIRE_LAST_FRAME) {
        Math_ScaledStepToS(&state.sweepCenter, GetAimCenter(actor, state), SWEEP_DRIFT_STEP);
        const f32 progress = (frame - FIRE_FIRST_FRAME) / (FIRE_LAST_FRAME - FIRE_FIRST_FRAME);
        const f32 offset = -cosf(progress * static_cast<f32>(M_PI)) * SWEEP_HALF_ANGLE * state.sweepDirection;
        actor.world.rot.y = LimitOutward(static_cast<s16>(state.sweepCenter + static_cast<s16>(offset)), state);
    }
    actor.shape.rot.y = actor.world.rot.y;
}

static void BeforeDodongoUpdate(void* actorPtr, bool* result) {
    BossDodongo& dodongo = *static_cast<BossDodongo*>(actorPtr);
    DodongoState& state = sStates[&dodongo.actor];
    if (!*result) {
        return;
    }
    SwallowMissile(dodongo);
    if (dodongo.actionFunc == BossDodongo_BlowFire) {
        SweepBreath(dodongo, state, *GET_PLAYER(gPlayState));
    } else {
        state.breathing = false;
    }
}

// Its roll steps toward the next corner by its roll speed on each axis; this adds the rest of the 1.3x.
static void UpdateDodongo(void* actorPtr) {
    BossDodongo& dodongo = *static_cast<BossDodongo*>(actorPtr);
    if ((dodongo.actionFunc != BossDodongo_Roll) || (dodongo.unk_1DA != 0) || (dodongo.unk_1A0 < 0) ||
        (dodongo.unk_1A0 >= static_cast<s16>(ARRAY_COUNT(CORNERS)))) {
        return;
    }
    const Vec3f& corner = CORNERS[dodongo.unk_1A0];
    const f32 extraStep = dodongo.unk_1E4 * (ROLL_SPEED_SCALE - 1.0f);
    Math_SmoothStepToF(&dodongo.actor.world.pos.x, corner.x, 1.0f, extraStep, 0.0f);
    Math_SmoothStepToF(&dodongo.actor.world.pos.z, corner.z, 1.0f, extraStep, 0.0f);
    dodongo.unk_1C4 = static_cast<s16>(dodongo.unk_1C4 + VANILLA_ROLL_SPIN_STEP * (ROLL_SPEED_SCALE - 1.0f));
}

static void RegisterSamusBossDodongo() {
    const bool active = IsActive();
    sStates.clear();
    COND_ID_HOOK(ShouldActorUpdate, ACTOR_BOSS_DODONGO, active, BeforeDodongoUpdate);
    COND_ID_HOOK(OnActorUpdate, ACTOR_BOSS_DODONGO, active, UpdateDodongo);
    COND_ID_HOOK(OnActorDestroy, ACTOR_BOSS_DODONGO, active,
                 [](void* actor) { sStates.erase(static_cast<const Actor*>(actor)); });
    COND_HOOK(OnSceneInit, active, [](int16_t) { sStates.clear(); });
}

static RegisterShipInitFunc initFunc(RegisterSamusBossDodongo,
                                     { CVAR_PLAYABLE_SAMUS_NAME, CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_NAME });
