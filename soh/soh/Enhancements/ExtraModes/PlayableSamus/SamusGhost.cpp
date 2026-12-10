#include <cmath>
#include <deque>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include <fast/resource/type/DisplayList.h>
#include <ship/Context.h>
#include <ship/resource/ResourceManager.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusGhost.h"
#include "soh/frame_interpolation.h"

extern "C" {
#include "macros.h"
#include "functions.h"
}

namespace {

struct GhostLimb {
    std::shared_ptr<Fast::DisplayList> source;
    std::vector<Gfx> instructions;
    // The shell's vertices, pushed out along their normals; a deque so the display list's pointers stay put.
    std::deque<std::vector<Vtx>> shellVertices;
};

struct GhostDrawArg {
    const SamusGhostPose* pose;
    bool shell;
};

} // namespace

[[nodiscard]] static bool IsTwoWord(u8 opcode) {
    switch (opcode) {
        case G_VTX_OTR_FILEPATH:
        case G_VTX_OTR_HASH:
        case G_SETTIMG_OTR_HASH:
        case G_DL_OTR_HASH:
        case G_MTX_OTR:
        case G_MARKER:
        case G_MOVEMEM_OTR:
        case G_BRANCH_Z_OTR:
        case G_LOADBLOCK_WIDE:
            return true;
        default:
            return false;
    }
}

// What the limb's triangles need: vertices, the skinning matrices and the triangles themselves.
[[nodiscard]] static bool IsGeometry(u8 opcode) {
    switch (opcode) {
        case G_VTX:
        case G_VTX_OTR_FILEPATH:
        case G_VTX_OTR_HASH:
        case G_TRI1:
        case G_TRI2:
        case G_QUAD:
        case G_TRI1_OTR:
        case G_MTX:
        case G_MTX_OTR:
        case G_MTX_OTR_FILEPATH:
        case G_POPMTX:
        case G_ENDDL:
        case G_RDPPIPESYNC:
            return true;
        default:
            return false;
    }
}

// How far the shell stands off Samus's surface, in model units (a hundredth of a world unit).
static constexpr f32 SHELL_OFFSET = 120.0f;

// Copies a vertex load's vertices pushed out along their normals, and loads the copy instead.
static void InflateVertexLoad(GhostLimb& limb, Gfx* command) {
    const char* path = reinterpret_cast<const char*>(command[0].words.w1);
    const size_t count = command[1].words.w0;
    const size_t bufferIndex = command[1].words.w1 >> 16;
    const size_t dataOffset = command[1].words.w1 & 0xFFFF;
    const auto* source =
        static_cast<const Vtx*>(Ship::Context::GetRawInstance()->GetResourceManager()->GetResourceRawPointer(path));
    if (source == nullptr) {
        return;
    }

    std::vector<Vtx>& vertices = limb.shellVertices.emplace_back(source + dataOffset, source + dataOffset + count);
    for (Vtx& vertex : vertices) {
        Vtx_tn& v = vertex.n;
        const f32 length =
            sqrtf(SQ(static_cast<f32>(v.n[0])) + SQ(static_cast<f32>(v.n[1])) + SQ(static_cast<f32>(v.n[2])));
        if (length < 1.0f) {
            continue;
        }
        for (s32 axis = 0; axis < 3; axis++) {
            v.ob[axis] = static_cast<s16>(v.ob[axis] + v.n[axis] / length * SHELL_OFFSET);
        }
    }
    gSPVertex(&command[0], reinterpret_cast<uintptr_t>(vertices.data()), static_cast<s32>(count),
              static_cast<s32>(bufferIndex));
    command[1] = gsDPNoOp();
}

// A limb's display list with its materials taken out (textures, colors, combiners and modes), so whatever the ghost
// sets up beforehand draws it; for the shell, with its surface pushed out too. Built once per limb.
[[nodiscard]] static Gfx* GhostLimbDL(const char* path, bool shell) {
    static std::unordered_map<std::string, GhostLimb> sCaches[2];
    auto [entry, added] = sCaches[shell ? 1 : 0].try_emplace(path);
    GhostLimb& limb = entry->second;
    if (added) {
        limb.source = std::static_pointer_cast<Fast::DisplayList>(
            Ship::Context::GetRawInstance()->GetResourceManager()->LoadResource(path));
        if (limb.source != nullptr) {
            limb.instructions = limb.source->Instructions;
            for (size_t i = 0; i < limb.instructions.size(); i++) {
                const u8 opcode = static_cast<u8>(limb.instructions[i].words.w0 >> 24);
                const bool twoWord = IsTwoWord(opcode) && ((i + 1) < limb.instructions.size());
                if (!IsGeometry(opcode)) {
                    limb.instructions[i] = gsDPNoOp();
                    if (twoWord) {
                        limb.instructions[i + 1] = gsDPNoOp();
                    }
                } else if (shell && (opcode == G_VTX_OTR_FILEPATH) && twoWord) {
                    InflateVertexLoad(limb, &limb.instructions[i]);
                }
                if (twoWord) {
                    i++;
                }
            }
        }
    }
    return limb.instructions.empty() ? nullptr : limb.instructions.data();
}

