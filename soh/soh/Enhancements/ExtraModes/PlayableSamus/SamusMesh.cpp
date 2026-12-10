#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusMesh.h"

#include <map>
#include <tuple>

#include <ship/Context.h>
#include <ship/resource/ResourceManager.h>

static constexpr size_t RSP_VERTEX_BUFFER = 64;

struct Vec3s16 {
    s16 x, y, z;
    bool operator<(const Vec3s16& other) const {
        return std::tie(x, y, z) < std::tie(other.x, other.y, other.z);
    }
};

struct MeshReader {
    SamusMesh mesh;
    std::map<Vec3s16, size_t> pointIndex;
    std::array<size_t, RSP_VERTEX_BUFFER> loaded = {};
};

[[nodiscard]] static u32 Bits(uintptr_t word, u32 shift, u32 width) {
    return static_cast<u32>((word >> shift) & ((1u << width) - 1));
}

static void LoadVertices(MeshReader& reader, const Vtx* source, size_t count, size_t start) {
    if (source == nullptr) {
        return;
    }
    for (size_t i = 0; (i < count) && ((start + i) < RSP_VERTEX_BUFFER); i++) {
        const Vtx_t& v = source[i].v;
        const Vec3s16 key = { v.ob[0], v.ob[1], v.ob[2] };
        auto [it, added] = reader.pointIndex.try_emplace(key, reader.mesh.points.size());
        if (added) {
            reader.mesh.points.push_back(
                { static_cast<f32>(v.ob[0]), static_cast<f32>(v.ob[1]), static_cast<f32>(v.ob[2]) });
        }
        reader.loaded[start + i] = it->second;
    }
}

static void AddTriangle(MeshReader& reader, u32 a, u32 b, u32 c) {
    if ((a < RSP_VERTEX_BUFFER) && (b < RSP_VERTEX_BUFFER) && (c < RSP_VERTEX_BUFFER)) {
        reader.mesh.triangles.push_back({ reader.loaded[a], reader.loaded[b], reader.loaded[c] });
    }
}

// Collects the positions and triangles a display list draws, following its calls.
static void ReadMesh(MeshReader& reader, const Gfx* dl, s32 depth) {
    auto resources = Ship::Context::GetRawInstance()->GetResourceManager();
    for (const Gfx* cmd = dl; (cmd != nullptr) && (depth < 8); cmd++) {
        const uintptr_t w0 = cmd->words.w0;
        const u8 opcode = static_cast<u8>(w0 >> 24);
        switch (opcode) {
            case G_ENDDL:
                return;
            case G_VTX: {
                const size_t count = Bits(w0, 12, 8);
                LoadVertices(reader, reinterpret_cast<const Vtx*>(cmd->words.w1), count, Bits(w0, 1, 7) - count);
                break;
            }
            case G_VTX_OTR_FILEPATH: {
                const auto* source = static_cast<const Vtx*>(
                    resources->GetResourceRawPointer(reinterpret_cast<const char*>(cmd->words.w1)));
                cmd++;
                if (source != nullptr) {
                    LoadVertices(reader, source + (cmd->words.w1 & 0xFFFF), cmd->words.w0, cmd->words.w1 >> 16);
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
                    LoadVertices(reader, reinterpret_cast<const Vtx*>(source + offset), count, start);
                }
                break;
            }
            case G_TRI1:
                AddTriangle(reader, Bits(w0, 16, 8) / 2, Bits(w0, 8, 8) / 2, Bits(w0, 0, 8) / 2);
                break;
            case G_TRI2:
            case G_QUAD:
                AddTriangle(reader, Bits(w0, 16, 8) / 2, Bits(w0, 8, 8) / 2, Bits(w0, 0, 8) / 2);
                AddTriangle(reader, Bits(cmd->words.w1, 16, 8) / 2, Bits(cmd->words.w1, 8, 8) / 2,
                            Bits(cmd->words.w1, 0, 8) / 2);
                break;
            case G_DL_OTR_FILEPATH: {
                const bool branch = Bits(w0, 16, 1) != 0;
                ReadMesh(reader,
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
                ReadMesh(reader, static_cast<const Gfx*>(resources->GetResourceRawPointer(hash)), depth + 1);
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

SamusMesh SamusMesh_Read(const Gfx* dl) {
    MeshReader reader;
    ReadMesh(reader, dl, 0);
    return reader.mesh;
}
