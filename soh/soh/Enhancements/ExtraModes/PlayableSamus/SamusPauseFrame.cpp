#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <optional>
#include <string_view>
#include <vector>

#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusPauseUi.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ResourceManagerHelpers.h"
#include "soh/ShipInit.hpp"
#include "soh/frame_interpolation.h"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "variables.h"
extern PlayState* gPlayState;
}

// Samus's pause cube: a glowing wireframe panel replaces each page's background, and the map gets a CRT filter.
// Everything is in page units (240 x 160, y up), the same space the vanilla page textures fill.
static constexpr f32 PAGE_LEFT = -120.0f;
static constexpr f32 PAGE_RIGHT = 120.0f;
static constexpr f32 PAGE_TOP = 80.0f;
static constexpr f32 PAGE_BOTTOM = -80.0f;
static constexpr f32 CHAMFER = 14.0f;
static constexpr f32 TAB_TOP = 79.0f;
static constexpr f32 TAB_BOTTOM = 65.0f;
static constexpr f32 TAB_POINT = 7.0f;
static constexpr f32 TAB_PADDING = 14.0f;
static constexpr s16 TAB_LABEL_TOP = 76;

static constexpr Color_RGBA8 EDGE_COLOR = { 93, 202, 165, 255 };
static constexpr Color_RGBA8 INNER_EDGE_COLOR = { 29, 158, 117, 255 };
static constexpr Color_RGBA8 TAB_FILL_COLOR = { 42, 26, 4, 255 };
static constexpr Color_RGB8 TAB_TEXT_COLOR = { 250, 199, 117 };

namespace {

struct FramePalette {
    Color_RGBA8 panel;
    Color_RGBA8 grid;
    Color_RGBA8 edge;
    Color_RGBA8 innerEdge;
    Color_RGBA8 accent;
    Color_RGBA8 tabFill;
    Color_RGB8 tabText;
};

} // namespace

static constexpr FramePalette FRAME_COLORS = {
    SAMUS_PAUSE_PANEL_COLOR, SAMUS_PAUSE_GRID_COLOR, EDGE_COLOR,     INNER_EDGE_COLOR,
    SAMUS_PAUSE_AMBER_COLOR, TAB_FILL_COLOR,         TAB_TEXT_COLOR,
};
// The game over screens tint the save page's frame red.
static constexpr FramePalette GAME_OVER_FRAME_COLORS = {
    { 26, 6, 8, 255 },     { 58, 12, 16, 255 }, { 232, 84, 76, 255 }, { 170, 34, 40, 255 },
    { 255, 110, 70, 255 }, { 48, 8, 6, 255 },   { 255, 160, 140 },
};

// The CRT filter covers the map page inside the frame.
static constexpr f32 CRT_LEFT = -114.0f;
static constexpr f32 CRT_RIGHT = 114.0f;
static constexpr f32 CRT_TOP = 64.0f;
static constexpr f32 CRT_BOTTOM = -74.0f;
static constexpr f32 SCANLINE_PITCH = 2.0f;
static constexpr Color_RGBA8 SCANLINE_COLOR = { 0, 0, 0, 70 };
static constexpr Color_RGBA8 ROLL_BAR_COLOR = { 200, 242, 226, 16 };
static constexpr f32 ROLL_BAR_HEIGHT = 10.0f;
static constexpr f32 ROLL_BAR_SPEED = 0.75f;
static constexpr s32 NOISE_SIZE = 64;
static constexpr s32 NOISE_FRAMES = 4;
static constexpr s32 NOISE_FRAME_LENGTH = 3;
static constexpr Color_RGBA8 NOISE_COLOR = { 200, 255, 230, 30 };

// Samus's GAME OVER logo replaces vanilla's at its size and place, three 64 x 32 tiles, under the same CRT filter in
// warm colors. The filter only covers the letters.
static constexpr std::array<const char*, 3> GAME_OVER_TEXTURES = {
    "__OTR__textures/samus/gSamusGameOver1Tex",
    "__OTR__textures/samus/gSamusGameOver2Tex",
    "__OTR__textures/samus/gSamusGameOver3Tex",
};
static constexpr s32 GAME_OVER_TILE_WIDTH = 64;
static constexpr s32 GAME_OVER_HEIGHT = 32;
static constexpr Color_RGB8 GAME_OVER_COLOR = { 255, 60, 50 };
static constexpr f32 GAME_OVER_FADE_FRAMES = 30.0f;
static constexpr Color_RGB8 GAME_OVER_ROLL_BAR_COLOR = { 255, 226, 214 };
static constexpr Color_RGB8 GAME_OVER_NOISE_COLOR = { 255, 214, 200 };

