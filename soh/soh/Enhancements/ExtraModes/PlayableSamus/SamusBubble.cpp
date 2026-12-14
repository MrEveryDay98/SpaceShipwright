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
#include "overlays/actors/ovl_En_Bb/z_en_bb.h"
extern PlayState* gPlayState;
void EnBb_Blue(EnBb* bubble, PlayState* play);
void EnBb_Red(EnBb* bubble, PlayState* play);
void EnBb_White(EnBb* bubble, PlayState* play);
void EnBb_Green(EnBb* bubble, PlayState* play);
void EnBb_FaceWaypoint(EnBb* bubble);
}

static constexpr f32 SPEED_SCALE = 1.5f;
// Every Bubble bites 3x as hard (vanilla 8).
static constexpr u8 VANILLA_BITE_DAMAGE = 8;
static constexpr u8 BITE_DAMAGE_SCALE = 3;
// EnBb's BBRED_ATTACK: out of the lava and bouncing.
static constexpr s16 RED_ATTACK_STATE = 1;
// Gravity 2.25x and launches 1.5x reach vanilla's bounce height and length in two-thirds the time.
static constexpr f32 RED_GRAVITY = -1.0f * SPEED_SCALE * SPEED_SCALE;
static constexpr f32 RED_MAX_SPEED = 5.0f * SPEED_SCALE;
static constexpr f32 RED_MIN_SPEED = 2.0f;
// Each bounce turns it at her, give or take this much.
static constexpr s16 RED_AIM_SPREAD = 0x600;
// Vanilla's white Bubbles fly their paths at 10 a frame; Blue charges and the big green one's path use the same scale.
static constexpr f32 PATH_SPEED = 10.0f;
static constexpr f32 BLUE_CHARGE_MIN_SPEED = 6.0f;
static constexpr f32 BLUE_EXTRA_ACCEL = 0.25f;
// Every other leg of its path, a white Bubble in range and sight swoops at her instead, then carries on.
static constexpr f32 WHITE_SWOOP_RANGE = 400.0f;
static constexpr f32 CHEST_HEIGHT = 30.0f;
static constexpr f32 MAX_LEAD_FRAMES = 20.0f;
// A longer step than this is a warp or void-out, not movement.
static constexpr f32 MAX_STEP = 100.0f;

struct BubbleState {
    bool attacking = false;
    f32 prevVelocityY = 0.0f;
    // -1 until its first update, so its starting leg isn't taken for a new one.
    s16 waypoint = -1;
    bool swoopNext = true;
    f32 prevBobPhase = 0.0f;
    bool orbiting = false;
};

static std::unordered_map<const Actor*, BubbleState> sStates;

[[nodiscard]] static bool IsActive() {
    return CVAR_PLAYABLE_SAMUS_VALUE && CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_VALUE;
}

// Her chest when something reaching her in about `frames` gets there, along her last step.
[[nodiscard]] static Vec3f LeadChest(Player& player, f32 frames) {
    const Vec3f& pos = player.actor.world.pos;
    Vec3f step = { pos.x - player.actor.prevPos.x, 0.0f, pos.z - player.actor.prevPos.z };
    if ((SQ(step.x) + SQ(step.z)) > SQ(MAX_STEP)) {
        step = { 0.0f, 0.0f, 0.0f };
    }
    const f32 lead = std::min(frames, MAX_LEAD_FRAMES);
    return { pos.x + step.x * lead, pos.y + CHEST_HEIGHT, pos.z + step.z * lead };
}

[[nodiscard]] static bool HasLineOfSight(const Vec3f& from, const Vec3f& to) {
    Vec3f a = from;
    Vec3f b = to;
    Vec3f hit;
    CollisionPoly* poly;
    s32 bgId;
    return !BgCheck_EntityLineTest1(&gPlayState->colCtx, &a, &b, &hit, &poly, true, true, true, true, &bgId);
}

