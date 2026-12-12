#include <algorithm>
#include <cmath>
#include <unordered_map>

#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusEnemyAi.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusPrismLens.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ShipInit.hpp"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
// Its header names a parameter `this`, which C++ reserves.
#define this thisx
#include "overlays/actors/ovl_En_Fd_Fire/z_en_fd_fire.h"
#undef this
#include "overlays/actors/ovl_En_Po_Field/z_en_po_field.h"
#include "overlays/actors/ovl_En_Poh/z_en_poh.h"
extern PlayState* gPlayState;
void EnPoh_UpdateLiving(Actor* thisx, PlayState* play);
void EnPoh_SetupIdle(EnPoh* poe);
void EnPoh_SetupAttack(EnPoh* poe);
void EnPoh_SetupAppear(EnPoh* poe);
void EnPoh_Idle(EnPoh* poe, PlayState* play);
void EnPoh_Attack(EnPoh* poe, PlayState* play);
void func_80ADEAC4(EnPoh* poe, PlayState* play);
void func_80ADEC9C(EnPoh* poe, PlayState* play);
void func_80ADEF38(EnPoh* poe, PlayState* play);
void func_80ADF15C(EnPoh* poe, PlayState* play);
void func_80ADF5E0(EnPoh* poe, PlayState* play);
void EnPoField_Update(Actor* thisx, PlayState* play);
void EnPoField_Appear(EnPoField* poe, PlayState* play);
void EnPoField_Disappear(EnPoField* poe, PlayState* play);
void EnPoField_Flee(EnPoField* poe, PlayState* play);
void func_80A0E70C(EnFdFire* fire, PlayState* play);
void EnFdFire_WaitToDie(EnFdFire* fire, PlayState* play);
void EnFdFire_Disappear(EnFdFire* fire, PlayState* play);
}

static constexpr u8 FULLY_SHOWN = 255;
// The raised Prism Lens draws out a hidden Poe it points at within this reach.
static constexpr f32 LENS_REVEAL_RANGE = 600.0f;
static constexpr s16 LENS_REVEAL_ARC = 0x2000;
// Lantern throw: its vanilla lantern-swing attack (it laughs, glows red and turns to her) held short of the lunge,
// then a lobbed Flare Dancer flame that lands where she'll be.
static constexpr f32 THROW_MIN_DISTANCE = 150.0f;
static constexpr f32 THROW_MAX_DISTANCE = 650.0f;
static constexpr f32 THROW_MAX_HEIGHT = 200.0f;
static constexpr f32 THROW_CHANCE = 0.04f;
static constexpr s16 THROW_RELEASE_FRAME = 14;
static constexpr s16 THROW_FRAMES = 22;
static constexpr s16 THROW_COOLDOWN_FRAMES = 70;
// The vanilla attack lunges once this counter falls to 9; it's held above that while throwing.
static constexpr s16 ATTACK_HOLD_COUNT = 12;
// Vanilla's wait after its own attack before it may close in again.
static constexpr s16 IDLE_AFTER_ATTACK = 23;
static constexpr f32 LANTERN_FALLBACK_HEIGHT = 40.0f;
static constexpr f32 LOB_RISE_SPEED = 7.0f;
static constexpr f32 MAX_LOB_SPEED = 22.0f;
static constexpr f32 MAX_LEAD_FRAMES = 15.0f;
static constexpr f32 MAX_STEP = 100.0f;
// Landed flames burn this long instead of 300 frames.
static constexpr s16 GROUND_BURN_FRAMES = 50;
// Big Poes jink sideways out of a charged shot aimed their way while fleeing.
static constexpr f32 DODGE_RANGE = 1200.0f;
static constexpr f32 DODGE_CHANCE = 0.08f;
static constexpr s16 DODGE_FRAMES = 8;
static constexpr f32 DODGE_STEP = 12.0f;
static constexpr s16 DODGE_COOLDOWN_FRAMES = 40;
static constexpr f32 DODGE_WALL_MARGIN = 40.0f;
static constexpr f32 BODY_HEIGHT = 40.0f;
static constexpr f32 MAX_DODGE_DROP = 120.0f;

struct PoeState {
    s16 throwCooldown = 0;
    // -1 when not throwing.
    s16 throwFrame = -1;
};

struct BigPoeState {
    s16 cooldown = 0;
    s16 dodgeFrames = 0;
    s16 dodgeYaw = 0;
};

static std::unordered_map<const Actor*, PoeState> sPoes;
static std::unordered_map<const Actor*, BigPoeState> sBigPoes;
// Lantern flames in flight or burning, with where each lands.
static std::unordered_map<Actor*, Vec3f> sFlames;

[[nodiscard]] static bool IsActive() {
    return CVAR_PLAYABLE_SAMUS_VALUE && CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_VALUE;
}

