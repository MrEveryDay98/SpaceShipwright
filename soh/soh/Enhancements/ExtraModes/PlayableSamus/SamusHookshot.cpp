#include <algorithm>
#include <cmath>

#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/ArmCannon.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ResourceManagerHelpers.h"
#include "soh/ShipInit.hpp"
#include "soh/frame_interpolation.h"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "objects/gameplay_keep/gameplay_keep.h"
}

static constexpr f32 GRAPPLE_MIN_LENGTH = 20.0f;
static constexpr f32 GRAPPLE_PARTICLE_SPACING = 12.0f;
static constexpr s32 GRAPPLE_MAX_PARTICLES = 128;
static constexpr f32 GRAPPLE_PARTICLE_SCALE = 0.25f;
static constexpr f32 GRAPPLE_HEAD_SCALE = 0.55f;

struct GrappleColors {
    Color_RGB8 prim;
    Color_RGB8 env;
};

static constexpr GrappleColors sHookshotColors = { { 210, 245, 255 }, { 60, 170, 255 } };
static constexpr GrappleColors sLongshotColors = { { 240, 215, 255 }, { 160, 60, 255 } };

[[nodiscard]] static bool IsSamusHookshot(const Player& player) {
    return PlayableSamus_UsesSamusSkeleton(player.skelAnime);
}

static void DrawGrappleParticle(PlayState* play, const Vec3f& pos, f32 scale, s32 spin) {
    OPEN_DISPS(play->state.gfxCtx);

    Matrix_Translate(pos.x, pos.y, pos.z, MTXMODE_NEW);
    Matrix_Mult(&play->billboardMtxF, MTXMODE_APPLY);
    Matrix_RotateZ((spin & 0xFFFF) * (M_PI / 0x8000), MTXMODE_APPLY);
    Matrix_Scale(scale, scale, scale, MTXMODE_APPLY);
    gSPMatrix(POLY_XLU_DISP++, MATRIX_NEWMTX(play->state.gfxCtx), G_MTX_NOPUSH | G_MTX_LOAD | G_MTX_MODELVIEW);
    gSPDisplayList(POLY_XLU_DISP++, ResourceMgr_LoadGfxByName(gEffSparklesDL));

    CLOSE_DISPS(play->state.gfxCtx);
}

static void DrawGrappleBeam(const Player& player, PlayState* play) {
    // The player drops its heldActor reference while the hook is in flight.
    const Actor* hook = Actor_Find(&play->actorCtx, ACTOR_ARMS_HOOK, ACTORCAT_ITEMACTION);
    if (hook == nullptr) {
        return;
    }

    Vec3f start = ArmCannon_GetCannonTip(player);
    Vec3f end = hook->world.pos;
    const f32 length = Math_Vec3f_DistXYZ(&start, &end);
    if (length < GRAPPLE_MIN_LENGTH) {
        return;
    }

    const GrappleColors& colors = (player.heldItemAction == PLAYER_IA_LONGSHOT) ? sLongshotColors : sHookshotColors;
    const s32 count = std::min(static_cast<s32>(length / GRAPPLE_PARTICLE_SPACING), GRAPPLE_MAX_PARTICLES);
    const s32 frames = static_cast<s32>(play->gameplayFrames);

    OPEN_DISPS(play->state.gfxCtx);
    Gfx_SetupDL_25Xlu2(play->state.gfxCtx);
    gDPSetPrimColor(POLY_XLU_DISP++, 0, 0, colors.prim.r, colors.prim.g, colors.prim.b, 255);
    gDPSetEnvColor(POLY_XLU_DISP++, colors.env.r, colors.env.g, colors.env.b, 255);
    CLOSE_DISPS(play->state.gfxCtx);

    for (s32 i = 0; i < count; i++) {
        const f32 t = static_cast<f32>(i) / count;
        const Vec3f pos = { start.x + (end.x - start.x) * t, start.y + (end.y - start.y) * t,
                            start.z + (end.z - start.z) * t };
        const f32 twinkle = 0.75f + 0.25f * sinf((frames + i * 3) * 0.9f);
        DrawGrappleParticle(play, pos, GRAPPLE_PARTICLE_SCALE * twinkle, frames * 3000 + i * 5000);
    }
    DrawGrappleParticle(play, end, GRAPPLE_HEAD_SCALE, frames * -4000);
}

static void HideHookshotTip(va_list args, bool* should) {
    const Player* player = va_arg(args, Player*);

    if (IsSamusHookshot(*player)) {
        *should = false;
    }
}

static void ReplaceHookshotChain(va_list args, bool* should) {
    const Player* player = va_arg(args, Player*);
    PlayState* play = va_arg(args, PlayState*);

    if (IsSamusHookshot(*player)) {
        *should = false;
        DrawGrappleBeam(*player, play);
    }
}

static void RegisterSamusHookshot() {
    COND_VB_SHOULD(VB_DRAW_HOOKSHOT_TIP, CVAR_PLAYABLE_SAMUS_VALUE, { HideHookshotTip(args, should); });
    COND_VB_SHOULD(VB_DRAW_HOOKSHOT_CHAIN, CVAR_PLAYABLE_SAMUS_VALUE, { ReplaceHookshotChain(args, should); });
}

static RegisterShipInitFunc initFunc(RegisterSamusHookshot, { CVAR_PLAYABLE_SAMUS_NAME });
