#include <algorithm>
#include <array>
#include <unordered_map>
#include <vector>

#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ShipInit.hpp"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "overlays/actors/ovl_Boss_Ganondrof/z_boss_ganondrof.h"
#include "overlays/actors/ovl_En_fHG/z_en_fhg.h"
#include "overlays/actors/ovl_En_Fhg_Fire/z_en_fhg_fire.h"
extern PlayState* gPlayState;
void EnfHG_Approach(EnfHG* horse, PlayState* play);
void EnfHG_Attack(EnfHG* horse, PlayState* play);
void EnfHG_Retreat(EnfHG* horse, PlayState* play);
void BossGanondrof_Stunned(BossGanondrof* phantomGanon, PlayState* play);
}

namespace {

struct BallState {
    bool spread = false;
    s16 lastFireMode = FHGFIRE_LIGHT_GREEN;
    // Phantom Ganon's fly mode and the ball's kill timer just before its update.
    u8 flyModeBefore = GND_FLY_NEUTRAL;
    s16 killTimerBefore = 0;
};

} // namespace

// Painting phase: the real one rides out of its painting after this hold (vanilla 40) and across 1.3x faster, so he's
// open to her for about 48 frames instead of 69. Its lightning still strikes before he reaches the far painting.
static constexpr s16 EMERGE_FRAMES = 26;
static constexpr f32 RIDE_SPEED_SCALE = 1.3f;
// Back in his painting, the next charge comes sooner (vanilla 140).
static constexpr s16 RETREAT_FRAMES = 110;
// Extra fakes riding out of other paintings with each charge, and one more once he's down to his last painting hit.
static constexpr s32 EXTRA_FAKES = 1;
static constexpr s8 LAST_PAINTING_HIT_HEALTH = 26;
static constexpr s16 PAINTING_COUNT = 6;
// Tennis: each volley's first ball flies 1 faster than the last one's (vanilla 8), up to 4 faster, and every return
// adds 1 more than vanilla (her +2, his +3). The speed-up stops at 18, under vanilla's 20, so her parry and beam keep
// up.
static constexpr f32 VOLLEY_START_STEP = 1.0f;
static constexpr s32 MAX_VOLLEY_STEPS = 4;
static constexpr f32 RETURN_SPEED_BONUS = 1.0f;
static constexpr f32 TENNIS_MAX_SPEED = 18.0f;
// Once he's this hurt, his ordinary throws come in spreads of three.
static constexpr s8 SPREAD_HEALTH = 12;
static constexpr s16 SPREAD_YAW = 0x1400;
static constexpr s16 THROW_NORMAL = 0;

static std::unordered_map<const Actor*, EnfHGActionFunc> sHorseActions;
static std::unordered_map<const Actor*, BallState> sBalls;
static std::vector<Actor*> sNewBalls;
static s32 sVolleys = 0;
static bool sSpawningSpread = false;

[[nodiscard]] static bool IsActive() {
    return CVAR_PLAYABLE_SAMUS_VALUE && CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_VALUE;
}

[[nodiscard]] static BossGanondrof* RealBoss(Actor* actor) {
    if ((actor == nullptr) || (actor->id != ACTOR_BOSS_GANONDROF) || (actor->params != GND_REAL_BOSS)) {
        return nullptr;
    }
    return reinterpret_cast<BossGanondrof*>(actor);
}

[[nodiscard]] static bool IsEnergyBall(const Actor& actor) {
    return actor.params == FHGFIRE_ENERGY_BALL;
}

