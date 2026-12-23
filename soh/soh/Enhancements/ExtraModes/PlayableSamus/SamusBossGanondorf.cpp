#include <algorithm>
#include <unordered_map>
#include <vector>

#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusBossGanondorfAttacks.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusContactDamage.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ShipInit.hpp"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "overlays/actors/ovl_Boss_Ganon/z_boss_ganon.h"
extern PlayState* gPlayState;
void BossGanon_PlayTennis(BossGanon* dorf, PlayState* play);
void BossGanon_HitByLightBall(BossGanon* dorf, PlayState* play);
void BossGanon_Vulnerable(BossGanon* dorf, PlayState* play);
void BossGanon_Damaged(BossGanon* dorf, PlayState* play);
void BossGanonEff_SpawnLightRay(PlayState* play, Vec3f* pos, Vec3f* velocity, Vec3f* accel, f32 scale, f32 arg5,
                                s16 arg6);
}

namespace {

struct BallState {
    bool spread = false;
    // Whether Ganondorf's tennis is masked for this fanned ball's update.
    bool masked = false;
    s16 lastState = 0;
};

} // namespace

// Ganondorf himself has params below this; his thrown light ball has exactly this.
static constexpr s16 THROWN_BALL_PARAMS = 0x64;
// The ball's tennis states: flying at her, sent back toward him (1, or 3 when he'll miss it), and his return (2 to 0).
static constexpr s16 BALL_AT_HER = 0;
static constexpr s16 BALL_SENT_BACK = 1;
static constexpr s16 BALL_SENT_BACK_PAST_HIM = 3;
static constexpr s16 BALL_HE_RETURNS = 2;
// Each throw's ball flies 1 faster than the last one's (vanilla always 12), up to 2 faster, and every return adds 1
// (vanilla adds nothing). The speed-up stops at 18, under the 19 where he'd start reaching farther for it, so her parry
// keeps up.
static constexpr f32 THROW_START_STEP = 1.0f;
static constexpr s32 MAX_THROW_STEPS = 2;
static constexpr f32 RETURN_SPEED_BONUS = 1.0f;
static constexpr f32 TENNIS_MAX_SPEED = 18.0f;
// Below this health (where vanilla adds his other attacks), each throw adds two balls fanned out beside the real one.
static constexpr s8 SPREAD_BELOW_HEALTH = 20;
static constexpr s16 SPREAD_YAW = 0x1000;
// A fanned ball bursts above the floor rather than breaking a platform.
static constexpr f32 SPREAD_BURST_HEIGHT = 10.0f;
static constexpr s32 BURST_RAYS = 40;

static std::unordered_map<const Actor*, BallState> sBalls;
static std::vector<Actor*> sNewBalls;
static s32 sThrows = 0;
static bool sSpawningSpread = false;

[[nodiscard]] static bool IsActive() {
    return CVAR_PLAYABLE_SAMUS_VALUE && CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_VALUE;
}

[[nodiscard]] static BossGanon* Ganondorf(Actor* actor) {
    if ((actor == nullptr) || (actor->id != ACTOR_BOSS_GANON) || (actor->params >= THROWN_BALL_PARAMS)) {
        return nullptr;
    }
    return reinterpret_cast<BossGanon*>(actor);
}

// Stands in for his tennis while a fanned ball updates, so that ball ending can't send him back to waiting.
static void MaskedTennis(BossGanon* dorf, PlayState* play) {
    dorf->actionFunc = BossGanon_PlayTennis;
    BossGanon_PlayTennis(dorf, play);
}

static void Burst(BossGanon& ball) {
    Vec3f zero = { 0.0f, 0.0f, 0.0f };
    for (s32 i = 0; i < BURST_RAYS; i++) {
        Vec3f velocity = { Rand_CenteredFloat(25.0f), Rand_CenteredFloat(25.0f), Rand_CenteredFloat(25.0f) };
        BossGanonEff_SpawnLightRay(gPlayState, &ball.actor.world.pos, &velocity, &zero, Rand_ZeroFloat(100.0f) + 300.0f,
                                   10.0f, 0x1E);
    }
    SoundSource_PlaySfxAtFixedWorldPos(gPlayState, &ball.actor.world.pos, 40, NA_SE_EN_GANON_HIT_THUNDER);
}

