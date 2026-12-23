#include <algorithm>
#include <cmath>

#include "soh/Enhancements/ExtraModes/PlayableSamus/MorphBall.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusBossTwinrovaHazards.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusGfxScan.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusParry.h"
#include "soh/ResourceManagerHelpers.h"
#include "soh/frame_interpolation.h"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "objects/gameplay_keep/gameplay_keep.h"
#include "objects/object_tw/object_tw.h"
void BossTw_AddFlameEffect(PlayState* play, Vec3f* pos, Vec3f* speed, Vec3f* accel, f32 scale, s16 element);
}

namespace {
struct VerticalExtent {
    f32 bottom;
    f32 height;
};

// A surface of revolution around Z.
struct NoiseMesh {
    s32 rings;
    s32 segments;
    std::vector<Vtx> vertices;
};

struct ProfilePoint {
    f32 radius;
    f32 z;
    f32 alpha;
};
} // namespace

static constexpr f32 SAMUS_HEAD = 58.0f;
static constexpr f32 SAMUS_BALL_HEAD = 28.0f;
static constexpr f32 PARRY_REACH = 60.0f;
static constexpr s16 PARRY_HALF_ANGLE = 0x3000;

static constexpr size_t MAX_PATCHES = 60;
static constexpr s16 PATCH_GROW_FRAMES = 5;
static constexpr s16 PATCH_FADE_FRAMES = 12;
static constexpr f32 PATCH_RADIUS = 24.0f;
static constexpr f32 PATCH_REACH = 18.0f;
static constexpr f32 PATCH_HEIGHT = 42.0f;
static constexpr u32 PATCH_DAMAGE = 8;
static constexpr f32 PATCH_KNOCKBACK = 4.0f;

static constexpr s32 CONE_RINGS = 6;
static constexpr s32 CONE_SEGMENTS = 14;
static constexpr s32 SPHERE_RINGS = 6;
static constexpr s32 SPHERE_SEGMENTS = 10;
// Few enough that the lance reads as a cut crystal.
static constexpr s32 LANCE_RINGS = 4;
static constexpr s32 LANCE_SEGMENTS = 5;
static constexpr f32 LANCE_WIDEST = 0.25f;
static constexpr f32 MESH_UNIT = 1000.0f;
static constexpr f32 CONE_OUTER_SCALE = 1.25f;
static constexpr u8 CONE_OUTER_ALPHA = 220;
static constexpr u8 CONE_INNER_ALPHA = 130;
static constexpr s32 CONE_SCROLL_RATE = 28;
static constexpr s32 NOISE_TEX_SIZE = 32;
static constexpr s32 MESH_TEX_WRAPS = 3;

static constexpr Color_RGB8 FIRE_CORE = { 255, 235, 140 };
static constexpr Color_RGB8 FIRE_GLOW = { 255, 60, 0 };
static constexpr Color_RGB8 ICE_CORE = { 235, 250, 255 };
static constexpr Color_RGB8 ICE_GLOW = { 60, 140, 255 };

static s32 sNextPatchId = 0;

const Color_RGB8& SamusTwinrova_CoreColor(TwinrovaElement element) {
    return (element == TwinrovaElement::Fire) ? FIRE_CORE : ICE_CORE;
}

const Color_RGB8& SamusTwinrova_GlowColor(TwinrovaElement element) {
    return (element == TwinrovaElement::Fire) ? FIRE_GLOW : ICE_GLOW;
}

bool SamusTwinrova_IsOnPlatform(const Vec3f& pos) {
    return (std::abs(pos.x) < TWINROVA_PLATFORM_HALF_WIDTH) && (std::abs(pos.z) < TWINROVA_PLATFORM_HALF_WIDTH) &&
           (pos.y > TWINROVA_PLATFORM_Y - 10.0f);
}

bool SamusTwinrova_CanBeHit(const Player& player) {
    return (player.invincibilityTimer == 0) && !(player.stateFlags1 & PLAYER_STATE1_DAMAGED);
}

