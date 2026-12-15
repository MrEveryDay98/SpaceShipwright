#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <optional>
#include <vector>

#include <fast/resource/type/DisplayList.h>
#include <libultraship/bridge/consolevariablebridge.h>
#include <ship/Context.h>
#include <ship/resource/ResourceManager.h>

#include "soh/ActorDB.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/ArmCannon.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusReflection.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusAbilities.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusMissiles.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusPickup.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/Enhancements/randomizer/SeedContext.h"
#include "soh/ResourceManagerHelpers.h"
#include "soh/ShipInit.hpp"
#include "soh/frame_interpolation.h"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "variables.h"
#include "overlays/actors/ovl_Boss_Fd/z_boss_fd.h"
extern PlayState* gPlayState;
}

static constexpr s16 PICKUP_LIFETIME = 400;
static constexpr s16 PICKUP_BLINK_FRAMES = 60;
static constexpr s16 PICKUP_COLLECT_DELAY = 10;
static constexpr f32 PICKUP_COLLECT_XZ_DIST = 30.0f;
static constexpr f32 PICKUP_COLLECT_Y_DIST = 60.0f;
static constexpr f32 PICKUP_SPAWN_HEIGHT = 25.0f;
static constexpr f32 PLACED_PICKUP_HEIGHT = 15.0f;
static constexpr f32 PICKUP_BOB_HEIGHT = 3.0f;
static constexpr s16 PICKUP_SPIN_SPEED = 0x3C0;
// A collected pickup flashes white, then fades out as it swells a little.
static constexpr s16 COLLECT_FADE_FRAMES = 16;
static constexpr s16 COLLECT_FLASH_FRAMES = 3;
static constexpr f32 COLLECT_FADE_GROWTH = 0.3f;
// Samus glows faintly yellow as she takes one in.
static constexpr s16 SAMUS_GLOW_FRAMES = 12;
static constexpr Color_RGB8 SAMUS_GLOW_COLOR = { 255, 230, 80 };
static constexpr s16 SAMUS_GLOW_FOG_FAR_START = 3200;
static constexpr s16 SAMUS_GLOW_FOG_FAR_RANGE = 3300;
static constexpr u8 MISSILE_PICKUP_AMOUNT = 5;
static constexpr f32 DROP_CHANCE = 0.55f;
static constexpr f32 LARGE_ENERGY_CHANCE = 0.2f;
static constexpr f32 POWER_BOMB_CHANCE = 0.15f;
static constexpr f32 MAGNET_RANGE = 250.0f;
static constexpr f32 MAGNET_START_SPEED = 4.0f;
static constexpr f32 MAGNET_ACCEL = 1.0f;
static constexpr f32 MAGNET_MAX_SPEED = 25.0f;
static constexpr f32 MAGNET_COLLECT_DIST = 20.0f;
static constexpr s16 BOSS_PICKUP_LIFETIME = 1200;
static constexpr s32 VOLVAGIA_STUN_MISSILE_DROPS = 2;
static constexpr s16 VOLVAGIA_BIG_ROCK_PARAMS = 100;
static constexpr f32 VOLVAGIA_ROCK_DROP_CHANCE = 0.35f;
static constexpr s16 BOSS_DROP_MIN_DELAY = 30;
static constexpr s16 BOSS_DROP_FREE_FRAMES = 10;
static constexpr f32 BOSS_DROP_ORIGIN_HEIGHT = 60.0f;
static constexpr f32 BOSS_DROP_INNER_RADIUS = 60.0f;
static constexpr f32 BOSS_DROP_OUTER_RADIUS = 130.0f;
static constexpr f32 BOSS_DROP_RADIUS_JITTER = 30.0f;
static constexpr s16 BOSS_DROP_ANGLE_JITTER = 0x800;
static constexpr f32 BOSS_DROP_HEIGHT_SPREAD = 30.0f;
static constexpr f32 BOSS_DROP_CHECK_HEIGHT = 40.0f;
static constexpr f32 BOSS_DROP_MAX_FLOOR_DIFF = 50.0f;
static constexpr f32 BOSS_DROP_WALL_MARGIN = 20.0f;
static constexpr s32 BOSS_DROP_PLACE_TRIES = 3;
static constexpr f32 BOSS_DROP_FLY_FRACTION = 0.2f;
static constexpr f32 BOSS_DROP_FLY_MAX_STEP = 15.0f;

static constexpr std::array<SamusPickupType, 14> sBossDropTypes = {
    SAMUS_PICKUP_ENERGY_LARGE, SAMUS_PICKUP_MISSILE,      SAMUS_PICKUP_ENERGY_SMALL, SAMUS_PICKUP_MISSILE,
    SAMUS_PICKUP_ENERGY_SMALL, SAMUS_PICKUP_ENERGY_LARGE, SAMUS_PICKUP_MISSILE,      SAMUS_PICKUP_ENERGY_SMALL,
    SAMUS_PICKUP_ENERGY_SMALL, SAMUS_PICKUP_MISSILE,      SAMUS_PICKUP_ENERGY_LARGE, SAMUS_PICKUP_ENERGY_SMALL,
    SAMUS_PICKUP_MISSILE,      SAMUS_PICKUP_ENERGY_SMALL,
};

