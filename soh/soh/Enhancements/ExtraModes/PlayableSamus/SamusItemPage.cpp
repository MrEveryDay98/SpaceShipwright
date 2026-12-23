#include <array>
#include <cmath>
#include <optional>
#include <string_view>

#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusAbilities.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusFaroresWind.h"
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
#include "overlays/misc/ovl_kaleido_scope/z_kaleido_scope.h"
extern const char* _gAmmoDigit0Tex[];
}

// Samus's Select Item page: the items she can put on C, her Farore's Wind warp point, her beams, and the D-pad items.
// Page units (y up, before offsetY).
static constexpr s32 GRID_COLUMNS = 7;
static constexpr s32 GRID_CELLS = GRID_COLUMNS * 2;
static constexpr s32 ITEM_CELLS = GRID_CELLS - 2;
static constexpr s32 TRADE_CELL = ITEM_CELLS - 1;
static constexpr f32 WARP_MARK_SIZE = 4.0f;
static constexpr f32 GRID_LEFT = -105.0f;
static constexpr f32 GRID_TOP = 60.0f;
static constexpr f32 PITCH = 30.0f;
static constexpr f32 CELL_SIZE = 28.0f;
static constexpr f32 ICON_INSET = 2.0f;
static constexpr f32 BOX_TOP = -13.0f;
static constexpr f32 BOX_BOTTOM = -50.0f;
static constexpr f32 BOX_CELL_TOP = -18.0f;
static constexpr f32 BOX_CHAMFER = 4.0f;
static constexpr s16 BOX_LABEL_TOP = -3;
static constexpr f32 BEAM_BOX_LEFT = -110.0f;
static constexpr f32 BEAM_BOX_RIGHT = 14.0f;
static constexpr f32 BEAM_LEFT = -106.0f;
static constexpr f32 DPAD_BOX_LEFT = 22.0f;
static constexpr f32 DPAD_BOX_RIGHT = 110.0f;
static constexpr f32 LENS_LEFT = 26.0f;
static constexpr f32 OCARINA_LEFT = 78.0f;
static constexpr SamusPausePoint DPAD_CENTER = { 66.0f, -32.0f };
static constexpr f32 AMMO_DIGIT_SIZE = 8.0f;
static constexpr f32 AMMO_DIGIT_TOP = -19.0f;
static constexpr u16 EQUIP_BUTTONS = BTN_CLEFT | BTN_CDOWN | BTN_CRIGHT;
// Missiles keep the Bomb Bag's slot on buttons, since bombs never go on Samus's.
static constexpr u8 MISSILE_BUTTON_SLOT = SLOT_BOMB;
static constexpr s16 BOMBCHU_CAPACITY = 50;
static constexpr s16 BEAN_CAPACITY = 15;

static constexpr Color_RGBA8 SOCKET_COLOR = { 15, 110, 86, 255 };
static constexpr Color_RGBA8 BOX_COLOR = { 29, 158, 117, 255 };
static constexpr Color_RGBA8 AMBER_COLOR = { 239, 159, 39, 255 };
static constexpr Color_RGBA8 EQUIPPED_COLOR = { 255, 255, 255, 255 };
static constexpr Color_RGB8 HEADING_COLOR = { 239, 159, 39 };

enum class EntryKind : u8 {
    Item,
    Warp,
    Beam,
    Dpad,
};

struct Entry {
    EntryKind kind;
    s32 index;
    f32 left;
    f32 top;
};

struct EntryInfo {
    bool shown = false;
    s32 item = ITEM_NONE;
    const char* icon = nullptr;
    std::string_view name;
    u8 slot = SLOT_NONE;
    bool greyed = false;
};

[[nodiscard]] static constexpr Entry GridEntry(s32 cell) {
    return { EntryKind::Item, cell, GRID_LEFT + (cell % GRID_COLUMNS) * PITCH,
             GRID_TOP - (cell / GRID_COLUMNS) * PITCH };
}

[[nodiscard]] static constexpr Entry WarpEntry(s32 index) {
    const Entry cell = GridEntry(ITEM_CELLS + index);
    return { EntryKind::Warp, index, cell.left, cell.top };
}

[[nodiscard]] static constexpr Entry BeamEntry(SamusBeamKind beam) {
    const s32 index = static_cast<s32>(beam);
    return { EntryKind::Beam, index, BEAM_LEFT + index * PITCH, BOX_CELL_TOP };
}

