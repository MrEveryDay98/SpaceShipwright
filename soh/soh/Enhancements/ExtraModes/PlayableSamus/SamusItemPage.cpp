#include <cmath>
#include <optional>
#include <string_view>

#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusAbilities.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusItems.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusMissiles.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusPauseUi.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ShipInit.hpp"
#include "soh/frame_interpolation.h"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "variables.h"
#include "textures/parameter_static/parameter_static.h"
#include "overlays/misc/ovl_kaleido_scope/z_kaleido_scope.h"
extern const char* _gAmmoDigit0Tex[];
void KaleidoScope_DrawAmmoCount(PauseContext* pauseCtx, GraphicsContext* gfxCtx, s16 item, int slot);
s8 ItemInSlotUsesAmmo(s16 slot);
}

// Samus's Select Item page: the vanilla grid, with the items absorbed into her suit shown as her abilities.
static constexpr s32 ITEM_ROWS = 4;
static constexpr s32 ITEM_COLUMNS = 6;
static constexpr s32 ITEM_SLOTS = ITEM_ROWS * ITEM_COLUMNS;
static constexpr s32 ITEM_SLOTS_WITH_AMMO_DIGITS = 15;
// The equipped outline is a 32 unit square, 2 units out from the 28 unit icon quad.
static constexpr s16 OUTLINE_INSET = 2;
// Missiles keep the Bomb Bag's slot on buttons: magic arrows already use the Bow's, and bombs never go on Samus's.
static constexpr u8 MISSILE_BUTTON_SLOT = SLOT_BOMB;
// The bow slot's two ammo digit quads, after the slot and outline quads.
static constexpr s32 MISSILE_AMMO_TENS_VTX = (6 + 31) * 4;
static constexpr s32 MISSILE_AMMO_ONES_VTX = (6 + 32) * 4;
static constexpr s32 ICON_SIZE = 32;
// Just below the grid, in page units.
static constexpr s16 LABEL_TOP_Y = -71;
static constexpr u16 EQUIP_BUTTONS = BTN_CLEFT | BTN_CDOWN | BTN_CRIGHT;

enum class CellKind : u8 {
    Empty,
    Story,
    Ability,
    Bombs,
    Beam,
};

struct Cell {
    CellKind kind;
    s32 item;
    const char* icon;
    std::string_view name;
};

// The grid cell an equipped button item is outlined on.
[[nodiscard]] static s32 OutlineCell(u8 item, u8 slot) {
    return (item == SAMUS_ITEM_MISSILE) ? SLOT_BOW : slot;
}

[[nodiscard]] static Cell CellAt(s32 slot) {
    switch (slot) {
        case SLOT_BOMB:
            if (SamusAbilities_Owns(SamusAbility::Bombs) && (INV_CONTENT(ITEM_BOMB) == ITEM_BOMB)) {
                return { CellKind::Bombs, ITEM_NONE, SamusItems_Icon(SamusIcon::Bomb), "Bombs: B in Morph Ball" };
            }
            return { CellKind::Empty };
        case SLOT_BOW:
            if (SamusAbilities_Owns(SamusAbility::Missiles)) {
                return { CellKind::Ability, SAMUS_ITEM_MISSILE, SamusItems_Icon(SamusIcon::Missile), "Missiles" };
            }
            return { CellKind::Empty };
        case SLOT_HOOKSHOT:
            if (SamusAbilities_Owns(SamusAbility::GrappleBeam)) {
                return { CellKind::Ability, INV_CONTENT(ITEM_HOOKSHOT), SamusItems_Icon(SamusIcon::Grapple),
                         "Grapple Beam" };
            }
            return { CellKind::Empty };
        case SLOT_HAMMER:
            if (SamusAbilities_Owns(SamusAbility::SuperMissile)) {
                return { CellKind::Ability, SAMUS_ITEM_SUPER_MISSILE, SamusItems_Icon(SamusIcon::SuperMissile),
                         "Super Missiles" };
            }
            return { CellKind::Empty };
        default: {
            const s32 item = gSaveContext.inventory.items[slot];
            if (item == ITEM_NONE) {
                return { CellKind::Empty };
            }
            const char* icon = static_cast<const char*>(gItemIcons[item]);
            switch (item) {
                case ITEM_ARROW_ICE:
                    return { CellKind::Beam, item, icon,
                             (SamusAbilities_GetBeam() == SamusBeamKind::Ice) ? "Ice Beam: on"
                                                                              : "Ice Beam: A to switch on" };
                case ITEM_ARROW_FIRE:
                    return { CellKind::Beam, item, icon,
                             (SamusAbilities_GetBeam() == SamusBeamKind::Fire) ? "Fire Beam: on"
                                                                               : "Fire Beam: A to switch on" };
                case ITEM_ARROW_LIGHT:
                    return { CellKind::Beam, item, icon,
                             (SamusAbilities_GetBeam() == SamusBeamKind::Light) ? "Light Beam: on"
                                                                                : "Light Beam: A to switch on" };
                case ITEM_SLINGSHOT:
                    return { CellKind::Beam, item, icon, "Long Beam" };
                default:
                    return { CellKind::Story, item, icon };
            }
        }
    }
}

