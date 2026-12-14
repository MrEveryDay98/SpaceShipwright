#include <algorithm>
#include <cmath>
#include <vector>

#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusScreenMelt.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ShipInit.hpp"
#include "soh/frame_interpolation.h"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "variables.h"
#include "soh/framebuffer_effects.h"
extern PlayState* gPlayState;
uint32_t OTRGetGameRenderWidth();
uint32_t OTRGetGameRenderHeight();
int gfx_create_framebuffer(uint32_t width, uint32_t height, uint32_t native_width, uint32_t native_height,
                           uint8_t resize, bool forceFixedAspect);
}

// The melt is laid out in the captured frame's own pixels: 2-pixel columns that fall in whole pixels. Its pace is
// counted in N64 screen lines, so it takes as long at any resolution.
static constexpr s32 MELT_COLUMN_PX = 2;
static constexpr f32 MELT_LINES = SCREEN_HEIGHT;
static constexpr s32 MELT_DELAY_BLOCK_COLUMNS = 8;
static constexpr f32 MELT_MAX_DELAY = 8.0f;
static constexpr f32 MELT_COLUMN_JITTER = 1.5f;
static constexpr f32 MELT_ACCEL = 0.2f;
static constexpr f32 MELT_MAX_SPEED = 6.0f;
static constexpr f32 MELT_TINT_START = 0.4f;
static constexpr f32 MELT_TINT_RATE = 1.5f;
static constexpr s32 MELT_EDGE_PX = 2;
static constexpr s32 RAIN_GROUP_COLUMNS = 2;
static constexpr s32 RAIN_BIT_PX = 4;
static constexpr f32 RAIN_LENGTH = 0.08f;
static constexpr u8 RAIN_ALPHA = 210;
static constexpr u32 RAIN_DENSITY_PERCENT = 55;
static constexpr u32 RAIN_BRIGHT_ONE_IN = 8;
static constexpr s32 SCANLINE_PERIOD_PX = 3;
static constexpr u8 SCANLINE_ALPHA = 90;
static constexpr s32 DATA_SPARKS = 8;
static constexpr s32 DATA_SPARK_MAX_PX = 12;
static constexpr u8 DATA_SPARK_ALPHA = 170;
// Before it melts, the frozen frame glitches: horizontal slices jump sideways in the tint, with tear lines across it.
static constexpr s16 GLITCH_FRAMES = 10;
static constexpr s32 GLITCH_BANDS = 6;
static constexpr f32 GLITCH_BAND_MAX_HEIGHT = 0.05f;
static constexpr f32 GLITCH_BAND_MAX_SHIFT = 0.05f;
static constexpr u8 GLITCH_TINT_LERP = 180;
static constexpr s32 GLITCH_TEARS = 3;
static constexpr s32 GLITCH_TEAR_PX = 2;
static constexpr s16 CAPTURE_WAIT_FRAMES = 3;
// Rectangles and the scissor are given in 10.2 units of the target's size, which the scissor holds only up to 1023.
static constexpr s32 MAX_TARGET_UNITS = 1023;

// A framebuffer to draw the melt in, sized in units that land on whole or half pixels of the game's frame.
struct MeltTarget {
    s32 fb;
    s32 width;
    s32 height;
};

namespace {

struct Melt {
    SamusMeltStage stage = SamusMeltStage::None;
    SamusMeltColors colors = SAMUS_MELT_GREEN;
    bool coverPauseBackground = false;
    u8 captured = false;
    s16 timer = 0;
    u32 frame = 0;
    std::vector<f32> drop;
};

} // namespace

static Melt sMelt;
static s32 sMeltFrameBuffer = -1;
static std::vector<MeltTarget> sMeltTargets;

[[nodiscard]] static u32 Hash(u32 a, u32 b, u32 c) {
    u32 h = (a * 0x9E3779B1u) ^ ((b + 0x7F4A7C15u) * 0x85EBCA77u) ^ ((c + 0x165667B1u) * 0xC2B2AE3Du);
    h ^= h >> 15;
    h *= 0x2C1B3C6Du;
    h ^= h >> 12;
    return h;
}

[[nodiscard]] static f32 HashUnit(u32 a, u32 b, u32 c) {
    return static_cast<f32>(Hash(a, b, c) & 0xFFFF) / 65535.0f;
}

