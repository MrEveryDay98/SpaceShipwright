#include <algorithm>
#include <cmath>
#include <unordered_map>

#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/MorphBall.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusEnemyAi.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusReDead.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/Enhancements/game-interactor/GameInteractor_Hooks.h"
#include "soh/ShipInit.hpp"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "overlays/actors/ovl_En_Rd/z_en_rd.h"
extern PlayState* gPlayState;
void EnRd_SetupWalkToPlayer(EnRd* reDead, PlayState* play);
void EnRd_SetupAttemptPlayerFreeze(EnRd* reDead);
void EnRd_SetupStandUp(EnRd* reDead);
void EnRd_SetupGrab(EnRd* reDead);
}

// Its actions, from z_en_rd.c.
enum ReDeadAction : u8 {
    REDEAD_IDLE = 0,
    REDEAD_WALK_TO_HOME = 2,
    REDEAD_WALK_TO_PARENT = 3,
    REDEAD_WALK_TO_PLAYER = 4,
    REDEAD_CROUCH = 6,
    REDEAD_GRAB = 8,
    REDEAD_DEAD = 10,
};
static constexpr s16 SOBBING_PARAMS = 2;

// It follows her this far from its home instead of 150.
static constexpr f32 LEASH_DISTANCE = 500.0f;
// Its scream reaches twice as far when she can see it and faces it.
static constexpr f32 SCREAM_DISTANCE = 300.0f;
static constexpr f32 VANILLA_SCREAM_DISTANCE = 150.0f;
static constexpr s16 SCREAM_FACING = 0x1554;
static constexpr u8 SCREAM_FREEZE_FRAMES = 40;
static constexpr u8 SCREAM_WAIT_FRAMES = 60;
static constexpr f32 EYE_HEIGHT = 50.0f;
// It walks twice as fast as vanilla's 0.4. Its walk toward her plays one frame per unit of speed, so its legs keep
// pace; its walk home plays at a fixed rate, which doubles too.
static constexpr f32 WALK_SPEED = 0.8f;
static constexpr f32 WALK_HOME_ANIM_SPEED = 1.0f;
// One dying sets the others nearby screaming instead of crouching over its body.
static constexpr f32 GROUP_CALL_DISTANCE = 600.0f;

// Instead of vanilla's grab, which holds her out of the morph ball and lets her mash free, it latches onto her like a
// Metroid: it holds her in place and bites until a bomb in the morph ball shakes it off, and rolls with the ball.
static constexpr const char* GRAB_START_ANIM = "__OTR__objects/object_rd/gGibdoRedeadGrabStartAnim";
static constexpr const char* GRAB_ATTACK_ANIM = "__OTR__objects/object_rd/gGibdoRedeadGrabAttackAnim";
static constexpr const char* GRAB_END_ANIM = "__OTR__objects/object_rd/gGibdoRedeadGrabEndAnim";
static constexpr f32 BITE_DAMAGE = 8.0f;
static constexpr s16 BITE_INTERVAL = 20;
static constexpr f32 BACK_HOLD_DISTANCE = 25.0f;
// Where its arms close in its grab, from its feet (vanilla holds an adult 25 behind his feet), so the ball sits in its
// arms against its chest; it tumbles around the ball with the roll.
static constexpr f32 BALL_HUG_HEIGHT = 52.0f;
static constexpr f32 BALL_HUG_FORWARD = 27.0f;
static constexpr f32 LATCHED_BALL_SPEED_SCALE = 0.5f;
static constexpr f32 SHAKEN_OFF_DISTANCE = 40.0f;
static constexpr u8 SHAKEN_OFF_GRAB_WAIT = 30;

struct ReDeadState {
    bool latched = false;
    bool biting = false;
    s16 biteTimer = 0;
};

static std::unordered_map<const Actor*, ReDeadState> sStates;
static EnRd* sLatched = nullptr;

bool SamusReDead_IsLatched() {
    return sLatched != nullptr;
}

f32 SamusReDead_BallSpeedScale() {
    return SamusReDead_IsLatched() ? LATCHED_BALL_SPEED_SCALE : 1.0f;
}

[[nodiscard]] static bool IsSamusActive() {
    return CVAR_PLAYABLE_SAMUS_VALUE != 0;
}

[[nodiscard]] static s16 RadiansToBinang(f32 radians) {
    return static_cast<s16>(static_cast<s32>(radians * (32768.0f / 3.14159265f)));
}