static constexpr std::array<Entry, GRID_CELLS + 6> ENTRIES = { {
    GridEntry(0),
    GridEntry(1),
    GridEntry(2),
    GridEntry(3),
    GridEntry(4),
    GridEntry(5),
    GridEntry(6),
    GridEntry(7),
    GridEntry(8),
    GridEntry(9),
    GridEntry(10),
    GridEntry(11),
    WarpEntry(0),
    WarpEntry(1),
    BeamEntry(SamusBeamKind::Power),
    BeamEntry(SamusBeamKind::Ice),
    BeamEntry(SamusBeamKind::Fire),
    BeamEntry(SamusBeamKind::Light),
    { EntryKind::Dpad, 0, LENS_LEFT, BOX_CELL_TOP },
    { EntryKind::Dpad, 1, OCARINA_LEFT, BOX_CELL_TOP },
} };

// The inventory slots of the story items after Samus's three abilities, before the shared trade item cell.
static constexpr std::array<u8, TRADE_CELL - 3> STORY_SLOTS = {
    SLOT_BOMBCHU, SLOT_BOOMERANG, SLOT_BEAN, SLOT_STICK, SLOT_BOTTLE_1, SLOT_BOTTLE_2, SLOT_BOTTLE_3, SLOT_BOTTLE_4,
};

static size_t sCursor = GRID_CELLS;

[[nodiscard]] static EntryInfo AbilityInfo(SamusAbility ability, s32 item, SamusIcon icon, std::string_view name,
                                           u8 slot) {
    if (!SamusAbilities_Owns(ability)) {
        return {};
    }
    return { true, item, SamusItems_Icon(icon), name, slot };
}

[[nodiscard]] static EntryInfo StoryInfo(u8 slot) {
    const s32 item = gSaveContext.inventory.items[slot];
    if ((item == ITEM_NONE) || (item == ITEM_SOLD_OUT) || SamusItems_IsUnequippable(item) ||
        !CHECK_AGE_REQ_SLOT(slot)) {
        return {};
    }
    if (SamusItems_IsLasso(item)) {
        return { true, item, SamusItems_Icon(SamusIcon::Lasso), "Plasma Lasso", slot };
    }
    if (SamusItems_IsShadowVisor(item)) {
        return { true, item, SamusItems_Icon(SamusIcon::ShadowVisor), "Shadow Visor", slot };
    }
    return { true, item, static_cast<const char*>(gItemIcons[item]), {}, slot };
}

[[nodiscard]] static EntryInfo GridInfo(s32 cell) {
    switch (cell) {
        case 0:
            return AbilityInfo(SamusAbility::Missiles, SAMUS_ITEM_MISSILE, SamusIcon::Missile, "Missiles",
                               MISSILE_BUTTON_SLOT);
        case 1:
            return AbilityInfo(SamusAbility::SuperMissile, SAMUS_ITEM_SUPER_MISSILE, SamusIcon::SuperMissile,
                               "Super Missiles", SLOT_HAMMER);
        case 2:
            return AbilityInfo(SamusAbility::GrappleBeam, INV_CONTENT(ITEM_HOOKSHOT), SamusIcon::Grapple,
                               "Grapple Beam", SLOT_HOOKSHOT);
        // Only one trade sequence is usable in an era, so the two share a cell.
        case TRADE_CELL: {
            const EntryInfo adult = StoryInfo(SLOT_TRADE_ADULT);
            return adult.shown ? adult : StoryInfo(SLOT_TRADE_CHILD);
        }
        default:
            return StoryInfo(STORY_SLOTS[cell - 3]);
    }
}

[[nodiscard]] static EntryInfo WarpInfo(s32 index) {
    if (INV_CONTENT(ITEM_FARORES_WIND) != ITEM_FARORES_WIND) {
        return {};
    }
    const char* icon = static_cast<const char*>(gItemIcons[ITEM_FARORES_WIND]);
    if (index == 0) {
        return { true, ITEM_NONE, icon, "Warp Point: A to set here" };
    }
    if (!SamusFaroresWind_IsSet()) {
        return { true, ITEM_NONE, icon, "Warp Point: none set", SLOT_NONE, true };
    }
    return { true, ITEM_NONE, icon, "Warp Point: A to return" };
}

