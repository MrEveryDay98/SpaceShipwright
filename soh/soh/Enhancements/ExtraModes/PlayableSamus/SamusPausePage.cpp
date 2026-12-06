#include <algorithm>
#include <array>
#include <climits>
#include <optional>
#include <string_view>

#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusAbilities.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ShipInit.hpp"
#include "soh/frame_interpolation.h"
#include "soh/ShipUtils.h"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "variables.h"
#include "textures/icon_item_static/icon_item_static.h"
extern PlayState* gPlayState;
void KaleidoScope_MoveCursorToSpecialPos(PlayState* play, u16 specialPos);
void KaleidoScope_SetCursorVtx(PauseContext* pauseCtx, u16 index, Vtx* vtx);
void KaleidoScope_DrawCursor(PlayState* play, u16 pageIndex);
void KaleidoScope_DrawQuadTextureRGBA32(GraphicsContext* gfxCtx, void* texture, u16 width, u16 height, u16 point);
}

// C-Up on the Equipment page swaps its contents for Samus's abilities, in the Equipment page's slot squares.
static constexpr u16 PAUSE_STATE_MAIN = 6;
static constexpr u16 PAUSE_STATE_SETUP = 3;
static constexpr s8 STICK_THRESHOLD = 30;
static constexpr s32 EQUIP_COLUMNS = 4;
static constexpr s32 ICON_SIZE = 32;
// The empty frame where the Equipment page shows Link; in page units, y up.
static constexpr s16 LABEL_CENTER_X = -36;
static constexpr s16 LABEL_TOP_Y = 18;
static constexpr s16 LABEL_LINE_HEIGHT = 12;
static constexpr s16 MAX_LABEL_CHARS = 16;

struct AbilitySlot {
    SamusAbility ability;
    s32 row;
    s32 column;
    const char* icon;
    std::string_view name;
};

// Stand-in vanilla icons. Rows: weapons, morph ball, movement.
static const std::array<AbilitySlot, static_cast<size_t>(SamusAbility::Count)> sSlots = { {
    { SamusAbility::ChargeBeam, 0, 1, gItemIconArrowLightTex, "Charge Beam" },
    { SamusAbility::Missiles, 0, 2, gItemIconArrowFireTex, "Missiles" },
    { SamusAbility::GrappleBeam, 0, 3, gItemIconHookshotTex, "Grapple Beam" },
    { SamusAbility::MorphBall, 1, 1, gItemIconDekuNutTex, "Morph Ball" },
    { SamusAbility::Bombs, 1, 2, gItemIconBombTex, "Bombs" },
    { SamusAbility::SpaceJump, 2, 1, gItemIconBootsHoverTex, "Space Jump" },
    { SamusAbility::ScrewAttack, 2, 2, gItemIconFaroresWindTex, "Screw Attack" },
    { SamusAbility::SpeedBooster, 2, 3, gItemIconMaskBunnyHoodTex, "Speed Booster" },
} };

static bool sShown = false;
static size_t sCursor = 0;

[[nodiscard]] static u16 SlotVtxIndex(const AbilitySlot& slot) {
    return static_cast<u16>((slot.row * EQUIP_COLUMNS + slot.column) * 4);
}

static void PlayMenuSfx(u16 sfxId) {
    Audio_PlaySfxGeneral(sfxId, &gSfxDefaultPos, 4, &gSfxDefaultFreqAndVolScale, &gSfxDefaultFreqAndVolScale,
                         &gSfxDefaultReverb);
}

[[nodiscard]] static bool AcceptsInput(const PauseContext& pauseCtx) {
    return (pauseCtx.state == PAUSE_STATE_MAIN) && (pauseCtx.unk_1E4 == 0) && (pauseCtx.pageIndex == PAUSE_EQUIP);
}

// The nearest owned slot in the given row, or the current one if the row has none.
[[nodiscard]] static size_t SlotInRow(s32 row, s32 column) {
    size_t best = sCursor;
    s32 bestDistance = INT32_MAX;
    for (size_t i = 0; i < sSlots.size(); i++) {
        const s32 distance = ABS(sSlots[i].column - column);
        if ((sSlots[i].row == row) && SamusAbilities_Owns(sSlots[i].ability) && (distance < bestDistance)) {
            best = i;
            bestDistance = distance;
        }
    }
    return best;
}

// The next owned slot along the row, or none at the row's end.
[[nodiscard]] static std::optional<size_t> SlotAlongRow(s32 step) {
    const AbilitySlot& current = sSlots[sCursor];
    std::optional<size_t> best;
    for (size_t i = 0; i < sSlots.size(); i++) {
        const s32 offset = (sSlots[i].column - current.column) * step;
        if ((sSlots[i].row == current.row) && SamusAbilities_Owns(sSlots[i].ability) && (offset > 0) &&
            (!best.has_value() || (offset < (sSlots[*best].column - current.column) * step))) {
            best = i;
        }
    }
    return best;
}