static void SpawnSpread(BossGanon& dorf, const BossGanon& ball) {
    Actor* child = dorf.actor.child;
    sSpawningSpread = true;
    for (const s16 side : { static_cast<s16>(-SPREAD_YAW), SPREAD_YAW }) {
        Actor* extra =
            Actor_SpawnAsChild(&gPlayState->actorCtx, &dorf.actor, gPlayState, ACTOR_BOSS_GANON, ball.actor.world.pos.x,
                               ball.actor.world.pos.y, ball.actor.world.pos.z, 0, 0, 0, THROWN_BALL_PARAMS);
        if (extra == nullptr) {
            continue;
        }
        extra->world.rot.x = ball.actor.world.rot.x;
        extra->world.rot.y = static_cast<s16>(ball.actor.world.rot.y + side);
        extra->speedXZ = ball.actor.speedXZ;
        sBalls[extra].spread = true;
    }
    sSpawningSpread = false;
    dorf.actor.child = child;
}

// A ball he threw this frame: it starts faster as the fight goes on, and once he's hurt it comes with a fan.
static void SetUpNewBall(BossGanon& dorf, BossGanon& ball) {
    ball.actor.speedXZ += std::min(sThrows, MAX_THROW_STEPS) * THROW_START_STEP;
    sThrows++;
    sBalls[&ball.actor] = BallState{};
    const s8 health = static_cast<s8>(dorf.actor.colChkInfo.health);
    if ((dorf.actionFunc == BossGanon_PlayTennis) && (health > 0) && (health < SPREAD_BELOW_HEALTH)) {
        SpawnSpread(dorf, ball);
    }
}

static void UpdateGanondorf(BossGanon& dorf) {
    std::vector<Actor*> newBalls;
    newBalls.swap(sNewBalls);
    for (Actor* ball : newBalls) {
        if (ball->parent == &dorf.actor) {
            SetUpNewBall(dorf, *reinterpret_cast<BossGanon*>(ball));
        }
    }
    SamusBossGanondorfAttacks_AfterUpdate(dorf, gPlayState);
}

[[nodiscard]] static f32 Boosted(f32 speed) {
    return std::max(speed, std::min(speed + RETURN_SPEED_BONUS, TENNIS_MAX_SPEED));
}

static void UpdateBall(BossGanon& ball) {
    BallState& state = sBalls[&ball.actor];
    if (state.spread) {
        BossGanon* dorf = Ganondorf(ball.actor.parent);
        if (state.masked && (dorf != nullptr) && (dorf->actionFunc == MaskedTennis)) {
            dorf->actionFunc = BossGanon_PlayTennis;
        }
        state.masked = false;
        return;
    }
    const s16 now = ball.unk_1C2;
    const bool herReturn =
        (state.lastState == BALL_AT_HER) && ((now == BALL_SENT_BACK) || (now == BALL_SENT_BACK_PAST_HIM));
    const bool hisReturn = (state.lastState == BALL_HE_RETURNS) && (now == BALL_AT_HER);
    if ((ball.unk_1A8 == 0) && (herReturn || hisReturn)) {
        ball.actor.speedXZ = Boosted(ball.actor.speedXZ);
    }
    state.lastState = now;
}

static void UpdateGanonActor(void* actorPtr) {
    Actor* actor = static_cast<Actor*>(actorPtr);
    if (BossGanon* dorf = Ganondorf(actor)) {
        UpdateGanondorf(*dorf);
    } else if (actor->params == THROWN_BALL_PARAMS) {
        UpdateBall(*reinterpret_cast<BossGanon*>(actor));
    }
}

