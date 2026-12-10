#include <algorithm>
#include <array>
#include <cmath>
#include <optional>

#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/ActorDB.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/ArmCannon.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusPrismLens.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ResourceManagerHelpers.h"
#include "soh/ShipInit.hpp"
#include "soh/frame_interpolation.h"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "variables.h"
extern PlayState* gPlayState;
}

static constexpr const char* RING_TEX = "__OTR__textures/samus/gSamusMissileRingTex";
static constexpr s16 RING_TEXELS = 32;
static constexpr s16 RING_HALF_SIZE = 16;
static constexpr f32 RING_SCALE = 0.55f;
// How far back from the cannon tip, along the barrel, the ring sits.
static constexpr f32 RING_SET_BACK = 5.0f;
static constexpr f32 GLOW_SCALE = 1.4f;
static constexpr f32 GLOW_ALPHA = 0.35f;
static constexpr f32 FADE_IN_STEP = 1.0f / 8.0f;
static constexpr f32 FADE_OUT_STEP = 1.0f / 12.0f;
static constexpr s16 SPIN_PER_FRAME = 0x180;
static constexpr f32 PULSE_AMOUNT = 0.15f;
static constexpr f32 SHOT_GROWTH = 0.3f;
static constexpr s16 LIGHT_RADIUS = 80;
static constexpr Color_RGB8 MISSILE_COLOR = { 255, 30, 30 };
static constexpr Color_RGB8 SUPER_MISSILE_COLOR = { 30, 255, 30 };
static constexpr Color_RGB8 PRISM_LENS_COLOR = { 200, 245, 255 };

enum class RingKind : u8 { None, Missile, SuperMissile, PrismLens };

typedef struct SamusMissileRing {
    Actor actor;
    LightNode* lightNode;
    LightInfo lightInfo;
    f32 alpha;
    RingKind kind;
} SamusMissileRing;

// The raised Prism Lens shows the ring too, over missile mode.
[[nodiscard]] static RingKind ActiveKind() {
    if (SamusPrismLens_IsRaised()) {
        return RingKind::PrismLens;
    }
    switch (ArmCannon_GetMissileMode()) {
        case ArmCannonMissileMode::Missile:
            return RingKind::Missile;
        case ArmCannonMissileMode::SuperMissile:
            return RingKind::SuperMissile;
        default:
            return RingKind::None;
    }
}

[[nodiscard]] static Color_RGB8 RingColor(const SamusMissileRing& ring) {
    if (ring.kind == RingKind::PrismLens) {
        return PRISM_LENS_COLOR;
    }
    const Color_RGB8& base = (ring.kind == RingKind::SuperMissile) ? SUPER_MISSILE_COLOR : MISSILE_COLOR;
    const f32 flash = ArmCannon_GetMissileShotFlash();
    const auto toWhite = [flash](u8 channel) { return static_cast<u8>(channel + (255 - channel) * flash); };
    return { toWhite(base.r), toWhite(base.g), toWhite(base.b) };
}

[[nodiscard]] static Vtx* RingQuad() {
    static std::array<Vtx, 4> sQuad;
    static bool sBuilt = false;
    if (!sBuilt) {
        static constexpr std::array<std::array<s16, 2>, 4> CORNERS = { { { -1, 1 }, { 1, 1 }, { -1, -1 }, { 1, -1 } } };
        for (size_t i = 0; i < CORNERS.size(); i++) {
            Vtx_t& v = sQuad[i].v;
            v.ob[0] = static_cast<s16>(CORNERS[i][0] * RING_HALF_SIZE);
            v.ob[1] = static_cast<s16>(CORNERS[i][1] * RING_HALF_SIZE);
            v.ob[2] = 0;
            v.flag = 0;
            v.tc[0] = static_cast<s16>((CORNERS[i][0] > 0) ? (RING_TEXELS << 5) : 0);
            v.tc[1] = static_cast<s16>((CORNERS[i][1] < 0) ? (RING_TEXELS << 5) : 0);
            v.cn[0] = v.cn[1] = v.cn[2] = v.cn[3] = 255;
        }
        sBuilt = true;
    }
    return sQuad.data();
}