[[nodiscard]] static const MeltTarget& GetMeltTarget(s32 renderWidth, s32 renderHeight) {
    s32 step = 1;
    while ((renderWidth / step > MAX_TARGET_UNITS) || (renderHeight / step > MAX_TARGET_UNITS)) {
        step *= 2;
    }
    const s32 width = std::max((renderWidth / step) & ~1, 2);
    const s32 height = std::max((renderHeight / step) & ~1, 2);
    for (const MeltTarget& target : sMeltTargets) {
        if ((target.width == width) && (target.height == height)) {
            return target;
        }
    }
    // Resized with the game's frame, at a fixed aspect, so its units stay a fixed number of pixels.
    sMeltTargets.push_back({ gfx_create_framebuffer(width, height, width, height, true, true), width, height });
    return sMeltTargets.back();
}

// Pixel positions in the captured frame, as 10.2 units of the target.
struct MeltCanvas {
    const MeltTarget& target;
    s32 width;
    s32 height;

    [[nodiscard]] s32 X(s32 px) const {
        return static_cast<s32>(lroundf(4.0f * px * target.width / width));
    }
    [[nodiscard]] s32 Y(s32 py) const {
        return static_cast<s32>(lroundf(4.0f * py * target.height / height));
    }
};

static Gfx* SolidRect(Gfx* gfx, const MeltCanvas& canvas, s32 x0, s32 y0, s32 x1, s32 y1, Color_RGBA8 color) {
    x0 = std::max(x0, 0);
    y0 = std::max(y0, 0);
    x1 = std::min(x1, canvas.width);
    y1 = std::min(y1, canvas.height);
    if ((x1 <= x0) || (y1 <= y0)) {
        return gfx;
    }
    gDPSetPrimColor(gfx++, 0, 0, color.r, color.g, color.b, color.a);
    gSPTextureRectangle(gfx++, canvas.X(x0), canvas.Y(y0), canvas.X(x1), canvas.Y(y1), G_TX_RENDERTILE, 0, 0, 0, 0);
    return gfx;
}

// Part of the captured frame, from (sx, sy), drawn at (x0, y0) to (x1, y1), turned toward the tint by `tintLerp`.
static Gfx* FrameRect(Gfx* gfx, const MeltCanvas& canvas, s32 x0, s32 y0, s32 x1, s32 y1, s32 sx, s32 sy, u8 tintLerp) {
    const s32 clipLeft = std::max(-x0, 0);
    const s32 clipRight = std::max(x1 - canvas.width, 0);
    x0 += clipLeft;
    sx += clipLeft;
    x1 -= clipRight;
    y1 = std::min(y1, canvas.height);
    if ((x1 <= x0) || (y1 <= y0)) {
        return gfx;
    }
    gDPSetGrayscaleColor(gfx++, sMelt.colors.tint.r, sMelt.colors.tint.g, sMelt.colors.tint.b, tintLerp);
    gDPImageRectangle(gfx++, canvas.X(x0), canvas.Y(y0), sx, sy, canvas.X(x1), canvas.Y(y1), sx + (x1 - x0),
                      sy + (y1 - y0), G_TX_RENDERTILE, canvas.width, canvas.height);
    return gfx;
}

static Gfx* SetupFrameRects(Gfx* gfx) {
    gDPSetOtherMode(gfx++,
                    G_AD_DISABLE | G_CD_DISABLE | G_CK_NONE | G_TC_FILT | G_TF_POINT | G_TT_NONE | G_TL_TILE |
                        G_TD_CLAMP | G_TP_NONE | G_CYC_1CYCLE | G_PM_NPRIMITIVE,
                    G_AC_NONE | G_ZS_PRIM | G_RM_OPA_SURF | G_RM_OPA_SURF2);
    gDPSetEnvColor(gfx++, 255, 255, 255, 255);
    gDPSetCombineLERP(gfx++, TEXEL0, 0, ENVIRONMENT, 0, 0, 0, 0, ENVIRONMENT, TEXEL0, 0, ENVIRONMENT, 0, 0, 0, 0,
                      ENVIRONMENT);
    gDPSetTextureImageFB(gfx++, 0, 0, 0, sMeltFrameBuffer);
    gSPGrayscale(gfx++, true);
    return gfx;
}

