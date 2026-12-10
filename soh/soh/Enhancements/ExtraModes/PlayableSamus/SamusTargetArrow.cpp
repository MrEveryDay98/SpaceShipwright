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
static constexpr size_t RSP_VERTEX_BUFFER = 64;

struct Vec3s16 {
    s16 x, y, z;
    bool operator<(const Vec3s16& other) const {
        return std::tie(x, y, z) < std::tie(other.x, other.y, other.z);
    }
};

struct ArrowMesh {
    std::vector<Vec3f> points;
    std::vector<std::array<size_t, 3>> triangles;
    std::map<Vec3s16, size_t> pointIndex;
    std::array<size_t, RSP_VERTEX_BUFFER> loaded = {};
};

struct WireArrow {
    bool built = false;
    std::vector<Vtx> vertices;
    std::vector<Gfx> instructions;
};

[[nodiscard]] static u32 Bits(uintptr_t word, u32 shift, u32 width) {
    return static_cast<u32>((word >> shift) & ((1u << width) - 1));
}

static void LoadVertices(ArrowMesh& mesh, const Vtx* source, size_t count, size_t start) {
    if (source == nullptr) {
        return;
    }
    for (size_t i = 0; (i < count) && ((start + i) < RSP_VERTEX_BUFFER); i++) {
        const Vtx_t& v = source[i].v;
        const Vec3s16 key = { v.ob[0], v.ob[1], v.ob[2] };
        auto [it, added] = mesh.pointIndex.try_emplace(key, mesh.points.size());
        if (added) {
            mesh.points.push_back({ static_cast<f32>(v.ob[0]), static_cast<f32>(v.ob[1]), static_cast<f32>(v.ob[2]) });
        }
        mesh.loaded[start + i] = it->second;
    }
}

static void AddTriangle(ArrowMesh& mesh, u32 a, u32 b, u32 c) {
    if ((a < RSP_VERTEX_BUFFER) && (b < RSP_VERTEX_BUFFER) && (c < RSP_VERTEX_BUFFER)) {
        mesh.triangles.push_back({ mesh.loaded[a], mesh.loaded[b], mesh.loaded[c] });
    }
}

// Collects the positions and triangles a display list draws, following its calls.
static void ReadMesh(ArrowMesh& mesh, const Gfx* dl, s32 depth) {
    auto resources = Ship::Context::GetRawInstance()->GetResourceManager();
    for (const Gfx* cmd = dl; (cmd != nullptr) && (depth < 8); cmd++) {
        const uintptr_t w0 = cmd->words.w0;
        const u8 opcode = static_cast<u8>(w0 >> 24);
        switch (opcode) {
            case G_ENDDL:
                return;
            case G_VTX: {
                const size_t count = Bits(w0, 12, 8);
                LoadVertices(mesh, reinterpret_cast<const Vtx*>(cmd->words.w1), count, Bits(w0, 1, 7) - count);
                break;
            }
            case G_VTX_OTR_FILEPATH: {
                const auto* source = static_cast<const Vtx*>(
                    resources->GetResourceRawPointer(reinterpret_cast<const char*>(cmd->words.w1)));
                cmd++;
                if (source != nullptr) {
                    LoadVertices(mesh, source + (cmd->words.w1 & 0xFFFF), cmd->words.w0, cmd->words.w1 >> 16);
                }
                break;
            }
            case G_VTX_OTR_HASH: {
                const uintptr_t offset = cmd->words.w1;
                const size_t count = Bits(w0, 12, 8);
                const size_t start = Bits(w0, 1, 7) - count;
                cmd++;
                const u64 hash = (static_cast<u64>(cmd->words.w0) << 32) + cmd->words.w1;
                const auto* source = static_cast<const char*>(resources->GetResourceRawPointer(hash));
                if (source != nullptr) {
                    LoadVertices(mesh, reinterpret_cast<const Vtx*>(source + offset), count, start);
                }
                break;
            }
            case G_TRI1:
                AddTriangle(mesh, Bits(w0, 16, 8) / 2, Bits(w0, 8, 8) / 2, Bits(w0, 0, 8) / 2);
                break;
            case G_TRI2:
            case G_QUAD:
                AddTriangle(mesh, Bits(w0, 16, 8) / 2, Bits(w0, 8, 8) / 2, Bits(w0, 0, 8) / 2);
                AddTriangle(mesh, Bits(cmd->words.w1, 16, 8) / 2, Bits(cmd->words.w1, 8, 8) / 2,
                            Bits(cmd->words.w1, 0, 8) / 2);
                break;
            case G_DL_OTR_FILEPATH: {
                const bool branch = Bits(w0, 16, 1) != 0;
                ReadMesh(mesh,
                         static_cast<const Gfx*>(
                             resources->GetResourceRawPointer(reinterpret_cast<const char*>(cmd->words.w1))),
                         depth + 1);
                if (branch) {
                    return;
                }
                break;
            }
            case G_DL_OTR_HASH: {
                const bool branch = Bits(w0, 16, 1) != 0;
                cmd++;
                const u64 hash = (static_cast<u64>(cmd->words.w0) << 32) + cmd->words.w1;
                ReadMesh(mesh, static_cast<const Gfx*>(resources->GetResourceRawPointer(hash)), depth + 1);
                if (branch) {
                    return;
                }
                break;
            }
            default:
                break;
        }
    }
}

[[nodiscard]] static Vec3f Normal(const ArrowMesh& mesh, const std::array<size_t, 3>& tri) {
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
    ArrowMesh mesh;
    ReadMesh(mesh, dl->Instructions.data(), 0);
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