// Fakes ride out of free paintings, not the real one's nor another fake's.
static void AddFakes(EnfHG& horse, const BossGanondrof& boss) {
    std::array<bool, PAINTING_COUNT> used = {};
    used[horse.curPainting] = true;
    for (Actor* actor = gPlayState->actorCtx.actorLists[ACTORCAT_BOSS].head; actor != nullptr; actor = actor->next) {
        if ((actor->id == ACTOR_BOSS_GANONDROF) && (actor->params >= GND_FAKE_BOSS) &&
            (actor->params < GND_FAKE_BOSS + PAINTING_COUNT) &&
            !reinterpret_cast<const BossGanondrof*>(actor)->killActor) {
            used[actor->params - GND_FAKE_BOSS] = true;
        }
    }
    const s32 fakes = EXTRA_FAKES + (((s8)boss.actor.colChkInfo.health <= LAST_PAINTING_HIT_HEALTH) ? 1 : 0);
    for (s32 i = 0; i < fakes; i++) {
        std::vector<s16> freePaintings;
        for (s16 painting = 0; painting < PAINTING_COUNT; painting++) {
            if (!used[painting]) {
                freePaintings.push_back(painting);
            }
        }
        if (freePaintings.empty()) {
            return;
        }
        const s16 painting = freePaintings[std::min(static_cast<size_t>(Rand_ZeroOne() * freePaintings.size()),
                                                    freePaintings.size() - 1)];
        used[painting] = true;
        Actor_SpawnAsChild(&gPlayState->actorCtx, &horse.actor, gPlayState, ACTOR_BOSS_GANONDROF,
                           horse.actor.world.pos.x, horse.actor.world.pos.y, horse.actor.world.pos.z, 0, 0, 0,
                           static_cast<s16>(painting + GND_FAKE_BOSS));
    }
}

// The real horse, after its update: each change of action is where vanilla set its timers and speeds.
static void UpdateHorse(void* actorPtr) {
    EnfHG& horse = *static_cast<EnfHG*>(actorPtr);
    const BossGanondrof* boss = RealBoss(horse.actor.parent);
    if ((horse.actor.params != GND_REAL_BOSS) || (boss == nullptr)) {
        return;
    }
    EnfHGActionFunc& last = sHorseActions[&horse.actor];
    if (horse.actionFunc == last) {
        return;
    }
    if (horse.actionFunc == EnfHG_Approach) {
        AddFakes(horse, *boss);
    } else if (horse.actionFunc == EnfHG_Attack) {
        horse.timers[0] = std::min(horse.timers[0], EMERGE_FRAMES);
        horse.inPaintingVelX *= RIDE_SPEED_SCALE;
        horse.inPaintingVelZ *= RIDE_SPEED_SCALE;
    } else if (horse.actionFunc == EnfHG_Retreat) {
        horse.timers[0] = std::min(horse.timers[0], RETREAT_FRAMES);
    }
    last = horse.actionFunc;
}

static void SpawnSpread(BossGanondrof& boss, const EnFhgFire& ball) {
    Actor* horse = boss.actor.child;
    sSpawningSpread = true;
    for (const s16 side : { static_cast<s16>(-SPREAD_YAW), SPREAD_YAW }) {
        Actor* extra = Actor_SpawnAsChild(&gPlayState->actorCtx, &boss.actor, gPlayState, ACTOR_EN_FHG_FIRE,
                                          ball.actor.world.pos.x, ball.actor.world.pos.y, ball.actor.world.pos.z, 0, 0,
                                          0, FHGFIRE_ENERGY_BALL);
        if (extra == nullptr) {
            continue;
        }
        extra->world.rot.x = ball.actor.world.rot.x;
        extra->world.rot.y = static_cast<s16>(ball.actor.world.rot.y + side);
        extra->speedXZ = ball.actor.speedXZ;
        sBalls[extra].spread = true;
    }
    sSpawningSpread = false;
    boss.actor.child = horse;
}

// A ball he threw this frame: a tennis volley's starts faster, and his late ordinary throws fan out.
static void SetUpNewBall(BossGanondrof& boss, EnFhgFire& ball) {
    if (boss.flyMode == GND_FLY_RETURN) {
        ball.actor.speedXZ += std::min(sVolleys, MAX_VOLLEY_STEPS) * VOLLEY_START_STEP;
        sVolleys++;
    } else if ((boss.flyMode == GND_FLY_NEUTRAL) && (boss.actionFunc != BossGanondrof_Stunned) &&
               (boss.deathState == NOT_DEAD) && (boss.work[GND_ACTION_STATE] == THROW_NORMAL) &&
               ((s8)boss.actor.colChkInfo.health > 0) && ((s8)boss.actor.colChkInfo.health <= SPREAD_HEALTH)) {
        SpawnSpread(boss, ball);
    }
}

