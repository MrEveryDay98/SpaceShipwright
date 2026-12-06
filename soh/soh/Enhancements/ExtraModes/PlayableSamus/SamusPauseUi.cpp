#include <algorithm>
#include <climits>

#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusPauseUi.h"
#include "soh/ShipUtils.h"
#include "soh/cvar_prefixes.h"
#include "soh/frame_interpolation.h"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "variables.h"
void KaleidoScope_MoveCursorToSpecialPos(PlayState* play, u16 specialPos);
void KaleidoScope_DrawQuadTextureRGBA32(GraphicsContext* gfxCtx, void* texture, u16 width, u16 height, u16 point);
}

static constexpr s8 STICK_THRESHOLD = 30;
static constexpr s32 ICON_SIZE = 32;
static constexpr size_t MAX_LABEL_CHARS = 24;

void SamusPauseUi_PlaySfx(u16 sfxId) {
    Audio_PlaySfxGeneral(sfxId, &gSfxDefaultPos, 4, &gSfxDefaultFreqAndVolScale, &gSfxDefaultFreqAndVolScale,
                         &gSfxDefaultReverb);
}

SamusPauseDirections SamusPauseUi_ReadDirections(PlayState* play) {
    const PauseContext& pauseCtx = play->pauseCtx;
    const Input& input = play->state.input[0];
    const bool dpad = CVarGetInteger(CVAR_SETTING("DPadOnPause"), 0) && !CHECK_BTN_ALL(input.cur.button, BTN_CUP);

    return {
        (pauseCtx.stickRelX < -STICK_THRESHOLD) || (dpad && CHECK_BTN_ALL(input.press.button, BTN_DLEFT)),
        (pauseCtx.stickRelX > STICK_THRESHOLD) || (dpad && CHECK_BTN_ALL(input.press.button, BTN_DRIGHT)),
        (pauseCtx.stickRelY > STICK_THRESHOLD) || (dpad && CHECK_BTN_ALL(input.press.button, BTN_DUP)),
        (pauseCtx.stickRelY < -STICK_THRESHOLD) || (dpad && CHECK_BTN_ALL(input.press.button, BTN_DDOWN)),
    };
}

bool SamusPauseUi_UpdatePageArrow(PlayState* play, const SamusPauseDirections& directions) {
    PauseContext& pauseCtx = play->pauseCtx;

    if (pauseCtx.cursorSpecialPos == 0) {
        return false;
    }
    if (((pauseCtx.cursorSpecialPos == PAUSE_CURSOR_PAGE_LEFT) && directions.right) ||
        ((pauseCtx.cursorSpecialPos == PAUSE_CURSOR_PAGE_RIGHT) && directions.left)) {
        pauseCtx.cursorSpecialPos = 0;
        SamusPauseUi_PlaySfx(NA_SE_SY_CURSOR);
    }
    return true;
}

