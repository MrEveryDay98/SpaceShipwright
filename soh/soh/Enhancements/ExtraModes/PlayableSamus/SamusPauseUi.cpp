#include <algorithm>
#include <climits>
#include <cmath>
#include <cstring>

#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusItems.h"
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
static constexpr size_t MAX_LABEL_CHARS = 32;
static constexpr s32 CANVAS_QUADS_PER_LOAD = 8;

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

s16 SamusPauseUi_LabelWidth(std::string_view text) {
    const size_t length = std::min(text.size(), MAX_LABEL_CHARS);
    s32 width = 0;
    for (size_t i = 0; i < length; i++) {
        width += static_cast<s32>(Ship_GetCharFontWidth(static_cast<u8>(text[i]))) / 2;
    }
    return static_cast<s16>(width);
}

void SamusPauseUi_DrawLabel(PlayState* play, std::string_view text, s16 centerX, s16 top, u8 r, u8 g, u8 b) {
    PauseContext& pauseCtx = play->pauseCtx;
    const size_t length = std::min(text.size(), MAX_LABEL_CHARS);
    if (length == 0) {
        return;
    }

    const s32 width = SamusPauseUi_LabelWidth(text);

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

static void DrawTintedIcon(PlayState* play, Vtx* vtx, const char* texture, Color_RGBA8 tint, bool greyed) {
    PauseContext& pauseCtx = play->pauseCtx;

    OPEN_DISPS(play->state.gfxCtx);
    gDPPipeSync(POLY_OPA_DISP++);
    gDPSetCombineMode(POLY_OPA_DISP++, G_CC_MODULATEIA_PRIM, G_CC_MODULATEIA_PRIM);
    gDPSetPrimColor(POLY_OPA_DISP++, 0, 0, tint.r, tint.g, tint.b, pauseCtx.alpha);
    gDPSetGrayscaleColor(POLY_OPA_DISP++, 109, 109, 109, 255);
    gSPGrayscale(POLY_OPA_DISP++, greyed);
    gSPVertex(POLY_OPA_DISP++, reinterpret_cast<uintptr_t>(vtx), 4, 0);
    KaleidoScope_DrawQuadTextureRGBA32(play->state.gfxCtx, const_cast<char*>(texture), ICON_SIZE, ICON_SIZE, 0);
    gSPGrayscale(POLY_OPA_DISP++, false);
    CLOSE_DISPS(play->state.gfxCtx);
}

void SamusPauseUi_DrawIcon(PlayState* play, Vtx* vtx, const char* texture, bool greyed) {
    DrawTintedIcon(play, vtx, texture, { 255, 255, 255, 255 }, greyed);
}

void SamusPauseUi_DrawBeamIcon(PlayState* play, Vtx* vtx, Color_RGBA8 core) {
    const char* ring = SamusItems_Icon(SamusIcon::BeamRing);
    const char* coreTexture = SamusItems_Icon(SamusIcon::BeamCore);
    if ((ring == nullptr) || (coreTexture == nullptr)) {
        return;
    }
    DrawTintedIcon(play, vtx, coreTexture, core, false);
    DrawTintedIcon(play, vtx, ring, { 255, 255, 255, 255 }, false);
}

SamusPauseCanvas::SamusPauseCanvas(PlayState* play, bool pageSpace) : mPlay(play), mPageSpace(pageSpace) {
}

void SamusPauseCanvas::Quad(SamusPausePoint tl, SamusPausePoint tr, SamusPausePoint bl, SamusPausePoint br,
                            Color_RGBA8 color) {
    const f32 cross = (bl.x - tl.x) * (br.y - tl.y) - (bl.y - tl.y) * (br.x - tl.x);
    if (cross < 0.0f) {
        std::swap(tl, tr);
        std::swap(bl, br);
    }
    const PauseContext& pauseCtx = mPlay->pauseCtx;
    const u8 alpha = static_cast<u8>(color.a * pauseCtx.alpha / 255);
    for (const SamusPausePoint& point : { tl, tr, bl, br }) {
        Vtx vtx = {};
        vtx.v.ob[0] = static_cast<s16>(lroundf(point.x));
        vtx.v.ob[1] = static_cast<s16>(lroundf(point.y) + (mPageSpace ? pauseCtx.offsetY : 0));
        vtx.v.cn[0] = color.r;
        vtx.v.cn[1] = color.g;
        vtx.v.cn[2] = color.b;
        vtx.v.cn[3] = alpha;
        mVertices.push_back(vtx);
    }
}

void SamusPauseCanvas::Rect(f32 left, f32 top, f32 right, f32 bottom, Color_RGBA8 color) {
    Quad({ left, top }, { right, top }, { left, bottom }, { right, bottom }, color);
}

void SamusPauseCanvas::Triangle(SamusPausePoint a, SamusPausePoint b, SamusPausePoint c, Color_RGBA8 color) {
    Quad(a, a, b, c, color);
}

void SamusPauseCanvas::Line(SamusPausePoint a, SamusPausePoint b, f32 width, Color_RGBA8 color) {
    const f32 dx = b.x - a.x;
    const f32 dy = b.y - a.y;
    const f32 length = sqrtf(dx * dx + dy * dy);
    if (length <= 0.0f) {
        return;
    }
    const f32 nx = -dy / length * width * 0.5f;
    const f32 ny = dx / length * width * 0.5f;
    Quad({ a.x + nx, a.y + ny }, { b.x + nx, b.y + ny }, { a.x - nx, a.y - ny }, { b.x - nx, b.y - ny }, color);
}

void SamusPauseCanvas::Outline(const SamusPausePoint* points, size_t count, f32 width, Color_RGBA8 color) {
    for (size_t i = 0; i < count; i++) {
        Line(points[i], points[(i + 1) % count], width, color);
    }
}

void SamusPauseCanvas::Ring(SamusPausePoint center, f32 radius, f32 width, s32 segments, Color_RGBA8 color) {
    const f32 outer = radius + width * 0.5f;
    const f32 inner = radius - width * 0.5f;
    for (s32 i = 0; i < segments; i++) {
        const f32 a0 = static_cast<f32>(i) / segments * 2.0f * M_PI;
        const f32 a1 = static_cast<f32>(i + 1) / segments * 2.0f * M_PI;
        Quad({ center.x + cosf(a0) * outer, center.y + sinf(a0) * outer },
             { center.x + cosf(a1) * outer, center.y + sinf(a1) * outer },
             { center.x + cosf(a0) * inner, center.y + sinf(a0) * inner },
             { center.x + cosf(a1) * inner, center.y + sinf(a1) * inner }, color);
    }
}

void SamusPauseCanvas::Flush() {
    if (mVertices.empty()) {
        return;
    }
    Vtx* vertices = static_cast<Vtx*>(Graph_Alloc(mPlay->state.gfxCtx, mVertices.size() * sizeof(Vtx)));
    memcpy(vertices, mVertices.data(), mVertices.size() * sizeof(Vtx));
    const s32 quads = static_cast<s32>(mVertices.size() / 4);

    OPEN_DISPS(mPlay->state.gfxCtx);
    gDPPipeSync(POLY_OPA_DISP++);
    gDPSetCombineMode(POLY_OPA_DISP++, G_CC_SHADE, G_CC_SHADE);
    for (s32 first = 0; first < quads; first += CANVAS_QUADS_PER_LOAD) {
        const s32 count = std::min(CANVAS_QUADS_PER_LOAD, quads - first);
        gSPVertex(POLY_OPA_DISP++, reinterpret_cast<uintptr_t>(&vertices[first * 4]), count * 4, 0);
        for (s32 i = 0; i < count; i++) {
            const s32 v = i * 4;
            gSP2Triangles(POLY_OPA_DISP++, v, v + 2, v + 3, 0, v, v + 3, v + 1, 0);
        }
    }
    gDPPipeSync(POLY_OPA_DISP++);
    gDPSetCombineMode(POLY_OPA_DISP++, G_CC_MODULATEIA, G_CC_MODULATEIA);
    CLOSE_DISPS(mPlay->state.gfxCtx);
    mVertices.clear();
}

Vtx* SamusPauseUi_IconQuad(PlayState* play, f32 left, f32 top, f32 size, s16 texels) {
    PauseContext& pauseCtx = play->pauseCtx;
    Vtx* vtx = static_cast<Vtx*>(Graph_Alloc(play->state.gfxCtx, 4 * sizeof(Vtx)));
    const s16 side = static_cast<s16>(lroundf(size));
    SetQuad(vtx, static_cast<s16>(lroundf(left)), static_cast<s16>(lroundf(top) + pauseCtx.offsetY), side, side, texels,
            texels, static_cast<u8>(pauseCtx.alpha));
    return vtx;
}

Color_RGBA8 SamusPauseUi_SwordPowerColor(SamusSwordPower power) {
    switch (power) {
        case SamusSwordPower::MasterSword:
            return { 255, 130, 20, 255 };
        case SamusSwordPower::BigSword:
            return { 90, 255, 90, 255 };
        default:
            return { 255, 230, 60, 255 };
    }
}

Color_RGBA8 SamusPauseUi_BeamColor(SamusBeamKind beam) {
    switch (beam) {
        case SamusBeamKind::Ice:
            return { 60, 160, 255, 255 };
        case SamusBeamKind::Fire:
            return { 255, 70, 10, 255 };
        case SamusBeamKind::Light:
            return { 255, 230, 120, 255 };
        default:
            return SamusPauseUi_SwordPowerColor(SamusAbilities_GetSwordPower());
    }
}

void SamusPauseUi_AddPlate(SamusPauseCanvas& canvas, f32 left, f32 top, f32 right, f32 bottom) {
    static constexpr Color_RGBA8 PLATE_FILL = { 42, 26, 4, 255 };
    const f32 point = (top - bottom) * 0.5f;
    const f32 middle = (top + bottom) * 0.5f;
    const SamusPausePoint plate[] = {
        { left + point, top },     { right - point, top },   { right, middle },
        { right - point, bottom }, { left + point, bottom }, { left, middle },
    };
    canvas.Rect(plate[0].x, top, plate[1].x, bottom, PLATE_FILL);
    canvas.Triangle(plate[0], plate[5], plate[4], PLATE_FILL);
    canvas.Triangle(plate[1], plate[3], plate[2], PLATE_FILL);
    canvas.Outline(plate, 6, 1.0f, SAMUS_PAUSE_AMBER_COLOR);
}

void SamusPauseUi_DrawNamePlate(PlayState* play, std::string_view text) {
    static constexpr f32 PLATE_TOP = -60.0f;
    static constexpr f32 PLATE_BOTTOM = -71.0f;
    static constexpr f32 PLATE_PADDING = 10.0f;
    static constexpr s16 PLATE_LABEL_TOP = -61;
    if (text.empty()) {
        return;
    }
    const f32 half = SamusPauseUi_LabelWidth(text) * 0.5f + PLATE_PADDING;
    SamusPauseCanvas canvas(play);
    SamusPauseUi_AddPlate(canvas, -half, PLATE_TOP, half, PLATE_BOTTOM);
    canvas.Flush();
    SamusPauseUi_DrawLabel(play, text, 0, PLATE_LABEL_TOP, 250, 199, 117);
}

void SamusPauseUi_AddSquare(SamusPauseCanvas& canvas, f32 left, f32 top, f32 size, f32 width, Color_RGBA8 color) {
    const SamusPausePoint corners[] = {
        { left, top }, { left + size, top }, { left + size, top - size }, { left, top - size }
    };
    canvas.Outline(corners, 4, width, color);
}

void SamusPauseUi_DrawCursor(PlayState* play, f32 left, f32 top, f32 size) {
    const f32 pulse = 0.5f + 0.5f * sinf(static_cast<f32>(play->state.frames) * 0.25f);
    const Color_RGBA8 color = { 239, 159, 39, static_cast<u8>(170 + 85 * pulse) };
    const f32 right = left + size + 2.0f;
    const f32 bottom = top - size - 2.0f;
    const f32 arm = size * 0.3f;
    left -= 2.0f;
    top += 2.0f;
    SamusPauseCanvas canvas(play);
    for (const f32 x : { left, right }) {
        for (const f32 y : { top, bottom }) {
            const f32 sx = (x == left) ? 1.0f : -1.0f;
            const f32 sy = (y == top) ? -1.0f : 1.0f;
            canvas.Line({ x, y }, { x + sx * arm, y }, 2.0f, color);
            canvas.Line({ x, y }, { x, y + sy * arm }, 2.0f, color);
        }
    }
    canvas.Flush();
}

void SamusPauseUi_MoveCursor(PlayState* play, const SamusPauseDirections& directions, size_t count,
                             const std::function<std::optional<SamusPausePoint>(size_t)>& selectableCenter,
                             size_t& cursor) {
    const std::optional<SamusPausePoint> from = selectableCenter(cursor);
    const bool horizontal = directions.left || directions.right;
    if (!from.has_value() || (!horizontal && !directions.up && !directions.down)) {
        return;
    }

    std::optional<size_t> best;
    f32 bestScore = 0.0f;
    for (size_t i = 0; i < count; i++) {
        const std::optional<SamusPausePoint> to = (i == cursor) ? std::nullopt : selectableCenter(i);
        if (!to.has_value()) {
            continue;
        }
        const f32 dx = to->x - from->x;
        const f32 dy = to->y - from->y;
        const f32 along = directions.right ? dx : directions.left ? -dx : directions.up ? dy : -dy;
        if (along <= 1.0f) {
            continue;
        }
        const f32 score = along + 2.0f * fabsf(horizontal ? dy : dx);
        if (!best.has_value() || (score < bestScore)) {
            best = i;
            bestScore = score;
        }
    }

    if (best.has_value()) {
        cursor = *best;
        SamusPauseUi_PlaySfx(NA_SE_SY_CURSOR);
    } else if (horizontal) {
        KaleidoScope_MoveCursorToSpecialPos(play, directions.left ? PAUSE_CURSOR_PAGE_LEFT : PAUSE_CURSOR_PAGE_RIGHT);
    }
}