static void UpdatePhantomGanon(void* actorPtr) {
    BossGanondrof* boss = RealBoss(static_cast<Actor*>(actorPtr));
    if (boss == nullptr) {
        return;
    }
    std::vector<Actor*> newBalls;
    newBalls.swap(sNewBalls);
    for (Actor* ball : newBalls) {
        if (ball->parent == &boss->actor) {
            SetUpNewBall(*boss, *reinterpret_cast<EnFhgFire*>(ball));
        }
    }
}

static void NoteNewBall(void* actorPtr) {
    Actor* actor = static_cast<Actor*>(actorPtr);
    if (IsEnergyBall(*actor) && !sSpawningSpread) {
        sNewBalls.push_back(actor);
    }
}

static void BeforeBallUpdate(void* actorPtr, bool* result) {
    EnFhgFire& ball = *static_cast<EnFhgFire*>(actorPtr);
    const BossGanondrof* boss = RealBoss(ball.actor.parent);
    if (!*result || !IsEnergyBall(ball.actor) || (boss == nullptr)) {
        return;
    }
    BallState& state = sBalls[&ball.actor];
    state.flyModeBefore = boss->flyMode;
    state.killTimerBefore = ball.work[FHGFIRE_KILL_TIMER];
}

[[nodiscard]] static f32 Boosted(f32 speed) {
    return std::max(speed, std::min(speed + RETURN_SPEED_BONUS, TENNIS_MAX_SPEED));
}

static void UpdateBall(void* actorPtr) {
    EnFhgFire& ball = *static_cast<EnFhgFire*>(actorPtr);
    BossGanondrof* boss = RealBoss(ball.actor.parent);
    if (!IsEnergyBall(ball.actor) || (boss == nullptr)) {
        return;
    }
    BallState& state = sBalls[&ball.actor];
    const s16 mode = ball.work[FHGFIRE_FIRE_MODE];
    const bool herReturn = (state.lastFireMode == FHGFIRE_LIGHT_GREEN) && (mode == FHGFIRE_LIGHT_BLUE) &&
                           (state.flyModeBefore != GND_FLY_NEUTRAL);
    const bool hisReturn = (state.lastFireMode == FHGFIRE_LIGHT_REFLECT) && (mode == FHGFIRE_LIGHT_GREEN);
    if (herReturn || hisReturn) {
        ball.actor.speedXZ = Boosted(ball.actor.speedXZ);
    }
    // A fanned ball ending doesn't end a volley he has started meanwhile, as vanilla's single ball would.
    if (state.spread && (state.killTimerBefore == 0) && (ball.work[FHGFIRE_KILL_TIMER] != 0) &&
        (boss->actionFunc != BossGanondrof_Stunned)) {
        boss->flyMode = state.flyModeBefore;
    }
    state.lastFireMode = mode;
}

static void ForgetBall(void* actorPtr) {
    Actor* actor = static_cast<Actor*>(actorPtr);
    sBalls.erase(actor);
    std::erase(sNewBalls, actor);
}

static void ResetFight() {
    sHorseActions.clear();
    sBalls.clear();
    sNewBalls.clear();
    sVolleys = 0;
}

static void RegisterSamusBossPhantomGanon() {
    const bool active = IsActive();
    ResetFight();
    COND_ID_HOOK(OnActorUpdate, ACTOR_EN_FHG, active, UpdateHorse);
    COND_ID_HOOK(OnActorDestroy, ACTOR_EN_FHG, active,
                 [](void* actor) { sHorseActions.erase(static_cast<const Actor*>(actor)); });
    COND_ID_HOOK(OnActorUpdate, ACTOR_BOSS_GANONDROF, active, UpdatePhantomGanon);
    COND_ID_HOOK(OnActorInit, ACTOR_EN_FHG_FIRE, active, NoteNewBall);
    COND_ID_HOOK(ShouldActorUpdate, ACTOR_EN_FHG_FIRE, active, BeforeBallUpdate);
    COND_ID_HOOK(OnActorUpdate, ACTOR_EN_FHG_FIRE, active, UpdateBall);
    COND_ID_HOOK(OnActorDestroy, ACTOR_EN_FHG_FIRE, active, ForgetBall);
    COND_HOOK(OnSceneInit, active, [](int16_t) { ResetFight(); });
}

static RegisterShipInitFunc initFunc(RegisterSamusBossPhantomGanon,
                                     { CVAR_PLAYABLE_SAMUS_NAME, CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_NAME });