// Each launch and bounce goes 1.5x as fast at her, landing where she'll be.
static void BounceRed(EnBb& bubble, BubbleState& state, Player& player) {
    Actor& actor = bubble.actor;
    const bool attacking = (bubble.actionFunc == EnBb_Red) && (bubble.actionState == RED_ATTACK_STATE);
    const bool launched = attacking && (actor.velocity.y > 0.0f) && (!state.attacking || (state.prevVelocityY <= 0.0f));
    state.attacking = attacking;
    if (!attacking) {
        return;
    }
    if (launched) {
        const f32 vanillaLaunch = actor.velocity.y - actor.gravity;
        const f32 launch = vanillaLaunch * SPEED_SCALE;
        const f32 velocityY = launch + RED_GRAVITY;
        actor.world.pos.y += velocityY - actor.velocity.y;
        actor.velocity.y = velocityY;
        const f32 airFrames = std::max(2.0f * launch / -RED_GRAVITY, 1.0f);
        Vec3f target = LeadChest(player, airFrames);
        const s16 yaw = static_cast<s16>(Math_Vec3f_Yaw(&actor.world.pos, &target) +
                                         static_cast<s16>(Rand_CenteredFloat(2.0f * RED_AIM_SPREAD)));
        actor.world.rot.y = actor.shape.rot.y = yaw;
        actor.speedXZ =
            std::clamp(Math_Vec3f_DistXZ(&actor.world.pos, &target) / airFrames, RED_MIN_SPEED, RED_MAX_SPEED);
    }
    actor.gravity = RED_GRAVITY;
    state.prevVelocityY = actor.velocity.y;
}

static void SwoopAtHer(EnBb& bubble, Player& player) {
    const Path& path = gPlayState->setupPathList[bubble.path];
    const f32 frames =
        Math_Vec3f_DistXYZ(&bubble.actor.world.pos, &player.actor.world.pos) / (PATH_SPEED * SPEED_SCALE);
    bubble.waypointPos = LeadChest(player, frames);
    // Back one, so its next leg returns to the point it skipped.
    bubble.waypoint = (bubble.waypoint == 0) ? static_cast<u8>(path.count - 1) : static_cast<u8>(bubble.waypoint - 1);
    EnBb_FaceWaypoint(&bubble);
}

// Flies its path 1.5x as fast, waits two-thirds as long, swoops at her every other leg, and bites with ice.
static void UpdateWhite(EnBb& bubble, BubbleState& state, Player& player) {
    Actor& actor = bubble.actor;
    if ((bubble.actionFunc != EnBb_White) || (actor.colChkInfo.health == 0)) {
        state.waypoint = bubble.waypoint;
        return;
    }
    bubble.collider.elements[0].info.toucher.effect = HIT_SPECIAL_EFFECT_ICE;
    if ((actor.speedXZ == 0.0f) && (bubble.maxSpeed != 0.0f)) {
        // Vanilla only bites while knocked back, so its path never hurt; this bites while it flies a leg, not while it
        // waits, so it can't freeze her again and again.
        CollisionCheck_SetAT(gPlayState, &gPlayState->colChkCtx, &bubble.collider.base);
    }
    if ((state.waypoint >= 0) && (bubble.waypoint != state.waypoint)) {
        Vec3f chest = player.actor.world.pos;
        chest.y += CHEST_HEIGHT;
        if (state.swoopNext && (Math_Vec3f_DistXYZ(&actor.world.pos, &chest) < WHITE_SWOOP_RANGE) &&
            HasLineOfSight(actor.world.pos, chest)) {
            SwoopAtHer(bubble, player);
            state.swoopNext = false;
        } else {
            state.swoopNext = true;
        }
        state.waypoint = bubble.waypoint;
    }
    if (bubble.maxSpeed == PATH_SPEED) {
        bubble.maxSpeed = PATH_SPEED * SPEED_SCALE;
    } else if ((bubble.maxSpeed == 0.0f) && (bubble.timer > 1) && (gPlayState->gameplayFrames & 1)) {
        bubble.timer--;
    }
}

