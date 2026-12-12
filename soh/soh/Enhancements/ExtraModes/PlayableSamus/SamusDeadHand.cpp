#include <algorithm>
#include <cmath>
#include <optional>
#include <unordered_map>

#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusAudio.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ShipInit.hpp"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "overlays/actors/ovl_En_Dh/z_en_dh.h"
#include "overlays/actors/ovl_En_Dha/z_en_dha.h"
#include "overlays/effects/ovl_Effect_Ss_HitMark/z_eff_ss_hitmark.h"
extern PlayState* gPlayState;
void EnDh_SetupBurrow(EnDh* deadHand);
void EnDha_Wait(EnDha* hand, PlayState* play);
void EnDha_Die(EnDha* hand, PlayState* play);
}

// Its actions, from z_en_dh.c.
enum DeadHandAction : u8 {
    DEAD_HAND_WAIT = 0,
    DEAD_HAND_BURROW = 2,
    DEAD_HAND_WALK = 3,
};

// Beyond this its head hides, and her shots glance off it.
static constexpr f32 HIDE_DISTANCE = 300.0f;
static constexpr u32 HIDDEN_HEAD_DMG_FLAGS = DMG_SLASH_MASTER | DMG_SPIN_MASTER | DMG_EXPLOSIVE;
// Kept at range this long while walking, it burrows and surfaces beside her.
static constexpr s16 TUNNEL_DELAY_FRAMES = 40;
// It surfaces this far from her toward its home whenever it tunnels to her or a hand grabs her, staying inside the
// square vanilla surfaces in.
static constexpr f32 SURFACE_DISTANCE = 150.0f;
static constexpr f32 ARENA_HALF_WIDTH = 300.0f;
static constexpr f32 MAX_FLOOR_STEP = 40.0f;
// Vanilla stops for good once she's been within its bite; it keeps walking after her, and hurries while she's held.
static constexpr f32 BITE_REACH = 100.0f;
static constexpr f32 WALK_SPEED = 1.0f;
static constexpr f32 HURRY_SPEED = 2.0f;
// A hand holding her drags her toward the Dead Hand, as far as its arm reaches.
static constexpr f32 DRAG_SPEED = 2.0f;
static constexpr f32 DRAG_STOP_DISTANCE = 60.0f;
static constexpr f32 HAND_REACH = 90.0f;
static constexpr f32 DRAG_WALL_CHECK_HEIGHT = 20.0f;
// Health it's left at by the hit that sends it to retreat, one step below each of vanilla's retreat thresholds.
static constexpr s32 RETREAT_HEALTH[] = { 14, 8, 2 };
// A killed hand rises again after half vanilla's 300 frames sunk.
static constexpr f32 SUNK_OFFSET = -12000.0f;

struct DeadHandState {
    bool hidden = false;
    u32 headDmgFlags = 0;
    bool tunneling = false;
    s16 farFrames = 0;
};

static std::unordered_map<const Actor*, DeadHandState> sStates;
static std::optional<u32> sHeldFrame;
static std::optional<u32> sDraggedFrame;

[[nodiscard]] static bool IsActive() {
    return CVAR_PLAYABLE_SAMUS_VALUE && CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_VALUE;
}

[[nodiscard]] static bool IsHeldByHand() {
    return sHeldFrame.has_value() && (gPlayState->gameplayFrames - *sHeldFrame <= 1);
}

// The hidden head bounces everything, and only takes hits whose damage table entry is a sword's or an explosive's, so
// no shot is turned into a slash with damage on the way.
static void SetHeadHidden(EnDh& deadHand, DeadHandState& state, bool hidden) {
    if (hidden == state.hidden) {
        return;
    }
    state.hidden = hidden;
    ColliderJntSph& head = deadHand.collider2;
    ColliderInfo& info = head.elements[0].info;
    if (hidden) {
        state.headDmgFlags = info.bumper.dmgFlags;
        info.bumper.dmgFlags &= HIDDEN_HEAD_DMG_FLAGS;
        head.base.acFlags |= AC_HARD;
        info.bumperFlags |= BUMP_NO_HITMARK;
    } else {
        info.bumper.dmgFlags = state.headDmgFlags;
        head.base.acFlags &= ~AC_HARD;
        info.bumperFlags &= ~BUMP_NO_HITMARK;
    }
}

// A hit on the hidden head glances off before its update sees it, after the damage rules have run.
static void DeflectFromHiddenHead(EnDh& deadHand) {
    ColliderJntSph& head = deadHand.collider2;
    if (!(head.base.acFlags & AC_BOUNCED)) {
        return;
    }
    ColliderInfo& info = head.elements[0].info;
    Vec3f hitPos = { static_cast<f32>(info.bumper.hitPos.x), static_cast<f32>(info.bumper.hitPos.y),
                     static_cast<f32>(info.bumper.hitPos.z) };
    head.base.acFlags &= ~(AC_HIT | AC_BOUNCED);
    info.bumperFlags &= ~BUMP_HIT;
    deadHand.actor.colChkInfo.damage = 0;
    deadHand.actor.colChkInfo.damageEffect = 0;
    EffectSsHitMark_SpawnFixedScale(gPlayState, EFFECT_HITMARK_METAL, &hitPos);
    if (!SamusAudio_Play(SamusSfx::DudShot)) {
        Audio_PlayActorSound2(&deadHand.actor, NA_SE_IT_SHIELD_REFLECT_SW);
    }
}