// Model-space sizes from the user's exports: the missile spans Y -28..98, the energy orb has a radius of 29.
static constexpr f32 MISSILE_PICKUP_SCALE = 0.15f;
static constexpr f32 MISSILE_MODEL_CENTER_Y = 35.0f;
static constexpr f32 ENERGY_PICKUP_SCALE = 0.3f;
// Get-item models are drawn at a fifth of world scale.
static constexpr f32 EXPANSION_MODEL_SCALE = 1.0f;
static constexpr f32 ENERGY_MODEL_SCALE = 2.0f;
// Wherever a get-item model is drawn larger, like the randomizer's items on the ground, Large Energy is kept to the
// size of the pickup itself.
static constexpr f32 MAX_ENERGY_WORLD_SCALE = ENERGY_PICKUP_SCALE;
// Model-space: the missile is 72 wide, so bundled missiles sit just apart around a ring, leaning out.
static constexpr f32 MISSILE_MODEL_HALF_WIDTH = 36.0f;
static constexpr f32 BUNDLE_SCALE = 0.75f;
static constexpr f32 BUNDLE_LEAN = 0.15f;
static constexpr Color_RGB8 EXPANSION_GLOW_COLOR = { 255, 150, 20 };
static constexpr s16 EXPANSION_GLOW_FOG_FAR = 1150;
static constexpr f32 EXPANSION_GLOW_PULSE = 450.0f;
static constexpr u32 EXPANSION_SPARKLE_INTERVAL = 3;
static constexpr f32 EXPANSION_SPARKLE_SPREAD = 12.0f;

struct SamusPickupInfo {
    s16 healAmount;
    Color_RGB8 shellColor;
};

static constexpr SamusPickupInfo sPickupInfo[SAMUS_PICKUP_MAX] = {
    { 0, { 0, 0, 0 } },
    { 0x10, { 190, 70, 255 } },
    { 0x30, { 255, 210, 40 } },
    { 0, { 120, 235, 255 } },
};

typedef struct SamusPickup {
    Actor actor;
    s16 timer;
    s16 collectDelay;
    f32 pullSpeed;
    bool settling;
    Vec3f settlePos;
    bool permanent;
    s32 collectibleFlag;
    s16 fadeTimer;
} SamusPickup;

static s16 sSamusGlowTimer = 0;

typedef struct SamusPickupBurst {
    Actor actor;
    s16 delay;
    s16 freeFrames;
} SamusPickupBurst;

static void SamusPickup_Init(Actor* thisx, PlayState* play) {
    SamusPickup& pickup = *reinterpret_cast<SamusPickup*>(thisx);

    if ((pickup.actor.params < 0) || (pickup.actor.params >= SAMUS_PICKUP_MAX)) {
        Actor_Kill(&pickup.actor);
        return;
    }

    pickup.timer = PICKUP_LIFETIME;
    pickup.collectDelay = PICKUP_COLLECT_DELAY;
    pickup.fadeTimer = 0;
    pickup.actor.shape.rot.y = static_cast<s16>(Rand_CenteredFloat(65536.0f));
}

static void SamusPickup_Collect(SamusPickup& pickup, PlayState* play) {
    if (pickup.actor.params == SAMUS_PICKUP_MISSILE) {
        SamusMissiles_Add(MISSILE_PICKUP_AMOUNT);
        Sfx_PlaySfxCentered(NA_SE_SY_GET_ITEM);
    } else if (pickup.actor.params == SAMUS_PICKUP_POWER_BOMB) {
        SamusPowerBombs_Add(1);
        Sfx_PlaySfxCentered(NA_SE_SY_GET_ITEM);
    } else {
        Health_ChangeBy(play, sPickupInfo[pickup.actor.params].healAmount);
    }
    if (pickup.collectibleFlag != 0) {
        Flags_SetCollectible(play, pickup.collectibleFlag);
    }
    pickup.fadeTimer = COLLECT_FADE_FRAMES;
    sSamusGlowTimer = SAMUS_GLOW_FRAMES;
}

// While the beam charges, pickups in range fly to the cannon tip. Returns true once one reaches it.
[[nodiscard]] static bool SamusPickup_UpdateMagnet(SamusPickup& pickup, PlayState* play) {
    const Player* player = GET_PLAYER(play);

    if (!ArmCannon_IsCharging() || !PlayableSamus_UsesSamusSkeleton(player->skelAnime)) {
        pickup.pullSpeed = 0.0f;
        return false;
    }

    Vec3f tip = ArmCannon_GetCannonTip(*player);
    const f32 dist = Math_Vec3f_DistXYZ(&pickup.actor.world.pos, &tip);
    if ((pickup.pullSpeed == 0.0f) && (dist > MAGNET_RANGE)) {
        return false;
    }

    pickup.pullSpeed = std::min(std::max(pickup.pullSpeed, MAGNET_START_SPEED) + MAGNET_ACCEL, MAGNET_MAX_SPEED);
    if (dist <= pickup.pullSpeed + MAGNET_COLLECT_DIST) {
        return true;
    }

    const f32 step = pickup.pullSpeed / dist;
    pickup.actor.world.pos.x += (tip.x - pickup.actor.world.pos.x) * step;
    pickup.actor.world.pos.y += (tip.y - pickup.actor.world.pos.y) * step;
    pickup.actor.world.pos.z += (tip.z - pickup.actor.world.pos.z) * step;
    return false;
}