f32 SamusTwinrova_HeadHeight() {
    return MorphBall_IsActive() ? SAMUS_BALL_HEAD : SAMUS_HEAD;
}

Vec3f SamusTwinrova_Direction(s16 yaw, s16 pitch) {
    return { Math_SinS(yaw) * Math_CosS(pitch), Math_SinS(pitch), Math_CosS(yaw) * Math_CosS(pitch) };
}

Vec3f SamusTwinrova_LeadSamus(const Player& player, f32 frames, f32 maxLead) {
    const Vec3f& samus = player.actor.world.pos;
    Vec3f lead = { (samus.x - player.actor.prevPos.x) * frames, 0.0f, (samus.z - player.actor.prevPos.z) * frames };
    const f32 length = sqrtf(SQ(lead.x) + SQ(lead.z));
    if (length > maxLead) {
        lead.x *= maxLead / length;
        lead.z *= maxLead / length;
    }
    return { samus.x + lead.x, samus.y, samus.z + lead.z };
}

TwinrovaAim SamusTwinrova_AimAt(const Vec3f& from, const Vec3f& target) {
    Vec3f start = from;
    Vec3f end = target;
    const f32 across = Math_Vec3f_DistXZ(&start, &end);
    return { target, Math_Vec3f_Yaw(&start, &end),
             static_cast<s16>(Math_FAtan2F(target.y - from.y, across) * (0x8000 / M_PI)) };
}

bool SamusTwinrova_IsParried(const Player& player, const Vec3f& body, const Vec3f& step) {
    if (!SamusParry_IsWindowOpen() || !PlayableSamus_UsesSamusSkeleton(player.skelAnime)) {
        return false;
    }
    const Vec3f& samus = player.actor.world.pos;
    Vec3f chest = { samus.x, samus.y + TWINROVA_CHEST_HEIGHT, samus.z };
    Vec3f from = body;
    const f32 stepSq = SQ(step.x) + SQ(step.y) + SQ(step.z);
    const f32 toward = (chest.x - body.x) * step.x + (chest.y - body.y) * step.y + (chest.z - body.z) * step.z;
    const f32 t = (stepSq > 0.0f) ? std::clamp(toward / stepSq, 0.0f, 1.0f) : 0.0f;
    Vec3f nearest = { body.x + step.x * t, body.y + step.y * t, body.z + step.z * t };
    const s16 facing = static_cast<s16>(Math_Vec3f_Yaw(&chest, &from) - player.actor.shape.rot.y);
    return (Math_Vec3f_DistXYZ(&chest, &nearest) <= PARRY_REACH) && (std::abs(facing) < PARRY_HALF_ANGLE);
}

void SamusTwinrova_SpawnFlames(PlayState* play, TwinrovaElement element, const Vec3f& center, s32 count, f32 spread,
                               f32 speed) {
    for (s32 i = 0; i < count; i++) {
        Vec3f pos = { center.x + Rand_CenteredFloat(spread), center.y + Rand_CenteredFloat(spread),
                      center.z + Rand_CenteredFloat(spread) };
        Vec3f velocity = { Rand_CenteredFloat(speed), Rand_CenteredFloat(speed), Rand_CenteredFloat(speed) };
        Vec3f accel = { 0.0f, 0.0f, 0.0f };
        BossTw_AddFlameEffect(play, &pos, &velocity, &accel, Rand_ZeroFloat(8.0f) + 14.0f, static_cast<s16>(element));
    }
}

void SamusTwinrova_AddPatch(TwinrovaPatches& patches, TwinrovaElement element, const Vec3f& pos, s16 frames, f32 size,
                            bool harmful) {
    if (patches.size() < MAX_PATCHES) {
        const s16 yaw = static_cast<s16>(Rand_ZeroOne() * 0x10000);
        patches.push_back({ element, pos, frames, size, harmful, 0, yaw, sNextPatchId++ });
    }
}

