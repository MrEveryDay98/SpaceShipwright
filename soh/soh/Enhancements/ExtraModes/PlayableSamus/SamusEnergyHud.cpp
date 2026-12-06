#include <algorithm>
#include <array>

#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ShipInit.hpp"
#include "soh/frame_interpolation.h"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "variables.h"
#include "textures/parameter_static/parameter_static.h"
Gfx* Gfx_TextureI8(Gfx* displayListHead, void* texture, s16 textureWidth, s16 textureHeight, s16 rectLeft, s16 rectTop,
                   s16 rectWidth, s16 rectHeight, u16 dsdx, u16 dtdy);
}

// Samus's energy in place of the hearts: each heart container is an energy tank. The tank in use reads as a number
// from 0 to 99, and the full tanks behind it show as filled cells. Health itself is unchanged.
static constexpr s32 TANK_HEALTH = 16;
static constexpr s32 TANK_DISPLAY_MAX = 99;
static constexpr s32 CELLS_PER_ROW = 10;
static constexpr s16 CELL_SIZE = 7;
static constexpr s16 CELL_STRIDE = 8;
static constexpr s16 CELL_BORDER = 1;
static constexpr s16 DIGIT_WIDTH = 8;
static constexpr s16 DIGIT_HEIGHT = 16;
static constexpr s16 CELLS_OFFSET_X = 20;
// The meter's top-left in screen space, relative to the health meter offsets; the first heart is centered at 30, 26.
static constexpr s16 METER_LEFT = 25;
static constexpr s16 METER_TOP = 20;

static constexpr Color_RGB8 DIGIT_COLOR = { 255, 255, 255 };
static constexpr Color_RGB8 CRITICAL_DIGIT_COLOR = { 255, 70, 70 };
static constexpr Color_RGB8 CELL_BORDER_COLOR = { 20, 20, 30 };
static constexpr Color_RGB8 FULL_CELL_COLOR = { 255, 140, 210 };
static constexpr Color_RGB8 EMPTY_CELL_COLOR = { 60, 60, 80 };

static const std::array<const char*, 10> sDigitTextures = {
    gCounterDigit0Tex, gCounterDigit1Tex, gCounterDigit2Tex, gCounterDigit3Tex, gCounterDigit4Tex,
    gCounterDigit5Tex, gCounterDigit6Tex, gCounterDigit7Tex, gCounterDigit8Tex, gCounterDigit9Tex,
};

[[nodiscard]] static void* Texture(const char* texture) {
    return const_cast<char*>(texture);
}

// The combine mode ignores the texture, so any loaded one gives a solid rectangle in the primitive color.
static Gfx* DrawRect(Gfx* gfx, s16 left, s16 top, s16 size, const Color_RGB8& color, u8 alpha) {
    gDPPipeSync(gfx++);
    gDPSetPrimColor(gfx++, 0, 0, color.r, color.g, color.b, alpha);
    return Gfx_TextureI8(gfx, Texture(sDigitTextures[0]), DIGIT_WIDTH, DIGIT_HEIGHT, left, top, size, size, 1 << 10,
                         1 << 10);
}

static void DrawEnergy(PlayState* play) {
    const s32 health = std::max<s32>(gSaveContext.health, 0);
    const s32 tanks = gSaveContext.healthCapacity / TANK_HEALTH;
    const s32 tankInUse = (health > 0) ? (health - 1) / TANK_HEALTH : 0;
    const s32 tankHealth = health - tankInUse * TANK_HEALTH;
    const s32 shown = (tankHealth * TANK_DISPLAY_MAX + TANK_HEALTH - 1) / TANK_HEALTH;
    const u8 alpha = static_cast<u8>(play->interfaceCtx.healthAlpha);
    const s16 left = static_cast<s16>(getHealthMeterXOffset() + METER_LEFT);
    const s16 top = static_cast<s16>(getHealthMeterYOffset() + METER_TOP);

    OPEN_DISPS(play->state.gfxCtx);

    Gfx_SetupDL_39Overlay(play->state.gfxCtx);
    const Color_RGB8& digitColor = HealthMeter_IsCritical() ? CRITICAL_DIGIT_COLOR : DIGIT_COLOR;
    gDPPipeSync(OVERLAY_DISP++);
    gDPSetPrimColor(OVERLAY_DISP++, 0, 0, digitColor.r, digitColor.g, digitColor.b, alpha);
    gDPSetCombineLERP(OVERLAY_DISP++, 0, 0, 0, PRIMITIVE, TEXEL0, 0, PRIMITIVE, 0, 0, 0, 0, PRIMITIVE, TEXEL0, 0,
                      PRIMITIVE, 0);
    OVERLAY_DISP = Gfx_TextureI8(OVERLAY_DISP, Texture(sDigitTextures[shown / 10]), DIGIT_WIDTH, DIGIT_HEIGHT, left,
                                 top, DIGIT_WIDTH, DIGIT_HEIGHT, 1 << 10, 1 << 10);
    OVERLAY_DISP =
        Gfx_TextureI8(OVERLAY_DISP, Texture(sDigitTextures[shown % 10]), DIGIT_WIDTH, DIGIT_HEIGHT,
                      static_cast<s16>(left + DIGIT_WIDTH), top, DIGIT_WIDTH, DIGIT_HEIGHT, 1 << 10, 1 << 10);

    gDPPipeSync(OVERLAY_DISP++);
    gDPSetCombineLERP(OVERLAY_DISP++, 0, 0, 0, PRIMITIVE, 0, 0, 0, PRIMITIVE, 0, 0, 0, PRIMITIVE, 0, 0, 0, PRIMITIVE);
    for (s32 cell = 0; cell < tanks - 1; cell++) {
        const s16 cellLeft = static_cast<s16>(left + CELLS_OFFSET_X + (cell % CELLS_PER_ROW) * CELL_STRIDE);
        const s16 cellTop = static_cast<s16>(top + (cell / CELLS_PER_ROW) * CELL_STRIDE);
        OVERLAY_DISP = DrawRect(OVERLAY_DISP, cellLeft, cellTop, CELL_SIZE, CELL_BORDER_COLOR, alpha);
        OVERLAY_DISP =
            DrawRect(OVERLAY_DISP, static_cast<s16>(cellLeft + CELL_BORDER), static_cast<s16>(cellTop + CELL_BORDER),
                     CELL_SIZE - 2 * CELL_BORDER, (cell < tankInUse) ? FULL_CELL_COLOR : EMPTY_CELL_COLOR, alpha);
    }

    CLOSE_DISPS(play->state.gfxCtx);
}

static void RegisterSamusEnergyHud() {
    COND_VB_SHOULD(VB_RENDER_HEALTH_METER, CVAR_PLAYABLE_SAMUS_VALUE, {
        PlayState* play = va_arg(args, PlayState*);
        if (PlayableSamus_UsesSamusSkeleton(GET_PLAYER(play)->skelAnime)) {
            *should = false;
            DrawEnergy(play);
        }
    });
}

static RegisterShipInitFunc initFunc(RegisterSamusEnergyHud, { CVAR_PLAYABLE_SAMUS_NAME });