[[nodiscard]] static bool IsAbsorbedSlot(s32 slot) {
    return (slot == SLOT_BOMB) || (slot == SLOT_BOW) || (slot == SLOT_HOOKSHOT) || (slot == SLOT_HAMMER);
}

[[nodiscard]] static bool IsOccupied(s32 row, s32 column) {
    return CellAt(row * ITEM_COLUMNS + column).kind != CellKind::Empty;
}

[[nodiscard]] static bool AcceptsInput(const PauseContext& pauseCtx) {
    return (pauseCtx.state == SAMUS_PAUSE_STATE_MAIN) && (pauseCtx.unk_1E4 == 0) && (pauseCtx.pageIndex == PAUSE_ITEM);
}

// The magic arrows pick a beam with A, so they aren't greyed even though they never go on a button.
[[nodiscard]] static bool IsMagicArrowBeam(const Cell& cell) {
    return (cell.kind == CellKind::Beam) &&
           ((cell.item == ITEM_ARROW_FIRE) || (cell.item == ITEM_ARROW_ICE) || (cell.item == ITEM_ARROW_LIGHT));
}

[[nodiscard]] static std::optional<SamusBeamKind> BeamKindOf(const Cell& cell) {
    if (cell.kind != CellKind::Beam) {
        return std::nullopt;
    }
    switch (cell.item) {
        case ITEM_ARROW_ICE:
            return SamusBeamKind::Ice;
        case ITEM_ARROW_FIRE:
            return SamusBeamKind::Fire;
        case ITEM_ARROW_LIGHT:
            return SamusBeamKind::Light;
        default:
            return std::nullopt;
    }
}

[[nodiscard]] static bool CanEquip(const Cell& cell, s32 slot) {
    if (cell.kind == CellKind::Ability) {
        return true;
    }
    return (cell.kind == CellKind::Story) && !SamusItems_IsUnequippable(cell.item) && CHECK_AGE_REQ_SLOT(slot) &&
           (cell.item != ITEM_SOLD_OUT);
}

// Keeps the cursor on a filled cell, e.g. when the vanilla cursor was left on a slot that's empty for Samus.
static void SnapCursorToCell(PauseContext& pauseCtx) {
    if (CellAt(pauseCtx.cursorPoint[PAUSE_ITEM]).kind != CellKind::Empty) {
        return;
    }
    for (s32 slot = 0; slot < ITEM_SLOTS; slot++) {
        if (CellAt(slot).kind != CellKind::Empty) {
            pauseCtx.cursorPoint[PAUSE_ITEM] = slot;
            return;
        }
    }
}

static void TryEquip(PlayState* play, const Cell& cell, s32 slot) {
    PauseContext& pauseCtx = play->pauseCtx;

    if (!CanEquip(cell, slot)) {
        SamusPauseUi_PlaySfx(NA_SE_SY_ERROR);
        return;
    }
    if (GameInteractor_Should(VB_EQUIP_ITEM_TO_C_BUTTON, true, play, slot, cell.item)) {
        const Vtx& vtx = pauseCtx.itemVtx[slot * 4];
        const s32 buttonSlot = (cell.item == SAMUS_ITEM_MISSILE) ? MISSILE_BUTTON_SLOT : slot;
        KaleidoScope_SetupItemEquip(play, static_cast<u16>(cell.item), static_cast<u16>(buttonSlot),
                                    static_cast<s16>(vtx.v.ob[0] * 10), static_cast<s16>(vtx.v.ob[1] * 10));
    }
}