[[nodiscard]] static std::array<SamusPausePoint, 8> Octagon(f32 inset) {
    const f32 left = PAGE_LEFT + inset;
    const f32 right = PAGE_RIGHT - inset;
    const f32 top = PAGE_TOP - inset;
    const f32 bottom = PAGE_BOTTOM + inset;
    return { {
        { left + CHAMFER, top },
        { right - CHAMFER, top },
        { right, top - CHAMFER },
        { right, bottom + CHAMFER },
        { right - CHAMFER, bottom },
        { left + CHAMFER, bottom },
        { left, bottom + CHAMFER },
        { left, top - CHAMFER },
    } };
}

// Kaleido states 8 to 0x11 are the game over screens, which share the save page.
[[nodiscard]] static bool IsGameOverPage(const PauseContext& pauseCtx) {
    return (pauseCtx.state >= 8) && (pauseCtx.state <= 0x11);
}

[[nodiscard]] static std::optional<std::string_view> PageTitle(const PauseContext& pauseCtx, const Vtx* vertices) {
    if (vertices == pauseCtx.itemPageVtx) {
        return "Equipment";
    }
    if (vertices == pauseCtx.equipPageVtx) {
        return "Suit status";
    }
    if (vertices == pauseCtx.mapPageVtx) {
        return "Map";
    }
    if ((vertices == pauseCtx.questPageVtx) && !pauseCtx.randoQuestMode) {
        return "Quest status";
    }
    if (vertices == pauseCtx.saveVtx) {
        return IsGameOverPage(pauseCtx) ? "Game over" : "Save";
    }
    return std::nullopt;
}

static void DrawPanel(SamusPauseCanvas& canvas, const FramePalette& colors) {
    const std::array<SamusPausePoint, 8> edge = Octagon(0.0f);
    canvas.Rect(edge[0].x, PAGE_TOP, edge[1].x, PAGE_BOTTOM, colors.panel);
    canvas.Rect(PAGE_LEFT, edge[7].y, edge[0].x, edge[6].y, colors.panel);
    canvas.Rect(edge[1].x, edge[2].y, PAGE_RIGHT, edge[3].y, colors.panel);
    canvas.Triangle(edge[0], edge[7], { edge[0].x, edge[7].y }, colors.panel);
    canvas.Triangle(edge[1], { edge[1].x, edge[2].y }, edge[2], colors.panel);
    canvas.Triangle({ edge[5].x, edge[6].y }, edge[6], edge[5], colors.panel);
    canvas.Triangle({ edge[4].x, edge[3].y }, edge[4], edge[3], colors.panel);

    // Grid lines run right of and below their unit, so they land on whole pixels in the pause preview image.
    for (f32 x = -SAMUS_PAUSE_GRID_STEP * 6; x <= SAMUS_PAUSE_GRID_STEP * 6; x += SAMUS_PAUSE_GRID_STEP) {
        canvas.Rect(x, PAGE_TOP - 8.0f, x + 1.0f, PAGE_BOTTOM + 8.0f, colors.grid);
    }
    for (f32 y = -SAMUS_PAUSE_GRID_STEP * 4; y <= SAMUS_PAUSE_GRID_STEP * 4; y += SAMUS_PAUSE_GRID_STEP) {
        canvas.Rect(PAGE_LEFT + 8.0f, y, PAGE_RIGHT - 8.0f, y - 1.0f, colors.grid);
    }

    const std::array<SamusPausePoint, 8> outer = Octagon(1.0f);
    const std::array<SamusPausePoint, 8> inner = Octagon(5.0f);
    canvas.Outline(outer.data(), outer.size(), 2.0f, colors.edge);
    canvas.Outline(inner.data(), inner.size(), 1.0f, colors.innerEdge);

    canvas.Rect(PAGE_LEFT, 14.0f, PAGE_LEFT + 4.0f, -14.0f, colors.accent);
    canvas.Rect(PAGE_RIGHT - 4.0f, 14.0f, PAGE_RIGHT, -14.0f, colors.accent);
}

