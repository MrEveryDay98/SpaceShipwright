#include <array>
#include <optional>
#include <string_view>

#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusAbilities.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusItems.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusPauseUi.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ShipInit.hpp"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "variables.h"
#include "textures/icon_item_static/icon_item_static.h"
extern PlayState* gPlayState;
void KaleidoScope_SetCursorVtx(PauseContext* pauseCtx, u16 index, Vtx* vtx);
void KaleidoScope_DrawCursor(PlayState* play, u16 pageIndex);
}

// C-Up on the Equipment page swaps its contents for Samus's suit abilities, in the Equipment page's slot squares.
static constexpr s32 EQUIP_ROWS = 4;
static constexpr s32 EQUIP_COLUMNS = 4;
// The empty frame where the Equipment page shows Link; in page units, y up.
static constexpr s16 LABEL_CENTER_X = -36;
static constexpr s16 LABEL_TOP_Y = 18;
static constexpr s16 LABEL_LINE_HEIGHT = 12;

struct AbilitySlot {
    SamusAbility ability;
    s32 row;
    s32 column;
    const char* icon;
    std::string_view name;
};

// Missiles, super missiles and the grapple beam are C button items on the Items page instead.
// Stand-in vanilla icons except bombs. Rows: weapons, morph ball, movement.
static const std::array<AbilitySlot, 7> sSlots = { {
    { SamusAbility::ChargeBeam, 0, 1, gItemIconArrowLightTex, "Charge Beam" },
    { SamusAbility::MorphBall, 1, 1, gItemIconDekuNutTex, "Morph Ball" },
    { SamusAbility::Bombs, 1, 2, nullptr, "Bombs" },
    { SamusAbility::PowerBomb, 1, 3, gItemIconGoldenGauntletsTex, "Power Bomb" },
    { SamusAbility::SpaceJump, 2, 1, gItemIconBootsHoverTex, "Space Jump" },
    { SamusAbility::ScrewAttack, 2, 2, gItemIconFaroresWindTex, "Screw Attack" },
    { SamusAbility::SpeedBooster, 2, 3, gItemIconMaskBunnyHoodTex, "Speed Booster" },
} };

static bool sShown = false;
static size_t sCursor = 0;

[[nodiscard]] static u16 SlotVtxIndex(const AbilitySlot& slot) {
    return static_cast<u16>((slot.row * EQUIP_COLUMNS + slot.column) * 4);
}

[[nodiscard]] static const char* SlotIcon(const AbilitySlot& slot) {
    return (slot.icon != nullptr) ? slot.icon : SamusItems_Icon(SamusIcon::Bomb);
}

[[nodiscard]] static bool AcceptsInput(const PauseContext& pauseCtx) {
    return (pauseCtx.state == SAMUS_PAUSE_STATE_MAIN) && (pauseCtx.unk_1E4 == 0) && (pauseCtx.pageIndex == PAUSE_EQUIP);
}

[[nodiscard]] static std::optional<size_t> SlotAt(s32 row, s32 column) {
    for (size_t i = 0; i < sSlots.size(); i++) {
        if ((sSlots[i].row == row) && (sSlots[i].column == column) && SamusAbilities_Owns(sSlots[i].ability)) {
            return i;
        }
    }
    return std::nullopt;
}

static void UpdateCursor(PlayState* play) {
    const SamusPauseDirections directions = SamusPauseUi_ReadDirections(play);
    if (SamusPauseUi_UpdatePageArrow(play, directions)) {
        return;
    }

    const AbilitySlot& current = sSlots[sCursor];
    if (directions.left || directions.right || directions.up || directions.down) {
        s32 row = current.row;
        s32 column = current.column;
        SamusPauseUi_MoveInGrid(
            play, directions, EQUIP_ROWS, EQUIP_COLUMNS, [](s32 r, s32 c) { return SlotAt(r, c).has_value(); }, row,
            column);
        sCursor = SlotAt(row, column).value_or(sCursor);
    } else if (CHECK_BTN_ALL(play->state.input[0].press.button, BTN_A) && SamusAbilities_Owns(current.ability)) {
        SamusAbilities_ToggleOn(current.ability);
        SamusPauseUi_PlaySfx(SamusAbilities_IsOn(current.ability) ? NA_SE_SY_DECIDE : NA_SE_SY_CANCEL);
    }
}

static void DrawPage(PlayState* play) {
    PauseContext& pauseCtx = play->pauseCtx;
    const bool current = pauseCtx.pageIndex == PAUSE_EQUIP;

    if (current && AcceptsInput(pauseCtx)) {
        UpdateCursor(play);
    }

    for (const AbilitySlot& slot : sSlots) {
        if (SamusAbilities_Owns(slot.ability)) {
            SamusPauseUi_DrawIcon(play, &pauseCtx.equipVtx[SlotVtxIndex(slot)], SlotIcon(slot),
                                  !SamusAbilities_IsOn(slot.ability));
        }
    }

    const AbilitySlot& selected = sSlots[sCursor];
    SamusPauseUi_DrawLabel(play, "Samus", LABEL_CENTER_X, static_cast<s16>(LABEL_TOP_Y + LABEL_LINE_HEIGHT * 2), 255,
                           200, 0);
    if (current && (pauseCtx.cursorSpecialPos == 0) && SamusAbilities_Owns(selected.ability)) {
        const bool on = SamusAbilities_IsOn(selected.ability);
        SamusPauseUi_DrawLabel(play, selected.name, LABEL_CENTER_X, LABEL_TOP_Y, 255, 255, 255);
        SamusPauseUi_DrawLabel(play, on ? "On" : "Off", LABEL_CENTER_X,
                               static_cast<s16>(LABEL_TOP_Y - LABEL_LINE_HEIGHT), on ? 120 : 160, on ? 255 : 160,
                               on ? 120 : 160);

        pauseCtx.cursorColorSet = 0;
        KaleidoScope_SetCursorVtx(&pauseCtx, SlotVtxIndex(selected), pauseCtx.equipVtx);
        KaleidoScope_DrawCursor(play, PAUSE_EQUIP);
    }
}

static void UpdatePauseToggle() {
    PauseContext& pauseCtx = gPlayState->pauseCtx;
    if (pauseCtx.state == SAMUS_PAUSE_STATE_SETUP) {
        sShown = false;
        return;
    }

    if (AcceptsInput(pauseCtx) && CHECK_BTN_ALL(gPlayState->state.input[0].press.button, BTN_CUP)) {
        sShown = !sShown;
        SamusPauseUi_PlaySfx(NA_SE_SY_DECIDE);
    }

    // Keeps the name panel empty; the Equipment page sets its own item again when it draws.
    if (sShown) {
        pauseCtx.cursorItem[PAUSE_EQUIP] = PAUSE_ITEM_NONE;
    }
}

static void RegisterSamusPausePage() {
    sShown = false;
    COND_HOOK(OnKaleidoUpdate, CVAR_PLAYABLE_SAMUS_VALUE, UpdatePauseToggle);
    COND_VB_SHOULD(VB_KALEIDO_DRAW_EQUIPMENT, CVAR_PLAYABLE_SAMUS_VALUE, {
        if (sShown) {
            *should = false;
            DrawPage(va_arg(args, PlayState*));
        }
    });
}

static RegisterShipInitFunc initFunc(RegisterSamusPausePage, { CVAR_PLAYABLE_SAMUS_NAME });