static void SamusPickup_Update(Actor* thisx, PlayState* play) {
    SamusPickup& pickup = *reinterpret_cast<SamusPickup*>(thisx);

    if (pickup.fadeTimer > 0) {
        if (DECR(pickup.fadeTimer) == 0) {
            Actor_Kill(&pickup.actor);
        }
        return;
    }

    if (!pickup.permanent && (DECR(pickup.timer) == 0)) {
        Actor_Kill(&pickup.actor);
        return;
    }

    DECR(pickup.collectDelay);
    pickup.actor.shape.rot.y += PICKUP_SPIN_SPEED;

    if (SamusPickup_UpdateMagnet(pickup, play)) {
        SamusPickup_Collect(pickup, play);
        return;
    }

    if (pickup.pullSpeed > 0.0f) {
        pickup.settling = false;
    } else if (pickup.settling) {
        Math_SmoothStepToF(&pickup.actor.world.pos.x, pickup.settlePos.x, BOSS_DROP_FLY_FRACTION,
                           BOSS_DROP_FLY_MAX_STEP, 0.0f);
        Math_SmoothStepToF(&pickup.actor.world.pos.y, pickup.settlePos.y, BOSS_DROP_FLY_FRACTION,
                           BOSS_DROP_FLY_MAX_STEP, 0.0f);
        Math_SmoothStepToF(&pickup.actor.world.pos.z, pickup.settlePos.z, BOSS_DROP_FLY_FRACTION,
                           BOSS_DROP_FLY_MAX_STEP, 0.0f);
    }

    if ((pickup.collectDelay == 0) && (pickup.actor.xzDistToPlayer < PICKUP_COLLECT_XZ_DIST) &&
        (fabsf(pickup.actor.yDistToPlayer) < PICKUP_COLLECT_Y_DIST)) {
        SamusPickup_Collect(pickup, play);
    }
}

// The shell material sets its own primitive color; swap it for a call into segment 8 so each pickup sets its own.
static void PatchEnergyShellColor() {
    auto material = std::static_pointer_cast<Fast::DisplayList>(
        Ship::Context::GetRawInstance()->GetResourceManager()->LoadResource(PLAYABLE_SAMUS_ENERGY_SHELL_MATERIAL_PATH));
    if ((material == nullptr) || (material->Instructions.size() < 2)) {
        return;
    }

    Gfx& primColorCmd = material->Instructions[material->Instructions.size() - 2];
    if (((primColorCmd.words.w0 >> 24) & 0xFF) == G_SETPRIMCOLOR) {
        primColorCmd = gsSPDisplayList(0x08000001);
    }
}

static void SetEnergyShellColor(PlayState* play, s16 type) {
    const Color_RGB8& color = sPickupInfo[type].shellColor;
    Gfx* colorDList = static_cast<Gfx*>(Graph_Alloc(play->state.gfxCtx, 2 * sizeof(Gfx)));
    gDPSetPrimColor(&colorDList[0], 0, 0, color.r, color.g, color.b, 255);
    gSPEndDisplayList(&colorDList[1]);

    OPEN_DISPS(play->state.gfxCtx);
    gSPSegment(POLY_OPA_DISP++, 0x08, reinterpret_cast<uintptr_t>(colorDList));
    CLOSE_DISPS(play->state.gfxCtx);

    PatchEnergyShellColor();
}

// The pickup's triangles without its material calls, built once per model, so it can be drawn in one flat color.
[[nodiscard]] static Gfx* SilhouetteDL(bool isMissile) {
    struct Silhouette {
        std::shared_ptr<Fast::DisplayList> source;
        std::vector<Gfx> instructions;
    };
    static std::array<Silhouette, 2> sSilhouettes;
    Silhouette& silhouette = sSilhouettes[isMissile ? 1 : 0];
    if (silhouette.instructions.empty()) {
        silhouette.source = std::static_pointer_cast<Fast::DisplayList>(
            Ship::Context::GetRawInstance()->GetResourceManager()->LoadResource(
                isMissile ? PLAYABLE_SAMUS_MISSILE_DL_PATH : PLAYABLE_SAMUS_ENERGY_DL_PATH));
        if (silhouette.source == nullptr) {
            return nullptr;
        }
        silhouette.instructions = silhouette.source->Instructions;
        for (size_t i = 0; i < silhouette.instructions.size(); i++) {
            const u8 opcode = static_cast<u8>(silhouette.instructions[i].words.w0 >> 24);
            if (opcode == G_DL_OTR_FILEPATH) {
                silhouette.instructions[i] = gsDPNoOp();
            } else if (opcode == G_VTX_OTR_FILEPATH) {
                // Its second entry holds the vertex counts, not a command.
                i++;
            }
        }
    }
    return silhouette.instructions.data();
}

static void SetPickupMatrix(const SamusPickup& pickup, PlayState* play, f32 growth) {
    const bool isMissile = pickup.actor.params == SAMUS_PICKUP_MISSILE;
    const f32 bob = PICKUP_BOB_HEIGHT * sinf(play->gameplayFrames * 0.25f);
    const f32 scale = (isMissile ? MISSILE_PICKUP_SCALE : ENERGY_PICKUP_SCALE) * growth;

    Matrix_Translate(pickup.actor.world.pos.x, pickup.actor.world.pos.y + bob, pickup.actor.world.pos.z, MTXMODE_NEW);
    Matrix_RotateY(static_cast<f32>(BINANG_TO_RAD(pickup.actor.shape.rot.y)), MTXMODE_APPLY);
    Matrix_Scale(scale, scale, scale, MTXMODE_APPLY);
    if (isMissile) {
        Matrix_Translate(0.0f, -MISSILE_MODEL_CENTER_Y, 0.0f, MTXMODE_APPLY);
    }
}