static void DrawTitleTab(SamusPauseCanvas& canvas, std::string_view title, const FramePalette& colors) {
    const f32 half = SamusPauseUi_LabelWidth(title) * 0.5f + TAB_PADDING;
    const f32 middle = (TAB_TOP + TAB_BOTTOM) * 0.5f;
    const std::array<SamusPausePoint, 6> tab = { {
        { -half + TAB_POINT, TAB_TOP },
        { half - TAB_POINT, TAB_TOP },
        { half, middle },
        { half - TAB_POINT, TAB_BOTTOM },
        { -half + TAB_POINT, TAB_BOTTOM },
        { -half, middle },
    } };
    canvas.Rect(tab[0].x, TAB_TOP, tab[1].x, TAB_BOTTOM, colors.tabFill);
    canvas.Triangle(tab[0], tab[5], tab[4], colors.tabFill);
    canvas.Triangle(tab[1], tab[3], tab[2], colors.tabFill);
    canvas.Outline(tab.data(), tab.size(), 1.0f, colors.accent);
}

// The vanilla Quest Status slots (left, top, width, height): medallions, songs, stones, the Stone of Agony, the
// Gerudo Card, the Skulltula token and the heart pieces.
static constexpr std::array<std::array<s16, 4>, 25> QUEST_SLOTS = { {
    { 74, 38, 24, 24 },   { 74, 6, 24, 24 },     { 46, -12, 24, 24 },  { 18, 6, 24, 24 },    { 18, 38, 24, 24 },
    { 46, 56, 24, 24 },   { -108, -20, 16, 22 }, { -90, -20, 16, 22 }, { -72, -20, 16, 22 }, { -54, -20, 16, 22 },
    { -36, -20, 16, 22 }, { -18, -20, 16, 22 },  { -108, 2, 16, 22 },  { -90, 2, 16, 22 },   { -72, 2, 16, 22 },
    { -54, 2, 16, 22 },   { -36, 2, 16, 22 },    { -18, 2, 16, 22 },   { 20, -46, 24, 24 },  { 46, -46, 24, 24 },
    { 72, -46, 24, 24 },  { -110, 58, 24, 24 },  { -86, 58, 24, 24 },  { -110, 34, 24, 24 }, { -54, 58, 48, 48 },
} };

static void AddQuestSockets(SamusPauseCanvas& canvas) {
    for (const auto& [left, top, width, height] : QUEST_SLOTS) {
        const SamusPausePoint corners[] = {
            { left + 1.0f, top - 1.0f },
            { left + width - 1.0f, top - 1.0f },
            { left + width - 1.0f, top - height + 1.0f },
            { left + 1.0f, top - height + 1.0f },
        };
        canvas.Outline(corners, 4, 1.0f, SAMUS_PAUSE_SOCKET_COLOR);
    }
}

static void DrawFrame(PlayState* play, std::string_view title, bool questPage, const FramePalette& colors) {
    SamusPauseCanvas canvas(play);
    DrawPanel(canvas, colors);
    DrawTitleTab(canvas, title, colors);
    if (questPage) {
        AddQuestSockets(canvas);
    }
    canvas.Flush();
    SamusPauseUi_DrawLabel(play, title, 0, TAB_LABEL_TOP, colors.tabText.r, colors.tabText.g, colors.tabText.b);

    OPEN_DISPS(play->state.gfxCtx);
    gDPPipeSync(POLY_OPA_DISP++);
    gDPSetCombineMode(POLY_OPA_DISP++, G_CC_MODULATEIA, G_CC_MODULATEIA);
    CLOSE_DISPS(play->state.gfxCtx);
}

// A few frames of static, generated once: the renderer caches textures by address, so they never change after.
[[nodiscard]] static const u8* NoiseFrame(s32 index) {
    alignas(8) static std::array<std::array<u8, NOISE_SIZE * NOISE_SIZE>, NOISE_FRAMES> sNoise;
    static bool sGenerated = false;
    if (!sGenerated) {
        u32 seed = 0x5A3C9E1Du;
        for (auto& frame : sNoise) {
            for (u8& texel : frame) {
                seed = seed * 1664525u + 1013904223u;
                texel = static_cast<u8>(seed >> 24);
            }
        }
        sGenerated = true;
    }
    return sNoise[index].data();
}

