#include <libultraship/bridge/consolevariablebridge.h>
#include <libultraship/libultraship.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ShipInit.hpp"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "variables.h"
extern PlayState* gPlayState;
}

#define CVAR_CLEFT_COLOR(suffix) CVAR_COSMETIC("HUD.CLeftButton." suffix)
#define CVAR_SAMUS_CLEFT_COLOR_APPLIED CVAR_ENHANCEMENT("PlayableSamus.CLeftColorApplied")

static constexpr Color_RGBA8 MISSILE_BUTTON_COLOR = { 255, 0, 0, 255 };

static void ApplyMissileButtonColor() {
    CVarSetColor(CVAR_CLEFT_COLOR("Value"), MISSILE_BUTTON_COLOR);
    CVarSetInteger(CVAR_CLEFT_COLOR("Changed"), 1);
    CVarSetInteger(CVAR_CLEFT_COLOR("Locked"), 1);
    CVarSetInteger(CVAR_CLEFT_COLOR("Rainbow"), 0);
    CVarSetInteger(CVAR_SAMUS_CLEFT_COLOR_APPLIED, 1);
    Ship::Context::GetRawInstance()->GetWindow()->GetGui()->SaveConsoleVariablesNextFrame();
}

static void RestoreCLeftButtonColor() {
    if (!CVarGetInteger(CVAR_SAMUS_CLEFT_COLOR_APPLIED, 0)) {
        return;
    }

    CVarClear(CVAR_CLEFT_COLOR("Value"));
    CVarClear(CVAR_CLEFT_COLOR("Changed"));
    CVarClear(CVAR_CLEFT_COLOR("Locked"));
    CVarClear(CVAR_CLEFT_COLOR("Rainbow"));
    CVarClear(CVAR_SAMUS_CLEFT_COLOR_APPLIED);
    Ship::Context::GetRawInstance()->GetWindow()->GetGui()->SaveConsoleVariablesNextFrame();
}

static void ReserveCLeftButton() {
    if (!PlayableSamus_UsesSamusSkeleton(GET_PLAYER(gPlayState)->skelAnime) ||
        (gSaveContext.equips.buttonItems[1] == ITEM_NONE)) {
        return;
    }

    gSaveContext.equips.buttonItems[1] = ITEM_NONE;
    gSaveContext.equips.cButtonSlots[0] = SLOT_NONE;
}

static void BlockCLeftEquip(va_list args, bool* should) {
    PlayState* play = va_arg(args, PlayState*);

    if (!CHECK_BTN_ALL(play->state.input[0].press.button, BTN_CLEFT) ||
        !PlayableSamus_UsesSamusSkeleton(GET_PLAYER(play)->skelAnime)) {
        return;
    }

    *should = false;
    Audio_PlaySfxGeneral(NA_SE_SY_ERROR, &gSfxDefaultPos, 4, &gSfxDefaultFreqAndVolScale, &gSfxDefaultFreqAndVolScale,
                         &gSfxDefaultReverb);
}

static void RegisterMissileButton() {
    if (CVAR_PLAYABLE_SAMUS_VALUE) {
        ApplyMissileButtonColor();
    } else {
        RestoreCLeftButtonColor();
    }

    COND_HOOK(OnPlayerUpdate, CVAR_PLAYABLE_SAMUS_VALUE, ReserveCLeftButton);
    COND_VB_SHOULD(VB_EQUIP_ITEM_TO_C_BUTTON, CVAR_PLAYABLE_SAMUS_VALUE, { BlockCLeftEquip(args, should); });
}

static RegisterShipInitFunc initFunc(RegisterMissileButton, { CVAR_PLAYABLE_SAMUS_NAME });