// A collected pickup: solid white for a few frames, then fading out.
static void DrawCollectedPickup(const SamusPickup& pickup, PlayState* play) {
    Gfx* silhouette = SilhouetteDL(pickup.actor.params == SAMUS_PICKUP_MISSILE);
    if (silhouette == nullptr) {
        return;
    }
    const s16 fadeFrames = COLLECT_FADE_FRAMES - COLLECT_FLASH_FRAMES;
    const f32 visible = std::min(static_cast<f32>(pickup.fadeTimer) / fadeFrames, 1.0f);
    const f32 progress = 1.0f - static_cast<f32>(pickup.fadeTimer) / COLLECT_FADE_FRAMES;

    OPEN_DISPS(play->state.gfxCtx);

    Gfx_SetupDL_25Xlu(play->state.gfxCtx);
    gDPSetCombineMode(POLY_XLU_DISP++, G_CC_PRIMITIVE, G_CC_PRIMITIVE);
    gDPSetRenderMode(POLY_XLU_DISP++, G_RM_FOG_SHADE_A, G_RM_AA_ZB_XLU_SURF2);
    gDPSetPrimColor(POLY_XLU_DISP++, 0, 0, 255, 255, 255, static_cast<u8>(255.0f * visible));
    gSPClearGeometryMode(POLY_XLU_DISP++, G_TEXTURE_GEN | G_TEXTURE_GEN_LINEAR | G_LIGHTING);
    gSPSetGeometryMode(POLY_XLU_DISP++, G_CULL_BACK);
    SetPickupMatrix(pickup, play, 1.0f + COLLECT_FADE_GROWTH * progress);
    gSPMatrix(POLY_XLU_DISP++, MATRIX_NEWMTX(play->state.gfxCtx), G_MTX_NOPUSH | G_MTX_LOAD | G_MTX_MODELVIEW);
    gSPDisplayList(POLY_XLU_DISP++, silhouette);

    CLOSE_DISPS(play->state.gfxCtx);
}

// Aims the reflection at the model drawn at the current matrix, for draws without an actor (held up, in shops).
[[nodiscard]] static Gfx* AimReflectionHere(PlayState* play, Gfx* gfx) {
    Vec3f zero = { 0.0f, 0.0f, 0.0f };
    Vec3f pos;
    Matrix_MultVec3f(&zero, &pos);
    return SamusReflection_Aim(play, gfx, pos);
}

static void SamusPickup_Draw(Actor* thisx, PlayState* play) {
    const SamusPickup& pickup = *reinterpret_cast<SamusPickup*>(thisx);
    const bool isMissile = pickup.actor.params == SAMUS_PICKUP_MISSILE;

    if (pickup.fadeTimer > 0) {
        DrawCollectedPickup(pickup, play);
        return;
    }
    if ((pickup.timer < PICKUP_BLINK_FRAMES) && (pickup.timer & 2)) {
        return;
    }

    Gfx* dList = ResourceMgr_LoadGfxByName(isMissile ? PLAYABLE_SAMUS_MISSILE_DL_PATH : PLAYABLE_SAMUS_ENERGY_DL_PATH);
    if (dList == nullptr) {
        return;
    }

    OPEN_DISPS(play->state.gfxCtx);

    Gfx_SetupDL_25Opa(play->state.gfxCtx);
    POLY_OPA_DISP = SamusReflection_Aim(play, POLY_OPA_DISP, pickup.actor.world.pos);
    if (!isMissile) {
        SetEnergyShellColor(play, pickup.actor.params);
    }

    SetPickupMatrix(pickup, play, 1.0f);
    gSPMatrix(POLY_OPA_DISP++, MATRIX_NEWMTX(play->state.gfxCtx), G_MTX_NOPUSH | G_MTX_LOAD | G_MTX_MODELVIEW);
    gSPDisplayList(POLY_OPA_DISP++, dList);

    CLOSE_DISPS(play->state.gfxCtx);
}

// Fogs Samus toward yellow, the way the game tints a hurt actor, fading over the glow.
static void TintSamusGlow(void* actor, bool* should) {
    if (sSamusGlowTimer == 0) {
        return;
    }
    const f32 strength = static_cast<f32>(sSamusGlowTimer) / SAMUS_GLOW_FRAMES;
    OPEN_DISPS(gPlayState->state.gfxCtx);
    gDPPipeSync(POLY_OPA_DISP++);
    gDPSetFogColor(POLY_OPA_DISP++, SAMUS_GLOW_COLOR.r, SAMUS_GLOW_COLOR.g, SAMUS_GLOW_COLOR.b, 255);
    gSPFogPosition(POLY_OPA_DISP++, 0,
                   static_cast<s16>(SAMUS_GLOW_FOG_FAR_START + SAMUS_GLOW_FOG_FAR_RANGE * (1.0f - strength)));
    CLOSE_DISPS(gPlayState->state.gfxCtx);
}

static void UntintSamusGlow(void* actor) {
    if (sSamusGlowTimer == 0) {
        return;
    }
    OPEN_DISPS(gPlayState->state.gfxCtx);
    gDPPipeSync(POLY_OPA_DISP++);
    POLY_OPA_DISP = Play_SetFog(gPlayState, POLY_OPA_DISP);
    CLOSE_DISPS(gPlayState->state.gfxCtx);
}