static void DrawNoise(PlayState* play) {
    PauseContext& pauseCtx = play->pauseCtx;
    const u32 frame = play->state.frames / NOISE_FRAME_LENGTH;
    const s16 scrollS = static_cast<s16>(((frame * 37u) % NOISE_SIZE) << 5);
    const s16 scrollT = static_cast<s16>(((frame * 23u) % NOISE_SIZE) << 5);
    const s16 width = static_cast<s16>(CRT_RIGHT - CRT_LEFT);
    const s16 height = static_cast<s16>(CRT_TOP - CRT_BOTTOM);

    Vtx* vtx = static_cast<Vtx*>(Graph_Alloc(play->state.gfxCtx, 4 * sizeof(Vtx)));
    for (s32 corner = 0; corner < 4; corner++) {
        const bool right = (corner & 1) != 0;
        const bool bottom = (corner & 2) != 0;
        vtx[corner] = {};
        vtx[corner].v.ob[0] = static_cast<s16>(right ? CRT_RIGHT : CRT_LEFT);
        vtx[corner].v.ob[1] = static_cast<s16>((bottom ? CRT_BOTTOM : CRT_TOP) + pauseCtx.offsetY);
        vtx[corner].v.tc[0] = static_cast<s16>(scrollS + (right ? width << 5 : 0));
        vtx[corner].v.tc[1] = static_cast<s16>(scrollT + (bottom ? height << 5 : 0));
        vtx[corner].v.cn[0] = vtx[corner].v.cn[1] = vtx[corner].v.cn[2] = vtx[corner].v.cn[3] = 255;
    }

    OPEN_DISPS(play->state.gfxCtx);
    gDPPipeSync(POLY_OPA_DISP++);
    gDPSetTextureFilter(POLY_OPA_DISP++, G_TF_POINT);
    gDPSetCombineMode(POLY_OPA_DISP++, G_CC_MODULATEIA_PRIM, G_CC_MODULATEIA_PRIM);
    gDPSetPrimColor(POLY_OPA_DISP++, 0, 0, NOISE_COLOR.r, NOISE_COLOR.g, NOISE_COLOR.b,
                    NOISE_COLOR.a * pauseCtx.alpha / 255);
    gDPLoadTextureBlock(POLY_OPA_DISP++, const_cast<u8*>(NoiseFrame(static_cast<s32>(frame % NOISE_FRAMES))),
                        G_IM_FMT_I, G_IM_SIZ_8b, NOISE_SIZE, NOISE_SIZE, 0, G_TX_NOMIRROR | G_TX_WRAP,
                        G_TX_NOMIRROR | G_TX_WRAP, 6, 6, G_TX_NOLOD, G_TX_NOLOD);
    gSPVertex(POLY_OPA_DISP++, reinterpret_cast<uintptr_t>(vtx), 4, 0);
    gSP1Quadrangle(POLY_OPA_DISP++, 0, 2, 3, 1, 0);
    gDPPipeSync(POLY_OPA_DISP++);
    gDPSetTextureFilter(POLY_OPA_DISP++, G_TF_BILERP);
    CLOSE_DISPS(play->state.gfxCtx);
}

static void DrawCrtFilter(PlayState* play) {
    SamusPauseCanvas canvas(play);
    for (f32 y = CRT_TOP; y > CRT_BOTTOM; y -= SCANLINE_PITCH) {
        canvas.Rect(CRT_LEFT, y, CRT_RIGHT, y - 1.0f, SCANLINE_COLOR);
    }
    const f32 span = CRT_TOP - CRT_BOTTOM + ROLL_BAR_HEIGHT;
    const f32 barTop = CRT_TOP + ROLL_BAR_HEIGHT - fmodf(play->state.frames * ROLL_BAR_SPEED, span);
    canvas.Rect(CRT_LEFT, std::min(barTop, CRT_TOP), CRT_RIGHT, std::max(barTop - ROLL_BAR_HEIGHT, CRT_BOTTOM),
                ROLL_BAR_COLOR);
    canvas.Flush();
    DrawNoise(play);
}