[[nodiscard]] static AnimationHeader* Anim(const char* path) {
    return reinterpret_cast<AnimationHeader*>(const_cast<char*>(path));
}

static void Bite(EnRd& reDead, Player& player) {
    f32 damage = BITE_DAMAGE;
    if (GameInteractor_Should(VB_DEAL_ATTACK_DAMAGE, true, &player.actor, &reDead.actor, &damage)) {
        gPlayState->damagePlayer(gPlayState, -static_cast<s32>(damage));
    }
    Rumble_Request(reDead.actor.xzDistToPlayer, 0xF0, 1, 0xC);
    Player_PlaySfx(&player.actor, NA_SE_VO_LI_DAMAGE_S + player.ageProperties->unk_92);
    Audio_PlayActorSound2(&reDead.actor, NA_SE_EN_REDEAD_ATTACK);
}

static void StartLatch(EnRd& reDead, ReDeadState& state) {
    EnRd_SetupGrab(&reDead);
    reDead.actor.flags &= ~ACTOR_FLAG_ATTENTION_ENABLED;
    state.latched = true;
    state.biting = false;
    sLatched = &reDead;
}

// Back into its vanilla grab's release, which plays the end of the grab and walks after her again.
static void ShakeOff(EnRd& reDead, ReDeadState& state, const Player& player) {
    state.latched = false;
    if (sLatched == &reDead) {
        sLatched = nullptr;
    }
    const s16 yaw = player.actor.shape.rot.y;
    reDead.actor.world.pos = player.actor.world.pos;
    reDead.actor.world.pos.x -= Math_SinS(yaw) * SHAKEN_OFF_DISTANCE;
    reDead.actor.world.pos.z -= Math_CosS(yaw) * SHAKEN_OFF_DISTANCE;
    reDead.actor.shape.rot.x = 0;
    reDead.actor.shape.rot.y = reDead.actor.world.rot.y = yaw;
    reDead.actor.speedXZ = 0.0f;
    Animation_Change(&reDead.skelAnime, Anim(GRAB_END_ANIM), 0.5f, 0.0f, Animation_GetLastFrame(Anim(GRAB_END_ANIM)),
                     ANIMMODE_ONCE_INTERP, 0.0f);
    reDead.grabState = 3;
    reDead.action = REDEAD_WALK_TO_PLAYER;
    reDead.grabWaitTimer = SHAKEN_OFF_GRAB_WAIT;
    Audio_PlayActorSound2(&reDead.actor, NA_SE_EN_REDEAD_DAMAGE);
}

static void HoldOn(EnRd& reDead, Player& player) {
    Actor& actor = reDead.actor;
    if (MorphBall_IsActive()) {
        const MorphBallView& view = MorphBall_GetView();
        const s16 yaw = RadiansToBinang(view.yaw);
        const s16 roll = RadiansToBinang(view.roll);
        const f32 up = BALL_HUG_HEIGHT * Math_CosS(roll) - BALL_HUG_FORWARD * Math_SinS(roll);
        const f32 ahead = BALL_HUG_HEIGHT * Math_SinS(roll) + BALL_HUG_FORWARD * Math_CosS(roll);
        actor.world.pos = { view.center.x - Math_SinS(yaw) * ahead, view.center.y - up,
                            view.center.z - Math_CosS(yaw) * ahead };
        actor.shape.rot.y = actor.world.rot.y = yaw;
        actor.shape.rot.x = roll;
        return;
    }
    // Held in place, as vanilla's grab holds her.
    player.actor.world.pos.x = player.actor.prevPos.x;
    player.actor.world.pos.z = player.actor.prevPos.z;
    player.linearVelocity = 0.0f;
    const s16 yaw = player.actor.shape.rot.y;
    actor.world.pos = { player.actor.world.pos.x - Math_SinS(yaw) * BACK_HOLD_DISTANCE, player.actor.world.pos.y,
                        player.actor.world.pos.z - Math_CosS(yaw) * BACK_HOLD_DISTANCE };
    actor.shape.rot.y = actor.world.rot.y = yaw;
    actor.shape.rot.x = 0;
}

