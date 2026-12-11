#include <algorithm>
#include <array>

#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/Enhancements/cosmetics/cosmeticsTypes.h"
#include "soh/SaveManager.h"
#include "soh/ShipInit.hpp"
#include "soh/frame_interpolation.h"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "variables.h"
#include "textures/parameter_static/parameter_static.h"
#include "overlays/gamestates/ovl_file_choose/file_choose.h"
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

// The HUD's heart scale setting, relative to the vanilla size it defaults to, applies to the meter too.
static constexpr f32 VANILLA_HEARTS_SCALE = 0.7f;
// File select: each heart quad (10 units, 9 apart) becomes an energy tank cell, with a 1-unit border inset by 1.
static constexpr std::array<u16, 3> FILE_INFO_VTX_START = { 0x007C, 0x0124, 0x01CC };
static constexpr s32 FILE_HEARTS_VTX_OFFSET = 0x30;
static constexpr s16 FILE_CELL_INSET = 1;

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

[[nodiscard]] static f32 MeterScale() {
    if (CVarGetInteger(CVAR_COSMETIC("HUD.HeartsCount.PosType"), 0) == ORIGINAL_LOCATION) {
        return 1.0f;
    }
    return CVarGetFloat(CVAR_COSMETIC("HUD.HeartsCount.Scale"), VANILLA_HEARTS_SCALE) / VANILLA_HEARTS_SCALE;
}

[[nodiscard]] static s16 Scaled(s16 size, f32 scale) {
    return static_cast<s16>(std::max(1.0f, size * scale + 0.5f));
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
    const f32 scale = MeterScale();
    const s16 digitWidth = Scaled(DIGIT_WIDTH, scale);
    const s16 digitHeight = Scaled(DIGIT_HEIGHT, scale);
    const u16 texStep = static_cast<u16>((1 << 10) / scale);
    OVERLAY_DISP = Gfx_TextureI8(OVERLAY_DISP, Texture(sDigitTextures[shown / 10]), DIGIT_WIDTH, DIGIT_HEIGHT, left,
                                 top, digitWidth, digitHeight, texStep, texStep);
    OVERLAY_DISP = Gfx_TextureI8(OVERLAY_DISP, Texture(sDigitTextures[shown % 10]), DIGIT_WIDTH, DIGIT_HEIGHT,
                                 static_cast<s16>(left + digitWidth), top, digitWidth, digitHeight, texStep, texStep);

    gDPPipeSync(OVERLAY_DISP++);
    gDPSetCombineLERP(OVERLAY_DISP++, 0, 0, 0, PRIMITIVE, 0, 0, 0, PRIMITIVE, 0, 0, 0, PRIMITIVE, 0, 0, 0, PRIMITIVE);
    const s16 cellSize = Scaled(CELL_SIZE, scale);
    const s16 cellStride = Scaled(CELL_STRIDE, scale);
    const s16 border = Scaled(CELL_BORDER, scale);
    const s16 cellsLeft = static_cast<s16>(left + Scaled(CELLS_OFFSET_X, scale));
    for (s32 cell = 0; cell < tanks - 1; cell++) {
        const s16 cellLeft = static_cast<s16>(cellsLeft + (cell % CELLS_PER_ROW) * cellStride);
        const s16 cellTop = static_cast<s16>(top + (cell / CELLS_PER_ROW) * cellStride);
        OVERLAY_DISP = DrawRect(OVERLAY_DISP, cellLeft, cellTop, cellSize, CELL_BORDER_COLOR, alpha);
        OVERLAY_DISP = DrawRect(OVERLAY_DISP, static_cast<s16>(cellLeft + border), static_cast<s16>(cellTop + border),
                                static_cast<s16>(cellSize - 2 * border),
                                (cell < tankInUse) ? FULL_CELL_COLOR : EMPTY_CELL_COLOR, alpha);
    }

    CLOSE_DISPS(play->state.gfxCtx);
}

