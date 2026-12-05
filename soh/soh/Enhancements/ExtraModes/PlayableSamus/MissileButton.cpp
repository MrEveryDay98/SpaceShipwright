#include <libultraship/bridge/consolevariablebridge.h>
#include <libultraship/libultraship.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusMissiles.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ShipInit.hpp"
#include "soh/frame_interpolation.h"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "variables.h"
extern PlayState* gPlayState;
void Interface_DrawAmmoCount(PlayState* play, s16 button, s16 alpha);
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

// C-Left belongs to missiles and bombs only drop from the morph ball.
static void ReserveSamusButtons() {
    if (!PlayableSamus_UsesSamusSkeleton(GET_PLAYER(gPlayState)->skelAnime)) {
        return;
    }

    for (size_t button = 1; button < ARRAY_COUNT(gSaveContext.equips.buttonItems); button++) {
        if ((button == 1) || (gSaveContext.equips.buttonItems[button] == ITEM_BOMB)) {
            gSaveContext.equips.buttonItems[button] = ITEM_NONE;
            gSaveContext.equips.cButtonSlots[button - 1] = SLOT_NONE;
        }
    }
}

static void BlockSamusEquips(va_list args, bool* should) {
    PlayState* play = va_arg(args, PlayState*);
    va_arg(args, int);
    const int cursorItem = va_arg(args, int);

    if ((!CHECK_BTN_ALL(play->state.input[0].press.button, BTN_CLEFT) && (cursorItem != ITEM_BOMB)) ||
        !PlayableSamus_UsesSamusSkeleton(GET_PLAYER(play)->skelAnime)) {
        return;
    }

    *should = false;
    Audio_PlaySfxGeneral(NA_SE_SY_ERROR, &gSfxDefaultPos, 4, &gSfxDefaultFreqAndVolScale, &gSfxDefaultFreqAndVolScale,
                         &gSfxDefaultReverb);
}

// The empty C-Left slot reaches Interface_DrawAmmoCount as ITEM_NONE, which marks the missile count.
static void DrawMissileCount(va_list args, bool* should) {
    PlayState* play = va_arg(args, PlayState*);
    const s32 button = va_arg(args, s32);

    if ((button != 1) || !PlayableSamus_UsesSamusSkeleton(GET_PLAYER(play)->skelAnime)) {
        return;
    }

    const s16 alpha = play->interfaceCtx.cLeftAlpha;
    OPEN_DISPS(play->state.gfxCtx);
    gDPPipeSync(OVERLAY_DISP++);
    gDPSetPrimColor(OVERLAY_DISP++, 0, 0, 255, 255, 255, alpha);
    gDPSetCombineLERP(OVERLAY_DISP++, PRIMITIVE, ENVIRONMENT, TEXEL0, ENVIRONMENT, TEXEL0, 0, PRIMITIVE, 0, PRIMITIVE,
                      ENVIRONMENT, TEXEL0, ENVIRONMENT, TEXEL0, 0, PRIMITIVE, 0);
    CLOSE_DISPS(play->state.gfxCtx);

    Interface_DrawAmmoCount(play, 1, alpha);
    *should = false;
}

static void ShowMissileCount(va_list args, bool* should) {
    const s16* item = va_arg(args, s16*);

    if (*item == ITEM_NONE) {
        *should = true;
    }
}

static void OverrideMissileCount(va_list args, bool* should) {
    const s16* item = va_arg(args, s16*);
    s16* ammo = va_arg(args, s16*);

    if (*item == ITEM_NONE) {
        *ammo = SamusMissiles_GetCount();
        *should = false;
    }
}

static void ColorFullMissileCount(va_list args, bool* should) {
    const s32 item = va_arg(args, s32);

    if ((item == ITEM_NONE) && SamusMissiles_IsFull()) {
        *should = true;
    }
}

static void RegisterMissileButton() {
    if (CVAR_PLAYABLE_SAMUS_VALUE) {
        ApplyMissileButtonColor();
    } else {
        RestoreCLeftButtonColor();
    }

    COND_HOOK(OnPlayerUpdate, CVAR_PLAYABLE_SAMUS_VALUE, ReserveSamusButtons);
    COND_VB_SHOULD(VB_EQUIP_ITEM_TO_C_BUTTON, CVAR_PLAYABLE_SAMUS_VALUE, { BlockSamusEquips(args, should); });
    COND_VB_SHOULD(VB_DRAW_C_BUTTON_ITEM, CVAR_PLAYABLE_SAMUS_VALUE, { DrawMissileCount(args, should); });
    COND_VB_SHOULD(VB_DRAW_AMMO_COUNT, CVAR_PLAYABLE_SAMUS_VALUE, { ShowMissileCount(args, should); });
    COND_VB_SHOULD(VB_OVERRIDE_AMMO_COUNT, CVAR_PLAYABLE_SAMUS_VALUE, { OverrideMissileCount(args, should); });
    COND_VB_SHOULD(VB_COLOR_AMMO_GREEN, CVAR_PLAYABLE_SAMUS_VALUE, { ColorFullMissileCount(args, should); });
}

static RegisterShipInitFunc initFunc(RegisterMissileButton, { CVAR_PLAYABLE_SAMUS_NAME });