[[nodiscard]] static bool GameOverLogoInstalled() {
    static const bool sInstalled = std::all_of(GAME_OVER_TEXTURES.begin(), GAME_OVER_TEXTURES.end(),
                                               [](const char* path) { return ResourceMgr_FileExists(path) != 0; });
    return sInstalled;
}

// How far the logo has faded in: it starts over whenever it wasn't drawn on the frame before.
[[nodiscard]] static f32 GameOverLogoFade(PlayState* play) {
    static u32 sStartFrame = 0;
    static u32 sLastFrame = 0;
    const u32 frame = play->state.frames;
    if ((frame - sLastFrame) > 1) {
        sStartFrame = frame;
    }
    sLastFrame = frame;
    return std::min(static_cast<f32>(frame - sStartFrame) / GAME_OVER_FADE_FRAMES, 1.0f);
}

// A strip of the tile at (x, y), rows `top` to `bottom`, sampling the tile's own rows so its letters mask it.
static void DrawLogoRows(PlayState* play, s32 x, s32 y, s32 top, s32 bottom) {
    OPEN_DISPS(play->state.gfxCtx);
    gSPTextureRectangle(POLY_OPA_DISP++, x << 2, (y + top) << 2, (x + GAME_OVER_TILE_WIDTH) << 2, (y + bottom) << 2,
                        G_TX_RENDERTILE, 0, top << 5, 1 << 10, 1 << 10);
    CLOSE_DISPS(play->state.gfxCtx);
}