void SamusTwinrova_UpdatePatches(TwinrovaPatches& patches, PlayState* play) {
    const Player& player = *GET_PLAYER(play);
    Vec3f samus = player.actor.world.pos;
    for (TwinrovaPatch& patch : patches) {
        patch.age++;
        const bool burning = patch.harmful && (patch.age >= PATCH_GROW_FRAMES) &&
                             (patch.age <= patch.frames - PATCH_FADE_FRAMES) && !Player_InCsMode(play);
        if (burning && SamusTwinrova_CanBeHit(player) && (player.knockbackType == 0) &&
            (std::abs(samus.y - patch.pos.y) <= PATCH_REACH) &&
            (Math_Vec3f_DistXZ(&samus, &patch.pos) <= PATCH_RADIUS * patch.size)) {
            Actor_SetPlayerKnockbackSmall(play, nullptr, PATCH_KNOCKBACK, Math_Vec3f_Yaw(&patch.pos, &samus),
                                          PATCH_KNOCKBACK, PATCH_DAMAGE);
        }
    }
    std::erase_if(patches, [](const TwinrovaPatch& patch) { return patch.age >= patch.frames; });
}

[[nodiscard]] static Gfx* DisplayList(const char* name) {
    return reinterpret_cast<Gfx*>(const_cast<char*>(name));
}

[[nodiscard]] static VerticalExtent MeasureHeight(const char* path) {
    f32 bottom = 0.0f;
    f32 top = 0.0f;
    bool any = false;
    SamusGfxScan_ForEachVertex(ResourceMgr_LoadGfxByName(path), [&](u8, const Vtx& vtx) {
        const f32 y = vtx.v.ob[1];
        bottom = any ? std::min(bottom, y) : y;
        top = any ? std::max(top, y) : y;
        any = true;
    });
    return (top - bottom > 1.0f) ? VerticalExtent{ bottom, top - bottom } : VerticalExtent{ -1000.0f, 2000.0f };
}

// Vanilla's own flames and ice, standing on the floor.
static void DrawPatchesOf(PlayState* play, const TwinrovaPatches& patches, TwinrovaElement element) {
    static const VerticalExtent sFireExtent = MeasureHeight(gTwinrovaFireDL);
    static const VerticalExtent sIceExtent = MeasureHeight(gTwinrovaIceModelDL);
    const bool fire = element == TwinrovaElement::Fire;
    const VerticalExtent& extent = fire ? sFireExtent : sIceExtent;
    const u32 frames = play->gameplayFrames;
    OPEN_DISPS(play->state.gfxCtx);
    Gfx_SetupDL_25Xlu(play->state.gfxCtx);
    if (fire) {
        gDPSetEnvColor(POLY_XLU_DISP++, 255, 215, 255, 128);
    } else {
        gSPDisplayList(POLY_XLU_DISP++, DisplayList(gTwinrovaIceSurroundingPlayerMaterialDL));
    }
    for (const TwinrovaPatch& patch : patches) {
        if (patch.element != element) {
            continue;
        }
        const f32 grown = std::min(1.0f, static_cast<f32>(patch.age + 1) / PATCH_GROW_FRAMES);
        const f32 left = std::min(1.0f, static_cast<f32>(patch.frames - patch.age) / PATCH_FADE_FRAMES);
        const f32 scale = PATCH_HEIGHT * patch.size * grown * left / extent.height;
        const u8 alpha = static_cast<u8>(255 * left);
        FrameInterpolation_RecordOpenChild(&sNextPatchId, patch.id);
        gDPPipeSync(POLY_XLU_DISP++);
        Matrix_Translate(patch.pos.x, patch.pos.y, patch.pos.z, MTXMODE_NEW);
        if (fire) {
            const u32 scroll = frames + patch.id * 7;
            gDPSetPrimColor(POLY_XLU_DISP++, 0, 0, 200, 20, 0, alpha);
            gSPSegment(POLY_XLU_DISP++, 8,
                       reinterpret_cast<uintptr_t>(Gfx_TwoTexScrollEx(play->state.gfxCtx, 0, (scroll * 3) & 0x7F,
                                                                      (scroll * -15) & 0xFF, 0x20, 0x40, 1, 0, 0, 0x20,
                                                                      0x20, 3, -15, 0, 0)));
            Matrix_ReplaceRotation(&play->billboardMtxF);
        } else {
            gDPSetPrimColor(POLY_XLU_DISP++, 0, 0, 195, 225, 235, alpha);
            gSPSegment(POLY_XLU_DISP++, 8,
                       reinterpret_cast<uintptr_t>(Gfx_TwoTexScrollEx(play->state.gfxCtx, 0, 0, 0, 0x20, 0x40, 1, 0, 0,
                                                                      0x20, 0x20, 0, 0, 0, 0)));
            Matrix_RotateY(BINANG_TO_RAD(patch.yaw), MTXMODE_APPLY);
            Matrix_RotateX(0.3f, MTXMODE_APPLY);
        }
        Matrix_Scale(scale, scale, scale, MTXMODE_APPLY);
        Matrix_Translate(0.0f, -extent.bottom, 0.0f, MTXMODE_APPLY);
        gSPMatrix(POLY_XLU_DISP++, MATRIX_NEWMTX(play->state.gfxCtx), G_MTX_NOPUSH | G_MTX_LOAD | G_MTX_MODELVIEW);
        gSPDisplayList(POLY_XLU_DISP++, DisplayList(fire ? gTwinrovaFireDL : gTwinrovaIceModelDL));
        FrameInterpolation_RecordCloseChild();
    }
    CLOSE_DISPS(play->state.gfxCtx);
}

