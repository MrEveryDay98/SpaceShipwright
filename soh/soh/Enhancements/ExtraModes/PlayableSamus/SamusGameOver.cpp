#include <algorithm>

#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusScreenMelt.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ShipInit.hpp"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "variables.h"
extern PlayState* gPlayState;
extern s16 gGameOverTimer;
}

// Samus's game over: after her vanilla collapse, the screen melts away in red instead of fading, and the game over
// screens open on black once it's gone.
static constexpr s16 MENU_DELAY_HOLD = 2;
static constexpr s16 BLACK_HOLD_FRAMES = 10;

static bool sMelting = false;
static s16 sBlackFrames = 0;

static void ResetGameOver() {
    sMelting = false;
    sBlackFrames = 0;
}

// The game over menu opens when vanilla's delay runs out, so the delay is held until the melt has finished.
static void UpdateGameOver() {
    PlayState* play = gPlayState;
    if ((play == nullptr) || (play->gameOverCtx.state != GAMEOVER_DEATH_DELAY_MENU)) {
        return;
    }
    if (!sMelting) {
        if (!PlayableSamus_UsesSamusSkeleton(GET_PLAYER(play)->skelAnime)) {
            return;
        }
        sMelting = true;
        sBlackFrames = 0;
        SamusScreenMelt_Start(SAMUS_MELT_RED, true);
        Interface_ChangeHudVisibilityMode(HUD_VISIBILITY_NOTHING);
    }
    const bool finished =
        (SamusScreenMelt_GetStage() == SamusMeltStage::Black) && (++sBlackFrames >= BLACK_HOLD_FRAMES);
    if (!finished) {
        gGameOverTimer = std::max(gGameOverTimer, MENU_DELAY_HOLD);
    }
}

static void RegisterSamusGameOver() {
    const bool active = CVAR_PLAYABLE_SAMUS_VALUE;
    COND_HOOK(OnGameFrameUpdate, active, UpdateGameOver);
    COND_HOOK(OnSceneInit, active, [](int16_t) { ResetGameOver(); });
    COND_HOOK(OnLoadGame, active, [](int32_t) { ResetGameOver(); });
}

static RegisterShipInitFunc initFunc(RegisterSamusGameOver, { CVAR_PLAYABLE_SAMUS_NAME });