// One surfacing can only take it down to its next retreat, so a stream of shots can't kill it in one go.
static void CapDamageAtRetreat(EnDh& deadHand) {
    Actor& actor = deadHand.actor;
    const u8 effect = actor.colChkInfo.damageEffect;
    if (!(deadHand.collider2.base.acFlags & AC_HIT) || deadHand.retreat || (effect == 0) || (effect == 6)) {
        return;
    }
    const s32 health = actor.colChkInfo.health;
    for (const s32 retreatHealth : RETREAT_HEALTH) {
        if (health > retreatHealth) {
            actor.colChkInfo.damage = std::min<s32>(actor.colChkInfo.damage, health - retreatHealth);
            return;
        }
    }
}

// Moves it, still underground, to surface beside her instead of where vanilla placed it.
static void MoveBeside(EnDh& deadHand, Player& player) {
    Actor& actor = deadHand.actor;
    Vec3f her = player.actor.world.pos;
    Vec3f home = actor.home.pos;
    const s16 towardHome = Math_Vec3f_Yaw(&her, &home);
    Vec3f spot = { her.x + Math_SinS(towardHome) * SURFACE_DISTANCE, actor.world.pos.y + MAX_FLOOR_STEP,
                   her.z + Math_CosS(towardHome) * SURFACE_DISTANCE };
    spot.x = std::clamp(spot.x, home.x - ARENA_HALF_WIDTH, home.x + ARENA_HALF_WIDTH);
    spot.z = std::clamp(spot.z, home.z - ARENA_HALF_WIDTH, home.z + ARENA_HALF_WIDTH);
    CollisionPoly* poly;
    const f32 floorY = BgCheck_EntityRaycastFloor1(&gPlayState->colCtx, &poly, &spot);
    if (fabsf(floorY - actor.world.pos.y) > MAX_FLOOR_STEP) {
        return;
    }
    actor.world.pos = { spot.x, floorY, spot.z };
    actor.prevPos = actor.world.pos;
    actor.xzDistToPlayer = Actor_WorldDistXZToActor(&actor, &player.actor);
    actor.yawTowardsPlayer = Actor_WorldYawTowardActor(&actor, &player.actor);
    actor.shape.rot.y = actor.world.rot.y = actor.yawTowardsPlayer;
}

static void BeforeDeadHandUpdate(void* actorPtr, bool* result) {
    EnDh& deadHand = *static_cast<EnDh*>(actorPtr);
    if (!*result) {
        return;
    }
    DeadHandState& state = sStates[&deadHand.actor];
    if (state.hidden) {
        DeflectFromHiddenHead(deadHand);
    }
    CapDamageAtRetreat(deadHand);
    const bool surfacing = (deadHand.curAction == DEAD_HAND_WAIT) && (deadHand.actionState == 0) &&
                           ((deadHand.actor.params == ENDH_START_ATTACK_GRAB) || state.tunneling);
    if (surfacing) {
        state.tunneling = false;
        MoveBeside(deadHand, *GET_PLAYER(gPlayState));
    }
}

static void UpdateDeadHand(void* actorPtr) {
    EnDh& deadHand = *static_cast<EnDh*>(actorPtr);
    DeadHandState& state = sStates[&deadHand.actor];
    Player& player = *GET_PLAYER(gPlayState);
    const bool alive = (deadHand.actor.update != nullptr) && (deadHand.actor.colChkInfo.health > 0);
    SetHeadHidden(deadHand, state, alive && (deadHand.actor.xzDistToPlayer > HIDE_DISTANCE));
    if (!alive || Player_InBlockingCsMode(gPlayState, &player)) {
        state.farFrames = 0;
        return;
    }
    // Its burrow ends in vanilla's wait underground; it rises at once, without the grab's forced lock-on.
    if (state.tunneling && (deadHand.curAction == DEAD_HAND_WAIT) && (deadHand.actor.params == ENDH_WAIT_UNDERGROUND)) {
        deadHand.actor.params = ENDH_START_ATTACK_BOMB;
    } else if ((deadHand.curAction != DEAD_HAND_BURROW) && (deadHand.curAction != DEAD_HAND_WAIT)) {
        state.tunneling = false;
    }
    if (deadHand.curAction != DEAD_HAND_WALK) {
        state.farFrames = 0;
        return;
    }

    const bool held = IsHeldByHand();
    if (!held && (deadHand.actor.xzDistToPlayer > HIDE_DISTANCE)) {
        if (++state.farFrames >= TUNNEL_DELAY_FRAMES) {
            state.farFrames = 0;
            state.tunneling = true;
            EnDh_SetupBurrow(&deadHand);
            return;
        }
    } else {
        state.farFrames = 0;
    }
    if (deadHand.actor.xzDistToPlayer > BITE_REACH) {
        deadHand.actor.speedXZ = held ? HURRY_SPEED : WALK_SPEED;
        deadHand.skelAnime.playSpeed = deadHand.actor.speedXZ / WALK_SPEED;
    } else {
        deadHand.skelAnime.playSpeed = 1.0f;
    }
}