// The quad faces along +Z, so the barrel's pitch and yaw turn it to circle the barrel, and its roll spins it.
static void DrawRingQuad(PlayState* play, const Vec3f& pos, Vec3s rot, f32 scale, Color_RGB8 color, u8 alpha) {
    OPEN_DISPS(play->state.gfxCtx);
    gDPPipeSync(POLY_XLU_DISP++);
    gDPSetPrimColor(POLY_XLU_DISP++, 0, 0, color.r, color.g, color.b, alpha);
    Matrix_SetTranslateRotateYXZ(pos.x, pos.y, pos.z, &rot);
    Matrix_Scale(scale, scale, scale, MTXMODE_APPLY);
    gSPMatrix(POLY_XLU_DISP++, MATRIX_NEWMTX(play->state.gfxCtx), G_MTX_NOPUSH | G_MTX_LOAD | G_MTX_MODELVIEW);
    gSPVertex(POLY_XLU_DISP++, reinterpret_cast<uintptr_t>(RingQuad()), 4, 0);
    gSP2Triangles(POLY_XLU_DISP++, 0, 2, 1, 0, 1, 2, 3, 0);
    CLOSE_DISPS(play->state.gfxCtx);
}

static void SamusMissileRing_Init(Actor* thisx, PlayState* play) {
    SamusMissileRing& ring = *reinterpret_cast<SamusMissileRing*>(thisx);
    ring.alpha = 0.0f;
    ring.kind = RingKind::None;
    Lights_PointGlowSetInfo(&ring.lightInfo, 0, 0, 0, 0, 0, 0, 0);
    ring.lightNode = LightContext_InsertLight(play, &play->lightCtx, &ring.lightInfo);
}

static void SamusMissileRing_Destroy(Actor* thisx, PlayState* play) {
    SamusMissileRing& ring = *reinterpret_cast<SamusMissileRing*>(thisx);
    LightContext_RemoveLight(play, &play->lightCtx, ring.lightNode);
}

// Fades in while missile mode or the lens is on and out once it's off, keeping the last color as it goes.
static void SamusMissileRing_Update(Actor* thisx, PlayState* play) {
    SamusMissileRing& ring = *reinterpret_cast<SamusMissileRing*>(thisx);
    const RingKind kind = ActiveKind();
    if (kind != RingKind::None) {
        ring.kind = kind;
        ring.alpha = std::min(ring.alpha + FADE_IN_STEP, 1.0f);
    } else {
        ring.alpha -= FADE_OUT_STEP;
        if (ring.alpha <= 0.0f) {
            Actor_Kill(thisx);
        }
    }
}