// The player draw's own adjustments to the root, upper body and head, then each limb's ghost display list.
static s32 OverrideGhostLimb(PlayState* play, s32 limbIndex, Gfx** dList, Vec3f* pos, Vec3s* rot, void* arg,
                             Gfx** gfx) {
    const GhostDrawArg& ghost = *static_cast<GhostDrawArg*>(arg);
    const SamusGhostPose& pose = *ghost.pose;

    if (limbIndex == PLAYER_LIMB_ROOT) {
        pos->y -= pose.rootDrop;
        if (pose.spin != 0) {
            Matrix_Translate(pos->x, ((Math_CosS(pose.spin) - 1.0f) * 200.0f) + pos->y, pos->z, MTXMODE_APPLY);
            Matrix_RotateX(static_cast<f32>(BINANG_TO_RAD(pose.spin)), MTXMODE_APPLY);
            Matrix_RotateZYX(rot->x, rot->y, rot->z, MTXMODE_APPLY);
            pos->x = pos->y = pos->z = 0.0f;
            rot->x = rot->y = rot->z = 0;
        }
    } else if (limbIndex == PLAYER_LIMB_HEAD) {
        rot->x += pose.headLimbRot.z;
        rot->y -= pose.headLimbRot.y;
        rot->z += pose.headLimbRot.x;
    } else if (limbIndex == PLAYER_LIMB_UPPER) {
        if (pose.upperLimbYawSecondary != 0) {
            Matrix_RotateZ(static_cast<f32>(BINANG_TO_RAD(0x44C)), MTXMODE_APPLY);
            Matrix_RotateY(static_cast<f32>(BINANG_TO_RAD(pose.upperLimbYawSecondary)), MTXMODE_APPLY);
        }
        Matrix_RotateY(static_cast<f32>(BINANG_TO_RAD(pose.upperLimbRot.y)), MTXMODE_APPLY);
        Matrix_RotateX(static_cast<f32>(BINANG_TO_RAD(pose.upperLimbRot.x)), MTXMODE_APPLY);
        Matrix_RotateZ(static_cast<f32>(BINANG_TO_RAD(pose.upperLimbRot.z)), MTXMODE_APPLY);
    }

    if (*dList != nullptr) {
        *dList = GhostLimbDL(reinterpret_cast<const char*>(*dList), ghost.shell);
    }
    return false;
}

SamusGhostPose SamusGhost_Capture(const Player& player) {
    SamusGhostPose pose;
    pose.pos = player.actor.world.pos;
    pose.rot = player.actor.shape.rot;
    pose.scale = player.actor.scale;
    pose.yOffset = player.actor.shape.yOffset;
    pose.spin = player.unk_6C2;
    pose.rootDrop = player.unk_6C4;
    pose.upperLimbRot = player.upperLimbRot;
    pose.upperLimbYawSecondary = player.upperLimbYawSecondary;
    pose.headLimbRot = player.headLimbRot;
    pose.joints.fill({ 0, 0, 0 });
    for (s32 i = 0; (i < player.skelAnime.limbCount) && (i < PLAYER_LIMB_BUF_COUNT); i++) {
        pose.joints[i] = player.skelAnime.jointTable[i];
    }
    return pose;
}

static void DrawPose(PlayState* play, const Player& player, const SamusGhostPose& pose, bool shell) {
    OPEN_DISPS(play->state.gfxCtx);

    Matrix_Push();
    Vec3s rot = pose.rot;
    Matrix_SetTranslateRotateYXZ(pose.pos.x, pose.pos.y + (pose.yOffset * pose.scale.y), pose.pos.z, &rot);
    Matrix_Scale(pose.scale.x, pose.scale.y, pose.scale.z, MTXMODE_APPLY);
    GhostDrawArg arg = { &pose, shell };
    POLY_XLU_DISP = SkelAnime_DrawFlex(play, player.skelAnime.skeleton, const_cast<Vec3s*>(pose.joints.data()),
                                       player.skelAnime.dListCount, OverrideGhostLimb, nullptr, &arg, POLY_XLU_DISP);
    Matrix_Pop();

    CLOSE_DISPS(play->state.gfxCtx);
}

void SamusGhost_DrawSilhouette(PlayState* play, const Player& player, const SamusGhostPose& pose, Color_RGBA8 color) {
    OPEN_DISPS(play->state.gfxCtx);

    Gfx_SetupDL_25Xlu(play->state.gfxCtx);
    gDPSetCombineLERP(POLY_XLU_DISP++, PRIMITIVE, 0, SHADE, 0, 0, 0, 0, PRIMITIVE, 0, 0, 0, COMBINED, 0, 0, 0,
                      COMBINED);
    gDPSetRenderMode(POLY_XLU_DISP++, G_RM_FOG_SHADE_A, G_RM_AA_ZB_XLU_SURF2);
    gSPClearGeometryMode(POLY_XLU_DISP++, G_TEXTURE_GEN | G_TEXTURE_GEN_LINEAR | G_CULL_FRONT);
    gSPSetGeometryMode(POLY_XLU_DISP++, G_LIGHTING | G_SHADE | G_SHADING_SMOOTH | G_CULL_BACK | G_ZBUFFER | G_FOG);
    gDPSetPrimColor(POLY_XLU_DISP++, 0, 0, color.r, color.g, color.b, color.a);

    CLOSE_DISPS(play->state.gfxCtx);

    DrawPose(play, player, pose, false);
}

void SamusGhost_DrawShell(PlayState* play, const Player& player, const SamusGhostPose& pose, Gfx* material,
                          Color_RGBA8 color) {
    OPEN_DISPS(play->state.gfxCtx);

    Gfx_SetupDL_25Xlu(play->state.gfxCtx);
    gSPDisplayList(POLY_XLU_DISP++, material);
    gDPSetPrimColor(POLY_XLU_DISP++, 0, 0, color.r, color.g, color.b, color.a);
    // Only the near side, so the far side doesn't show through and double the color.
    gSPSetGeometryMode(POLY_XLU_DISP++, G_CULL_BACK);

    CLOSE_DISPS(play->state.gfxCtx);

    DrawPose(play, player, pose, true);
}