static Gfx* SetupSolidRects(Gfx* gfx) {
    gSPGrayscale(gfx++, false);
    gfx = Gfx_SetupDL_57(gfx);
    gDPSetRenderMode(gfx++, G_RM_XLU_SURF, G_RM_XLU_SURF2);
    gDPSetAlphaDither(gfx++, G_AD_DISABLE);
    gDPSetColorDither(gfx++, G_CD_DISABLE);
    return gfx;
}

// The frozen frame with slices of it jumping sideways, and bright tear lines.
static Gfx* DrawGlitch(Gfx* gfx, const MeltCanvas& canvas) {
    gfx = SetupFrameRects(gfx);
    gfx = FrameRect(gfx, canvas, 0, 0, canvas.width, canvas.height, 0, 0, 0);
    for (s32 i = 0; i < GLITCH_BANDS; i++) {
        const s32 y = static_cast<s32>(HashUnit(sMelt.frame, i, 1) * canvas.height);
        const s32 h = 1 + static_cast<s32>(HashUnit(sMelt.frame, i, 2) * GLITCH_BAND_MAX_HEIGHT * canvas.height);
        const s32 shift =
            static_cast<s32>((HashUnit(sMelt.frame, i, 3) * 2.0f - 1.0f) * GLITCH_BAND_MAX_SHIFT * canvas.width);
        gfx = FrameRect(gfx, canvas, shift, y, canvas.width + shift, y + h, 0, y, GLITCH_TINT_LERP);
    }
    gfx = SetupSolidRects(gfx);
    for (s32 i = 0; i < GLITCH_TEARS; i++) {
        const s32 y = static_cast<s32>(HashUnit(sMelt.frame, i, 4) * canvas.height);
        gfx = SolidRect(gfx, canvas, 0, y, canvas.width, y + GLITCH_TEAR_PX,
                        { sMelt.colors.edge.r, sMelt.colors.edge.g, sMelt.colors.edge.b, 200 });
    }
    return gfx;
}

[[nodiscard]] static s32 ColumnDrop(const MeltCanvas& canvas, s32 column) {
    const s32 columns = (canvas.width + MELT_COLUMN_PX - 1) / MELT_COLUMN_PX;
    const size_t index =
        std::min(static_cast<size_t>(column) * sMelt.drop.size() / std::max(columns, 1), sMelt.drop.size() - 1);
    return static_cast<s32>(std::max(sMelt.drop[index], 0.0f) * canvas.height / MELT_LINES);
}