void SamusPauseUi_MoveInGrid(PlayState* play, const SamusPauseDirections& directions, s32 rows, s32 columns,
                             const std::function<bool(s32 row, s32 column)>& occupied, s32& row, s32& column) {
    if (directions.left || directions.right) {
        const s32 step = directions.left ? -1 : 1;
        for (s32 next = column + step; (next >= 0) && (next < columns); next += step) {
            if (occupied(row, next)) {
                column = next;
                SamusPauseUi_PlaySfx(NA_SE_SY_CURSOR);
                return;
            }
        }
        KaleidoScope_MoveCursorToSpecialPos(play, directions.left ? PAUSE_CURSOR_PAGE_LEFT : PAUSE_CURSOR_PAGE_RIGHT);
    } else if (directions.up || directions.down) {
        const s32 step = directions.up ? -1 : 1;
        for (s32 next = row + step; (next >= 0) && (next < rows); next += step) {
            s32 best = -1;
            for (s32 candidate = 0; candidate < columns; candidate++) {
                if (occupied(next, candidate) && ((best < 0) || (ABS(candidate - column) < ABS(best - column)))) {
                    best = candidate;
                }
            }
            if (best >= 0) {
                row = next;
                column = best;
                SamusPauseUi_PlaySfx(NA_SE_SY_CURSOR);
                return;
            }
        }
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

void SamusPauseUi_DrawLabel(PlayState* play, std::string_view text, s16 centerX, s16 top, u8 r, u8 g, u8 b) {
    PauseContext& pauseCtx = play->pauseCtx;
    const size_t length = std::min(text.size(), MAX_LABEL_CHARS);
    if (length == 0) {
        return;
    }

    s32 width = 0;
    for (size_t i = 0; i < length; i++) {
        width += static_cast<s32>(Ship_GetCharFontWidth(static_cast<u8>(text[i]))) / 2;
    }

    Vtx* vtx = static_cast<Vtx*>(Graph_Alloc(play->state.gfxCtx, length * 4 * sizeof(Vtx)));
    s16 x = static_cast<s16>(centerX - width / 2);
    for (size_t i = 0; i < length; i++) {
        SetQuad(&vtx[i * 4], x, static_cast<s16>(top + pauseCtx.offsetY), FONT_CHAR_TEX_WIDTH / 2,
                FONT_CHAR_TEX_HEIGHT / 2, FONT_CHAR_TEX_WIDTH, FONT_CHAR_TEX_HEIGHT, static_cast<u8>(pauseCtx.alpha));
        x = static_cast<s16>(x + Ship_GetCharFontWidth(static_cast<u8>(text[i])) / 2);
    }

    OPEN_DISPS(play->state.gfxCtx);
    gDPPipeSync(POLY_OPA_DISP++);
    gDPSetCombineMode(POLY_OPA_DISP++, G_CC_MODULATEIA_PRIM, G_CC_MODULATEIA_PRIM);
    gDPSetPrimColor(POLY_OPA_DISP++, 0, 0, r, g, b, pauseCtx.alpha);
    for (size_t i = 0; i < length; i++) {
        gSPVertex(POLY_OPA_DISP++, reinterpret_cast<uintptr_t>(&vtx[i * 4]), 4, 0);
        gDPLoadTextureBlock_4b(POLY_OPA_DISP++, Ship_GetCharFontTexture(static_cast<u8>(text[i])), G_IM_FMT_I,
                               FONT_CHAR_TEX_WIDTH, FONT_CHAR_TEX_HEIGHT, 0, G_TX_NOMIRROR | G_TX_CLAMP,
                               G_TX_NOMIRROR | G_TX_CLAMP, G_TX_NOMASK, G_TX_NOMASK, G_TX_NOLOD, G_TX_NOLOD);
        gSP1Quadrangle(POLY_OPA_DISP++, 0, 2, 3, 1, 0);
    }
    CLOSE_DISPS(play->state.gfxCtx);
}

void SamusPauseUi_DrawIcon(PlayState* play, Vtx* vtx, const char* texture, bool greyed) {
    PauseContext& pauseCtx = play->pauseCtx;

    OPEN_DISPS(play->state.gfxCtx);
    gDPPipeSync(POLY_OPA_DISP++);
    gDPSetCombineMode(POLY_OPA_DISP++, G_CC_MODULATEIA_PRIM, G_CC_MODULATEIA_PRIM);
    gDPSetPrimColor(POLY_OPA_DISP++, 0, 0, 255, 255, 255, pauseCtx.alpha);
    gDPSetGrayscaleColor(POLY_OPA_DISP++, 109, 109, 109, 255);
    gSPGrayscale(POLY_OPA_DISP++, greyed);
    gSPVertex(POLY_OPA_DISP++, reinterpret_cast<uintptr_t>(vtx), 4, 0);
    KaleidoScope_DrawQuadTextureRGBA32(play->state.gfxCtx, const_cast<char*>(texture), ICON_SIZE, ICON_SIZE, 0);
    gSPGrayscale(POLY_OPA_DISP++, false);
    CLOSE_DISPS(play->state.gfxCtx);
}
