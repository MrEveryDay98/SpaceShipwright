#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusFloorRing.h"

#include "soh/frame_interpolation.h"

extern "C" {
#include "macros.h"
#include "functions.h"
}

static constexpr s32 SEGMENTS = 32;
static constexpr s32 CIRCLES = 3;
static constexpr f32 FLOOR_LIFT = 3.0f;

static void SetVertex(Vtx& vtx, f32 radius, s16 angle, const Color_RGBA8& color, u8 alpha) {
    vtx = {};
    vtx.v.ob[0] = static_cast<s16>(radius * Math_SinS(angle));
    vtx.v.ob[2] = static_cast<s16>(radius * Math_CosS(angle));
    vtx.v.cn[0] = color.r;
    vtx.v.cn[1] = color.g;
    vtx.v.cn[2] = color.b;
    vtx.v.cn[3] = alpha;
}

static void DrawBand(PlayState* play, const Vec3f& center, const SamusFloorRing& ring) {
    Vtx* vtx = static_cast<Vtx*>(Graph_Alloc(play->state.gfxCtx, (SEGMENTS + 1) * CIRCLES * sizeof(Vtx)));
    for (s32 i = 0; i <= SEGMENTS; i++) {
        const s16 angle = static_cast<s16>(i * (0x10000 / SEGMENTS));
        Vtx* circles = &vtx[i * CIRCLES];
        SetVertex(circles[0], ring.inner, angle, ring.color, ring.filled ? ring.color.a : 0);
        SetVertex(circles[1], ring.peak, angle, ring.color, ring.color.a);
        SetVertex(circles[2], ring.outer, angle, ring.color, 0);
    }

    OPEN_DISPS(play->state.gfxCtx);

    Gfx_SetupDL_25Xlu(play->state.gfxCtx);
    gSPClearGeometryMode(POLY_XLU_DISP++, G_LIGHTING | G_CULL_BOTH | G_FOG);
    gSPSetGeometryMode(POLY_XLU_DISP++, G_SHADE | G_SHADING_SMOOTH);
    gDPSetRenderMode(POLY_XLU_DISP++, G_RM_PASS, G_RM_AA_ZB_XLU_SURF2);
    gDPSetCombineLERP(POLY_XLU_DISP++, 0, 0, 0, SHADE, 0, 0, 0, SHADE, 0, 0, 0, COMBINED, 0, 0, 0, COMBINED);
    Matrix_Translate(center.x, center.y + FLOOR_LIFT, center.z, MTXMODE_NEW);
    gSPMatrix(POLY_XLU_DISP++, MATRIX_NEWMTX(play->state.gfxCtx), G_MTX_NOPUSH | G_MTX_LOAD | G_MTX_MODELVIEW);
    for (s32 i = 0; i < SEGMENTS; i++) {
        gSPVertex(POLY_XLU_DISP++, reinterpret_cast<uintptr_t>(&vtx[i * CIRCLES]), CIRCLES * 2, 0);
        gSP2Triangles(POLY_XLU_DISP++, 0, 1, 4, 0, 0, 4, 3, 0);
        gSP2Triangles(POLY_XLU_DISP++, 1, 2, 5, 0, 1, 5, 4, 0);
    }

    CLOSE_DISPS(play->state.gfxCtx);
}

void SamusFloorRing_Draw(PlayState* play, const Vec3f& center, const SamusFloorRing& ring) {
    if ((ring.color.a == 0) || (ring.outer <= 0.0f)) {
        return;
    }
    DrawBand(play, center, ring);
}