void SamusPickup_DrawMissileModel(PlayState* play, s32 count) {
    Gfx* dList = ResourceMgr_LoadGfxByName(PLAYABLE_SAMUS_MISSILE_DL_PATH);
    if (dList == nullptr) {
        return;
    }

    const f32 scale = EXPANSION_MODEL_SCALE * ((count > 1) ? BUNDLE_SCALE : 1.0f);
    const f32 ringRadius = (count > 1) ? (MISSILE_MODEL_HALF_WIDTH / sinf(static_cast<f32>(M_PI) / count)) : 0.0f;

    OPEN_DISPS(play->state.gfxCtx);

    Gfx_SetupDL_25Opa(play->state.gfxCtx);
    POLY_OPA_DISP = AimReflectionHere(play, POLY_OPA_DISP);
    for (s32 i = 0; i < count; i++) {
        Matrix_Push();
        Matrix_Scale(scale, scale, scale, MTXMODE_APPLY);
        if (count > 1) {
            Matrix_RotateY(2.0f * static_cast<f32>(M_PI) * i / count, MTXMODE_APPLY);
            Matrix_Translate(ringRadius, 0.0f, 0.0f, MTXMODE_APPLY);
            Matrix_RotateZ(-BUNDLE_LEAN, MTXMODE_APPLY);
        }
        Matrix_Translate(0.0f, -MISSILE_MODEL_CENTER_Y, 0.0f, MTXMODE_APPLY);
        gSPMatrix(POLY_OPA_DISP++, MATRIX_NEWMTX(play->state.gfxCtx), G_MTX_NOPUSH | G_MTX_LOAD | G_MTX_MODELVIEW);
        gSPDisplayList(POLY_OPA_DISP++, dList);
        Matrix_Pop();
    }

    CLOSE_DISPS(play->state.gfxCtx);
}

void SamusPickup_DrawLargeEnergyModel(PlayState* play) {
    Gfx* dList = ResourceMgr_LoadGfxByName(PLAYABLE_SAMUS_ENERGY_DL_PATH);
    if (dList == nullptr) {
        return;
    }

    OPEN_DISPS(play->state.gfxCtx);

    Gfx_SetupDL_25Opa(play->state.gfxCtx);
    POLY_OPA_DISP = AimReflectionHere(play, POLY_OPA_DISP);
    SetEnergyShellColor(play, SAMUS_PICKUP_ENERGY_LARGE);
    Matrix_Push();
    MtxF current;
    Matrix_Get(&current);
    const f32 worldScale = std::max(
        sqrtf(SQ(current.mf[0][0]) + SQ(current.mf[0][1]) + SQ(current.mf[0][2])) * ENERGY_MODEL_SCALE, 0.0001f);
    const f32 scale = ENERGY_MODEL_SCALE * std::min(1.0f, MAX_ENERGY_WORLD_SCALE / worldScale);
    Matrix_Scale(scale, scale, scale, MTXMODE_APPLY);
    gSPMatrix(POLY_OPA_DISP++, MATRIX_NEWMTX(play->state.gfxCtx), G_MTX_NOPUSH | G_MTX_LOAD | G_MTX_MODELVIEW);
    gSPDisplayList(POLY_OPA_DISP++, dList);
    Matrix_Pop();

    CLOSE_DISPS(play->state.gfxCtx);
}

void SamusPickup_SpawnPlacedEnergy(PlayState* play, f32 x, f32 y, f32 z, s32 collectibleFlag) {
    if ((collectibleFlag != 0) && Flags_GetCollectible(play, collectibleFlag)) {
        return;
    }
    Actor* actor = Actor_Spawn(&play->actorCtx, play, SamusPickup_GetActorId(), x, y + PLACED_PICKUP_HEIGHT, z, 0, 0, 0,
                               SAMUS_PICKUP_ENERGY_LARGE);
    if (actor == nullptr) {
        return;
    }
    SamusPickup& pickup = *reinterpret_cast<SamusPickup*>(actor);
    pickup.permanent = true;
    pickup.collectibleFlag = collectibleFlag;
}

// A missile expansion is the missile pickup tinted a pulsing bright orange, giving off sparkles.
void SamusPickup_DrawMissileExpansion(PlayState* play) {
    Gfx* dList = ResourceMgr_LoadGfxByName(PLAYABLE_SAMUS_MISSILE_DL_PATH);
    if (dList == nullptr) {
        return;
    }

    const f32 pulse = (sinf(play->gameplayFrames * 0.3f) + 1.0f) * 0.5f;
    Vec3f zero = { 0.0f, 0.0f, 0.0f };
    Vec3f center;
    Matrix_MultVec3f(&zero, &center);

    OPEN_DISPS(play->state.gfxCtx);

    Gfx_SetupDL_25Opa(play->state.gfxCtx);
    POLY_OPA_DISP = AimReflectionHere(play, POLY_OPA_DISP);
    gDPPipeSync(POLY_OPA_DISP++);
    gDPSetFogColor(POLY_OPA_DISP++, EXPANSION_GLOW_COLOR.r, EXPANSION_GLOW_COLOR.g, EXPANSION_GLOW_COLOR.b, 255);
    gSPFogPosition(POLY_OPA_DISP++, 0, static_cast<s16>(EXPANSION_GLOW_FOG_FAR + EXPANSION_GLOW_PULSE * pulse));
    Matrix_Push();
    Matrix_Scale(EXPANSION_MODEL_SCALE, EXPANSION_MODEL_SCALE, EXPANSION_MODEL_SCALE, MTXMODE_APPLY);
    Matrix_Translate(0.0f, -MISSILE_MODEL_CENTER_Y, 0.0f, MTXMODE_APPLY);
    gSPMatrix(POLY_OPA_DISP++, MATRIX_NEWMTX(play->state.gfxCtx), G_MTX_NOPUSH | G_MTX_LOAD | G_MTX_MODELVIEW);
    gSPDisplayList(POLY_OPA_DISP++, dList);
    Matrix_Pop();
    gDPPipeSync(POLY_OPA_DISP++);
    POLY_OPA_DISP = Play_SetFog(play, POLY_OPA_DISP);

    CLOSE_DISPS(play->state.gfxCtx);

    if ((play->gameplayFrames % EXPANSION_SPARKLE_INTERVAL) == 0) {
        Vec3f pos = { center.x + Rand_CenteredFloat(EXPANSION_SPARKLE_SPREAD),
                      center.y + Rand_CenteredFloat(EXPANSION_SPARKLE_SPREAD),
                      center.z + Rand_CenteredFloat(EXPANSION_SPARKLE_SPREAD) };
        Vec3f velocity = { Rand_CenteredFloat(1.0f), Rand_ZeroFloat(1.0f), Rand_CenteredFloat(1.0f) };
        Vec3f accel = { 0.0f, 0.05f, 0.0f };
        Color_RGBA8 primColor = { 255, 255, 200, 255 };
        Color_RGBA8 envColor = { EXPANSION_GLOW_COLOR.r, EXPANSION_GLOW_COLOR.g, EXPANSION_GLOW_COLOR.b, 255 };
        EffectSsKiraKira_SpawnDispersed(play, &pos, &velocity, &accel, &primColor, &envColor, 1000, 16);
    }
}

