#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <memory>
#include <tuple>
#include <vector>

#include <fast/resource/type/DisplayList.h>
#include <libultraship/bridge/consolevariablebridge.h>
#include <ship/Context.h>
#include <ship/resource/ResourceManager.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusMesh.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ShipInit.hpp"
#include "soh/frame_interpolation.h"

extern "C" {
#include "z64.h"
#include "variables.h"
#include "macros.h"
#include "functions.h"
#include "objects/gameplay_keep/gameplay_keep.h"
extern PlayState* gPlayState;
}

// Each edge is two thin crossed strips, so it reads as a line from any side.
static constexpr f32 WIRE_WIDTH_SHARE = 0.015f;
static constexpr f32 MIN_WIRE_HALF_WIDTH = 1.0f;
// Edges between faces this close to flat are triangulation seams, not part of the shape.
static constexpr f32 SEAM_MAX_DOT = 0.999f;
static constexpr size_t VERTICES_PER_EDGE = 8;
static constexpr size_t EDGES_PER_LOAD = 4;

struct WireArrow {
    bool built = false;
    std::vector<Vtx> vertices;
    std::vector<Gfx> instructions;
};

[[nodiscard]] static Vec3f Normal(const SamusMesh& mesh, const std::array<size_t, 3>& tri) {
    const Vec3f& a = mesh.points[tri[0]];
    const Vec3f& b = mesh.points[tri[1]];
    const Vec3f& c = mesh.points[tri[2]];
    Vec3f ab = { b.x - a.x, b.y - a.y, b.z - a.z };
    Vec3f ac = { c.x - a.x, c.y - a.y, c.z - a.z };
    Vec3f n;
    Math3D_Vec3f_Cross(&ab, &ac, &n);
    const f32 length = Math3D_Vec3fMagnitude(&n);
    return (length > 0.0f) ? Vec3f{ n.x / length, n.y / length, n.z / length } : Vec3f{ 0.0f, 0.0f, 0.0f };
}

[[nodiscard]] static Vec3f Normalized(Vec3f v) {
    const f32 length = Math3D_Vec3fMagnitude(&v);
    return (length > 0.0f) ? Vec3f{ v.x / length, v.y / length, v.z / length } : Vec3f{ 1.0f, 0.0f, 0.0f };
}

[[nodiscard]] static Vtx WireVertex(const Vec3f& p) {
    Vtx vtx = {};
    vtx.v.ob[0] = static_cast<s16>(lroundf(p.x));
    vtx.v.ob[1] = static_cast<s16>(lroundf(p.y));
    vtx.v.ob[2] = static_cast<s16>(lroundf(p.z));
    vtx.v.cn[0] = vtx.v.cn[1] = vtx.v.cn[2] = vtx.v.cn[3] = 255;
    return vtx;
}

static void AddStrip(std::vector<Vtx>& vertices, const Vec3f& a, const Vec3f& b, const Vec3f& side) {
    vertices.push_back(WireVertex({ a.x + side.x, a.y + side.y, a.z + side.z }));
    vertices.push_back(WireVertex({ a.x - side.x, a.y - side.y, a.z - side.z }));
    vertices.push_back(WireVertex({ b.x + side.x, b.y + side.y, b.z + side.z }));
    vertices.push_back(WireVertex({ b.x - side.x, b.y - side.y, b.z - side.z }));
}

