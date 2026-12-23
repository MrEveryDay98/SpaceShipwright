#include <algorithm>

#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ResourceManagerHelpers.h"
#include "soh/ShipInit.hpp"
#include "soh/frame_interpolation.h"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
extern PlayState* gPlayState;
}

// While the Lens of Truth is on, the Shadow Visor floats in front of Samus's helmet and follows her head.
// The visor is exported in its own object's space, in hundredths of a Blender unit; this is its middle.
static constexpr Vec3f VISOR_CENTER = { 0.0f, 548.0f, 58.0f };
static constexpr f32 BOB_HEIGHT = 30.0f;
static constexpr s16 BOB_STEP = 0x0500;
static constexpr s32 GROW_FRAMES = 6;

static MtxF sHeadMtx;
static bool sHeadPlaced = false;
static s32 sShownFrames = 0;

// Where the user placed it in Blender, in the head limb's space: the head bone's rest frame (tilted 0.1158 off level)
// and its object's transform, in limb units (a thousandth of a Blender unit).
[[nodiscard]] static MtxF VisorInHead() {
    MtxF placement = {};
    placement.xy = 1.158f;
    placement.xz = 9.933f;
    placement.xw = -268.6f;
    placement.yy = -9.933f;
    placement.yz = 1.158f;
    placement.yw = 5020.8f;
    placement.zx = 10.0f;
    placement.ww = 1.0f;
    return placement;
}

static void RecordHead(Player* player, s32 limbIndex, [[maybe_unused]] Gfx** dList) {
    if ((limbIndex == PLAYER_LIMB_HEAD) && PlayableSamus_UsesSamusSkeleton(player->skelAnime)) {
        Matrix_Get(&sHeadMtx);
        sHeadPlaced = true;
    }
}

static void DrawVisor(void* actorPtr) {
    Player& player = *static_cast<Player*>(actorPtr);
    const bool placed = sHeadPlaced;
    sHeadPlaced = false;
    if (!gPlayState->actorCtx.lensActive || !placed || !PlayableSamus_IsHeadDrawn() ||
        !PlayableSamus_UsesSamusSkeleton(player.skelAnime) ||
        !ResourceMgr_FileExists(PLAYABLE_SAMUS_SHADOW_VISOR_DL_PATH)) {
        sShownFrames = 0;
        return;
    }
    sShownFrames = std::min(sShownFrames + 1, GROW_FRAMES);
    const f32 grow = static_cast<f32>(sShownFrames) / GROW_FRAMES;
    const f32 bob = Math_SinS(static_cast<s16>(gPlayState->gameplayFrames * BOB_STEP)) * BOB_HEIGHT;
    MtxF placement = VisorInHead();
    Vec3f center = VISOR_CENTER;
    Vec3f middle;
    SkinMatrix_Vec3fMtxFMultXYZ(&placement, &center, &middle);

    OPEN_DISPS(gPlayState->state.gfxCtx);

    Gfx_SetupDL_25Opa(gPlayState->state.gfxCtx);
    // It bobs along the neck and grows in about its own middle.
    Matrix_Put(&sHeadMtx);
    Matrix_Translate(middle.x + bob, middle.y, middle.z, MTXMODE_APPLY);
    Matrix_Scale(grow, grow, grow, MTXMODE_APPLY);
    Matrix_Translate(-middle.x, -middle.y, -middle.z, MTXMODE_APPLY);
    Matrix_Mult(&placement, MTXMODE_APPLY);
    gSPMatrix(POLY_OPA_DISP++, MATRIX_NEWMTX(gPlayState->state.gfxCtx), G_MTX_NOPUSH | G_MTX_LOAD | G_MTX_MODELVIEW);
    gSPDisplayList(POLY_OPA_DISP++, ResourceMgr_LoadGfxByName(PLAYABLE_SAMUS_SHADOW_VISOR_DL_PATH));

    CLOSE_DISPS(gPlayState->state.gfxCtx);
}

static void RegisterSamusShadowVisor() {
    const bool active = CVAR_PLAYABLE_SAMUS_VALUE;
    sHeadPlaced = false;
    sShownFrames = 0;
    COND_HOOK(OnPlayerPostLimbDraw, active, RecordHead);
    COND_ID_HOOK(OnActorDraw, ACTOR_PLAYER, active, DrawVisor);
}

static RegisterShipInitFunc initFunc(RegisterSamusShadowVisor, { CVAR_PLAYABLE_SAMUS_NAME });