static void DrawGameOverTile(PlayState* play, const char* texture, s32 tile, f32 fade) {
    const s32 x = VREG(87) + tile * GAME_OVER_TILE_WIDTH;
    const s32 y = VREG(88);
    const u32 frame = play->state.frames / NOISE_FRAME_LENGTH;
    const s32 noiseS = static_cast<s32>(((frame * 37u) % NOISE_SIZE) + tile * GAME_OVER_TILE_WIDTH);
    const s32 noiseT = static_cast<s32>((frame * 23u) % NOISE_SIZE);
    const f32 span = GAME_OVER_HEIGHT + ROLL_BAR_HEIGHT;
    const s32 barBottom = static_cast<s32>(fmodf(play->state.frames * ROLL_BAR_SPEED, span));
    const s32 barTop = std::max(barBottom - static_cast<s32>(ROLL_BAR_HEIGHT), 0);

    OPEN_DISPS(play->state.gfxCtx);
    gDPPipeSync(POLY_OPA_DISP++);
    gDPSetCycleType(POLY_OPA_DISP++, G_CYC_1CYCLE);
    gDPSetRenderMode(POLY_OPA_DISP++, G_RM_XLU_SURF, G_RM_XLU_SURF2);
    gDPSetCombineMode(POLY_OPA_DISP++, G_CC_MODULATERGBA_PRIM, G_CC_MODULATERGBA_PRIM);
    gDPSetPrimColor(POLY_OPA_DISP++, 0, 0, GAME_OVER_COLOR.r, GAME_OVER_COLOR.g, GAME_OVER_COLOR.b,
                    static_cast<u8>(255 * fade));
    gDPLoadTextureBlock(POLY_OPA_DISP++, texture, G_IM_FMT_RGBA, G_IM_SIZ_32b, GAME_OVER_TILE_WIDTH, GAME_OVER_HEIGHT,
                        0, G_TX_NOMIRROR | G_TX_CLAMP, G_TX_NOMIRROR | G_TX_CLAMP, G_TX_NOMASK, G_TX_NOMASK, G_TX_NOLOD,
                        G_TX_NOLOD);
    CLOSE_DISPS(play->state.gfxCtx);
    DrawLogoRows(play, x, y, 0, GAME_OVER_HEIGHT);

    // Scanlines and the roll bar take the letters' alpha as their own.
    OPEN_DISPS(play->state.gfxCtx);
    gDPPipeSync(POLY_OPA_DISP++);
    gDPSetCombineLERP(POLY_OPA_DISP++, 0, 0, 0, PRIMITIVE, TEXEL0, 0, PRIMITIVE, 0, 0, 0, 0, PRIMITIVE, TEXEL0, 0,
                      PRIMITIVE, 0);
    gDPSetPrimColor(POLY_OPA_DISP++, 0, 0, SCANLINE_COLOR.r, SCANLINE_COLOR.g, SCANLINE_COLOR.b,
                    static_cast<u8>(SCANLINE_COLOR.a * fade));
    CLOSE_DISPS(play->state.gfxCtx);
    for (s32 row = 1; row < GAME_OVER_HEIGHT; row += static_cast<s32>(SCANLINE_PITCH)) {
        DrawLogoRows(play, x, y, row, row + 1);
    }
    if (barTop < std::min(barBottom, GAME_OVER_HEIGHT)) {
        OPEN_DISPS(play->state.gfxCtx);
        gDPSetPrimColor(POLY_OPA_DISP++, 0, 0, GAME_OVER_ROLL_BAR_COLOR.r, GAME_OVER_ROLL_BAR_COLOR.g,
                        GAME_OVER_ROLL_BAR_COLOR.b, static_cast<u8>(ROLL_BAR_COLOR.a * fade));
        CLOSE_DISPS(play->state.gfxCtx);
        DrawLogoRows(play, x, y, barTop, std::min(barBottom, GAME_OVER_HEIGHT));
    }

    // The static: the noise on the second tile, masked by the letters on the first.
    OPEN_DISPS(play->state.gfxCtx);
    gDPPipeSync(POLY_OPA_DISP++);
    gDPSetCycleType(POLY_OPA_DISP++, G_CYC_2CYCLE);
    gDPSetRenderMode(POLY_OPA_DISP++, G_RM_PASS, G_RM_XLU_SURF2);
    gDPSetCombineLERP(POLY_OPA_DISP++, TEXEL1, 0, PRIMITIVE, 0, TEXEL0, 0, PRIMITIVE, 0, 0, 0, 0, COMBINED, 0, 0, 0,
                      COMBINED);
    gDPSetPrimColor(POLY_OPA_DISP++, 0, 0, GAME_OVER_NOISE_COLOR.r, GAME_OVER_NOISE_COLOR.g, GAME_OVER_NOISE_COLOR.b,
                    static_cast<u8>(NOISE_COLOR.a * fade));
    gDPLoadMultiBlock(POLY_OPA_DISP++, texture, 0, G_TX_RENDERTILE, G_IM_FMT_RGBA, G_IM_SIZ_32b, GAME_OVER_TILE_WIDTH,
                      GAME_OVER_HEIGHT, 0, G_TX_NOMIRROR | G_TX_CLAMP, G_TX_NOMIRROR | G_TX_CLAMP, G_TX_NOMASK,
                      G_TX_NOMASK, G_TX_NOLOD, G_TX_NOLOD);
    gDPLoadMultiBlock(POLY_OPA_DISP++, const_cast<u8*>(NoiseFrame(static_cast<s32>(frame % NOISE_FRAMES))), 256, 1,
                      G_IM_FMT_I, G_IM_SIZ_8b, NOISE_SIZE, NOISE_SIZE, 0, G_TX_NOMIRROR | G_TX_WRAP,
                      G_TX_NOMIRROR | G_TX_WRAP, 6, 6, G_TX_NOLOD, G_TX_NOLOD);
    gDPSetTileSize(POLY_OPA_DISP++, 1, noiseS << 2, noiseT << 2, (noiseS + GAME_OVER_TILE_WIDTH - 1) << 2,
                   (noiseT + GAME_OVER_HEIGHT - 1) << 2);
    CLOSE_DISPS(play->state.gfxCtx);
    DrawLogoRows(play, x, y, 0, GAME_OVER_HEIGHT);

    OPEN_DISPS(play->state.gfxCtx);
    gDPPipeSync(POLY_OPA_DISP++);
    gDPSetCycleType(POLY_OPA_DISP++, G_CYC_1CYCLE);
    CLOSE_DISPS(play->state.gfxCtx);
}