// Columns of the frozen frame fall and take on the tint; data streams off their bright top edges, over CRT scanlines.
static Gfx* DrawMeltingFrame(Gfx* gfx, const MeltCanvas& canvas) {
    const s32 columns = (canvas.width + MELT_COLUMN_PX - 1) / MELT_COLUMN_PX;
    gfx = SetupFrameRects(gfx);
    for (s32 c = 0; c < columns; c++) {
        const s32 drop = ColumnDrop(canvas, c);
        if (drop >= canvas.height) {
            continue;
        }
        const f32 tint = (drop > 0) ? std::min(MELT_TINT_START + MELT_TINT_RATE * drop / canvas.height, 1.0f) : 0.0f;
        const s32 x = c * MELT_COLUMN_PX;
        gfx = FrameRect(gfx, canvas, x, drop, x + MELT_COLUMN_PX, canvas.height, x, 0, static_cast<u8>(255 * tint));
    }

    gfx = SetupSolidRects(gfx);
    for (s32 y = 0; y < canvas.height; y += SCANLINE_PERIOD_PX) {
        gfx = SolidRect(gfx, canvas, 0, y, canvas.width, y + 1, { 0, 0, 0, SCANLINE_ALPHA });
    }

    const s32 rainLength = static_cast<s32>(RAIN_LENGTH * canvas.height);
    const s32 groupPx = RAIN_GROUP_COLUMNS * MELT_COLUMN_PX;
    for (s32 g = 0; g * RAIN_GROUP_COLUMNS < columns; g++) {
        const s32 drop = ColumnDrop(canvas, g * RAIN_GROUP_COLUMNS);
        if ((drop <= 0) || (drop >= canvas.height)) {
            continue;
        }
        const s32 length = std::min(drop, rainLength);
        for (s32 j = 0; j * RAIN_BIT_PX < length; j++) {
            const u32 bit = Hash(g, j + sMelt.frame, 5);
            if ((bit % 100) >= RAIN_DENSITY_PERCENT) {
                continue;
            }
            const u8 alpha = static_cast<u8>(RAIN_ALPHA * (1.0f - static_cast<f32>(j * RAIN_BIT_PX) / length));
            const Color_RGB8 color = ((bit / 100) % RAIN_BRIGHT_ONE_IN == 0) ? sMelt.colors.edge : sMelt.colors.tint;
            const s32 bottom = drop - MELT_EDGE_PX - j * RAIN_BIT_PX;
            gfx = SolidRect(gfx, canvas, g * groupPx, bottom - RAIN_BIT_PX + 1, (g + 1) * groupPx - 1, bottom,
                            { color.r, color.g, color.b, alpha });
        }
    }

    for (s32 c = 0; c < columns; c++) {
        const s32 drop = ColumnDrop(canvas, c);
        if ((drop > 0) && (drop < canvas.height)) {
            gfx = SolidRect(gfx, canvas, c * MELT_COLUMN_PX, drop - MELT_EDGE_PX, (c + 1) * MELT_COLUMN_PX, drop,
                            { sMelt.colors.edge.r, sMelt.colors.edge.g, sMelt.colors.edge.b, 255 });
        }
    }

    for (s32 i = 0; i < DATA_SPARKS; i++) {
        const s32 x = static_cast<s32>(HashUnit(sMelt.frame, i, 6) * canvas.width);
        const s32 y = static_cast<s32>(HashUnit(sMelt.frame, i, 7) * canvas.height);
        const s32 size = 2 + static_cast<s32>(HashUnit(sMelt.frame, i, 8) * (DATA_SPARK_MAX_PX - 2));
        gfx = SolidRect(gfx, canvas, x, y, x + size, y + size,
                        { sMelt.colors.tint.r, sMelt.colors.tint.g, sMelt.colors.tint.b, DATA_SPARK_ALPHA });
    }
    return gfx;
}

// The melt is drawn in its own framebuffer at the game's resolution, then shown over the whole screen.
static Gfx* DrawMelt(Gfx* gfx) {
    const s32 renderWidth = static_cast<s32>(OTRGetGameRenderWidth());
    const s32 renderHeight = static_cast<s32>(OTRGetGameRenderHeight());
    const MeltCanvas canvas = { GetMeltTarget(renderWidth, renderHeight), renderWidth, renderHeight };

    gsSPSetFB(gfx++, canvas.target.fb);
    gDPSetScissor(gfx++, G_SC_NON_INTERLACE, 0, 0, canvas.target.width, canvas.target.height);
    gSPMatrix(gfx++, &gMtxClear, G_MTX_NOPUSH | G_MTX_LOAD | G_MTX_MODELVIEW);
    gSPClearGeometryMode(gfx++, G_CULL_BOTH | G_FOG | G_LIGHTING | G_TEXTURE_GEN | G_TEXTURE_GEN_LINEAR);
    gfx = SetupSolidRects(gfx);
    gDPSetRenderMode(gfx++, G_RM_OPA_SURF, G_RM_OPA_SURF2);
    gfx = SolidRect(gfx, canvas, 0, 0, canvas.width, canvas.height, { 0, 0, 0, 255 });
    if (sMelt.stage == SamusMeltStage::Glitching) {
        gfx = DrawGlitch(gfx, canvas);
    } else if (sMelt.stage == SamusMeltStage::Melting) {
        gfx = DrawMeltingFrame(gfx, canvas);
    }
    gSPGrayscale(gfx++, false);
    gsSPResetFB(gfx++);
    gDPSetScissor(gfx++, G_SC_NON_INTERLACE, 0, 0, SCREEN_WIDTH, SCREEN_HEIGHT);
    FB_DrawFromFramebuffer(&gfx, canvas.target.fb, 255);
    return gfx;
}