// The magic arrows pick Samus's beam instead of going on a button.
static void ToggleBeam(const Cell& cell) {
    const std::optional<SamusBeamKind> beam = BeamKindOf(cell);
    if (!beam.has_value()) {
        SamusPauseUi_PlaySfx(NA_SE_SY_ERROR);
        return;
    }
    SamusAbilities_SetBeam((SamusAbilities_GetBeam() == *beam) ? SamusBeamKind::Power : *beam);
    SamusPauseUi_PlaySfx(NA_SE_SY_DECIDE);
}

static void UpdateInput(PlayState* play) {
    PauseContext& pauseCtx = play->pauseCtx;
    const SamusPauseDirections directions = SamusPauseUi_ReadDirections(play);
    if (SamusPauseUi_UpdatePageArrow(play, directions)) {
        return;
    }

    s32 slot = pauseCtx.cursorPoint[PAUSE_ITEM];
    if (directions.left || directions.right || directions.up || directions.down) {
        s32 row = slot / ITEM_COLUMNS;
        s32 column = slot % ITEM_COLUMNS;
        SamusPauseUi_MoveInGrid(play, directions, ITEM_ROWS, ITEM_COLUMNS, IsOccupied, row, column);
        pauseCtx.cursorPoint[PAUSE_ITEM] = row * ITEM_COLUMNS + column;
    } else if (CHECK_BTN_ANY(play->state.input[0].press.button, EQUIP_BUTTONS)) {
        TryEquip(play, CellAt(slot), slot);
    } else if (CHECK_BTN_ALL(play->state.input[0].press.button, BTN_A)) {
        ToggleBeam(CellAt(slot));
    }
}

static void UpdateCursorState(PauseContext& pauseCtx) {
    const s32 slot = pauseCtx.cursorPoint[PAUSE_ITEM];
    const Cell cell = CellAt(slot);

    pauseCtx.cursorX[PAUSE_ITEM] = slot % ITEM_COLUMNS;
    pauseCtx.cursorY[PAUSE_ITEM] = slot / ITEM_COLUMNS;
    pauseCtx.cursorSlot[PAUSE_ITEM] = slot;
    // Story items keep their vanilla name in the info panel; abilities are labelled on the page.
    pauseCtx.cursorItem[PAUSE_ITEM] =
        ((cell.kind == CellKind::Story) && (pauseCtx.cursorSpecialPos == 0)) ? cell.item : PAUSE_ITEM_NONE;
}

static void DrawOutline(PlayState* play, s32 cell, u8 r, u8 g, u8 b) {
    PauseContext& pauseCtx = play->pauseCtx;
    Vtx* vtx = static_cast<Vtx*>(Graph_Alloc(play->state.gfxCtx, 4 * sizeof(Vtx)));
    const Vtx& icon = pauseCtx.itemVtx[cell * 4];
    const s16 left = static_cast<s16>(icon.v.ob[0] - OUTLINE_INSET);
    const s16 top = static_cast<s16>(icon.v.ob[1] + OUTLINE_INSET);
    for (s32 corner = 0; corner < 4; corner++) {
        vtx[corner] = pauseCtx.itemVtx[cell * 4 + corner];
        vtx[corner].v.ob[0] = static_cast<s16>(left + ((corner & 1) ? ICON_SIZE : 0));
        vtx[corner].v.ob[1] = static_cast<s16>(top - ((corner & 2) ? ICON_SIZE : 0));
    }

    OPEN_DISPS(play->state.gfxCtx);
    gDPPipeSync(POLY_OPA_DISP++);
    gDPSetCombineLERP(POLY_OPA_DISP++, PRIMITIVE, ENVIRONMENT, TEXEL0, ENVIRONMENT, TEXEL0, 0, PRIMITIVE, 0, PRIMITIVE,
                      ENVIRONMENT, TEXEL0, ENVIRONMENT, TEXEL0, 0, PRIMITIVE, 0);
    gDPSetPrimColor(POLY_OPA_DISP++, 0, 0, r, g, b, pauseCtx.alpha);
    gDPSetEnvColor(POLY_OPA_DISP++, 0, 0, 0, 0);
    gSPVertex(POLY_OPA_DISP++, reinterpret_cast<uintptr_t>(vtx), 4, 0);
    POLY_OPA_DISP =
        KaleidoScope_QuadTextureIA8(POLY_OPA_DISP, const_cast<char*>(gEquippedItemOutlineTex), ICON_SIZE, ICON_SIZE, 0);
    CLOSE_DISPS(play->state.gfxCtx);
}