[[nodiscard]] static EntryInfo BeamInfo(SamusBeamKind beam) {
    static constexpr std::array<std::string_view, 4> ON = { "Power Beam: on", "Ice Beam: A to switch off",
                                                            "Fire Beam: A to switch off",
                                                            "Light Beam: A to switch off" };
    static constexpr std::array<std::string_view, 4> OFF = { "Power Beam: A to switch on", "Ice Beam: A to switch on",
                                                             "Fire Beam: A to switch on",
                                                             "Light Beam: A to switch on" };
    if (!SamusAbilities_OwnsBeam(beam)) {
        return {};
    }
    const size_t index = static_cast<size_t>(beam);
    return { true, SamusItems_BeamItem(beam), nullptr, (SamusAbilities_GetBeam() == beam) ? ON[index] : OFF[index],
             SamusItems_BeamSlot(beam) };
}

[[nodiscard]] static EntryInfo DpadInfo(s32 index) {
    if (index == 0) {
        if (INV_CONTENT(ITEM_LENS) != ITEM_LENS) {
            return {};
        }
        return { true, ITEM_LENS, static_cast<const char*>(gItemIcons[ITEM_LENS]), "Lens of Truth: D-Left", SLOT_LENS };
    }
    const s32 ocarina = gSaveContext.inventory.items[SLOT_OCARINA];
    if (ocarina == ITEM_NONE) {
        return {};
    }
    return { true, ocarina, static_cast<const char*>(gItemIcons[ocarina]),
             (ocarina == ITEM_OCARINA_TIME) ? "Ocarina of Time: D-Right" : "Fairy Ocarina: D-Right", SLOT_OCARINA };
}

[[nodiscard]] static EntryInfo InfoOf(const Entry& entry) {
    switch (entry.kind) {
        case EntryKind::Item:
            return GridInfo(entry.index);
        case EntryKind::Warp:
            return WarpInfo(entry.index);
        case EntryKind::Beam:
            return BeamInfo(static_cast<SamusBeamKind>(entry.index));
        default:
            return DpadInfo(entry.index);
    }
}

[[nodiscard]] static SamusPausePoint CenterOf(const Entry& entry) {
    return { entry.left + CELL_SIZE * 0.5f, entry.top - CELL_SIZE * 0.5f };
}

[[nodiscard]] static std::optional<SamusPausePoint> SelectableCenter(size_t index) {
    const Entry& entry = ENTRIES[index];
    if (!InfoOf(entry).shown) {
        return std::nullopt;
    }
    return CenterOf(entry);
}

[[nodiscard]] static bool AcceptsInput(const PauseContext& pauseCtx) {
    return (pauseCtx.state == SAMUS_PAUSE_STATE_MAIN) && (pauseCtx.unk_1E4 == 0) && (pauseCtx.pageIndex == PAUSE_ITEM);
}

[[nodiscard]] static bool IsOnCButton(const EntryInfo& info) {
    for (s32 button = 1; button <= 3; button++) {
        if ((gSaveContext.equips.buttonItems[button] == info.item) &&
            (gSaveContext.equips.cButtonSlots[button - 1] == info.slot)) {
            return true;
        }
    }
    return false;
}

// The Power Beam is always shown, so there is always somewhere for the cursor to go.
static void KeepCursorOnShownEntry() {
    if ((sCursor < ENTRIES.size()) && InfoOf(ENTRIES[sCursor]).shown) {
        return;
    }
    for (size_t i = 0; i < ENTRIES.size(); i++) {
        if (InfoOf(ENTRIES[i]).shown) {
            sCursor = i;
            return;
        }
    }
}

// Beams go on C with their icons, which have no vanilla stand-in.
[[nodiscard]] static bool CanEquip(const Entry& entry) {
    if (entry.kind == EntryKind::Beam) {
        return SamusItems_IsIconInstalled(SamusIcon::BeamRing) && SamusItems_IsIconInstalled(SamusIcon::BeamCore);
    }
    return entry.kind == EntryKind::Item;
}

static void TryEquip(PlayState* play, const Entry& entry, const EntryInfo& info) {
    if (!CanEquip(entry)) {
        SamusPauseUi_PlaySfx(NA_SE_SY_ERROR);
        return;
    }
    if (GameInteractor_Should(VB_EQUIP_ITEM_TO_C_BUTTON, true, play, info.slot, info.item)) {
        KaleidoScope_SetupItemEquip(play, static_cast<u16>(info.item), info.slot, static_cast<s16>(entry.left * 10),
                                    static_cast<s16>((entry.top + play->pauseCtx.offsetY) * 10));
    }
}

