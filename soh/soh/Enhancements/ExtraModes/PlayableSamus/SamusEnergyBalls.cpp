#include <cmath>

#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusBeam.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusParry.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusPrismLens.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ShipInit.hpp"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "overlays/actors/ovl_Boss_Ganon/z_boss_ganon.h"
#include "overlays/actors/ovl_En_Fhg_Fire/z_en_fhg_fire.h"
extern PlayState* gPlayState;
}

// Ganondorf's and Phantom Ganon's energy balls return only to Samus's parry or a beam shot (not a missile). Either
// reads to the ball as a sword hit, since its toucher lacks the shield flag that would only block it.
static constexpr f32 PARRY_BALL_RANGE = 100.0f;
static constexpr s16 PARRY_BALL_HALF_ANGLE = 0x3000;
static constexpr f32 CHEST_HEIGHT = 40.0f;
static constexpr s16 GANON_LIGHT_BALL_FIRST = 0x64;
static constexpr s16 GANON_LIGHT_BALL_END = 0xC8;
static constexpr s16 GANON_BIG_BALL_FIRST = 0x104;
static constexpr s16 GANON_SPECIAL_BALLS[] = { 0x12C, 0x190 };

static ColliderInfo sParryHitInfo;

[[nodiscard]] static bool IsGanonEnergyBall(s16 params) {
    if ((params >= GANON_LIGHT_BALL_FIRST) && (params < GANON_LIGHT_BALL_END)) {
        return true;
    }
    for (const s16 special : GANON_SPECIAL_BALLS) {
        if (params == special) {
            return false;
        }
    }
    return params >= GANON_BIG_BALL_FIRST;
}

[[nodiscard]] static ColliderCylinder* EnergyBallCollider(Actor& actor) {
    if ((actor.id == ACTOR_BOSS_GANON) && IsGanonEnergyBall(actor.params)) {
        return &reinterpret_cast<BossGanon&>(actor).collider;
    }
    if ((actor.id == ACTOR_EN_FHG_FIRE) && (actor.params == FHGFIRE_ENERGY_BALL)) {
        return &reinterpret_cast<EnFhgFire&>(actor).collider;
    }
    return nullptr;
}

[[nodiscard]] static bool IsParryingBall(const Player& player, const Actor& ball) {
    if (!SamusParry_IsWindowOpen() && !SamusPrismLens_IsRaised()) {
        return false;
    }
    Vec3f chest = { player.actor.world.pos.x, player.actor.world.pos.y + CHEST_HEIGHT, player.actor.world.pos.z };
    Vec3f ballPos = ball.world.pos;
    if (Math_Vec3f_DistXYZ(&chest, &ballPos) > PARRY_BALL_RANGE) {
        return false;
    }
    const s16 yawToBall = Math_Vec3f_Yaw(&chest, &ballPos);
    return std::abs(static_cast<s16>(yawToBall - player.actor.shape.rot.y)) < PARRY_BALL_HALF_ANGLE;
}

[[nodiscard]] static bool IsBeamShot(const Actor* attacker) {
    return (attacker != nullptr) && (attacker->id == SamusBeam_GetActorId()) &&
           (attacker->params != SAMUS_SHOT_MISSILE) && (attacker->params != SAMUS_SHOT_SUPER_MISSILE);
}

// Runs just before the ball's update, after this frame's collision check.
static void ReturnBallsOnlyToParry(void* actorPtr, bool* result) {
    Actor& ball = *static_cast<Actor*>(actorPtr);
    ColliderCylinder* collider = EnergyBallCollider(ball);
    Player* player = GET_PLAYER(gPlayState);
    if ((collider == nullptr) || !PlayableSamus_UsesSamusSkeleton(player->skelAnime)) {
        return;
    }

    const bool beamHit = (collider->base.acFlags & AC_HIT) && IsBeamShot(collider->base.ac);
    collider->base.acFlags &= ~AC_HIT;
    if (beamHit || IsParryingBall(*player, ball)) {
        collider->base.acFlags |= AC_HIT;
        collider->base.ac = &player->actor;
        collider->info.acHitInfo = &sParryHitInfo;
    }
}

static void RegisterSamusEnergyBalls() {
    COND_HOOK(ShouldActorUpdate, CVAR_PLAYABLE_SAMUS_VALUE, ReturnBallsOnlyToParry);
    COND_VB_SHOULD(VB_BOTTLE_REFLECT_ENERGY_BALL, CVAR_PLAYABLE_SAMUS_VALUE, {
        if (PlayableSamus_UsesSamusSkeleton(GET_PLAYER(gPlayState)->skelAnime)) {
            *should = false;
        }
    });
}

static RegisterShipInitFunc initFunc(RegisterSamusEnergyBalls, { CVAR_PLAYABLE_SAMUS_NAME });