// Fanned balls can't be sent back: her parry bursts one, as does the floor. Otherwise they end as vanilla
// balls do, but without ending his tennis.
static void BeforeBallUpdate(Actor* actor) {
    auto it = sBalls.find(actor);
    BossGanon& ball = *reinterpret_cast<BossGanon*>(actor);
    if ((it == sBalls.end()) || !it->second.spread || (ball.unk_1A8 != 0)) {
        return;
    }
    if ((ball.collider.base.acFlags & AC_HIT) ||
        (ball.actor.world.pos.y + ball.actor.velocity.y < SPREAD_BURST_HEIGHT)) {
        ball.collider.base.acFlags &= ~AC_HIT;
        Burst(ball);
        ball.unk_1A8 = 1;
        return;
    }
    BossGanon* dorf = Ganondorf(ball.actor.parent);
    if ((dorf != nullptr) && (dorf->actionFunc == BossGanon_PlayTennis)) {
        dorf->actionFunc = MaskedTennis;
        it->second.masked = true;
    }
}

static void BeforeGanonActorUpdate(void* actorPtr, bool* result) {
    Actor* actor = static_cast<Actor*>(actorPtr);
    if (!*result) {
        return;
    }
    if (BossGanon* dorf = Ganondorf(actor)) {
        SamusBossGanondorfAttacks_BeforeUpdate(*dorf, gPlayState);
    } else if (actor->params == THROWN_BALL_PARAMS) {
        BeforeBallUpdate(actor);
    }
}

static void DrawAttacks(void* actorPtr) {
    if (const BossGanon* dorf = Ganondorf(static_cast<Actor*>(actorPtr))) {
        SamusBossGanondorfAttacks_Draw(*dorf, gPlayState);
    }
}

// Shocked or down, so the Grapple Beam can pull her to him without a bump.
[[nodiscard]] static bool IsHelpless(const Actor& actor) {
    const BossGanonActionFunc action = reinterpret_cast<const BossGanon&>(actor).actionFunc;
    return (action == BossGanon_HitByLightBall) || (action == BossGanon_Vulnerable) || (action == BossGanon_Damaged);
}

static void ResetFight() {
    sBalls.clear();
    sNewBalls.clear();
    sThrows = 0;
    SamusBossGanondorfAttacks_Reset();
}

static void NoteNewActor(void* actorPtr) {
    Actor* actor = static_cast<Actor*>(actorPtr);
    if (actor->params < THROWN_BALL_PARAMS) {
        ResetFight();
    } else if ((actor->params == THROWN_BALL_PARAMS) && !sSpawningSpread) {
        sNewBalls.push_back(actor);
    }
}

static void ForgetActor(void* actorPtr) {
    Actor* actor = static_cast<Actor*>(actorPtr);
    sBalls.erase(actor);
    std::erase(sNewBalls, actor);
}

static void RegisterSamusBossGanondorf() {
    const bool active = IsActive();
    ResetFight();
    COND_ID_HOOK(OnActorInit, ACTOR_BOSS_GANON, active, NoteNewActor);
    COND_ID_HOOK(ShouldActorUpdate, ACTOR_BOSS_GANON, active, BeforeGanonActorUpdate);
    COND_ID_HOOK(OnActorDraw, ACTOR_BOSS_GANON, active, DrawAttacks);
    COND_ID_HOOK(OnActorUpdate, ACTOR_BOSS_GANON, active, UpdateGanonActor);
    COND_ID_HOOK(OnActorDestroy, ACTOR_BOSS_GANON, active, ForgetActor);
    COND_HOOK(OnSceneInit, active, [](int16_t) { ResetFight(); });
    SamusContactDamage_SetHarmlessCheck(ACTOR_BOSS_GANON, active ? IsHelpless : nullptr);
    COND_VB_SHOULD(VB_GANONDORF_TAKE_DAMAGE, active, {
        BossGanon* dorf = va_arg(args, BossGanon*);
        u8* damage = va_arg(args, u8*);
        *should = SamusBossGanondorfAttacks_TakeDamage(*dorf, *damage, *should);
    });
}

static RegisterShipInitFunc initFunc(RegisterSamusBossGanondorf,
                                     { CVAR_PLAYABLE_SAMUS_NAME, CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_NAME });