static void DrawGameOverLogo(PlayState* play) {
    const f32 fade = GameOverLogoFade(play);
    OPEN_DISPS(play->state.gfxCtx);
    Gfx_SetupDL_39Opa(play->state.gfxCtx);
    gDPSetTextureFilter(POLY_OPA_DISP++, G_TF_POINT);
    CLOSE_DISPS(play->state.gfxCtx);
    for (s32 tile = 0; tile < static_cast<s32>(GAME_OVER_TEXTURES.size()); tile++) {
        DrawGameOverTile(play, GAME_OVER_TEXTURES[tile], tile, fade);
    }
    OPEN_DISPS(play->state.gfxCtx);
    gDPPipeSync(POLY_OPA_DISP++);
    gDPSetTextureFilter(POLY_OPA_DISP++, G_TF_BILERP);
    CLOSE_DISPS(play->state.gfxCtx);
}

// The info panel under the page, in its own screen-space units: the plate replaces the stone texture behind the
// vanilla item name and button prompts.
static void DrawNamePanel(PlayState* play) {
    static constexpr f32 PANEL_HALF_WIDTH = 72.0f;
    static constexpr f32 PANEL_TOP = -76.0f;
    static constexpr f32 PANEL_HEIGHT = 24.0f;
    const f32 top = play->pauseCtx.infoPanelOffsetY + PANEL_TOP;
    SamusPauseCanvas canvas(play, false);
    SamusPauseUi_AddPlate(canvas, -PANEL_HALF_WIDTH, top, PANEL_HALF_WIDTH, top - PANEL_HEIGHT);
    canvas.Flush();

    OPEN_DISPS(play->state.gfxCtx);
    gDPPipeSync(POLY_OPA_DISP++);
    gDPSetCombineMode(POLY_OPA_DISP++, G_CC_MODULATEIA_PRIM, G_CC_MODULATEIA_PRIM);
    CLOSE_DISPS(play->state.gfxCtx);
}

[[nodiscard]] static bool SamusPauseActive(PlayState* play) {
    return (play != nullptr) && PlayableSamus_UsesSamusSkeleton(GET_PLAYER(play)->skelAnime);
}

static void RegisterSamusPauseFrame() {
    COND_VB_SHOULD(VB_KALEIDO_DRAW_PAGE_SECTIONS, CVAR_PLAYABLE_SAMUS_VALUE, {
        Gfx** gfx = va_arg(args, Gfx**);
        const Vtx* vertices = va_arg(args, Vtx*);
        if (!SamusPauseActive(gPlayState)) {
            return;
        }
        const std::optional<std::string_view> title = PageTitle(gPlayState->pauseCtx, vertices);
        if (!title.has_value()) {
            return;
        }
        // The page sections are written through the returned pointer, so the frame is drawn there too.
        GraphicsContext* gfxCtx = gPlayState->state.gfxCtx;
        gfxCtx->polyOpa.p = *gfx;
        const FramePalette& colors = IsGameOverPage(gPlayState->pauseCtx) ? GAME_OVER_FRAME_COLORS : FRAME_COLORS;
        DrawFrame(gPlayState, *title, vertices == gPlayState->pauseCtx.questPageVtx, colors);
        *gfx = gfxCtx->polyOpa.p;
        *should = false;
    });
    COND_VB_SHOULD(VB_KALEIDO_DRAW_NAME_PANEL, CVAR_PLAYABLE_SAMUS_VALUE, {
        PlayState* play = va_arg(args, PlayState*);
        if (SamusPauseActive(play)) {
            DrawNamePanel(play);
            *should = false;
        }
    });
    COND_VB_SHOULD(VB_KALEIDO_DRAW_GAME_OVER, CVAR_PLAYABLE_SAMUS_VALUE, {
        PlayState* play = va_arg(args, PlayState*);
        if (SamusPauseActive(play) && GameOverLogoInstalled()) {
            DrawGameOverLogo(play);
            *should = false;
        }
    });
    COND_HOOK(OnKaleidoDrawPageContents, CVAR_PLAYABLE_SAMUS_VALUE, [](int16_t pageIndex) {
        if ((pageIndex == PAUSE_MAP) && SamusPauseActive(gPlayState)) {
            DrawCrtFilter(gPlayState);
        }
    });
}

static RegisterShipInitFunc initFunc(RegisterSamusPauseFrame, { CVAR_PLAYABLE_SAMUS_NAME });