[[nodiscard]] static bool UseWarpPoint(PlayState* play, s32 index) {
    return (index == 0) ? SamusFaroresWind_SetWarpPoint(play) : SamusFaroresWind_RequestReturn(play);
}

static void Select(PlayState* play, const Entry& entry) {
    if (entry.kind == EntryKind::Beam) {
        SamusAbilities_ToggleBeam(static_cast<SamusBeamKind>(entry.index));
    } else if ((entry.kind != EntryKind::Warp) || !UseWarpPoint(play, entry.index)) {
        SamusPauseUi_PlaySfx(NA_SE_SY_ERROR);
        return;
    }
    SamusPauseUi_PlaySfx(NA_SE_SY_DECIDE);
}

static void UpdateInput(PlayState* play) {
    const SamusPauseDirections directions = SamusPauseUi_ReadDirections(play);
    if (SamusPauseUi_UpdatePageArrow(play, directions)) {
        return;
    }
    const u16 pressed = play->state.input[0].press.button;
    if (directions.left || directions.right || directions.up || directions.down) {
        SamusPauseUi_MoveCursor(play, directions, ENTRIES.size(), SelectableCenter, sCursor);
    } else if (CHECK_BTN_ANY(pressed, EQUIP_BUTTONS)) {
        TryEquip(play, ENTRIES[sCursor], InfoOf(ENTRIES[sCursor]));
    } else if (CHECK_BTN_ALL(pressed, BTN_A)) {
        Select(play, ENTRIES[sCursor]);
    }
}

static void UpdateCursorState(PauseContext& pauseCtx) {
    const Entry& entry = ENTRIES[sCursor];
    const EntryInfo info = InfoOf(entry);
    const bool story = (entry.kind == EntryKind::Item) && info.name.empty();
    if (entry.kind == EntryKind::Item) {
        pauseCtx.cursorPoint[PAUSE_ITEM] = info.slot;
        pauseCtx.cursorSlot[PAUSE_ITEM] = info.slot;
    }
    // Story items keep their vanilla name in the info panel; everything else is labelled on the page.
    pauseCtx.cursorItem[PAUSE_ITEM] = (story && (pauseCtx.cursorSpecialPos == 0)) ? info.item : PAUSE_ITEM_NONE;
}

static void AddBox(SamusPauseCanvas& canvas, f32 left, f32 right) {
    const SamusPausePoint corners[] = {
        { left + BOX_CHAMFER, BOX_TOP },     { right - BOX_CHAMFER, BOX_TOP },    { right, BOX_TOP - BOX_CHAMFER },
        { right, BOX_BOTTOM + BOX_CHAMFER }, { right - BOX_CHAMFER, BOX_BOTTOM }, { left + BOX_CHAMFER, BOX_BOTTOM },
        { left, BOX_BOTTOM + BOX_CHAMFER },  { left, BOX_TOP - BOX_CHAMFER },
    };
    canvas.Outline(corners, ARRAY_COUNT(corners), 1.0f, BOX_COLOR);
}

// An amber pin in the corner: pointing down to set the warp point, up to return to it.
static void AddWarpMark(SamusPauseCanvas& canvas, const Entry& entry) {
    const f32 right = entry.left + CELL_SIZE - 3.0f;
    const f32 bottom = entry.top - CELL_SIZE + 3.0f;
    const f32 left = right - WARP_MARK_SIZE * 2.0f;
    const f32 top = bottom + WARP_MARK_SIZE * 2.0f;
    const f32 middle = right - WARP_MARK_SIZE;
    if (entry.index == 0) {
        canvas.Triangle({ left, top }, { right, top }, { middle, bottom }, AMBER_COLOR);
    } else {
        canvas.Triangle({ middle, top }, { right, bottom }, { left, bottom }, AMBER_COLOR);
    }
}

// The D-pad's left and right arms are lit for the Lens and the Ocarina.
static void AddDpadCross(SamusPauseCanvas& canvas) {
    static constexpr f32 ARM = 10.0f;
    static constexpr f32 HALF_WIDTH = 3.0f;
    const SamusPausePoint c = DPAD_CENTER;
    canvas.Rect(c.x - HALF_WIDTH, c.y + ARM, c.x + HALF_WIDTH, c.y - ARM, SOCKET_COLOR);
    canvas.Rect(c.x - ARM, c.y + HALF_WIDTH, c.x - HALF_WIDTH, c.y - HALF_WIDTH, AMBER_COLOR);
    canvas.Rect(c.x + HALF_WIDTH, c.y + HALF_WIDTH, c.x + ARM, c.y - HALF_WIDTH, AMBER_COLOR);
}