// Run in place of its update while it's latched.
static void UpdateLatched(EnRd& reDead, ReDeadState& state) {
    Player& player = *GET_PLAYER(gPlayState);
    const bool ballBlast = MorphBall_IsActive() && SamusEnemyAi_BlastReaches(MorphBall_GetView().center);
    if (ballBlast || (player.stateFlags1 & PLAYER_STATE1_DEAD) || !PlayableSamus_UsesSamusSkeleton(player.skelAnime)) {
        ShakeOff(reDead, state, player);
        return;
    }
    if (SkelAnime_Update(&reDead.skelAnime) && !state.biting) {
        Animation_PlayLoop(&reDead.skelAnime, Anim(GRAB_ATTACK_ANIM));
        state.biting = true;
        state.biteTimer = 0;
    }
    HoldOn(reDead, player);
    if (state.biting && !Player_InBlockingCsMode(gPlayState, &player) && (DECR(state.biteTimer) == 0)) {
        Bite(reDead, player);
        state.biteTimer = BITE_INTERVAL;
    }
}

static void SkipUpdateWhileLatched(void* actorPtr, bool* result) {
    EnRd& reDead = *static_cast<EnRd*>(actorPtr);
    auto it = sStates.find(&reDead.actor);
    if (!*result || (it == sStates.end()) || !it->second.latched) {
        return;
    }
    *result = false;
    UpdateLatched(reDead, it->second);
}

[[nodiscard]] static bool IsActive() {
    return CVAR_PLAYABLE_SAMUS_VALUE && CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_VALUE;
}

// The states vanilla won't scream at or chase her in.
[[nodiscard]] static bool CanBeChased(const Player& player) {
    return !(player.stateFlags1 & (PLAYER_STATE1_DEAD | PLAYER_STATE1_HANGING_OFF_LEDGE | PLAYER_STATE1_CLIMBING_LEDGE |
                                   PLAYER_STATE1_JUMPING | PLAYER_STATE1_FREEFALL | PLAYER_STATE1_CLIMBING_LADDER)) &&
           !(player.stateFlags2 & PLAYER_STATE2_GRABBED_BY_ENEMY);
}

[[nodiscard]] static bool CanSee(const Actor& reDead, const Player& player) {
    Vec3f from = reDead.world.pos;
    Vec3f to = player.actor.world.pos;
    from.y += EYE_HEIGHT;
    to.y += EYE_HEIGHT;
    Vec3f hitPos;
    CollisionPoly* poly;
    return !BgCheck_AnyLineTest1(&gPlayState->colCtx, &from, &to, &hitPos, &poly, true);
}

[[nodiscard]] static bool SeesHerFacingIt(EnRd& reDead, Player& player, f32 maxDistance) {
    return (Actor_WorldDistXYZToActor(&reDead.actor, &player.actor) <= maxDistance) && CanBeChased(player) &&
           SamusEnemyAi_IsAimedAt(reDead.actor, player) && CanSee(reDead.actor, player);
}

// Its walking scream, as vanilla does it within 150.
static void Scream(EnRd& reDead, Player& player) {
    if (!(reDead.rdFlags & 0x80) && GameInteractor_Should(VB_REDEAD_GIBDO_FREEZE_LINK, true, &reDead)) {
        player.actor.freezeTimer = SCREAM_FREEZE_FRAMES;
        Player_SetAutoLockOnActor(gPlayState, &reDead.actor);
        player.autoLockOnActor = &reDead.actor;
        Rumble_Request(reDead.actor.xzDistToPlayer, 0xFF, 0x14, 0x96);
    }
    reDead.playerStunWaitTimer = SCREAM_WAIT_FRAMES;
    Audio_PlayActorSound2(&reDead.actor, NA_SE_EN_REDEAD_AIM);
}

static void Rouse(EnRd& reDead) {
    if (reDead.actor.params == SOBBING_PARAMS) {
        EnRd_SetupStandUp(&reDead);
    } else {
        EnRd_SetupAttemptPlayerFreeze(&reDead);
    }
}

// Vanilla sends the others to crouch over the body; they scream at her instead.
static void AnswerGroupCall(EnRd& reDead, Player& player) {
    Actor* parent = reDead.actor.parent;
    if ((parent == nullptr) || (parent->id != ACTOR_EN_RD) ||
        (reinterpret_cast<EnRd*>(parent)->action != REDEAD_DEAD)) {
        return;
    }
    reDead.actor.parent = nullptr;
    reDead.isMourning = 0;
    if (Actor_WorldDistXYZToActor(&reDead.actor, &player.actor) > GROUP_CALL_DISTANCE) {
        return;
    }
    if (reDead.action == REDEAD_WALK_TO_PLAYER) {
        if (reDead.playerStunWaitTimer == 0) {
            Scream(reDead, player);
        }
    } else {
        Rouse(reDead);
    }
}