// Its idle, approach and turn states, the ones vanilla lets it fade in from.
[[nodiscard]] static bool IsDrifting(const EnPoh& poe) {
    return (poe.actionFunc == func_80ADEAC4) || (poe.actionFunc == EnPoh_Idle) || (poe.actionFunc == func_80ADEC9C) ||
           (poe.actionFunc == func_80ADF5E0);
}

[[nodiscard]] static bool LensPointsAt(Actor& actor) {
    if (!SamusPrismLens_IsRaised()) {
        return false;
    }
    Player& player = *GET_PLAYER(gPlayState);
    const s16 yaw = Actor_WorldYawTowardActor(&player.actor, &actor);
    return (Actor_WorldDistXZToActor(&player.actor, &actor) <= LENS_REVEAL_RANGE) &&
           (ABS(static_cast<s16>(yaw - player.actor.shape.rot.y)) < LENS_REVEAL_ARC);
}

static void SetLockOnAllowed(Actor& actor, bool allowed) {
    if (allowed) {
        actor.flags |= ACTOR_FLAG_ATTENTION_ENABLED;
    } else {
        // Vanilla releases a lock-on the frame its target loses this flag.
        actor.flags &= ~ACTOR_FLAG_ATTENTION_ENABLED;
    }
}

// Vanilla clears the flag itself while it first rises and while it dies; everywhere else it's only shown when solid.
static void UpdatePoeLockOn(EnPoh& poe) {
    if ((poe.actionFunc == func_80ADEF38) || (poe.actionFunc == func_80ADF15C)) {
        return;
    }
    if ((poe.lightColor.a == 0) && IsDrifting(poe) && LensPointsAt(poe.actor)) {
        EnPoh_SetupAppear(&poe);
    }
    SetLockOnAllowed(poe.actor, (poe.lightColor.a == FULLY_SHOWN) || SamusPrismLens_IsRaised());
}

// Where her feet will be when a lob launched from `from` comes down, her last step carried on.
[[nodiscard]] static Vec3f PredictLanding(const Vec3f& from, const Player& player, f32 gravity) {
    const Vec3f& pos = player.actor.world.pos;
    Vec3f step = { pos.x - player.actor.prevPos.x, 0.0f, pos.z - player.actor.prevPos.z };
    if ((SQ(step.x) + SQ(step.z)) > SQ(MAX_STEP)) {
        step = { 0.0f, 0.0f, 0.0f };
    }
    const f32 groundY =
        (player.actor.bgCheckFlags & BGCHECKFLAG_GROUND) ? pos.y : std::max(player.actor.floorHeight, pos.y - 200.0f);
    const f32 drop = from.y - groundY;
    const f32 frames = (LOB_RISE_SPEED + sqrtf(std::max(SQ(LOB_RISE_SPEED) + 2.0f * gravity * drop, 0.0f))) / gravity;
    const f32 lead = std::min(frames, MAX_LEAD_FRAMES);
    return { pos.x + step.x * lead, groundY, pos.z + step.z * lead };
}

// Sets its sideways speed so it comes down on `target`, from its rise speed and gravity.
static void SteerFlame(Actor& flame, const Vec3f& target) {
    const f32 gravity = std::max(-flame.gravity, 0.01f);
    const f32 vy = flame.velocity.y;
    const f32 drop = flame.world.pos.y - target.y;
    const f32 frames = std::max((vy + sqrtf(std::max(SQ(vy) + 2.0f * gravity * drop, 0.0f))) / gravity, 1.0f);
    const f32 dx = target.x - flame.world.pos.x;
    const f32 dz = target.z - flame.world.pos.z;
    const f32 distance = sqrtf(SQ(dx) + SQ(dz));
    if (distance < 1.0f) {
        flame.velocity.x = flame.velocity.z = 0.0f;
        return;
    }
    const f32 speed = std::min(distance / frames, MAX_LOB_SPEED);
    flame.velocity.x = dx / distance * speed;
    flame.velocity.z = dz / distance * speed;
}

static void ThrowFlame(EnPoh& poe, const Player& player) {
    Actor& actor = poe.actor;
    Vec3f from = { poe.unk_368.xw, poe.unk_368.yw, poe.unk_368.zw };
    if ((from.x == 0.0f) && (from.y == 0.0f) && (from.z == 0.0f)) {
        from = { actor.world.pos.x, actor.world.pos.y + LANTERN_FALLBACK_HEIGHT, actor.world.pos.z };
    }
    Actor* flame = Actor_SpawnAsChild(&gPlayState->actorCtx, &actor, gPlayState, ACTOR_EN_FD_FIRE, from.x, from.y,
                                      from.z, 0, actor.shape.rot.y, 0, 0);
    if (flame == nullptr) {
        return;
    }
    if (flame->parent != &actor) {
        Actor_Kill(flame);
        return;
    }
    const Vec3f target = PredictLanding(from, player, std::max(-flame->gravity, 0.01f));
    flame->velocity.y = LOB_RISE_SPEED;
    SteerFlame(*flame, target);
    sFlames[flame] = target;
    Audio_PlayActorSound2(&actor, NA_SE_EV_FLAME_IGNITION);
}