static void SamusMissileRing_Draw(Actor* thisx, PlayState* play) {
    SamusMissileRing& ring = *reinterpret_cast<SamusMissileRing*>(thisx);
    if ((ring.alpha <= 0.0f) || !ResourceMgr_FileExists(RING_TEX)) {
        return;
    }
    const Player& player = *GET_PLAYER(play);
    Vec3f forearm = player.bodyPartsPos[PLAYER_BODYPART_R_FOREARM];
    Vec3f hand = player.bodyPartsPos[PLAYER_BODYPART_R_HAND];
    Vec3f tip = ArmCannon_GetCannonTip(player);
    const f32 barrel = Math_Vec3f_DistXYZ(&hand, &tip);
    const f32 back = (barrel > RING_SET_BACK) ? RING_SET_BACK / barrel : 0.0f;
    thisx->world.pos = { tip.x + (hand.x - tip.x) * back, tip.y + (hand.y - tip.y) * back,
                         tip.z + (hand.z - tip.z) * back };

    const f32 flash = (ring.kind == RingKind::PrismLens) ? 0.0f : ArmCannon_GetMissileShotFlash();
    const f32 pulse = 1.0f + PULSE_AMOUNT * sinf(play->gameplayFrames * 0.25f);
    const Color_RGB8 color = RingColor(ring);
    const Vec3s rot = { Math_Vec3f_Pitch(&forearm, &hand), Math_Vec3f_Yaw(&forearm, &hand),
                        static_cast<s16>(play->gameplayFrames * SPIN_PER_FRAME) };
    const f32 scale = RING_SCALE * (1.0f + SHOT_GROWTH * flash);

    LightPoint& point = ring.lightInfo.params.point;
    point.x = static_cast<s16>(thisx->world.pos.x);
    point.y = static_cast<s16>(thisx->world.pos.y);
    point.z = static_cast<s16>(thisx->world.pos.z);
    Lights_PointSetColorAndRadius(&ring.lightInfo, color.r, color.g, color.b,
                                  static_cast<s16>(LIGHT_RADIUS * ring.alpha * pulse));

    OPEN_DISPS(play->state.gfxCtx);
    Gfx_SetupDL_25Xlu(play->state.gfxCtx);
    gSPClearGeometryMode(POLY_XLU_DISP++, G_CULL_BACK | G_LIGHTING | G_TEXTURE_GEN | G_TEXTURE_GEN_LINEAR);
    // The setup runs two cycles: the first tints the ring's texture, the second passes it through with fog.
    gDPSetCombineMode(POLY_XLU_DISP++, G_CC_MODULATEIA_PRIM, G_CC_PASS2);
    gDPSetRenderMode(POLY_XLU_DISP++, G_RM_FOG_SHADE_A, G_RM_AA_ZB_XLU_SURF2);
    gSPTexture(POLY_XLU_DISP++, 0xFFFF, 0xFFFF, 0, G_TX_RENDERTILE, G_ON);
    gDPLoadTextureBlock(POLY_XLU_DISP++, RING_TEX, G_IM_FMT_IA, G_IM_SIZ_8b, RING_TEXELS, RING_TEXELS, 0,
                        G_TX_NOMIRROR | G_TX_CLAMP, G_TX_NOMIRROR | G_TX_CLAMP, G_TX_NOMASK, G_TX_NOMASK, G_TX_NOLOD,
                        G_TX_NOLOD);
    CLOSE_DISPS(play->state.gfxCtx);

    const f32 alpha = std::min(ring.alpha * (0.85f + 0.15f * pulse), 1.0f);
    DrawRingQuad(play, thisx->world.pos, rot, scale * GLOW_SCALE * pulse, color,
                 static_cast<u8>(255 * alpha * GLOW_ALPHA));
    DrawRingQuad(play, thisx->world.pos, rot, scale, color, static_cast<u8>(255 * alpha));
}

[[nodiscard]] static s16 SamusMissileRing_GetActorId() {
    static std::optional<s16> sActorId;

    if (!sActorId.has_value()) {
        ActorDBInit init;
        init.name = "En_Samus_Missile_Ring";
        init.desc = "Samus Missile Mode Ring";
        init.category = ACTORCAT_ITEMACTION;
        init.flags = ACTOR_FLAG_UPDATE_CULLING_DISABLED | ACTOR_FLAG_DRAW_CULLING_DISABLED;
        init.objectId = OBJECT_GAMEPLAY_KEEP;
        init.instanceSize = sizeof(SamusMissileRing);
        init.init = SamusMissileRing_Init;
        init.destroy = SamusMissileRing_Destroy;
        init.update = SamusMissileRing_Update;
        init.draw = SamusMissileRing_Draw;
        sActorId = static_cast<s16>(ActorDB::Instance->AddEntry(init).entry.id);
    }

    return *sActorId;
}

static void SpawnMissileRing() {
    if ((ActiveKind() == RingKind::None) ||
        (Actor_Find(&gPlayState->actorCtx, SamusMissileRing_GetActorId(), ACTORCAT_ITEMACTION) != nullptr)) {
        return;
    }
    const Vec3f tip = ArmCannon_GetCannonTip(*GET_PLAYER(gPlayState));
    Actor_Spawn(&gPlayState->actorCtx, gPlayState, SamusMissileRing_GetActorId(), tip.x, tip.y, tip.z, 0, 0, 0, 0);
}

static void RegisterSamusMissileRing() {
    COND_HOOK(OnPlayerUpdate, CVAR_PLAYABLE_SAMUS_VALUE, SpawnMissileRing);
}

static RegisterShipInitFunc initFunc(RegisterSamusMissileRing, { CVAR_PLAYABLE_SAMUS_NAME });
