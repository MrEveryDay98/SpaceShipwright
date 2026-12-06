#include <libultraship/bridge/consolevariablebridge.h>
#include <libultraship/libultraship.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/MorphBall.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusAbilities.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusItems.h"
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
void Interface_DrawItemIconTexture(PlayState* play, void* texture, s16 button);
void Interface_DrawAmmoCount(PlayState* play, s16 button, s16 alpha);
}

#define CVAR_CLEFT_COLOR(suffix) CVAR_COSMETIC("HUD.CLeftButton." suffix)
#define CVAR_SAMUS_CLEFT_COLOR_APPLIED CVAR_ENHANCEMENT("PlayableSamus.CLeftColorApplied")

[[nodiscard]] static bool IsSamus(PlayState* play) {
    return PlayableSamus_UsesSamusSkeleton(GET_PLAYER(play)->skelAnime);
}

// Older builds locked C-Left red for a dedicated missile button.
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

// Samus absorbs these into her suit: bombs drop from the morph ball, the Bow and Hammer become missiles and the
// magic arrows become beams.
[[nodiscard]] static bool IsAbsorbedItem(s32 item) {
    switch (item) {
        case ITEM_BOMB:
        case ITEM_BOW:
        case ITEM_HAMMER:
        case ITEM_SLINGSHOT:
        case ITEM_ARROW_FIRE:
        case ITEM_ARROW_ICE:
        case ITEM_ARROW_LIGHT:
        case ITEM_BOW_ARROW_FIRE:
        case ITEM_BOW_ARROW_ICE:
        case ITEM_BOW_ARROW_LIGHT:
            return true;
        default:
            return false;
    }
}

static void RemoveAbsorbedItemsFromButtons() {
    if (!IsSamus(gPlayState)) {
        return;
    }

    for (size_t button = 1; button < ARRAY_COUNT(gSaveContext.equips.buttonItems); button++) {
        if (IsAbsorbedItem(gSaveContext.equips.buttonItems[button])) {
            gSaveContext.equips.buttonItems[button] = ITEM_NONE;
            gSaveContext.equips.cButtonSlots[button - 1] = SLOT_NONE;
        }
    }
}

static void BlockAbsorbedItemEquips(va_list args, bool* should) {
    PlayState* play = va_arg(args, PlayState*);
    va_arg(args, int);
    const int cursorItem = va_arg(args, int);

    if (!IsAbsorbedItem(cursorItem) || !IsSamus(play)) {
        return;
    }

    *should = false;
    Audio_PlaySfxGeneral(NA_SE_SY_ERROR, &gSfxDefaultPos, 4, &gSfxDefaultFreqAndVolScale, &gSfxDefaultFreqAndVolScale,
                         &gSfxDefaultReverb);
}

[[nodiscard]] static s16 CButtonAlpha(const InterfaceContext& interfaceCtx, s32 button) {
    switch (button) {
        case 1:
            return interfaceCtx.cLeftAlpha;
        case 2:
            return interfaceCtx.cDownAlpha;
        default:
            return interfaceCtx.cRightAlpha;
    }
}

static void DrawSamusCButtonItem(va_list args, bool* should) {
    PlayState* play = va_arg(args, PlayState*);
    const s32 button = va_arg(args, s32);
    const s32 item = gSaveContext.equips.buttonItems[button];
    const char* icon = SamusItems_ButtonIcon(item);

    if ((icon == nullptr) || !IsSamus(play)) {
        return;
    }

    const s16 alpha = CButtonAlpha(play->interfaceCtx, button);
    OPEN_DISPS(play->state.gfxCtx);
    gDPSetPrimColor(OVERLAY_DISP++, 0, 0, 255, 255, 255, alpha);
    gDPSetCombineMode(OVERLAY_DISP++, G_CC_MODULATERGBA_PRIM, G_CC_MODULATERGBA_PRIM);
    Interface_DrawItemIconTexture(play, const_cast<char*>(icon), static_cast<s16>(button));
    gDPPipeSync(OVERLAY_DISP++);
    gDPSetCombineLERP(OVERLAY_DISP++, PRIMITIVE, ENVIRONMENT, TEXEL0, ENVIRONMENT, TEXEL0, 0, PRIMITIVE, 0, PRIMITIVE,
                      ENVIRONMENT, TEXEL0, ENVIRONMENT, TEXEL0, 0, PRIMITIVE, 0);
    CLOSE_DISPS(play->state.gfxCtx);

    if (SamusItems_IsCustom(item)) {
        Interface_DrawAmmoCount(play, static_cast<s16>(button), alpha);
    }
    *should = false;
}

