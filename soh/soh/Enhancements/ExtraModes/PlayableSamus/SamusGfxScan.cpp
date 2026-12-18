#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusGfxScan.h"

#include <libultraship/bridge/resourcebridge.h>

static constexpr u32 SCAN_LIMIT = 4096;
static constexpr s32 SCAN_DEPTH = 3;
static constexpr u8 OPCODE_MTX = 0xDA;
static constexpr u8 OPCODE_ENDDL = 0xDF;
static constexpr uintptr_t MAX_VTX_OFFSET = 0xFFFFF;

[[nodiscard]] static bool IsTwoPartCommand(u8 opcode) {
    return (opcode == G_SETTIMG_OTR_HASH) || (opcode == G_DL_OTR_HASH) || (opcode == G_VTX_OTR_HASH) ||
           (opcode == G_BRANCH_Z_OTR) || (opcode == G_MARKER) || (opcode == G_MTX_OTR) || (opcode == G_MOVEMEM_OTR);
}

[[nodiscard]] static u64 CommandHash(const Gfx& second) {
    return (static_cast<u64>(second.words.w0) << 32) | second.words.w1;
}

// A vertex command's offset is replaced by the vertices' address once the list has been drawn.
static void Scan(const Gfx* gfx, s32 depth, u8& segment,
                 const std::function<void(u8 matrixSegment, const Vtx& vtx)>& visit) {
    for (u32 i = 0; i < SCAN_LIMIT; i++, gfx++) {
        const u8 opcode = static_cast<u8>(gfx->words.w0 >> 24);
        if (opcode == OPCODE_ENDDL) {
            return;
        }
        if (opcode == OPCODE_MTX) {
            segment = static_cast<u8>(gfx->words.w1 >> 24);
            continue;
        }
        if (!IsTwoPartCommand(opcode)) {
            continue;
        }
        const Gfx& first = *gfx;
        gfx++;
        i++;
        if (opcode == G_DL_OTR_HASH) {
            const Gfx* child = static_cast<const Gfx*>(ResourceGetDataByCrc(CommandHash(*gfx)));
            if ((child != nullptr) && (depth < SCAN_DEPTH)) {
                Scan(child, depth + 1, segment, visit);
            }
            continue;
        }
        if (opcode != G_VTX_OTR_HASH) {
            continue;
        }
        const uintptr_t offset = first.words.w1;
        const char* data = (offset > MAX_VTX_OFFSET)
                               ? reinterpret_cast<const char*>(offset)
                               : static_cast<const char*>(ResourceGetDataByCrc(CommandHash(*gfx)));
        if (data == nullptr) {
            continue;
        }
        const Vtx* vtx = reinterpret_cast<const Vtx*>((offset > MAX_VTX_OFFSET) ? data : data + offset);
        const u32 count = (first.words.w0 >> 12) & 0xFF;
        for (u32 v = 0; v < count; v++) {
            visit(segment, vtx[v]);
        }
    }
}

void SamusGfxScan_ForEachVertex(const Gfx* gfx, const std::function<void(u8 matrixSegment, const Vtx& vtx)>& visit) {
    u8 segment = 0;
    if (gfx != nullptr) {
        Scan(gfx, 0, segment, visit);
    }
}