s16 SamusPickup_GetActorId() {
    static std::optional<s16> sActorId;

    if (!sActorId.has_value()) {
        ActorDBInit init;
        init.name = "En_Samus_Pickup";
        init.desc = "Samus Missile, Energy or Power Bomb Pickup";
        init.category = ACTORCAT_MISC;
        init.flags = ACTOR_FLAG_UPDATE_CULLING_DISABLED;
        init.objectId = OBJECT_GAMEPLAY_KEEP;
        init.instanceSize = sizeof(SamusPickup);
        init.init = SamusPickup_Init;
        init.update = SamusPickup_Update;
        init.draw = SamusPickup_Draw;
        sActorId = static_cast<s16>(ActorDB::Instance->AddEntry(init).entry.id);
    }

    return *sActorId;
}

[[nodiscard]] static bool NeedsPowerBombs() {
    return SamusAbilities_Owns(SamusAbility::PowerBomb) && !SamusPowerBombs_IsFull();
}

// Only drops what Samus is missing.
[[nodiscard]] static std::optional<s16> RollDropType() {
    if (NeedsPowerBombs() && (Rand_ZeroOne() < POWER_BOMB_CHANCE)) {
        return SAMUS_PICKUP_POWER_BOMB;
    }
    const bool needsMissiles =
        (SamusAbilities_Owns(SamusAbility::Missiles) || SamusAbilities_Owns(SamusAbility::SuperMissile)) &&
        !SamusMissiles_IsFull();
    const bool needsEnergy = gSaveContext.health < gSaveContext.healthCapacity;

    if (needsMissiles && (!needsEnergy || (Rand_ZeroOne() < 0.5f))) {
        return SAMUS_PICKUP_MISSILE;
    }
    if (needsEnergy) {
        return (Rand_ZeroOne() < LARGE_ENERGY_CHANCE) ? SAMUS_PICKUP_ENERGY_LARGE : SAMUS_PICKUP_ENERGY_SMALL;
    }
    return std::nullopt;
}

static void DropPickupFromEnemy(void* refActor) {
    const Actor* enemy = static_cast<Actor*>(refActor);

    if (!PlayableSamus_UsesSamusSkeleton(GET_PLAYER(gPlayState)->skelAnime) || (Rand_ZeroOne() >= DROP_CHANCE)) {
        return;
    }

    const std::optional<s16> type = RollDropType();
    if (!type.has_value()) {
        return;
    }

    Actor_Spawn(&gPlayState->actorCtx, gPlayState, SamusPickup_GetActorId(), enemy->world.pos.x,
                enemy->world.pos.y + PICKUP_SPAWN_HEIGHT, enemy->world.pos.z, 0, 0, 0, *type);
}

[[nodiscard]] static std::optional<f32> FindFloorBelow(PlayState* play, Vec3f pos) {
    CollisionPoly* poly;
    s32 bgId;
    const f32 floorY = BgCheck_EntityRaycastFloor3(&play->colCtx, &poly, &bgId, &pos);
    if (floorY <= BGCHECK_Y_MIN) {
        return std::nullopt;
    }
    return floorY;
}

// Steps in from walls, then halves the distance until the floor there is level with the center's.
[[nodiscard]] static Vec3f PlaceBossDrop(PlayState* play, const Vec3f& center, f32 floorY, s16 angle, f32 radius) {
    Vec3f from = { center.x, floorY + BOSS_DROP_CHECK_HEIGHT, center.z };

    for (s32 i = 0; i < BOSS_DROP_PLACE_TRIES; i++) {
        f32 dist = radius / static_cast<f32>(1 << i);
        Vec3f to = { from.x + Math_SinS(angle) * dist, from.y, from.z + Math_CosS(angle) * dist };
        Vec3f hit;
        CollisionPoly* poly;
        s32 bgId;
        if (BgCheck_EntityLineTest1(&play->colCtx, &from, &to, &hit, &poly, true, false, false, true, &bgId)) {
            dist = Math_Vec3f_DistXZ(&from, &hit) - BOSS_DROP_WALL_MARGIN;
            if (dist <= 0.0f) {
                break;
            }
            to.x = from.x + Math_SinS(angle) * dist;
            to.z = from.z + Math_CosS(angle) * dist;
        }

        const std::optional<f32> floorHere = FindFloorBelow(play, to);
        if (floorHere.has_value() && (fabsf(*floorHere - floorY) <= BOSS_DROP_MAX_FLOOR_DIFF)) {
            return { to.x, *floorHere, to.z };
        }
    }
    return { center.x, floorY, center.z };
}