static void TryStartThrow(EnPoh& poe, PoeState& state, const Player& player) {
    Actor& actor = poe.actor;
    const f32 distance = Actor_WorldDistXZToActor(&actor, const_cast<Actor*>(&player.actor));
    if ((state.throwCooldown != 0) || (poe.lightColor.a != FULLY_SHOWN) || !IsDrifting(poe) ||
        (distance < THROW_MIN_DISTANCE) || (distance > THROW_MAX_DISTANCE) ||
        (fabsf(player.actor.world.pos.y - actor.world.pos.y) > THROW_MAX_HEIGHT) || (Rand_ZeroOne() >= THROW_CHANCE)) {
        return;
    }
    EnPoh_SetupAttack(&poe);
    poe.unk_198 = ATTACK_HOLD_COUNT;
    state.throwFrame = 0;
    state.throwCooldown = THROW_COOLDOWN_FRAMES;
}

// Holds the vanilla attack short of its lunge (no hitbox until then), so it only swings the lantern and turns to her.
static void UpdateThrow(EnPoh& poe, PoeState& state, const Player& player) {
    if (poe.actionFunc != EnPoh_Attack) {
        state.throwFrame = -1;
        return;
    }
    poe.unk_198 = ATTACK_HOLD_COUNT;
    poe.actor.speedXZ = 0.0f;
    if (++state.throwFrame == THROW_RELEASE_FRAME) {
        ThrowFlame(poe, player);
    }
    if (state.throwFrame >= THROW_FRAMES) {
        state.throwFrame = -1;
        EnPoh_SetupIdle(&poe);
        poe.unk_198 = IDLE_AFTER_ATTACK;
    }
}

static void UpdatePoe(void* actorPtr) {
    EnPoh& poe = *static_cast<EnPoh*>(actorPtr);
    if ((poe.infoIdx != EN_POH_INFO_NORMAL) || (poe.actor.update != EnPoh_UpdateLiving)) {
        return;
    }
    Player& player = *GET_PLAYER(gPlayState);
    PoeState& state = sPoes[&poe.actor];
    DECR(state.throwCooldown);
    if (state.throwFrame >= 0) {
        UpdateThrow(poe, state, player);
    } else if (!Player_InBlockingCsMode(gPlayState, &player)) {
        TryStartThrow(poe, state, player);
    }
    UpdatePoeLockOn(poe);
}

[[nodiscard]] static bool CanDodgeTo(const Actor& actor, s16 yaw, f32 distance) {
    Vec3f from = { actor.world.pos.x, actor.world.pos.y + BODY_HEIGHT, actor.world.pos.z };
    Vec3f to = { from.x + Math_SinS(yaw) * distance, from.y, from.z + Math_CosS(yaw) * distance };
    Vec3f hit;
    CollisionPoly* poly;
    s32 bgId;
    if (BgCheck_EntityLineTest1(&gPlayState->colCtx, &from, &to, &hit, &poly, true, true, true, true, &bgId)) {
        return false;
    }
    const f32 floorY = BgCheck_EntityRaycastFloor4(&gPlayState->colCtx, &poly, &bgId, const_cast<Actor*>(&actor), &to);
    return (floorY != BGCHECK_Y_MIN) && ((actor.world.pos.y - floorY) < MAX_DODGE_DROP);
}

// Moves it after its own update, so its hurtbox and focus point move with it this frame.
static void ContinueDodge(EnPoField& poe, BigPoeState& state) {
    Actor& actor = poe.actor;
    if ((poe.actionFunc != EnPoField_Flee) || !CanDodgeTo(actor, state.dodgeYaw, DODGE_STEP + DODGE_WALL_MARGIN)) {
        state.dodgeFrames = 0;
        return;
    }
    actor.world.pos.x += Math_SinS(state.dodgeYaw) * DODGE_STEP;
    actor.world.pos.z += Math_CosS(state.dodgeYaw) * DODGE_STEP;
    Actor_SetFocus(&actor, 42.0f);
    Collider_UpdateCylinder(&actor, &poe.collider);
    state.dodgeFrames--;
}