// A square inside the heart quad at `quad`, inset by `inset` units on every side.
static Gfx* DrawFileCell(Gfx* gfx, GraphicsContext* gfxCtx, const Vtx* quad, s16 inset, const Color_RGB8& color,
                         u8 alpha) {
    Vtx* vtx = static_cast<Vtx*>(Graph_Alloc(gfxCtx, 4 * sizeof(Vtx)));
    for (s32 i = 0; i < 4; i++) {
        vtx[i] = quad[i];
        vtx[i].v.ob[0] += (i % 2 == 0) ? inset : -inset;
        vtx[i].v.ob[1] += (i < 2) ? -inset : inset;
    }
    gDPPipeSync(gfx++);
    gDPSetPrimColor(gfx++, 0, 0, color.r, color.g, color.b, alpha);
    gSPVertex(gfx++, reinterpret_cast<uintptr_t>(vtx), 4, 0);
    gSP1Quadrangle(gfx++, 0, 2, 3, 1, 0);
    return gfx;
}

// The file's energy tanks as full cells in place of its hearts.
static void DrawFileTanks(FileChooseContext* fileChoose, s32 fileIndex) {
    const s32 tanks = SaveManager::Instance->fileMetaInfo[fileIndex].healthCapacity / TANK_HEALTH;
    const u8 alpha = static_cast<u8>(fileChoose->fileInfoAlpha[fileIndex]);
    const Vtx* quads = &fileChoose->windowContentVtx[FILE_INFO_VTX_START[fileIndex] + FILE_HEARTS_VTX_OFFSET];
    GraphicsContext* gfxCtx = fileChoose->state.gfxCtx;

    OPEN_DISPS(gfxCtx);
    gDPPipeSync(POLY_OPA_DISP++);
    gDPSetCombineLERP(POLY_OPA_DISP++, 0, 0, 0, PRIMITIVE, 0, 0, 0, PRIMITIVE, 0, 0, 0, PRIMITIVE, 0, 0, 0, PRIMITIVE);
    for (s32 tank = 0; tank < tanks; tank++) {
        const Vtx* quad = &quads[tank * 4];
        POLY_OPA_DISP = DrawFileCell(POLY_OPA_DISP, gfxCtx, quad, FILE_CELL_INSET, CELL_BORDER_COLOR, alpha);
        POLY_OPA_DISP =
            DrawFileCell(POLY_OPA_DISP, gfxCtx, quad, FILE_CELL_INSET + CELL_BORDER, FULL_CELL_COLOR, alpha);
    }
    CLOSE_DISPS(gfxCtx);
}

static void RegisterSamusEnergyHud() {
    COND_VB_SHOULD(VB_RENDER_HEALTH_METER, CVAR_PLAYABLE_SAMUS_VALUE, {
        PlayState* play = va_arg(args, PlayState*);
        if (PlayableSamus_UsesSamusSkeleton(GET_PLAYER(play)->skelAnime)) {
            *should = false;
            DrawEnergy(play);
        }
    });
    COND_VB_SHOULD(VB_FILE_SELECT_DRAW_HEARTS, CVAR_PLAYABLE_SAMUS_VALUE, {
        FileChooseContext* fileChoose = va_arg(args, FileChooseContext*);
        const s32 fileIndex = va_arg(args, int);
        // File Select More Info hides the hearts on the file list; the tanks follow it.
        const bool moreInfoHides =
            CVarGetInteger(CVAR_ENHANCEMENT("FileSelect.MoreInfo"), 0) && (fileChoose->menuMode == FS_MENU_MODE_SELECT);
        if (!moreInfoHides) {
            DrawFileTanks(fileChoose, fileIndex);
        }
        *should = false;
    });
}

static RegisterShipInitFunc initFunc(RegisterSamusEnergyHud, { CVAR_PLAYABLE_SAMUS_NAME });