static void MoveCursor(size_t slot) {
    if (slot != sCursor) {
        sCursor = slot;
        PlayMenuSfx(NA_SE_SY_CURSOR);
    }
}

static void UpdateCursor(PlayState* play) {
    PauseContext& pauseCtx = play->pauseCtx;
    const Input& input = play->state.input[0];
    const bool dpad = CVarGetInteger(CVAR_SETTING("DPadOnPause"), 0) && !CHECK_BTN_ALL(input.cur.button, BTN_CUP);
    const bool left = (pauseCtx.stickRelX < -STICK_THRESHOLD) || (dpad && CHECK_BTN_ALL(input.press.button, BTN_DLEFT));
    const bool right =
        (pauseCtx.stickRelX > STICK_THRESHOLD) || (dpad && CHECK_BTN_ALL(input.press.button, BTN_DRIGHT));
    const bool up = (pauseCtx.stickRelY > STICK_THRESHOLD) || (dpad && CHECK_BTN_ALL(input.press.button, BTN_DUP));
    const bool down = (pauseCtx.stickRelY < -STICK_THRESHOLD) || (dpad && CHECK_BTN_ALL(input.press.button, BTN_DDOWN));

    if (pauseCtx.cursorSpecialPos == PAUSE_CURSOR_PAGE_LEFT) {
        if (right) {
            pauseCtx.cursorSpecialPos = 0;
            PlayMenuSfx(NA_SE_SY_CURSOR);
        }
        return;
    }
    if (pauseCtx.cursorSpecialPos == PAUSE_CURSOR_PAGE_RIGHT) {
        if (left) {
            pauseCtx.cursorSpecialPos = 0;
            PlayMenuSfx(NA_SE_SY_CURSOR);
        }
        return;
    }

    const AbilitySlot& current = sSlots[sCursor];
    if (left || right) {
        const std::optional<size_t> next = SlotAlongRow(left ? -1 : 1);
        if (next.has_value()) {
            MoveCursor(*next);
        } else {
            KaleidoScope_MoveCursorToSpecialPos(play, left ? PAUSE_CURSOR_PAGE_LEFT : PAUSE_CURSOR_PAGE_RIGHT);
        }
    } else if (up || down) {
        const s32 rows = sSlots.back().row + 1;
        for (s32 row = current.row + (up ? -1 : 1); (row >= 0) && (row < rows); row += up ? -1 : 1) {
            const size_t slot = SlotInRow(row, current.column);
            if (slot != sCursor) {
                MoveCursor(slot);
                break;
            }
        }
    } else if (CHECK_BTN_ALL(input.press.button, BTN_A) && SamusAbilities_Owns(current.ability)) {
        SamusAbilities_ToggleOn(current.ability);
        PlayMenuSfx(SamusAbilities_IsOn(current.ability) ? NA_SE_SY_DECIDE : NA_SE_SY_CANCEL);
    }
}

static void SetQuad(Vtx* vtx, s16 x, s16 top, s16 width, s16 height, s16 texWidth, s16 texHeight, u8 alpha) {
    const s16 xs[4] = { x, static_cast<s16>(x + width), x, static_cast<s16>(x + width) };
    const s16 ys[4] = { top, top, static_cast<s16>(top - height), static_cast<s16>(top - height) };
    const s16 us[4] = { 0, static_cast<s16>(texWidth << 5), 0, static_cast<s16>(texWidth << 5) };
    const s16 vs[4] = { 0, 0, static_cast<s16>(texHeight << 5), static_cast<s16>(texHeight << 5) };
    for (s32 i = 0; i < 4; i++) {
        vtx[i].v.ob[0] = xs[i];
        vtx[i].v.ob[1] = ys[i];
        vtx[i].v.ob[2] = 0;
        vtx[i].v.flag = 0;
        vtx[i].v.tc[0] = us[i];
        vtx[i].v.tc[1] = vs[i];
        vtx[i].v.cn[0] = vtx[i].v.cn[1] = vtx[i].v.cn[2] = 255;
        vtx[i].v.cn[3] = alpha;
    }
}

