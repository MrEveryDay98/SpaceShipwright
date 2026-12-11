#include <array>

#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/ArmCannon.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusFirstPerson.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ShipInit.hpp"
#include "soh/frame_interpolation.h"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "variables.h"
#include "textures/parameter_static/parameter_static.h"
extern PlayState* gPlayState;
Gfx* Gfx_TextureI8(Gfx* displayListHead, void* texture, s16 textureWidth, s16 textureHeight, s16 rectLeft, s16 rectTop,
                   s16 rectWidth, s16 rectHeight, u16 dsdx, u16 dtdy);
}

struct CrosshairRect {
    s16 left;
    s16 top;
    s16 width;
    s16 height;
};

static constexpr Color_RGBA8 CROSSHAIR_COLOR = { 120, 255, 170, 210 };

// A "[•]" centered on the 320x240 screen.
static constexpr std::array<CrosshairRect, 7> sCrosshairRects = { {
    { 151, 114, 1, 12 },
    { 151, 114, 3, 1 },
    { 151, 125, 3, 1 },
    { 168, 114, 1, 12 },
    { 166, 114, 3, 1 },
    { 166, 125, 3, 1 },
    { 159, 119, 2, 2 },
} };

[[nodiscard]] static bool ShowsCrosshair(PlayState* play) {
    const Player* player = GET_PLAYER(play);
    const bool ridingAim = ArmCannon_IsRidingAim(*player);
    const s16 mode = Play_GetCamera(play, CAM_ID_MAIN)->mode;
    return ((player->unk_6AD == 1) || SamusFirstPerson_IsEngaged() || ridingAim) &&
           PlayableSamus_UsesSamusSkeleton(player->skelAnime) && (play->activeCamera == CAM_ID_MAIN) &&
           ((mode == CAM_MODE_FIRST_PERSON) || (ridingAim && (mode == CAM_MODE_AIM_ADULT))) &&
           (play->pauseCtx.state == 0);
}

// The combine mode ignores the texture, so any loaded one gives a solid rectangle in the primitive color.
static void DrawCrosshair() {
    PlayState* play = gPlayState;
    if ((play == nullptr) || !ShowsCrosshair(play)) {
        return;
    }

    OPEN_DISPS(play->state.gfxCtx);
    Gfx_SetupDL_39Overlay(play->state.gfxCtx);
    gDPPipeSync(OVERLAY_DISP++);
    gDPSetCombineLERP(OVERLAY_DISP++, 0, 0, 0, PRIMITIVE, 0, 0, 0, PRIMITIVE, 0, 0, 0, PRIMITIVE, 0, 0, 0, PRIMITIVE);
    gDPSetPrimColor(OVERLAY_DISP++, 0, 0, CROSSHAIR_COLOR.r, CROSSHAIR_COLOR.g, CROSSHAIR_COLOR.b, CROSSHAIR_COLOR.a);
    for (const CrosshairRect& rect : sCrosshairRects) {
        OVERLAY_DISP = Gfx_TextureI8(OVERLAY_DISP, const_cast<char*>(gCounterDigit0Tex), 8, 16, rect.left, rect.top,
                                     rect.width, rect.height, 1 << 10, 1 << 10);
    }
    gDPPipeSync(OVERLAY_DISP++);
    CLOSE_DISPS(play->state.gfxCtx);
}

static void RegisterSamusCrosshair() {
    COND_HOOK(OnPlayDrawEnd, CVAR_PLAYABLE_SAMUS_VALUE, DrawCrosshair);
}

static RegisterShipInitFunc initFunc(RegisterSamusCrosshair, { CVAR_PLAYABLE_SAMUS_NAME });