// Big Poes only change how they flee from a charged shot; catching, bottling and their points stay vanilla.
static void UpdateBigPoeDodge(EnPoField& poe, const Player& player) {
    Actor& actor = poe.actor;
    BigPoeState& state = sBigPoes[&actor];
    DECR(state.cooldown);
    if (state.dodgeFrames > 0) {
        ContinueDodge(poe, state);
        return;
    }
    if ((state.cooldown != 0) || (poe.actionFunc != EnPoField_Flee) || (poe.lightColor.a != FULLY_SHOWN) ||
        !SamusEnemyAi_SeesChargeAimed(actor, player, DODGE_RANGE) || (Rand_ZeroOne() >= DODGE_CHANCE)) {
        return;
    }
    const f32 dodgeDistance = DODGE_STEP * DODGE_FRAMES + DODGE_WALL_MARGIN;
    s16 side = (Rand_ZeroOne() < 0.5f) ? 0x4000 : -0x4000;
    if (!CanDodgeTo(actor, actor.shape.rot.y + side, dodgeDistance)) {
        side = -side;
        if (!CanDodgeTo(actor, actor.shape.rot.y + side, dodgeDistance)) {
            return;
        }
    }
    state.dodgeYaw = actor.shape.rot.y + side;
    state.dodgeFrames = DODGE_FRAMES;
    state.cooldown = DODGE_COOLDOWN_FRAMES;
    Audio_PlayActorSound2(&actor, NA_SE_EN_PO_LAUGH);
}

static void UpdateFieldPoe(void* actorPtr) {
    EnPoField& poe = *static_cast<EnPoField*>(actorPtr);
    if (poe.actor.update != EnPoField_Update) {
        return;
    }
    // Only fading in or out is it ever see-through; vanilla clears the flag itself while it waits to spawn.
    if ((poe.actionFunc == EnPoField_Appear) || (poe.actionFunc == EnPoField_Disappear)) {
        SetLockOnAllowed(poe.actor, (poe.lightColor.a == FULLY_SHOWN) || SamusPrismLens_IsRaised());
    }
    Player& player = *GET_PLAYER(gPlayState);
    if ((poe.actor.params == EN_PO_FIELD_BIG) && !Player_InBlockingCsMode(gPlayState, &player)) {
        UpdateBigPoeDodge(poe, player);
    }
}

static void UpdateFlame(void* actorPtr) {
    auto entry = sFlames.find(static_cast<Actor*>(actorPtr));
    if (entry == sFlames.end()) {
        return;
    }
    EnFdFire& flame = *static_cast<EnFdFire*>(actorPtr);
    if (flame.actionFunc == func_80A0E70C) {
        SteerFlame(flame.actor, entry->second);
    } else if (flame.actionFunc == EnFdFire_WaitToDie) {
        flame.deathTimer = std::min(flame.deathTimer, GROUND_BURN_FRAMES);
    }
}

// A flame reads its thrower every frame until it goes out, so it goes out before the thrower is freed.
static void PutOutFlames(const Actor* thrower) {
    for (auto& [flame, target] : sFlames) {
        if ((thrower == nullptr) || (flame->parent == thrower)) {
            reinterpret_cast<EnFdFire*>(flame)->actionFunc = EnFdFire_Disappear;
            flame->parent = nullptr;
        }
    }
}

static void OnPoeDestroyed(void* actor) {
    sPoes.erase(static_cast<const Actor*>(actor));
    PutOutFlames(static_cast<const Actor*>(actor));
}

static void RegisterSamusPoe() {
    const bool active = IsActive();
    if (!active) {
        PutOutFlames(nullptr);
    }
    sPoes.clear();
    sBigPoes.clear();
    sFlames.clear();
    COND_ID_HOOK(OnActorUpdate, ACTOR_EN_POH, active, UpdatePoe);
    COND_ID_HOOK(OnActorUpdate, ACTOR_EN_PO_FIELD, active, UpdateFieldPoe);
    COND_ID_HOOK(OnActorUpdate, ACTOR_EN_FD_FIRE, active, UpdateFlame);
    COND_ID_HOOK(OnActorDestroy, ACTOR_EN_POH, active, OnPoeDestroyed);
    COND_ID_HOOK(OnActorDestroy, ACTOR_EN_PO_FIELD, active,
                 [](void* actor) { sBigPoes.erase(static_cast<const Actor*>(actor)); });
    COND_ID_HOOK(OnActorDestroy, ACTOR_EN_FD_FIRE, active,
                 [](void* actor) { sFlames.erase(static_cast<Actor*>(actor)); });
    COND_HOOK(OnSceneInit, active, [](int16_t) {
        sPoes.clear();
        sBigPoes.clear();
        sFlames.clear();
    });
}

static RegisterShipInitFunc initFunc(RegisterSamusPoe,
                                     { CVAR_PLAYABLE_SAMUS_NAME, CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_NAME });