void SamusTwinrova_DrawPatches(PlayState* play, const TwinrovaPatches& patches) {
    for (const TwinrovaElement element : { TwinrovaElement::Ice, TwinrovaElement::Fire }) {
        if (std::any_of(patches.begin(), patches.end(),
                        [element](const TwinrovaPatch& patch) { return patch.element == element; })) {
            DrawPatchesOf(play, patches, element);
        }
    }
}

// Widens quickly behind its tip, so it bulges around a body instead of cutting through it, and fades at the open end.
[[nodiscard]] static ProfilePoint ConeProfile(f32 along) {
    return { std::pow(along, 0.7f), -along, 1.0f - SQ(along) };
}

[[nodiscard]] static ProfilePoint SphereProfile(f32 along) {
    const s16 angle = static_cast<s16>(along * 0x7FFF);
    return { Math_SinS(angle), Math_CosS(angle), 1.0f };
}

[[nodiscard]] static ProfilePoint LanceProfile(f32 along) {
    const f32 radius = (along < LANCE_WIDEST) ? (along / LANCE_WIDEST) : ((1.0f - along) / (1.0f - LANCE_WIDEST));
    return { radius, 0.5f - along, 1.0f };
}

[[nodiscard]] static NoiseMesh BuildMesh(s32 rings, s32 segments, ProfilePoint (*profile)(f32 along)) {
    NoiseMesh mesh = { rings, segments, {} };
    for (s32 ring = 0; ring <= rings; ring++) {
        const ProfilePoint point = profile(static_cast<f32>(ring) / rings);
        const f32 radius = point.radius * MESH_UNIT;
        for (s32 seg = 0; seg <= segments; seg++) {
            const s16 angle = static_cast<s16>(seg * 0x10000 / segments);
            mesh.vertices.push_back(
                { { { static_cast<s16>(Math_CosS(angle) * radius), static_cast<s16>(Math_SinS(angle) * radius),
                      static_cast<s16>(point.z * MESH_UNIT) },
                    0,
                    { static_cast<s16>(seg * MESH_TEX_WRAPS * NOISE_TEX_SIZE * 32 / segments),
                      static_cast<s16>(ring * 2 * NOISE_TEX_SIZE * 32 / rings) },
                    { 255, 255, 255, static_cast<u8>(255.0f * point.alpha) } } });
        }
    }
    return mesh;
}

