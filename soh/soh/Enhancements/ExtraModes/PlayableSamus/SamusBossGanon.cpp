#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusBossGanonAttacks.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusContactDamage.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ShipInit.hpp"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "overlays/actors/ovl_Boss_Ganon2/z_boss_ganon2.h"
extern PlayState* gPlayState;
void func_808FFEBC(BossGanon2* ganon, PlayState* play);
void func_808FFFE0(BossGanon2* ganon, PlayState* play);
void func_80900650(BossGanon2* ganon, PlayState* play);
}

// Ganon's waits are cut to 1/1.3: his guarded stance before walking at her (vanilla 0-29 frames once he has fought for
// the sword, 40 before) and his head-shaking guard after a blocked hit (40 to 30, its shake whole). His swings recover
// 1.3x faster once their hit has passed. Swings, walking and the stun keep vanilla timing.
static constexpr f32 CADENCE_SCALE = 1.3f;
// A swing hits until 6 frames past its sound frame (`unk_198`).
static constexpr f32 SWING_HIT_END = 6.0f;

static BossGanon2ActionFunc sLastAction = nullptr;

[[nodiscard]] static bool IsActive() {
    return CVAR_PLAYABLE_SAMUS_VALUE && CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_VALUE;
}

static void QuickenWaits(BossGanon2& ganon) {
    if ((ganon.actionFunc == func_80900650) && (ganon.skelAnime.curFrame > ganon.unk_198 + SWING_HIT_END) &&
        (ganon.skelAnime.playSpeed == 1.0f)) {
        ganon.skelAnime.playSpeed = CADENCE_SCALE;
    }
    if (ganon.actionFunc == sLastAction) {
        return;
    }
    if ((ganon.actionFunc == func_808FFEBC) || (ganon.actionFunc == func_808FFFE0)) {
        ganon.unk_1A2[0] = static_cast<s16>(ganon.unk_1A2[0] / CADENCE_SCALE);
    }
    sLastAction = ganon.actionFunc;
}

static void BeforeGanonUpdate(void* actorPtr, bool* result) {
    if (*result) {
        SamusBossGanonAttacks_BeforeUpdate(*static_cast<BossGanon2*>(actorPtr), gPlayState);
    }
}

static void UpdateGanon(void* actorPtr) {
    BossGanon2& ganon = *static_cast<BossGanon2*>(actorPtr);
    SamusBossGanonAttacks_AfterUpdate(ganon, gPlayState);
    QuickenWaits(ganon);
}

static void ResetFight() {
    sLastAction = nullptr;
    SamusBossGanonAttacks_Reset();
}

static void RegisterSamusBossGanon() {
    const bool active = IsActive();
    ResetFight();
    COND_ID_HOOK(ShouldActorUpdate, ACTOR_BOSS_GANON2, active, BeforeGanonUpdate);
    COND_ID_HOOK(OnActorUpdate, ACTOR_BOSS_GANON2, active, UpdateGanon);
    COND_ID_HOOK(OnActorDraw, ACTOR_BOSS_GANON2, active,
                 [](void* actor) { SamusBossGanonAttacks_Draw(*static_cast<BossGanon2*>(actor), gPlayState); });
    COND_ID_HOOK(OnActorDestroy, ACTOR_BOSS_GANON2, active, [](void*) { ResetFight(); });
    COND_HOOK(OnSceneInit, active, [](int16_t) { ResetFight(); });
    SamusContactDamage_SetHarmlessCheck(ACTOR_BOSS_GANON2, active ? SamusBossGanonAttacks_IsPassable : nullptr);
    COND_VB_SHOULD(VB_GANON_DRAW_SWORD, active, {
        va_arg(args, BossGanon2*);
        SamusBossGanonAttacks_NoteSword(va_arg(args, s32));
    });
    COND_VB_SHOULD(VB_GANON_GUARD_AGAINST_HIT, active,
                   { *should = SamusBossGanonAttacks_Guards(*va_arg(args, BossGanon2*), *should); });
    COND_VB_SHOULD(VB_GANON_TAKE_TAIL_DAMAGE, active, {
        const BossGanon2* ganon = va_arg(args, BossGanon2*);
        SamusBossGanonAttacks_TakeTailDamage(*ganon, *va_arg(args, u8*));
    });
}

static RegisterShipInitFunc initFunc(RegisterSamusBossGanon,
                                     { CVAR_PLAYABLE_SAMUS_NAME, CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_NAME });