[[nodiscard]] static bool IsLiveDeadHand(const Actor* actor) {
    return (actor != nullptr) && (actor->id == ACTOR_EN_DH) && (actor->update != nullptr) &&
           (actor->colChkInfo.health > 0);
}

[[nodiscard]] static bool CanBeDraggedTo(const Player& player, const Vec3f& to) {
    Vec3f from = player.actor.world.pos;
    Vec3f fromHigh = { from.x, from.y + DRAG_WALL_CHECK_HEIGHT, from.z };
    Vec3f toHigh = { to.x, to.y + DRAG_WALL_CHECK_HEIGHT, to.z };
    Vec3f hitPos;
    CollisionPoly* poly;
    if (BgCheck_AnyLineTest1(&gPlayState->colCtx, &fromHigh, &toHigh, &hitPos, &poly, true)) {
        return false;
    }
    Vec3f probe = { to.x, to.y + MAX_FLOOR_STEP, to.z };
    return fabsf(BgCheck_EntityRaycastFloor1(&gPlayState->colCtx, &poly, &probe) - from.y) <= MAX_FLOOR_STEP;
}

static void DragTowardDeadHand(const EnDha& hand, Player& player) {
    const Actor* deadHand = hand.actor.parent;
    if (!IsLiveDeadHand(deadHand)) {
        return;
    }
    const Vec3f& her = player.actor.world.pos;
    const f32 dx = deadHand->world.pos.x - her.x;
    const f32 dz = deadHand->world.pos.z - her.z;
    const f32 distance = sqrtf(SQ(dx) + SQ(dz));
    if (distance <= DRAG_STOP_DISTANCE) {
        return;
    }
    const f32 step = std::min(DRAG_SPEED, distance - DRAG_STOP_DISTANCE);
    Vec3f next = { her.x + dx / distance * step, her.y, her.z + dz / distance * step };
    const f32 rx = next.x - hand.actor.world.pos.x;
    const f32 rz = next.z - hand.actor.world.pos.z;
    const f32 reach = sqrtf(SQ(rx) + SQ(rz));
    if (reach > HAND_REACH) {
        next.x = hand.actor.world.pos.x + rx / reach * HAND_REACH;
        next.z = hand.actor.world.pos.z + rz / reach * HAND_REACH;
    }
    if (!CanBeDraggedTo(player, next)) {
        return;
    }
    player.actor.world.pos.x = next.x;
    player.actor.world.pos.z = next.z;
}

static void UpdateHand(void* actorPtr) {
    EnDha& hand = *static_cast<EnDha*>(actorPtr);
    Player& player = *GET_PLAYER(gPlayState);
    const u32 frame = gPlayState->gameplayFrames;
    if (hand.actionFunc == EnDha_Die) {
        const Actor* deadHand = hand.actor.parent;
        if (((deadHand == nullptr) || (deadHand->params != ENDH_DEATH)) && (hand.actor.shape.yOffset <= SUNK_OFFSET) &&
            (hand.actionTimer > 1)) {
            hand.actionTimer--;
        }
        return;
    }
    if ((hand.actionFunc != EnDha_Wait) || (hand.unk_1CC == 0) ||
        !(player.stateFlags2 & PLAYER_STATE2_GRABBED_BY_ENEMY) || (hand.actor.xzDistToPlayer > BITE_REACH) ||
        Player_InBlockingCsMode(gPlayState, &player)) {
        return;
    }
    sHeldFrame = frame;
    if (sDraggedFrame != frame) {
        sDraggedFrame = frame;
        DragTowardDeadHand(hand, player);
    }
}

static void RestoreAllHeads() {
    for (auto& [actor, state] : sStates) {
        SetHeadHidden(*reinterpret_cast<EnDh*>(const_cast<Actor*>(actor)), state, false);
    }
    sStates.clear();
    sHeldFrame.reset();
    sDraggedFrame.reset();
}

static void RegisterSamusDeadHand() {
    const bool active = IsActive();
    // Dead Hands still in the scene show their heads again when this turns off.
    RestoreAllHeads();
    COND_ID_HOOK(ShouldActorUpdate, ACTOR_EN_DH, active, BeforeDeadHandUpdate);
    COND_ID_HOOK(OnActorUpdate, ACTOR_EN_DH, active, UpdateDeadHand);
    COND_ID_HOOK(OnActorUpdate, ACTOR_EN_DHA, active, UpdateHand);
    COND_ID_HOOK(OnActorDestroy, ACTOR_EN_DH, active,
                 [](void* actor) { sStates.erase(static_cast<const Actor*>(actor)); });
    COND_HOOK(OnSceneInit, active, [](int16_t) {
        sStates.clear();
        sHeldFrame.reset();
        sDraggedFrame.reset();
    });
}

static RegisterShipInitFunc initFunc(RegisterSamusDeadHand,
                                     { CVAR_PLAYABLE_SAMUS_NAME, CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_NAME });