[[nodiscard]] static const NoiseMesh& MeshOf(TwinrovaMesh mesh) {
    static const NoiseMesh sCone = BuildMesh(CONE_RINGS, CONE_SEGMENTS, ConeProfile);
    static const NoiseMesh sSphere = BuildMesh(SPHERE_RINGS, SPHERE_SEGMENTS, SphereProfile);
    static const NoiseMesh sLance = BuildMesh(LANCE_RINGS, LANCE_SEGMENTS, LanceProfile);
    switch (mesh) {
        case TwinrovaMesh::Sphere:
            return sSphere;
        case TwinrovaMesh::Lance:
            return sLance;
        default:
            return sCone;
    }
}

static void SetNoiseCombine(PlayState* play, bool solid) {
    OPEN_DISPS(play->state.gfxCtx);
    gDPPipeSync(POLY_XLU_DISP++);
    if (solid) {
        gDPSetCombineLERP(POLY_XLU_DISP++, TEXEL0, 0, TEXEL1, TEXEL0, TEXEL0, 0, SHADE, SHADE, PRIMITIVE, ENVIRONMENT,
                          COMBINED, ENVIRONMENT, COMBINED, 0, PRIMITIVE, 0);
    } else {
        gDPSetCombineLERP(POLY_XLU_DISP++, TEXEL0, 0, TEXEL1, TEXEL0, TEXEL0, 0, SHADE, 0, PRIMITIVE, ENVIRONMENT,
                          COMBINED, ENVIRONMENT, COMBINED, 0, PRIMITIVE, 0);
    }
    CLOSE_DISPS(play->state.gfxCtx);
}

void SamusTwinrova_BeginNoise(PlayState* play, TwinrovaElement element, s32 scrollRate, bool solid) {
    SamusTwinrova_BeginNoise(play, SamusTwinrova_GlowColor(element), scrollRate, solid);
}

void SamusTwinrova_BeginNoise(PlayState* play, const Color_RGB8& glow, s32 scrollRate, bool solid) {
    const s32 frames = static_cast<s32>(play->gameplayFrames & 0xFFFF);
    const s32 fast = -scrollRate;
    const s32 slow = -scrollRate * 2 / 3;
    const s32 drift = scrollRate / 5;
    OPEN_DISPS(play->state.gfxCtx);
    Gfx_SetupDL_25Xlu(play->state.gfxCtx);
    gSPClearGeometryMode(POLY_XLU_DISP++, G_LIGHTING | G_CULL_BOTH | G_FOG);
    gSPSetGeometryMode(POLY_XLU_DISP++, G_SHADE | G_SHADING_SMOOTH);
    gDPSetRenderMode(POLY_XLU_DISP++, G_RM_PASS, G_RM_AA_ZB_XLU_SURF2);
    gDPLoadTextureBlock(POLY_XLU_DISP++, gEffUnknown12Tex, G_IM_FMT_I, G_IM_SIZ_8b, NOISE_TEX_SIZE, NOISE_TEX_SIZE, 0,
                        G_TX_NOMIRROR | G_TX_WRAP, G_TX_NOMIRROR | G_TX_WRAP, 5, 5, G_TX_NOLOD, G_TX_NOLOD);
    gDPLoadMultiBlock(POLY_XLU_DISP++, gEffUnknown12Tex, 0x100, 1, G_IM_FMT_I, G_IM_SIZ_8b, NOISE_TEX_SIZE,
                      NOISE_TEX_SIZE, 0, G_TX_NOMIRROR | G_TX_WRAP, G_TX_NOMIRROR | G_TX_WRAP, 5, 5, 1, 1);
    gSPDisplayList(POLY_XLU_DISP++,
                   Gfx_TwoTexScrollEx(play->state.gfxCtx, 0, (frames * drift) & 511, (frames * fast) & 511,
                                      NOISE_TEX_SIZE, NOISE_TEX_SIZE, 1, (frames * -drift) & 511, (frames * slow) & 511,
                                      NOISE_TEX_SIZE, NOISE_TEX_SIZE, drift, fast, -drift, slow));
    gDPSetEnvColor(POLY_XLU_DISP++, glow.r, glow.g, glow.b, 255);
    CLOSE_DISPS(play->state.gfxCtx);
    SetNoiseCombine(play, solid);
}

