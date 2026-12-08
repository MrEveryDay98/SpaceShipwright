#include <algorithm>

#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusDamage.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ShipInit.hpp"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "variables.h"
extern PlayState* gPlayState;
}

// Each hit on Samus varies by up to this much health, but never drops below half its damage or more than doubles.
// Small steady drains, like being frozen, stay exact.
static constexpr s16 DAMAGE_SPREAD = 10;
static constexpr s16 MIN_VARIED_DAMAGE = 4;

static bool sExactChange = false;

void SamusDamage_ChangeHealthExactly(PlayState* play, short healthChange) {
    sExactChange = true;
    Health_ChangeBy(play, healthChange);
    sExactChange = false;
}

static void RandomizeDamage(int16_t amount) {
    if (amount >= 0 || sExactChange || gPlayState == nullptr ||
        !PlayableSamus_UsesSamusSkeleton(GET_PLAYER(gPlayState)->skelAnime)) {
        return;
    }

    const s16 damage = static_cast<s16>(-amount);
    if (damage < MIN_VARIED_DAMAGE) {
        return;
    }
    const s16 lowest = static_cast<s16>(-std::min<s16>(DAMAGE_SPREAD, damage / 2));
    const s16 highest = std::min<s16>(DAMAGE_SPREAD, damage);
    const s16 modifier = Rand_S16Offset(lowest, static_cast<s16>(highest - lowest + 1));
    gSaveContext.health -= modifier;
    gSaveContext.ship.stats.count[COUNT_DAMAGE_TAKEN] += modifier;
}

static void RegisterSamusDamage() {
    COND_HOOK(OnPlayerHealthChange, CVAR_PLAYABLE_SAMUS_VALUE, RandomizeDamage);
    // Double Defense is the Screw Attack instead.
    COND_VB_SHOULD(VB_HALVE_DAMAGE_TAKEN, CVAR_PLAYABLE_SAMUS_VALUE, {
        if ((gPlayState != nullptr) && PlayableSamus_UsesSamusSkeleton(GET_PLAYER(gPlayState)->skelAnime)) {
            *should = false;
        }
    });
}

static RegisterShipInitFunc initFunc(RegisterSamusDamage, { CVAR_PLAYABLE_SAMUS_NAME });