// Half-size font characters, centered on the label frame.
static void DrawLabel(PlayState* play, std::string_view text, s16 top, u8 r, u8 g, u8 b) {
    PauseContext& pauseCtx = play->pauseCtx;
    const size_t length = std::min<size_t>(text.size(), MAX_LABEL_CHARS);
    if (length == 0) {
        return;
    }

    s32 width = 0;
    for (size_t i = 0; i < length; i++) {
        width += static_cast<s32>(Ship_GetCharFontWidth(static_cast<u8>(text[i]))) / 2;
    }

    Vtx* vtx = static_cast<Vtx*>(Graph_Alloc(play->state.gfxCtx, length * 4 * sizeof(Vtx)));
    s16 x = static_cast<s16>(LABEL_CENTER_X - width / 2);
    for (size_t i = 0; i < length; i++) {
        SetQuad(&vtx[i * 4], x, static_cast<s16>(top + pauseCtx.offsetY), FONT_CHAR_TEX_WIDTH / 2,
                FONT_CHAR_TEX_HEIGHT / 2, FONT_CHAR_TEX_WIDTH, FONT_CHAR_TEX_HEIGHT, static_cast<u8>(pauseCtx.alpha));
        x = static_cast<s16>(x + Ship_GetCharFontWidth(static_cast<u8>(text[i])) / 2);
    }

    OPEN_DISPS(play->state.gfxCtx);
    gDPPipeSync(POLY_OPA_DISP++);
    gDPSetPrimColor(POLY_OPA_DISP++, 0, 0, r, g, b, pauseCtx.alpha);
    gSPVertex(POLY_OPA_DISP++, reinterpret_cast<uintptr_t>(vtx), static_cast<s32>(length * 4), 0);
    for (size_t i = 0; i < length; i++) {
        const s32 v = static_cast<s32>(i * 4);
        gDPLoadTextureBlock_4b(POLY_OPA_DISP++, Ship_GetCharFontTexture(static_cast<u8>(text[i])), G_IM_FMT_I,
                               FONT_CHAR_TEX_WIDTH, FONT_CHAR_TEX_HEIGHT, 0, G_TX_NOMIRROR | G_TX_CLAMP,
                               G_TX_NOMIRROR | G_TX_CLAMP, G_TX_NOMASK, G_TX_NOMASK, G_TX_NOLOD, G_TX_NOLOD);
        gSP1Quadrangle(POLY_OPA_DISP++, v, v + 2, v + 3, v + 1, 0);
    }
    CLOSE_DISPS(play->state.gfxCtx);
}

static void DrawIcons(PlayState* play) {
    PauseContext& pauseCtx = play->pauseCtx;

    OPEN_DISPS(play->state.gfxCtx);
    gDPPipeSync(POLY_OPA_DISP++);
    gDPSetCombineMode(POLY_OPA_DISP++, G_CC_MODULATEIA_PRIM, G_CC_MODULATEIA_PRIM);
    gDPSetPrimColor(POLY_OPA_DISP++, 0, 0, 255, 255, 255, pauseCtx.alpha);
    gDPSetGrayscaleColor(POLY_OPA_DISP++, 109, 109, 109, 255);
    for (const AbilitySlot& slot : sSlots) {
        if (!SamusAbilities_Owns(slot.ability)) {
            continue;
        }
        const bool on = SamusAbilities_IsOn(slot.ability);
        gSPGrayscale(POLY_OPA_DISP++, !on);
        gSPVertex(POLY_OPA_DISP++, reinterpret_cast<uintptr_t>(&pauseCtx.equipVtx[SlotVtxIndex(slot)]), 4, 0);
        KaleidoScope_DrawQuadTextureRGBA32(play->state.gfxCtx, const_cast<char*>(slot.icon), ICON_SIZE, ICON_SIZE, 0);
    }
    gSPGrayscale(POLY_OPA_DISP++, false);
    CLOSE_DISPS(play->state.gfxCtx);
}

static void DrawPage(PlayState* play) {
    PauseContext& pauseCtx = play->pauseCtx;
    const bool current = pauseCtx.pageIndex == PAUSE_EQUIP;

    if (current && AcceptsInput(pauseCtx)) {
        UpdateCursor(play);
    }

    DrawIcons(play);

    const AbilitySlot& selected = sSlots[sCursor];
    DrawLabel(play, "Samus", static_cast<s16>(LABEL_TOP_Y + LABEL_LINE_HEIGHT * 2), 255, 200, 0);
    if (current && (pauseCtx.cursorSpecialPos == 0) && SamusAbilities_Owns(selected.ability)) {
        const bool on = SamusAbilities_IsOn(selected.ability);
        DrawLabel(play, selected.name, LABEL_TOP_Y, 255, 255, 255);
        DrawLabel(play, on ? "On" : "Off", static_cast<s16>(LABEL_TOP_Y - LABEL_LINE_HEIGHT), on ? 120 : 160,
                  on ? 255 : 160, on ? 120 : 160);

        pauseCtx.cursorColorSet = 0;
        KaleidoScope_SetCursorVtx(&pauseCtx, SlotVtxIndex(selected), pauseCtx.equipVtx);
        KaleidoScope_DrawCursor(play, PAUSE_EQUIP);
    }
}

static void UpdatePauseToggle() {
    PauseContext& pauseCtx = gPlayState->pauseCtx;
    if (pauseCtx.state == PAUSE_STATE_SETUP) {
        sShown = false;
        return;
    }

    if (AcceptsInput(pauseCtx) && CHECK_BTN_ALL(gPlayState->state.input[0].press.button, BTN_CUP)) {
        sShown = !sShown;
        PlayMenuSfx(NA_SE_SY_DECIDE);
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