static void DrawEquippedOutlines(PlayState* play) {
    const size_t buttons =
        CVarGetInteger(CVAR_ENHANCEMENT("DpadEquips"), 0) ? ARRAY_COUNT(gSaveContext.equips.cButtonSlots) : 3;
    for (size_t i = 0; i < buttons; i++) {
        const u8 item = gSaveContext.equips.buttonItems[i + 1];
        const s32 cell = OutlineCell(item, gSaveContext.equips.cButtonSlots[i]);
        if ((item == ITEM_NONE) || ((item >= ITEM_SHIELD_DEKU) && (item <= ITEM_BOOTS_HOVER)) || (cell < 0) ||
            (cell >= ITEM_SLOTS)) {
            continue;
        }
        DrawOutline(play, cell, 255, 255, 255);
    }
}

// A pulsing frame in the beam's color marks the beam picked with A.
static void DrawActiveBeamOutline(PlayState* play) {
    const f32 pulse = 0.5f + 0.5f * sinf(static_cast<f32>(play->state.frames) * 0.2f);
    switch (SamusAbilities_GetBeam()) {
        case SamusBeamKind::Ice:
            DrawOutline(play, SLOT_ARROW_ICE, static_cast<u8>(60 + 80 * pulse), static_cast<u8>(160 + 60 * pulse), 255);
            break;
        case SamusBeamKind::Fire:
            DrawOutline(play, SLOT_ARROW_FIRE, 255, static_cast<u8>(90 + 90 * pulse), static_cast<u8>(40 * pulse));
            break;
        case SamusBeamKind::Light:
            DrawOutline(play, SLOT_ARROW_LIGHT, 255, static_cast<u8>(220 + 35 * pulse),
                        static_cast<u8>(80 + 140 * pulse));
            break;
        default:
            break;
    }
}

static void DrawAmmoDigit(PlayState* play, s32 vtxIndex, s32 digit) {
    OPEN_DISPS(play->state.gfxCtx);
    gSPVertex(POLY_OPA_DISP++, reinterpret_cast<uintptr_t>(&play->pauseCtx.itemVtx[vtxIndex]), 4, 0);
    gDPLoadTextureBlock(POLY_OPA_DISP++, const_cast<char*>(_gAmmoDigit0Tex[digit]), G_IM_FMT_IA, G_IM_SIZ_8b, 8, 8, 0,
                        G_TX_NOMIRROR | G_TX_WRAP, G_TX_NOMIRROR | G_TX_WRAP, G_TX_NOMASK, G_TX_NOMASK, G_TX_NOLOD,
                        G_TX_NOLOD);
    gSP1Quadrangle(POLY_OPA_DISP++, 0, 2, 3, 1, 0);
    CLOSE_DISPS(play->state.gfxCtx);
}

// The vanilla ammo drawing looks up the item's slot, which Samus's items don't have.
static void DrawMissileAmmo(PlayState* play) {
    PauseContext& pauseCtx = play->pauseCtx;
    const s32 count = SamusMissiles_GetCount();

    OPEN_DISPS(play->state.gfxCtx);
    gDPPipeSync(POLY_OPA_DISP++);
    if (count == 0) {
        gDPSetPrimColor(POLY_OPA_DISP++, 0, 0, 130, 130, 130, pauseCtx.alpha);
    } else if (SamusMissiles_IsFull()) {
        gDPSetPrimColor(POLY_OPA_DISP++, 0, 0, 120, 255, 0, pauseCtx.alpha);
    } else {
        gDPSetPrimColor(POLY_OPA_DISP++, 0, 0, 255, 255, 255, pauseCtx.alpha);
    }
    CLOSE_DISPS(play->state.gfxCtx);

    if (count >= 10) {
        DrawAmmoDigit(play, MISSILE_AMMO_TENS_VTX, (count / 10) % 10);
    }
    DrawAmmoDigit(play, MISSILE_AMMO_ONES_VTX, count % 10);
}