[[nodiscard]] static bool ShowsBombsOnB(PlayState* play) {
    return IsSamus(play) && MorphBall_IsActive() && SamusAbilities_IsOn(SamusAbility::Bombs) &&
           (INV_CONTENT(ITEM_BOMB) == ITEM_BOMB);
}

static void DrawBombOnB(va_list args, bool* should) {
    PlayState* play = va_arg(args, PlayState*);

    if (!ShowsBombsOnB(play)) {
        return;
    }

    Interface_DrawItemIconTexture(play, const_cast<char*>(SamusItems_Icon(SamusIcon::Bomb)), 0);
    *should = false;
}

static void ReplaceEquipAnimationIcon(va_list args, bool* should) {
    const s32 item = va_arg(args, s32);
    void** texture = va_arg(args, void**);
    const char* icon = SamusItems_ButtonIcon(item);

    if ((icon != nullptr) && IsSamus(gPlayState)) {
        *texture = const_cast<char*>(icon);
        *should = false;
    }
}

static void ShowMissileCount(va_list args, bool* should) {
    const s16* item = va_arg(args, s16*);

    if (SamusItems_IsCustom(*item)) {
        *should = true;
    }
}

static void OverrideMissileCount(va_list args, bool* should) {
    const s16* item = va_arg(args, s16*);
    s16* ammo = va_arg(args, s16*);

    if (SamusItems_IsCustom(*item)) {
        *ammo = SamusMissiles_GetCount();
        *should = false;
    }
}

static void ColorFullMissileCount(va_list args, bool* should) {
    const s32 item = va_arg(args, s32);

    if (SamusItems_IsCustom(item) && SamusMissiles_IsFull()) {
        *should = true;
    }
}

static void RegisterSamusButtons() {
    RestoreCLeftButtonColor();

    COND_HOOK(OnPlayerUpdate, CVAR_PLAYABLE_SAMUS_VALUE, RemoveAbsorbedItemsFromButtons);
    COND_VB_SHOULD(VB_EQUIP_ITEM_TO_C_BUTTON, CVAR_PLAYABLE_SAMUS_VALUE, { BlockAbsorbedItemEquips(args, should); });
    COND_VB_SHOULD(VB_DRAW_C_BUTTON_ITEM, CVAR_PLAYABLE_SAMUS_VALUE, { DrawSamusCButtonItem(args, should); });
    COND_VB_SHOULD(VB_DRAW_B_BUTTON_ITEM, CVAR_PLAYABLE_SAMUS_VALUE, { DrawBombOnB(args, should); });
    COND_VB_SHOULD(VB_DRAW_EQUIP_ANIMATION_ITEM_ICON, CVAR_PLAYABLE_SAMUS_VALUE,
                   { ReplaceEquipAnimationIcon(args, should); });
    COND_VB_SHOULD(VB_DRAW_AMMO_COUNT, CVAR_PLAYABLE_SAMUS_VALUE, { ShowMissileCount(args, should); });
    COND_VB_SHOULD(VB_OVERRIDE_AMMO_COUNT, CVAR_PLAYABLE_SAMUS_VALUE, { OverrideMissileCount(args, should); });
    COND_VB_SHOULD(VB_COLOR_AMMO_GREEN, CVAR_PLAYABLE_SAMUS_VALUE, { ColorFullMissileCount(args, should); });
}

static RegisterShipInitFunc initFunc(RegisterSamusButtons, { CVAR_PLAYABLE_SAMUS_NAME });
