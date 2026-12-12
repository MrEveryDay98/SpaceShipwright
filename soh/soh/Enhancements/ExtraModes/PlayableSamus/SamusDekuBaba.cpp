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
#include "overlays/actors/ovl_En_Dekubaba/z_en_dekubaba.h"
extern PlayState* gPlayState;
s32 Object_Spawn(ObjectContext* objectCtx, s16 objectId);
void EnDekubaba_UpdateHeadPosition(EnDekubaba* baba);
void EnDekubaba_DecideLunge(EnDekubaba* baba, PlayState* play);
void EnDekubaba_Lunge(EnDekubaba* baba, PlayState* play);
void EnDekubaba_PrepareLunge(EnDekubaba* baba, PlayState* play);
void EnDekubaba_PullBack(EnDekubaba* baba, PlayState* play);
void EnDekubaba_Recover(EnDekubaba* baba, PlayState* play);
void EnDekubaba_Hit(EnDekubaba* baba, PlayState* play);
}

// Big Deku Babas only; small ones stay vanilla.
static constexpr f32 BIG_SIZE = 2.5f;
// Its stem stretches this much longer while it lunges, and eases back as it pulls back.
static constexpr f32 LUNGE_STRETCH = 1.5f;
static constexpr f32 STRETCH_STEP = 0.1f;
// Kept this far from its base (past the stretched lunge's ~210) for a while, it spits a Deku nut at her.
static constexpr f32 SPIT_MIN_DISTANCE = 230.0f;
static constexpr f32 SPIT_MAX_DISTANCE = 450.0f;
static constexpr f32 SPIT_MAX_HEIGHT = 150.0f;
static constexpr s16 SPIT_FACING = 0x1800;
static constexpr s16 LINGER_FRAMES = 20;
// Its head swells for the tell, then the nut leaves from in front of its mouth.
static constexpr s16 TELL_FRAMES = 10;
static constexpr f32 TELL_SWELL = 0.3f;
static constexpr f32 SPIT_FORWARD = 60.0f;
static constexpr s16 SPIT_COOLDOWN_FRAMES = 80;
static constexpr s16 MAD_SCRUB_NUT_PARAMS = 0;

struct BabaState {
    f32 stretch = 1.0f;
    s16 lingerFrames = 0;
    s16 tellFrames = 0;
    s16 spitCooldown = 0;
};

static std::unordered_map<const Actor*, BabaState> sStates;

[[nodiscard]] static bool IsActive() {
    return CVAR_PLAYABLE_SAMUS_VALUE && CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_VALUE;
}

[[nodiscard]] static f32 BaseScale() {
    return BIG_SIZE * 0.01f;
}

// The states whose head sits at the end of its stem, placed from the stem angles and its size.
[[nodiscard]] static bool HeadFollowsStem(const EnDekubaba& baba) {
    const EnDekubabaActionFunc action = baba.actionFunc;
    return (action == EnDekubaba_DecideLunge) || (action == EnDekubaba_Lunge) || (action == EnDekubaba_PrepareLunge) ||
           (action == EnDekubaba_PullBack) || (action == EnDekubaba_Recover) || (action == EnDekubaba_Hit);
}

[[nodiscard]] static bool NutObjectLoaded() {
    const s32 bankIndex = Object_GetIndex(&gPlayState->objectCtx, OBJECT_DEKUNUTS);
    return (bankIndex >= 0) && Object_IsLoaded(&gPlayState->objectCtx, bankIndex);
}

static void LoadNutObject(void* actor) {
    if ((static_cast<Actor*>(actor)->params == DEKUBABA_BIG) &&
        (Object_GetIndex(&gPlayState->objectCtx, OBJECT_DEKUNUTS) < 0)) {
        Object_Spawn(&gPlayState->objectCtx, OBJECT_DEKUNUTS);
    }
}

static void UpdateStretch(EnDekubaba& baba, BabaState& state) {
    const f32 stretch = (baba.actionFunc == EnDekubaba_Lunge) ? std::min(state.stretch + STRETCH_STEP, LUNGE_STRETCH)
                                                              : std::max(state.stretch - STRETCH_STEP, 1.0f);
    if (stretch == state.stretch) {
        return;
    }
    state.stretch = stretch;
    baba.size = BIG_SIZE * stretch;
    if (HeadFollowsStem(baba)) {
        EnDekubaba_UpdateHeadPosition(&baba);
    }
}