static void DrawAmmo(PlayState* play) {
    PauseContext& pauseCtx = play->pauseCtx;
    const s32 slots =
        CVarGetInteger(CVAR_ENHANCEMENT("BetterAmmoRendering"), 0) ? ITEM_SLOTS : ITEM_SLOTS_WITH_AMMO_DIGITS;

    OPEN_DISPS(play->state.gfxCtx);
    gDPPipeSync(POLY_OPA_DISP++);
    gDPSetCombineLERP(POLY_OPA_DISP++, PRIMITIVE, ENVIRONMENT, TEXEL0, ENVIRONMENT, TEXEL0, 0, PRIMITIVE, 0, PRIMITIVE,
                      ENVIRONMENT, TEXEL0, ENVIRONMENT, TEXEL0, 0, PRIMITIVE, 0);
    CLOSE_DISPS(play->state.gfxCtx);

    for (s32 slot = 0; slot < slots; slot++) {
        if (!IsAbsorbedSlot(slot) && ItemInSlotUsesAmmo(slot) && (gSaveContext.inventory.items[slot] != ITEM_NONE)) {
            KaleidoScope_DrawAmmoCount(&pauseCtx, play->state.gfxCtx, gSaveContext.inventory.items[slot], slot);
        }
    }
    DrawMissileAmmo(play);
}

static void DrawPage(PlayState* play) {
    PauseContext& pauseCtx = play->pauseCtx;
    const bool current = pauseCtx.pageIndex == PAUSE_ITEM;

    Gfx_SetupDL_42Opa(play->state.gfxCtx);
    pauseCtx.cursorColorSet = 0;
    pauseCtx.nameColorSet = 0;

    if (current) {
        SnapCursorToCell(pauseCtx);
        if (AcceptsInput(pauseCtx)) {
            UpdateInput(play);
        }
        UpdateCursorState(pauseCtx);
    }

    DrawEquippedOutlines(play);
    DrawActiveBeamOutline(play);
    for (s32 slot = 0; slot < ITEM_SLOTS; slot++) {
        const Cell cell = CellAt(slot);
        if (cell.kind != CellKind::Empty) {
            SamusPauseUi_DrawIcon(play, &pauseCtx.itemVtx[slot * 4], cell.icon,
                                  !CanEquip(cell, slot) && !IsMagicArrowBeam(cell));
        }
    }
    DrawAmmo(play);

    if (!current) {
        return;
    }

    const s32 slot = pauseCtx.cursorPoint[PAUSE_ITEM];
    const bool equipping = pauseCtx.unk_1E4 == SAMUS_PAUSE_EQUIP_ANIMATING;
    if ((pauseCtx.cursorSpecialPos == 0) || equipping) {
        pauseCtx.cursorColorSet = 4;
        KaleidoScope_SetCursorVtx(&pauseCtx, static_cast<u16>(slot * 4), pauseCtx.itemVtx);
        KaleidoScope_DrawCursor(play, PAUSE_ITEM);
    }

    const Cell cell = CellAt(slot);
    if ((pauseCtx.cursorSpecialPos == 0) && (cell.kind != CellKind::Story) && (cell.kind != CellKind::Empty)) {
        SamusPauseUi_DrawLabel(play, cell.name, 0, LABEL_TOP_Y, 255, 255, 255);
    }
}

static void RegisterSamusItemPage() {
    COND_VB_SHOULD(VB_KALEIDO_DRAW_ITEM_SELECT, CVAR_PLAYABLE_SAMUS_VALUE, {
        PlayState* play = va_arg(args, PlayState*);
        if (PlayableSamus_UsesSamusSkeleton(GET_PLAYER(play)->skelAnime)) {
            *should = false;
            DrawPage(play);
        }
    });
}

static RegisterShipInitFunc initFunc(RegisterSamusItemPage, { CVAR_PLAYABLE_SAMUS_NAME });