static void DrawBackdrop(PlayState* play, const std::array<EntryInfo, ENTRIES.size()>& infos) {
    const f32 pulse = 0.5f + 0.5f * sinf(static_cast<f32>(play->state.frames) * 0.2f);
    SamusPauseCanvas canvas(play);
    AddBox(canvas, BEAM_BOX_LEFT, BEAM_BOX_RIGHT);
    AddBox(canvas, DPAD_BOX_LEFT, DPAD_BOX_RIGHT);
    AddDpadCross(canvas);
    for (size_t i = 0; i < ENTRIES.size(); i++) {
        const Entry& entry = ENTRIES[i];
        const EntryInfo& info = infos[i];
        SamusPauseUi_AddSquare(canvas, entry.left + 1.0f, entry.top - 1.0f, CELL_SIZE - 2.0f, 1.0f, SOCKET_COLOR);
        if (!info.shown) {
            continue;
        }
        if (entry.kind == EntryKind::Beam) {
            const auto beam = static_cast<SamusBeamKind>(entry.index);
            const Color_RGBA8 color = SamusPauseUi_BeamColor(beam);
            if (SamusAbilities_GetBeam() == beam) {
                SamusPauseUi_AddSquare(canvas, entry.left, entry.top, CELL_SIZE, 2.0f,
                                       { color.r, color.g, color.b, static_cast<u8>(140 + 115 * pulse) });
            }
            if (IsOnCButton(info)) {
                SamusPauseUi_AddSquare(canvas, entry.left + 2.0f, entry.top - 2.0f, CELL_SIZE - 4.0f, 1.0f,
                                       EQUIPPED_COLOR);
            }
        } else if (entry.kind == EntryKind::Warp) {
            AddWarpMark(canvas, entry);
        } else if ((entry.kind == EntryKind::Item) && IsOnCButton(info)) {
            SamusPauseUi_AddSquare(canvas, entry.left, entry.top, CELL_SIZE, 2.0f, EQUIPPED_COLOR);
        }
    }
    canvas.Flush();

    SamusPauseUi_DrawLabel(play, "Beam", static_cast<s16>((BEAM_BOX_LEFT + BEAM_BOX_RIGHT) / 2), BOX_LABEL_TOP,
                           HEADING_COLOR.r, HEADING_COLOR.g, HEADING_COLOR.b);
    SamusPauseUi_DrawLabel(play, "D-Pad", static_cast<s16>((DPAD_BOX_LEFT + DPAD_BOX_RIGHT) / 2), BOX_LABEL_TOP,
                           HEADING_COLOR.r, HEADING_COLOR.g, HEADING_COLOR.b);
}

static void DrawIcons(PlayState* play, const std::array<EntryInfo, ENTRIES.size()>& infos) {
    for (size_t i = 0; i < ENTRIES.size(); i++) {
        const Entry& entry = ENTRIES[i];
        if (!infos[i].shown) {
            continue;
        }
        Vtx* vtx =
            SamusPauseUi_IconQuad(play, entry.left + ICON_INSET, entry.top - ICON_INSET, CELL_SIZE - ICON_INSET * 2.0f);
        if (entry.kind == EntryKind::Beam) {
            SamusPauseUi_DrawBeamIcon(play, vtx, SamusPauseUi_BeamColor(static_cast<SamusBeamKind>(entry.index)));
        } else if (infos[i].icon != nullptr) {
            SamusPauseUi_DrawIcon(play, vtx, infos[i].icon, infos[i].greyed);
        }
    }
}

