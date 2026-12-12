#include <algorithm>
#include <cmath>

#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ShipInit.hpp"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "overlays/actors/ovl_Boss_Fd/z_boss_fd.h"
#include "overlays/actors/ovl_Boss_Fd2/z_boss_fd2.h"
#include "overlays/actors/ovl_En_Vb_Ball/z_en_vb_ball.h"
extern PlayState* gPlayState;
void BossFd_SpawnDebris(BossFdEffect* effect, Vec3f* position, Vec3f* velocity, Vec3f* acceleration, f32 scale);
void BossFd2_Emerge(BossFd2* fd2, PlayState* play);
void BossFd2_Burrow(BossFd2* fd2, PlayState* play);
}

// Vanilla drops a rock under him every 16 frames of rock rain; another falls over Samus halfway between.
static constexpr s16 ROCK_INTERVAL = 16;
static constexpr s16 EXTRA_ROCK_PHASE = 8;
static constexpr s16 BIG_ROCK_PARAMS = 100;
static constexpr f32 ROCK_SPAWN_Y = 1000.0f;
static constexpr f32 ROCK_SPREAD = 200.0f;
static constexpr s32 ROCK_DEBRIS = 10;
// Underground between holes (and the fake-outs) he's twice as quick; the rumble before he surfaces keeps 70%.
static constexpr f32 UNDERGROUND_TIME_SCALE = 0.5f;
static constexpr f32 SURFACING_TIME_SCALE = 0.7f;
// BossFd's timers[4] (the hole's glow and rumble) runs this much past the surfacing wait, as in vanilla.
static constexpr s16 HOLE_GLOW_EXTRA = 10;

struct HoleState {
    BossFd2ActionFunc actionFunc = nullptr;
    s16 actionState = -1;
};

static HoleState sHoleState;

[[nodiscard]] static bool IsActive() {
    return CVAR_PLAYABLE_SAMUS_VALUE && CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_VALUE;
}

[[nodiscard]] static bool IsFighting(const BossFd& volvagia) {
    return (volvagia.introState == BFD_CS_NONE) && (volvagia.work[BFD_ACTION_STATE] < BOSSFD_DEATH_START) &&
           ((s8)volvagia.actor.colChkInfo.health > 0);
}

static void DropRockOverSamus(BossFd& volvagia) {
    const Player& player = *GET_PLAYER(gPlayState);
    const f32 x = player.actor.world.pos.x + Rand_CenteredFloat(ROCK_SPREAD);
    const f32 z = player.actor.world.pos.z + Rand_CenteredFloat(ROCK_SPREAD);
    Actor* rock =
        Actor_SpawnAsChild(&gPlayState->actorCtx, &volvagia.actor, gPlayState, ACTOR_EN_VB_BALL, x, ROCK_SPAWN_Y, z, 0,
                           0, static_cast<s16>(Rand_ZeroFloat(50.0f) + 130), BIG_ROCK_PARAMS);
    if (rock == nullptr) {
        return;
    }
    for (s32 i = 0; i < ROCK_DEBRIS; i++) {
        Vec3f velocity = { 0.0f, 0.0f, 0.0f };
        Vec3f accel = { 0.0f, -1.0f, 0.0f };
        Vec3f pos = { rock->world.pos.x + Rand_CenteredFloat(300.0f), rock->world.pos.y + Rand_CenteredFloat(300.0f),
                      rock->world.pos.z + Rand_CenteredFloat(300.0f) };
        BossFd_SpawnDebris(volvagia.effects, &pos, &velocity, &accel, static_cast<s16>(Rand_ZeroFloat(15.0f) + 20));
    }
}

static void UpdateVolvagia(void* actorPtr) {
    BossFd& volvagia = *static_cast<BossFd*>(actorPtr);
    const s16 rockTimer = volvagia.work[BFD_ROCK_TIMER];
    if ((rockTimer != 0) && ((rockTimer % ROCK_INTERVAL) == EXTRA_ROCK_PHASE) && IsFighting(volvagia)) {
        DropRockOverSamus(volvagia);
    }
}

[[nodiscard]] static s16 Scaled(s16 frames, f32 scale) {
    return std::max<s16>(1, static_cast<s16>(std::ceil(frames * scale)));
}

static void UpdateHoleVolvagia(void* actorPtr) {
    BossFd2& fd2 = *static_cast<BossFd2*>(actorPtr);
    const bool entered =
        (fd2.actionFunc != sHoleState.actionFunc) || (fd2.work[FD2_ACTION_STATE] != sHoleState.actionState);
    sHoleState.actionFunc = fd2.actionFunc;
    sHoleState.actionState = fd2.work[FD2_ACTION_STATE];
    BossFd* volvagia = reinterpret_cast<BossFd*>(fd2.actor.parent);
    if (!entered || (volvagia == nullptr) || !IsFighting(*volvagia) || (fd2.timers[0] <= 1)) {
        return;
    }

    if (fd2.actionFunc == BossFd2_Emerge) {
        if (fd2.work[FD2_ACTION_STATE] == 0) {
            fd2.timers[0] = Scaled(fd2.timers[0], UNDERGROUND_TIME_SCALE);
        } else if (fd2.work[FD2_ACTION_STATE] == 1) {
            fd2.timers[0] = Scaled(fd2.timers[0], SURFACING_TIME_SCALE);
            volvagia->timers[4] = fd2.timers[0] + HOLE_GLOW_EXTRA;
        }
    } else if ((fd2.actionFunc == BossFd2_Burrow) && (fd2.work[FD2_ACTION_STATE] == 1)) {
        fd2.timers[0] = Scaled(fd2.timers[0], UNDERGROUND_TIME_SCALE);
    }
}

static void RegisterSamusBossVolvagia() {
    const bool active = IsActive();
    sHoleState = {};
    COND_ID_HOOK(OnActorUpdate, ACTOR_BOSS_FD, active, UpdateVolvagia);
    COND_ID_HOOK(OnActorUpdate, ACTOR_BOSS_FD2, active, UpdateHoleVolvagia);
    COND_HOOK(OnSceneInit, active, [](int16_t) { sHoleState = {}; });
}

static RegisterShipInitFunc initFunc(RegisterSamusBossVolvagia,
                                     { CVAR_PLAYABLE_SAMUS_NAME, CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_NAME });