void SamusTwinrova_DrawMesh(PlayState* play, TwinrovaMesh mesh, const TwinrovaMeshPose& pose) {
    const NoiseMesh& shape = MeshOf(mesh);
    const s32 ringSize = shape.segments + 1;
    OPEN_DISPS(play->state.gfxCtx);
    gDPPipeSync(POLY_XLU_DISP++);
    gDPSetPrimColor(POLY_XLU_DISP++, 0, 0, pose.color.r, pose.color.g, pose.color.b, pose.alpha);
    Matrix_Translate(pose.pos.x, pose.pos.y, pose.pos.z, MTXMODE_NEW);
    Matrix_RotateY(BINANG_TO_RAD(pose.yaw), MTXMODE_APPLY);
    Matrix_RotateX(-BINANG_TO_RAD(pose.pitch), MTXMODE_APPLY);
    Matrix_Scale(pose.radius / MESH_UNIT, pose.radius / MESH_UNIT, pose.length / MESH_UNIT, MTXMODE_APPLY);
    gSPMatrix(POLY_XLU_DISP++, MATRIX_NEWMTX(play->state.gfxCtx), G_MTX_NOPUSH | G_MTX_LOAD | G_MTX_MODELVIEW);
    for (s32 ring = 0; ring < shape.rings; ring++) {
        gSPVertex(POLY_XLU_DISP++, reinterpret_cast<uintptr_t>(&shape.vertices[ring * ringSize]), ringSize * 2, 0);
        for (s32 seg = 0; seg < shape.segments; seg++) {
            gSP2Triangles(POLY_XLU_DISP++, seg, seg + ringSize, seg + 1, 0, seg + 1, seg + ringSize, seg + ringSize + 1,
                          0);
        }
    }
    CLOSE_DISPS(play->state.gfxCtx);
}

void SamusTwinrova_DrawCone(PlayState* play, TwinrovaElement element, const TwinrovaCone& cone) {
    const Vec3f axis = SamusTwinrova_Direction(cone.yaw, cone.pitch);
    const auto drawLayer = [&](f32 scale, const Color_RGB8& color, u8 alpha) {
        const f32 ahead = cone.ahead * (0.6f + 0.4f * cone.strength) * scale;
        const Vec3f tip = { cone.center.x + axis.x * ahead, cone.center.y + axis.y * ahead,
                            cone.center.z + axis.z * ahead };
        SamusTwinrova_DrawMesh(play, TwinrovaMesh::Cone,
                               { tip, cone.yaw, cone.pitch, cone.radius * (0.5f + 0.5f * cone.strength) * scale,
                                 (cone.ahead + cone.behind) * cone.strength * scale, color,
                                 static_cast<u8>(alpha * cone.strength) });
    };
    // Noise breaks up the outer layer; the inner one stays solid enough to wrap what's inside.
    SamusTwinrova_BeginNoise(play, element, CONE_SCROLL_RATE, false);
    drawLayer(CONE_OUTER_SCALE, SamusTwinrova_GlowColor(element), CONE_OUTER_ALPHA);
    SetNoiseCombine(play, true);
    drawLayer(1.0f, SamusTwinrova_CoreColor(element), CONE_INNER_ALPHA);
}
