#include <algorithm>
#include <cmath>
#include <unordered_map>

#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusContactDamage.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ShipInit.hpp"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "overlays/actors/ovl_En_Bom/z_en_bom.h"
#include "overlays/actors/ovl_En_Dodojr/z_en_dodojr.h"
extern PlayState* gPlayState;
void EnDodojr_CrawlTowardsTarget(EnDodojr* babyDodongo, PlayState* play);
void EnDodojr_JumpAttackBounce(EnDodojr* babyDodongo, PlayState* play);
void EnDodojr_DropItem(EnDodojr* babyDodongo, PlayState* play);
void EnDodojr_SetupJumpAttackBounce(EnDodojr* babyDodongo);
}

// It crawls 1.5x as fast (vanilla 2.6, legs at 1.8) and turns 1.5x as fast.
static constexpr f32 CRAWL_SPEED = 3.9f;
static constexpr f32 CRAWL_ANIM_SPEED = 2.7f;
static constexpr f32 EXTRA_TURN_SHARE = 0.5f;
// From about 110 units it stops with a cry, then lunges in a low arc onto where she's heading. Vanilla only hops at 40.
static constexpr f32 LUNGE_MIN_DISTANCE = 40.0f;
static constexpr f32 LUNGE_MAX_DISTANCE = 110.0f;
static constexpr f32 LUNGE_MAX_HEIGHT_DIFF = 40.0f;
static constexpr s16 LUNGE_FACING = 0x1800;
static constexpr s16 WINDUP_FRAMES = 12;
static constexpr s16 WINDUP_TURN = 0x800;
static constexpr s16 LUNGE_COOLDOWN_FRAMES = 75;
static constexpr f32 LUNGE_VELOCITY = 9.0f;
static constexpr f32 MIN_LUNGE_SPEED = 4.0f;
static constexpr f32 MAX_LUNGE_SPEED = 11.0f;
static constexpr f32 MAX_LEAD_DISTANCE = 50.0f;
// Its hop bounces start at 3; the first landing ends the lunge.
static constexpr s16 LUNGE_BOUNCES = 3;
// A quarter heart for its bite and lunge (vanilla half). Touching it otherwise does nothing more.
static constexpr u8 BITE_DAMAGE = 4;
// Its death blast grows 12 a frame instead of 8 (to 120 instead of 80): EnBom adds shape.rot.z to the growth.
static constexpr s16 BLAST_GROWTH_BONUS = 4;
static constexpr f32 SPAWN_MATCH_DISTANCE = 1.0f;

enum class Lunge : u8 { None, Windup, Flying };

struct BabyDodongoState {
    Lunge lunge = Lunge::None;
    s16 frames = 0;
    s16 cooldown = 0;
    s16 yawBefore = 0;
    bool wasCrawling = false;
};

static std::unordered_map<const Actor*, BabyDodongoState> sStates;

[[nodiscard]] static bool IsActive() {
    return CVAR_PLAYABLE_SAMUS_VALUE && CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_VALUE;
}

static void BeforeBabyDodongoUpdate(void* actorPtr, bool* result) {
    if (!*result) {
        return;
    }
    EnDodojr& babyDodongo = *static_cast<EnDodojr*>(actorPtr);
    BabyDodongoState& state = sStates[&babyDodongo.actor];
    state.yawBefore = babyDodongo.actor.world.rot.y;
    state.wasCrawling = babyDodongo.actionFunc == EnDodojr_CrawlTowardsTarget;
}

[[nodiscard]] static bool CanLunge(const EnDodojr& babyDodongo, const BabyDodongoState& state, const Player& player) {
    const Actor& actor = babyDodongo.actor;
    return (state.cooldown == 0) && (babyDodongo.bomb == nullptr) && (actor.xzDistToPlayer > LUNGE_MIN_DISTANCE) &&
           (actor.xzDistToPlayer < LUNGE_MAX_DISTANCE) &&
           (fabsf(player.actor.world.pos.y - actor.world.pos.y) < LUNGE_MAX_HEIGHT_DIFF) &&
           (ABS(static_cast<s16>(actor.yawTowardsPlayer - actor.world.rot.y)) < LUNGE_FACING) &&
           !Player_InBlockingCsMode(gPlayState, const_cast<Player*>(&player));
}

static void Launch(EnDodojr& babyDodongo, const Player& player) {
    Actor& actor = babyDodongo.actor;
    Audio_PlayActorSound2(&actor, NA_SE_EN_DODO_M_CRY);
    EnDodojr_SetupJumpAttackBounce(&babyDodongo);
    babyDodongo.actionFunc = EnDodojr_JumpAttackBounce;
    // Its hop applies gravity twice a frame, once in its update and once in the hop itself.
    const f32 flightFrames = LUNGE_VELOCITY / -actor.gravity;
    Vec3f target = player.actor.world.pos;
    f32 leadX = (player.actor.world.pos.x - player.actor.prevPos.x) * flightFrames;
    f32 leadZ = (player.actor.world.pos.z - player.actor.prevPos.z) * flightFrames;
    const f32 lead = sqrtf(leadX * leadX + leadZ * leadZ);
    if (lead > MAX_LEAD_DISTANCE) {
        leadX *= MAX_LEAD_DISTANCE / lead;
        leadZ *= MAX_LEAD_DISTANCE / lead;
    }
    target.x += leadX;
    target.z += leadZ;
    actor.world.rot.y = actor.shape.rot.y = Math_Vec3f_Yaw(&actor.world.pos, &target);
    actor.speedXZ =
        std::clamp(Math_Vec3f_DistXZ(&actor.world.pos, &target) / flightFrames, MIN_LUNGE_SPEED, MAX_LUNGE_SPEED);
    actor.velocity.y = LUNGE_VELOCITY;
}