static void DrawAmmoCount(PlayState* play, const Entry& entry, s32 count, bool full) {
    PauseContext& pauseCtx = play->pauseCtx;
    OPEN_DISPS(play->state.gfxCtx);
    gDPPipeSync(POLY_OPA_DISP++);
    gDPSetCombineLERP(POLY_OPA_DISP++, PRIMITIVE, ENVIRONMENT, TEXEL0, ENVIRONMENT, TEXEL0, 0, PRIMITIVE, 0, PRIMITIVE,
                      ENVIRONMENT, TEXEL0, ENVIRONMENT, TEXEL0, 0, PRIMITIVE, 0);
    gDPSetEnvColor(POLY_OPA_DISP++, 0, 0, 0, 0);
    if (count == 0) {
        gDPSetPrimColor(POLY_OPA_DISP++, 0, 0, 130, 130, 130, pauseCtx.alpha);
    } else if (full) {
        gDPSetPrimColor(POLY_OPA_DISP++, 0, 0, 120, 255, 0, pauseCtx.alpha);
    } else {
        gDPSetPrimColor(POLY_OPA_DISP++, 0, 0, 255, 255, 255, pauseCtx.alpha);
    }
    const s32 digitCount = (count >= 100) ? 3 : (count >= 10) ? 2 : 1;
    const s32 digits[] = { (count / 100) % 10, (count / 10) % 10, count % 10 };
    for (s32 i = 3 - digitCount; i < 3; i++) {
        Vtx* vtx = SamusPauseUi_IconQuad(play, entry.left + 3.0f + (i - 1) * 6.0f, entry.top + AMMO_DIGIT_TOP,
                                         AMMO_DIGIT_SIZE, static_cast<s16>(AMMO_DIGIT_SIZE));
        gSPVertex(POLY_OPA_DISP++, reinterpret_cast<uintptr_t>(vtx), 4, 0);
        gDPLoadTextureBlock(POLY_OPA_DISP++, const_cast<char*>(_gAmmoDigit0Tex[digits[i]]), G_IM_FMT_IA, G_IM_SIZ_8b, 8,
                            8, 0, G_TX_NOMIRROR | G_TX_WRAP, G_TX_NOMIRROR | G_TX_WRAP, G_TX_NOMASK, G_TX_NOMASK,
                            G_TX_NOLOD, G_TX_NOLOD);
        gSP1Quadrangle(POLY_OPA_DISP++, 0, 2, 3, 1, 0);
    }
    CLOSE_DISPS(play->state.gfxCtx);
}

static void DrawAmmo(PlayState* play, const std::array<EntryInfo, ENTRIES.size()>& infos) {
    for (size_t i = 0; i < ITEM_CELLS; i++) {
        const EntryInfo& info = infos[i];
        if (!info.shown) {
            continue;
        }
        if (info.item == SAMUS_ITEM_MISSILE) {
            DrawAmmoCount(play, ENTRIES[i], SamusMissiles_GetCount(), SamusMissiles_IsFull());
        } else if (info.item == SAMUS_ITEM_SUPER_MISSILE) {
            DrawAmmoCount(play, ENTRIES[i], SamusMissiles_GetSuperCount(), SamusMissiles_IsSuperFull());
        } else if ((info.item == ITEM_BOMBCHU) || (info.item == ITEM_BEAN) || (info.item == ITEM_STICK)) {
            const s16 ammo = AMMO(info.item);
            const s16 capacity = (info.item == ITEM_BOMBCHU) ? BOMBCHU_CAPACITY
                                 : (info.item == ITEM_BEAN)  ? BEAN_CAPACITY
                                                             : static_cast<s16>(CUR_CAPACITY(UPG_STICKS));
            DrawAmmoCount(play, ENTRIES[i], ammo, ammo == capacity);
        }
    }
}

static void DrawPage(PlayState* play) {
    PauseContext& pauseCtx = play->pauseCtx;
    const bool current = pauseCtx.pageIndex == PAUSE_ITEM;

    Gfx_SetupDL_42Opa(play->state.gfxCtx);
    pauseCtx.cursorColorSet = 0;
    pauseCtx.nameColorSet = 0;

    KeepCursorOnShownEntry();
    if (current) {
        if (AcceptsInput(pauseCtx)) {
            UpdateInput(play);
        }
        UpdateCursorState(pauseCtx);
    }

    std::array<EntryInfo, ENTRIES.size()> infos;
    for (size_t i = 0; i < ENTRIES.size(); i++) {
        infos[i] = InfoOf(ENTRIES[i]);
    }
    DrawBackdrop(play, infos);
    DrawIcons(play, infos);
    DrawAmmo(play, infos);

    const bool equipping = pauseCtx.unk_1E4 == SAMUS_PAUSE_EQUIP_ANIMATING;
    if (!current || ((pauseCtx.cursorSpecialPos != 0) && !equipping)) {
        return;
    }
    const Entry& entry = ENTRIES[sCursor];
    SamusPauseUi_DrawCursor(play, entry.left, entry.top, CELL_SIZE);
    if (pauseCtx.cursorSpecialPos == 0) {
        SamusPauseUi_DrawNamePlate(play, infos[sCursor].name);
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