static void UpdateBlue(EnBb& bubble) {
    if ((bubble.actionFunc != EnBb_Blue) || (bubble.maxSpeed < BLUE_CHARGE_MIN_SPEED)) {
        return;
    }
    if (bubble.maxSpeed < BLUE_CHARGE_MIN_SPEED * SPEED_SCALE) {
        bubble.maxSpeed *= SPEED_SCALE;
    }
    Math_StepToF(&bubble.actor.speedXZ, bubble.maxSpeed, BLUE_EXTRA_ACCEL);
}

// Its orbit, and the big one's path, run 1.5x as fast.
static void UpdateGreen(EnBb& bubble, BubbleState& state) {
    const bool orbiting = bubble.actionFunc == EnBb_Green;
    if (orbiting && state.orbiting) {
        const f32 step = bubble.bobPhase - state.prevBobPhase;
        if ((step > 0.0f) && (step < 1.0f)) {
            bubble.bobPhase += step * (SPEED_SCALE - 1.0f);
        }
        if (bubble.maxSpeed == PATH_SPEED) {
            bubble.maxSpeed = PATH_SPEED * SPEED_SCALE;
        }
    }
    state.orbiting = orbiting;
    state.prevBobPhase = bubble.bobPhase;
}

[[nodiscard]] static bool IsBubble(const Actor& actor) {
    return (actor.id == ACTOR_EN_BB) && (actor.params < ENBB_FLAME_TRAIL);
}

static void SharpenBite(void* actorPtr) {
    EnBb& bubble = *static_cast<EnBb*>(actorPtr);
    if (IsBubble(bubble.actor)) {
        bubble.collider.elements[0].info.toucher.damage = VANILLA_BITE_DAMAGE * BITE_DAMAGE_SCALE;
    }
}

static void UpdateBubble(void* actorPtr) {
    EnBb& bubble = *static_cast<EnBb*>(actorPtr);
    BubbleState& state = sStates[&bubble.actor];
    Player& player = *GET_PLAYER(gPlayState);
    switch (bubble.actor.params) {
        case ENBB_RED:
            BounceRed(bubble, state, player);
            break;
        case ENBB_WHITE:
            UpdateWhite(bubble, state, player);
            break;
        case ENBB_BLUE:
            UpdateBlue(bubble);
            break;
        case ENBB_GREEN:
        case ENBB_GREEN_BIG:
            UpdateGreen(bubble, state);
            break;
        default:
            break;
    }
}

// Bubbles still in the scene bite as in vanilla again when this turns off.
static void RestoreVanillaBites() {
    if (gPlayState == nullptr) {
        return;
    }
    for (Actor* actor = gPlayState->actorCtx.actorLists[ACTORCAT_ENEMY].head; actor != nullptr; actor = actor->next) {
        if (!IsBubble(*actor)) {
            continue;
        }
        ColliderInfo& bite = reinterpret_cast<EnBb*>(actor)->collider.elements[0].info;
        bite.toucher.damage = VANILLA_BITE_DAMAGE;
        if (actor->params == ENBB_WHITE) {
            bite.toucher.effect = HIT_SPECIAL_EFFECT_NONE;
        }
    }
}

static void RegisterSamusBubble() {
    const bool active = IsActive();
    sStates.clear();
    if (!active) {
        RestoreVanillaBites();
    }
    COND_ID_HOOK(OnActorInit, ACTOR_EN_BB, active, SharpenBite);
    COND_ID_HOOK(OnActorUpdate, ACTOR_EN_BB, active, UpdateBubble);
    COND_ID_HOOK(OnActorDestroy, ACTOR_EN_BB, active,
                 [](void* actor) { sStates.erase(static_cast<const Actor*>(actor)); });
    COND_HOOK(OnSceneInit, active, [](int16_t) { sStates.clear(); });
}

static RegisterShipInitFunc initFunc(RegisterSamusBubble,
                                     { CVAR_PLAYABLE_SAMUS_NAME, CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_NAME });