static void UpdateMelt() {
    if (sMelt.stage == SamusMeltStage::None) {
        return;
    }
    sMelt.frame++;
    switch (sMelt.stage) {
        case SamusMeltStage::Capturing:
            if (sMelt.captured || (++sMelt.timer > CAPTURE_WAIT_FRAMES)) {
                sMelt.stage = SamusMeltStage::Glitching;
                sMelt.timer = GLITCH_FRAMES;
            }
            break;
        case SamusMeltStage::Glitching:
            if (--sMelt.timer <= 0) {
                sMelt.stage = SamusMeltStage::Melting;
            }
            break;
        case SamusMeltStage::Melting: {
            bool done = true;
            for (f32& drop : sMelt.drop) {
                if (drop < 0.0f) {
                    drop = std::min(drop + 1.0f, 0.0f);
                } else if (drop < MELT_LINES) {
                    drop += std::min(1.0f + MELT_ACCEL * drop, MELT_MAX_SPEED);
                }
                done = done && (drop >= MELT_LINES);
            }
            if (done) {
                sMelt.stage = SamusMeltStage::Black;
            }
            break;
        }
        default:
            break;
    }
}

// The menu's background is captured on the frames the world is still drawn behind it, before this draw runs, so the
// black screen is copied over that capture.
static void DrawScreenMelt() {
    if ((sMelt.stage == SamusMeltStage::None) || (gPlayState == nullptr)) {
        return;
    }
    OPEN_DISPS(gPlayState->state.gfxCtx);
    Gfx* gfx = OVERLAY_DISP;
    if (sMelt.stage == SamusMeltStage::Capturing) {
        FB_CopyToFramebuffer(&gfx, 0, sMeltFrameBuffer, false, &sMelt.captured);
    } else {
        gfx = DrawMelt(gfx);
        if (sMelt.coverPauseBackground && (sMelt.stage == SamusMeltStage::Black) && (gPlayState->pauseCtx.state != 0)) {
            FB_CopyToFramebuffer(&gfx, 0, gPauseFrameBuffer, false, nullptr);
        }
    }
    OVERLAY_DISP = gfx;
    CLOSE_DISPS(gPlayState->state.gfxCtx);
}

void SamusScreenMelt_Start(const SamusMeltColors& colors, bool coverPauseBackground) {
    if (sMeltFrameBuffer == -1) {
        sMeltFrameBuffer =
            gfx_create_framebuffer(SCREEN_WIDTH, SCREEN_HEIGHT, SCREEN_WIDTH, SCREEN_HEIGHT, true, false);
    }
    sMelt = Melt{};
    sMelt.stage = SamusMeltStage::Capturing;
    sMelt.colors = colors;
    sMelt.coverPauseBackground = coverPauseBackground;
    // Each column waits a few frames before falling, close to its neighbors' wait, as in Doom's screen melt.
    const s32 columns = (static_cast<s32>(OTRGetGameRenderWidth()) + MELT_COLUMN_PX - 1) / MELT_COLUMN_PX;
    sMelt.drop.resize(std::max(columns, 1));
    f32 blockDelay = Rand_ZeroFloat(MELT_MAX_DELAY);
    for (size_t i = 0; i < sMelt.drop.size(); i++) {
        if ((i % MELT_DELAY_BLOCK_COLUMNS) == 0) {
            blockDelay = std::clamp(blockDelay + Rand_CenteredFloat(3.0f), 0.0f, MELT_MAX_DELAY);
        }
        sMelt.drop[i] = -(blockDelay + Rand_ZeroFloat(MELT_COLUMN_JITTER));
    }
}

void SamusScreenMelt_Stop() {
    sMelt = Melt{};
}

SamusMeltStage SamusScreenMelt_GetStage() {
    return sMelt.stage;
}

static void RegisterSamusScreenMelt() {
    const bool active = CVAR_PLAYABLE_SAMUS_VALUE;
    COND_HOOK(OnGameFrameUpdate, active, UpdateMelt);
    COND_HOOK(OnPlayDrawEnd, active, DrawScreenMelt);
    COND_HOOK(OnSceneInit, active, [](int16_t) { SamusScreenMelt_Stop(); });
}

static RegisterShipInitFunc initFunc(RegisterSamusScreenMelt, { CVAR_PLAYABLE_SAMUS_NAME });