// The vanilla arrow's outline as geometry, built once.
[[nodiscard]] static const WireArrow& GetWireArrow() {
    static WireArrow sArrow;
    if (sArrow.built) {
        return sArrow;
    }
    sArrow.built = true;

    auto resources = Ship::Context::GetRawInstance()->GetResourceManager();
    const auto dl =
        std::static_pointer_cast<Fast::DisplayList>(resources->LoadResource(gZTargetArrowDL + sizeof("__OTR__") - 1));
    if (dl == nullptr) {
        return sArrow;
    }
    const SamusMesh mesh = SamusMesh_Read(dl->Instructions.data());
    if (mesh.points.empty() || mesh.triangles.empty()) {
        return sArrow;
    }

    std::map<std::pair<size_t, size_t>, std::vector<Vec3f>> edgeFaces;
    for (const auto& tri : mesh.triangles) {
        const Vec3f normal = Normal(mesh, tri);
        for (size_t i = 0; i < 3; i++) {
            const size_t a = tri[i];
            const size_t b = tri[(i + 1) % 3];
            if (a != b) {
                edgeFaces[{ std::min(a, b), std::max(a, b) }].push_back(normal);
            }
        }
    }

    Vec3f low = mesh.points[0];
    Vec3f high = mesh.points[0];
    for (const Vec3f& p : mesh.points) {
        low = { std::min(low.x, p.x), std::min(low.y, p.y), std::min(low.z, p.z) };
        high = { std::max(high.x, p.x), std::max(high.y, p.y), std::max(high.z, p.z) };
    }
    const f32 extent = std::max({ high.x - low.x, high.y - low.y, high.z - low.z });
    const f32 halfWidth = std::max(extent * WIRE_WIDTH_SHARE, MIN_WIRE_HALF_WIDTH);

    for (const auto& [edge, normals] : edgeFaces) {
        const bool seam =
            (normals.size() == 2) &&
            ((normals[0].x * normals[1].x + normals[0].y * normals[1].y + normals[0].z * normals[1].z) > SEAM_MAX_DOT);
        if (seam) {
            continue;
        }
        const Vec3f& a = mesh.points[edge.first];
        const Vec3f& b = mesh.points[edge.second];
        Vec3f dir = Normalized({ b.x - a.x, b.y - a.y, b.z - a.z });
        Vec3f reference = (fabsf(dir.y) < 0.9f) ? Vec3f{ 0.0f, 1.0f, 0.0f } : Vec3f{ 1.0f, 0.0f, 0.0f };
        Vec3f side1;
        Vec3f side2;
        Math3D_Vec3f_Cross(&dir, &reference, &side1);
        side1 = Normalized(side1);
        Math3D_Vec3f_Cross(&dir, &side1, &side2);
        side2 = Normalized(side2);
        AddStrip(sArrow.vertices, a, b, { side1.x * halfWidth, side1.y * halfWidth, side1.z * halfWidth });
        AddStrip(sArrow.vertices, a, b, { side2.x * halfWidth, side2.y * halfWidth, side2.z * halfWidth });
    }

    const size_t edges = sArrow.vertices.size() / VERTICES_PER_EDGE;
    for (size_t first = 0; first < edges; first += EDGES_PER_LOAD) {
        const size_t count = std::min(EDGES_PER_LOAD, edges - first);
        Gfx load;
        gSPVertex(&load, reinterpret_cast<uintptr_t>(&sArrow.vertices[first * VERTICES_PER_EDGE]),
                  static_cast<s32>(count * VERTICES_PER_EDGE), 0);
        sArrow.instructions.push_back(load);
        for (size_t strip = 0; strip < (count * 2); strip++) {
            const u8 v = static_cast<u8>(strip * 4);
            Gfx tris;
            gSP2Triangles(&tris, v, v + 1, v + 2, 0, v + 2, v + 1, v + 3, 0);
            sArrow.instructions.push_back(tris);
        }
    }
    Gfx end;
    gSPEndDisplayList(&end);
    sArrow.instructions.push_back(end);
    return sArrow;
}

static void DrawWireArrow(Actor* actor, const Color_RGBA8* color, bool* should) {
    PlayState* play = gPlayState;
    const WireArrow& arrow = GetWireArrow();
    if ((play == nullptr) || (actor == nullptr) || (color == nullptr) || arrow.vertices.empty()) {
        return;
    }
    *should = false;

    OPEN_DISPS(play->state.gfxCtx);

    Gfx_SetupDL_25Xlu(play->state.gfxCtx);
    gSPClearGeometryMode(POLY_XLU_DISP++, G_CULL_BOTH | G_LIGHTING | G_TEXTURE_GEN | G_TEXTURE_GEN_LINEAR);
    gDPSetCombineLERP(POLY_XLU_DISP++, 0, 0, 0, PRIMITIVE, 0, 0, 0, PRIMITIVE, 0, 0, 0, PRIMITIVE, 0, 0, 0, PRIMITIVE);
    gDPSetPrimColor(POLY_XLU_DISP++, 0, 0, color->r, color->g, color->b, 255);
    Matrix_Translate(actor->focus.pos.x, actor->focus.pos.y + (actor->targetArrowOffset * actor->scale.y) + 17.0f,
                     actor->focus.pos.z, MTXMODE_NEW);
    Matrix_RotateY(static_cast<f32>(static_cast<u16>(play->gameplayFrames * 3000)) * static_cast<f32>(M_PI / 0x8000),
                   MTXMODE_APPLY);
    Matrix_Scale((iREG(27) + 35) / 1000.0f, (iREG(28) + 60) / 1000.0f, (iREG(29) + 50) / 1000.0f, MTXMODE_APPLY);
    gSPMatrix(POLY_XLU_DISP++, MATRIX_NEWMTX(play->state.gfxCtx), G_MTX_MODELVIEW | G_MTX_LOAD);
    gSPDisplayList(POLY_XLU_DISP++, const_cast<Gfx*>(arrow.instructions.data()));

    CLOSE_DISPS(play->state.gfxCtx);
}

static void RegisterSamusTargetArrow() {
    COND_VB_SHOULD(VB_DRAW_TARGET_ARROW, CVAR_PLAYABLE_SAMUS_VALUE, {
        Actor* actor = va_arg(args, Actor*);
        const Color_RGBA8* color = va_arg(args, const Color_RGBA8*);
        DrawWireArrow(actor, color, should);
    });
}

static RegisterShipInitFunc initFunc(RegisterSamusTargetArrow, { CVAR_PLAYABLE_SAMUS_NAME });