static void SpitNut(EnDekubaba& baba, const Player& player) {
    const Actor& actor = baba.actor;
    const Vec3f mouth = { actor.world.pos.x + Math_SinS(actor.shape.rot.y) * SPIT_FORWARD, actor.world.pos.y,
                          actor.world.pos.z + Math_CosS(actor.shape.rot.y) * SPIT_FORWARD };
    const s16 yaw =
        RADF_TO_BINANG(Math_FAtan2F(player.actor.world.pos.x - mouth.x, player.actor.world.pos.z - mouth.z));
    if (Actor_Spawn(&gPlayState->actorCtx, gPlayState, ACTOR_EN_NUTSBALL, mouth.x, mouth.y, mouth.z, 0, yaw, 0,
                    MAD_SCRUB_NUT_PARAMS) != nullptr) {
        Audio_PlayActorSound2(&baba.actor, NA_SE_EN_NUTS_THROW);
    }
}

static void EndTell(EnDekubaba& baba, BabaState& state) {
    state.tellFrames = 0;
    Actor_SetScale(&baba.actor, BaseScale());
}

// Watching her from just beyond its reach, it swells its head and spits a nut, then waits a while before the next.
static void UpdateSpit(EnDekubaba& baba, BabaState& state, const Player& player) {
    if (state.spitCooldown > 0) {
        state.spitCooldown--;
    }
    Vec3f her = player.actor.world.pos;
    const f32 distance = Math_Vec3f_DistXZ(&baba.actor.home.pos, &her);
    const bool lingering = (distance >= SPIT_MIN_DISTANCE) && (distance <= SPIT_MAX_DISTANCE) &&
                           (fabsf(her.y - baba.actor.home.pos.y) <= SPIT_MAX_HEIGHT);
    state.lingerFrames = lingering ? std::min<s16>(state.lingerFrames + 1, LINGER_FRAMES) : 0;
    if (state.tellFrames > 0) {
        if (baba.actionFunc != EnDekubaba_DecideLunge) {
            EndTell(baba, state);
            return;
        }
        state.tellFrames--;
        const f32 swell = 1.0f + TELL_SWELL * static_cast<f32>(TELL_FRAMES - state.tellFrames) / TELL_FRAMES;
        Actor_SetScale(&baba.actor, BaseScale() * swell);
        if (state.tellFrames == 0) {
            EndTell(baba, state);
            SpitNut(baba, player);
            state.spitCooldown = SPIT_COOLDOWN_FRAMES;
            state.lingerFrames = 0;
        }
        return;
    }
    const s16 yawToHer = Math_Vec3f_Yaw(&baba.actor.home.pos, &her);
    if ((baba.actionFunc != EnDekubaba_DecideLunge) || (state.lingerFrames < LINGER_FRAMES) ||
        (state.spitCooldown > 0) || (baba.timer <= TELL_FRAMES) ||
        (ABS(static_cast<s16>(baba.actor.shape.rot.y - yawToHer)) > SPIT_FACING) || !NutObjectLoaded()) {
        return;
    }
    state.tellFrames = TELL_FRAMES;
    Audio_PlayActorSound2(&baba.actor, NA_SE_EN_NUTS_UP);
}

static void UpdateBaba(void* actorPtr) {
    EnDekubaba& baba = *static_cast<EnDekubaba*>(actorPtr);
    if ((baba.actor.params != DEKUBABA_BIG) || (baba.actor.update == nullptr)) {
        return;
    }
    BabaState& state = sStates[&baba.actor];
    const bool alive = baba.actor.colChkInfo.health > 0;
    if (alive && ((baba.actionFunc == EnDekubaba_PullBack) || (baba.actionFunc == EnDekubaba_Recover))) {
        baba.actionFunc(&baba, gPlayState);
    }
    UpdateStretch(baba, state);
    Player& player = *GET_PLAYER(gPlayState);
    if (!alive || Player_InBlockingCsMode(gPlayState, &player)) {
        if (state.tellFrames > 0) {
            EndTell(baba, state);
        }
        return;
    }
    UpdateSpit(baba, state, player);
}

static void RestoreAllBabas() {
    for (auto& [actor, state] : sStates) {
        EnDekubaba& baba = *reinterpret_cast<EnDekubaba*>(const_cast<Actor*>(actor));
        baba.size = BIG_SIZE;
        if (state.tellFrames > 0) {
            EndTell(baba, state);
        }
    }
    sStates.clear();
}

static void RegisterSamusDekuBaba() {
    const bool active = IsActive();
    // Big Babas still in the scene get their vanilla stem back when this turns off.
    RestoreAllBabas();
    COND_ID_HOOK(OnActorInit, ACTOR_EN_DEKUBABA, active, LoadNutObject);
    COND_ID_HOOK(OnActorUpdate, ACTOR_EN_DEKUBABA, active, UpdateBaba);
    COND_ID_HOOK(OnActorDestroy, ACTOR_EN_DEKUBABA, active,
                 [](void* actor) { sStates.erase(static_cast<const Actor*>(actor)); });
    COND_HOOK(OnSceneInit, active, [](int16_t) { sStates.clear(); });
}

static RegisterShipInitFunc initFunc(RegisterSamusDekuBaba,
                                     { CVAR_PLAYABLE_SAMUS_NAME, CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_NAME });