// Centered on where the boss died, or on Samus if that spot is out of reach (lava, pits, behind walls).
static void SpawnBossDrops(PlayState* play, const Vec3f& bossPos) {
    const Player* player = GET_PLAYER(play);
    const bool ownsMissiles =
        SamusAbilities_Owns(SamusAbility::Missiles) || SamusAbilities_Owns(SamusAbility::SuperMissile);
    Vec3f center = player->actor.world.pos;
    f32 floorY = (player->actor.floorHeight > BGCHECK_Y_MIN) ? player->actor.floorHeight : center.y;

    const std::optional<f32> bossFloor =
        FindFloorBelow(play, { bossPos.x, bossPos.y + BOSS_DROP_CHECK_HEIGHT, bossPos.z });
    if (bossFloor.has_value() && (fabsf(*bossFloor - floorY) <= BOSS_DROP_MAX_FLOOR_DIFF)) {
        Vec3f eye = { center.x, floorY + BOSS_DROP_CHECK_HEIGHT, center.z };
        Vec3f target = { bossPos.x, *bossFloor + BOSS_DROP_CHECK_HEIGHT, bossPos.z };
        Vec3f hit;
        CollisionPoly* poly;
        s32 bgId;
        if (!BgCheck_EntityLineTest1(&play->colCtx, &eye, &target, &hit, &poly, true, true, true, true, &bgId)) {
            center = bossPos;
            floorY = *bossFloor;
        }
    }

    const s32 count = static_cast<s32>(sBossDropTypes.size());
    for (s32 i = 0; i < count; i++) {
        const s16 angle = static_cast<s16>(
            (i * 0x10000 / count) + static_cast<s32>(Rand_CenteredFloat(static_cast<f32>(BOSS_DROP_ANGLE_JITTER))));
        const f32 radius = (((i % 2) == 0) ? BOSS_DROP_OUTER_RADIUS : BOSS_DROP_INNER_RADIUS) +
                           Rand_CenteredFloat(BOSS_DROP_RADIUS_JITTER);
        Vec3f target = PlaceBossDrop(play, center, floorY, angle, radius);
        target.y += PICKUP_SPAWN_HEIGHT + Rand_ZeroFloat(BOSS_DROP_HEIGHT_SPREAD);

        SamusPickupType type = sBossDropTypes.at(static_cast<size_t>(i));
        if ((type == SAMUS_PICKUP_MISSILE) && !ownsMissiles) {
            type = SAMUS_PICKUP_ENERGY_SMALL;
        } else if ((i == count - 1) && SamusAbilities_Owns(SamusAbility::PowerBomb)) {
            type = SAMUS_PICKUP_POWER_BOMB;
        }

        Actor* actor = Actor_Spawn(&play->actorCtx, play, SamusPickup_GetActorId(), center.x,
                                   floorY + BOSS_DROP_ORIGIN_HEIGHT, center.z, 0, 0, 0, type);
        if (actor == nullptr) {
            continue;
        }
        SamusPickup& pickup = *reinterpret_cast<SamusPickup*>(actor);
        pickup.timer = BOSS_PICKUP_LIFETIME;
        pickup.settlePos = target;
        pickup.settling = true;
    }
}

static void SpawnMissilesAroundSamus(PlayState* play, s32 count) {
    const Player* player = GET_PLAYER(play);
    const Vec3f& center = player->actor.world.pos;
    const f32 floorY = (player->actor.floorHeight > BGCHECK_Y_MIN) ? player->actor.floorHeight : center.y;
    const s16 firstAngle = static_cast<s16>(Rand_CenteredFloat(65536.0f));

    for (s32 i = 0; i < count; i++) {
        const s16 angle = static_cast<s16>(firstAngle + (i * 0x10000 / count));
        Vec3f target = PlaceBossDrop(play, center, floorY, angle, BOSS_DROP_INNER_RADIUS);
        target.y += PICKUP_SPAWN_HEIGHT;
        Actor* actor = Actor_Spawn(&play->actorCtx, play, SamusPickup_GetActorId(), center.x,
                                   floorY + BOSS_DROP_ORIGIN_HEIGHT, center.z, 0, 0, 0, SAMUS_PICKUP_MISSILE);
        if (actor == nullptr) {
            continue;
        }
        SamusPickup& pickup = *reinterpret_cast<SamusPickup*>(actor);
        pickup.timer = BOSS_PICKUP_LIFETIME;
        pickup.settlePos = target;
        pickup.settling = true;
    }
}

// Volvagia takes about five Super Missile stuns, more than Samus's starting ammo, and his arena drops nothing, so each
// stun drops more missiles around her.
static void DropMissilesOnVolvagiaStun(void* refActor) {
    static bool sFaceExposed = false;
    const bool exposed = static_cast<BossFd*>(refActor)->faceExposed;
    if (exposed && !sFaceExposed && PlayableSamus_UsesSamusSkeleton(GET_PLAYER(gPlayState)->skelAnime)) {
        SpawnMissilesAroundSamus(gPlayState, VOLVAGIA_STUN_MISSILE_DROPS);
    }
    sFaceExposed = exposed;
}