static void UpdateCrawl(EnDodojr& babyDodongo, BabyDodongoState& state, const Player& player) {
    Actor& actor = babyDodongo.actor;
    if (state.lunge == Lunge::Windup) {
        actor.speedXZ = 0.0f;
        babyDodongo.skelAnime.playSpeed = 0.0f;
        Math_SmoothStepToS(&actor.world.rot.y, actor.yawTowardsPlayer, 1, WINDUP_TURN, 0);
        actor.shape.rot.y = actor.world.rot.y;
        if (--state.frames <= 0) {
            state.lunge = Lunge::Flying;
            Launch(babyDodongo, player);
        }
        return;
    }
    // Vanilla steers by a fixed step each frame; this takes half of it again.
    if (state.wasCrawling) {
        actor.world.rot.y += static_cast<s16>((actor.world.rot.y - state.yawBefore) * EXTRA_TURN_SHARE);
        actor.shape.rot.y = actor.world.rot.y;
    }
    actor.speedXZ = CRAWL_SPEED;
    babyDodongo.skelAnime.playSpeed = CRAWL_ANIM_SPEED;
    if (CanLunge(babyDodongo, state, player)) {
        Audio_PlayActorSound2(&actor, NA_SE_EN_DODO_M_CRY);
        state.lunge = Lunge::Windup;
        state.frames = WINDUP_FRAMES;
        actor.speedXZ = 0.0f;
        babyDodongo.skelAnime.playSpeed = 0.0f;
    }
}

// The blast spawns this frame at its body; explosives update before enemies, so it hasn't gone off yet.
static void WidenDeathBlast(EnDodojr& babyDodongo) {
    for (Actor* actor = gPlayState->actorCtx.actorLists[ACTORCAT_EXPLOSIVE].head; actor != nullptr;
         actor = actor->next) {
        EnBom& bomb = *reinterpret_cast<EnBom*>(actor);
        if ((actor->id == ACTOR_EN_BOM) && (actor->params == BOMB_BODY) && (bomb.timer == 0) &&
            (Math_Vec3f_DistXYZ(&actor->world.pos, &babyDodongo.actor.world.pos) < SPAWN_MATCH_DISTANCE)) {
            actor->shape.rot.z = BLAST_GROWTH_BONUS;
            return;
        }
    }
}

static void UpdateBabyDodongo(void* actorPtr) {
    EnDodojr& babyDodongo = *static_cast<EnDodojr*>(actorPtr);
    BabyDodongoState& state = sStates[&babyDodongo.actor];
    const Player& player = *GET_PLAYER(gPlayState);
    if (state.cooldown > 0) {
        state.cooldown--;
    }
    if (babyDodongo.actionFunc == EnDodojr_CrawlTowardsTarget) {
        if (state.lunge == Lunge::Flying) {
            state.lunge = Lunge::None;
        }
        UpdateCrawl(babyDodongo, state, player);
        return;
    }
    if (state.lunge == Lunge::Windup) {
        state.lunge = Lunge::None;
    } else if ((state.lunge == Lunge::Flying) && (babyDodongo.actionFunc == EnDodojr_JumpAttackBounce) &&
               (babyDodongo.counter < LUNGE_BOUNCES)) {
        // Landed: it bounces on at its crawling pace.
        babyDodongo.actor.speedXZ = CRAWL_SPEED;
        state.lunge = Lunge::None;
        state.cooldown = LUNGE_COOLDOWN_FRAMES;
    }
    if ((babyDodongo.actionFunc == EnDodojr_DropItem) && (babyDodongo.timer3 == 8)) {
        WidenDeathBlast(babyDodongo);
    }
}

[[nodiscard]] static bool HurtsOnlyByBiting(const Actor&) {
    return true;
}

static void RegisterSamusBabyDodongo() {
    const bool active = IsActive();
    sStates.clear();
    COND_ID_HOOK(OnActorInit, ACTOR_EN_DODOJR, active,
                 [](void* actor) { static_cast<EnDodojr*>(actor)->collider.info.toucher.damage = BITE_DAMAGE; });
    SamusContactDamage_SetHarmlessCheck(ACTOR_EN_DODOJR, active ? HurtsOnlyByBiting : nullptr);
    COND_ID_HOOK(ShouldActorUpdate, ACTOR_EN_DODOJR, active, BeforeBabyDodongoUpdate);
    COND_ID_HOOK(OnActorUpdate, ACTOR_EN_DODOJR, active, UpdateBabyDodongo);
    COND_ID_HOOK(OnActorDestroy, ACTOR_EN_DODOJR, active,
                 [](void* actor) { sStates.erase(static_cast<const Actor*>(actor)); });
    COND_HOOK(OnSceneInit, active, [](int16_t) { sStates.clear(); });
}

static RegisterShipInitFunc initFunc(RegisterSamusBabyDodongo,
                                     { CVAR_PLAYABLE_SAMUS_NAME, CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_NAME });