static void Hasten(EnRd& reDead) {
    if (reDead.actor.speedXZ <= 0.0f) {
        return;
    }
    reDead.actor.speedXZ = WALK_SPEED;
    if (reDead.action == REDEAD_WALK_TO_HOME) {
        reDead.skelAnime.playSpeed = WALK_HOME_ANIM_SPEED;
    }
}

static void UpdateReDead(void* actorPtr) {
    EnRd& reDead = *static_cast<EnRd*>(actorPtr);
    ReDeadState& state = sStates[&reDead.actor];
    Player& player = *GET_PLAYER(gPlayState);
    if ((reDead.actor.update == nullptr) || (reDead.actor.colChkInfo.health == 0) ||
        Player_InBlockingCsMode(gPlayState, &player)) {
        return;
    }
    AnswerGroupCall(reDead, player);

    switch (reDead.action) {
        case REDEAD_IDLE:
        case REDEAD_CROUCH:
            if ((reDead.actor.parent == nullptr) && SeesHerFacingIt(reDead, player, SCREAM_DISTANCE)) {
                Rouse(reDead);
            }
            break;
        case REDEAD_WALK_TO_HOME:
            Hasten(reDead);
            // Vanilla turns back to her only within 150 of its home.
            if (CanBeChased(player) &&
                (Actor_WorldDistXYZToPoint(&player.actor, &reDead.actor.home.pos) < LEASH_DISTANCE)) {
                EnRd_SetupWalkToPlayer(&reDead, gPlayState);
            }
            break;
        case REDEAD_WALK_TO_PLAYER: {
            const s16 facing = reDead.actor.yawTowardsPlayer - reDead.actor.shape.rot.y - reDead.headYRotation -
                               reDead.upperBodyYRotation;
            if ((reDead.playerStunWaitTimer == 0) && (ABS(facing) < SCREAM_FACING) &&
                (Actor_WorldDistXYZToActor(&reDead.actor, &player.actor) > VANILLA_SCREAM_DISTANCE) &&
                SeesHerFacingIt(reDead, player, SCREAM_DISTANCE)) {
                Scream(reDead, player);
            }
            Hasten(reDead);
            break;
        }
        case REDEAD_WALK_TO_PARENT:
            Hasten(reDead);
            break;
        default:
            break;
    }
}

static void RegisterSamusReDead() {
    const bool active = IsActive();
    sStates.clear();
    sLatched = nullptr;
    COND_ID_HOOK(OnActorUpdate, ACTOR_EN_RD, active, UpdateReDead);
    const bool samus = IsSamusActive();
    COND_ID_HOOK(ShouldActorUpdate, ACTOR_EN_RD, samus, SkipUpdateWhileLatched);
    COND_VB_SHOULD(VB_REDEAD_GIBDO_GRAB_PLAYER, samus, {
        EnRd& reDead = *va_arg(args, EnRd*);
        if (!PlayableSamus_UsesSamusSkeleton(GET_PLAYER(gPlayState)->skelAnime)) {
            return;
        }
        *should = false;
        if (!SamusReDead_IsLatched()) {
            StartLatch(reDead, sStates[&reDead.actor]);
        }
    });
    // Nothing else screams at her while one has hold of her, as vanilla's grab prevents.
    COND_VB_SHOULD(VB_REDEAD_GIBDO_FREEZE_LINK, samus, {
        if (SamusReDead_IsLatched()) {
            *should = false;
        }
    });
    COND_VB_SHOULD(VB_REDEAD_GIBDO_WALK_HOME, active, {
        const EnRd* reDead = va_arg(args, EnRd*);
        *should = Actor_WorldDistXYZToPoint(&GET_PLAYER(gPlayState)->actor,
                                            const_cast<Vec3f*>(&reDead->actor.home.pos)) >= LEASH_DISTANCE;
    });
    COND_ID_HOOK(OnActorDestroy, ACTOR_EN_RD, active || samus, [](void* actor) {
        if (sLatched == actor) {
            sLatched = nullptr;
        }
        sStates.erase(static_cast<const Actor*>(actor));
    });
    COND_HOOK(OnSceneInit, active || samus, [](int16_t) {
        sStates.clear();
        sLatched = nullptr;
    });
}

static RegisterShipInitFunc initFunc(RegisterSamusReDead,
                                     { CVAR_PLAYABLE_SAMUS_NAME, CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_NAME });