// The big rocks Volvagia brings down can leave a missile where they land.
static void DropMissileFromVolvagiaRock(void* refActor) {
    const Actor& rock = *static_cast<Actor*>(refActor);
    if ((rock.params != VOLVAGIA_BIG_ROCK_PARAMS) || !(rock.bgCheckFlags & BGCHECKFLAG_GROUND) ||
        !PlayableSamus_UsesSamusSkeleton(GET_PLAYER(gPlayState)->skelAnime) ||
        !(SamusAbilities_Owns(SamusAbility::Missiles) || SamusAbilities_Owns(SamusAbility::SuperMissile)) ||
        (Rand_ZeroOne() >= VOLVAGIA_ROCK_DROP_CHANCE)) {
        return;
    }
    Actor_Spawn(&gPlayState->actorCtx, gPlayState, SamusPickup_GetActorId(), rock.world.pos.x,
                rock.floorHeight + PICKUP_SPAWN_HEIGHT, rock.world.pos.z, 0, 0, 0, SAMUS_PICKUP_MISSILE);
}

static void SamusPickupBurst_Init(Actor* thisx, PlayState* play) {
    SamusPickupBurst& burst = *reinterpret_cast<SamusPickupBurst*>(thisx);

    burst.delay = BOSS_DROP_MIN_DELAY;
    burst.freeFrames = 0;
}

// Waits for the boss's death cutscene to end, so the drops aren't missed or left to time out.
static void SamusPickupBurst_Update(Actor* thisx, PlayState* play) {
    SamusPickupBurst& burst = *reinterpret_cast<SamusPickupBurst*>(thisx);

    DECR(burst.delay);
    if (Player_InCsMode(play) || (play->csCtx.state != CS_STATE_IDLE) || (play->msgCtx.msgMode != MSGMODE_NONE)) {
        burst.freeFrames = 0;
        return;
    }

    burst.freeFrames++;
    if ((burst.delay > 0) || (burst.freeFrames < BOSS_DROP_FREE_FRAMES)) {
        return;
    }

    SpawnBossDrops(play, burst.actor.world.pos);
    Actor_Kill(&burst.actor);
}

[[nodiscard]] static s16 SamusPickupBurst_GetActorId() {
    static std::optional<s16> sActorId;

    if (!sActorId.has_value()) {
        ActorDBInit init;
        init.name = "En_Samus_Pickup_Burst";
        init.desc = "Samus Boss Drop Burst";
        init.category = ACTORCAT_MISC;
        init.flags = ACTOR_FLAG_UPDATE_CULLING_DISABLED;
        init.objectId = OBJECT_GAMEPLAY_KEEP;
        init.instanceSize = sizeof(SamusPickupBurst);
        init.init = SamusPickupBurst_Init;
        init.update = SamusPickupBurst_Update;
        sActorId = static_cast<s16>(ActorDB::Instance->AddEntry(init).entry.id);
    }

    return *sActorId;
}

static void QueueBossDrops(void* refActor) {
    const Actor* boss = static_cast<Actor*>(refActor);

    if ((boss->id == ACTOR_BOSS_GANON) || (boss->id == ACTOR_BOSS_GANON2) ||
        !PlayableSamus_UsesSamusSkeleton(GET_PLAYER(gPlayState)->skelAnime)) {
        return;
    }

    Actor_Spawn(&gPlayState->actorCtx, gPlayState, SamusPickupBurst_GetActorId(), boss->world.pos.x, boss->world.pos.y,
                boss->world.pos.z, 0, 0, 0, 0);
}

// Hearts, and ammo for items Samus doesn't use. Bomb drops become blue rupees (`SamusBombPickups.cpp`).
[[nodiscard]] static bool IsBlockedDrop(s16 dropId) {
    switch (dropId) {
        case ITEM00_HEART:
        case ITEM00_SEEDS:
        case ITEM00_ARROWS_SINGLE:
        case ITEM00_ARROWS_SMALL:
        case ITEM00_ARROWS_MEDIUM:
        case ITEM00_ARROWS_LARGE:
        case ITEM00_NUTS:
        case ITEM00_STICK:
            return true;
        default:
            return false;
    }
}

static void BlockUnusedDrop(va_list args, bool* should) {
    const s16 dropId = static_cast<s16>(va_arg(args, int));

    if ((gPlayState != nullptr) && PlayableSamus_UsesSamusSkeleton(GET_PLAYER(gPlayState)->skelAnime) &&
        IsBlockedDrop(dropId)) {
        *should = false;
    }
}

static void RegisterSamusPickups() {
    COND_HOOK(OnEnemyDefeat, CVAR_PLAYABLE_SAMUS_VALUE, DropPickupFromEnemy);
    COND_HOOK(OnBossDefeat, CVAR_PLAYABLE_SAMUS_VALUE, QueueBossDrops);
    COND_ID_HOOK(OnActorUpdate, ACTOR_BOSS_FD, CVAR_PLAYABLE_SAMUS_VALUE, DropMissilesOnVolvagiaStun);
    COND_ID_HOOK(OnActorDestroy, ACTOR_EN_VB_BALL, CVAR_PLAYABLE_SAMUS_VALUE, DropMissileFromVolvagiaRock);
    COND_VB_SHOULD(VB_DROP_COLLECTIBLE, CVAR_PLAYABLE_SAMUS_VALUE, { BlockUnusedDrop(args, should); });
    sSamusGlowTimer = 0;
    COND_ID_HOOK(ShouldActorDraw, ACTOR_PLAYER, CVAR_PLAYABLE_SAMUS_VALUE, TintSamusGlow);
    COND_ID_HOOK(OnActorDraw, ACTOR_PLAYER, CVAR_PLAYABLE_SAMUS_VALUE, UntintSamusGlow);
    COND_ID_HOOK(OnActorUpdate, ACTOR_PLAYER, CVAR_PLAYABLE_SAMUS_VALUE, [](void*) { DECR(sSamusGlowTimer); });
}

static RegisterShipInitFunc initFunc(RegisterSamusPickups, { CVAR_PLAYABLE_SAMUS_NAME });
