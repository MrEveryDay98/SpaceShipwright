#include <cmath>
#include <optional>

#include "soh/ActorDB.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/ArmCannon.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusAbilities.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusChargeOrb.h"
#include "soh/ResourceManagerHelpers.h"
#include "soh/frame_interpolation.h"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "objects/gameplay_keep/gameplay_keep.h"
}

static constexpr f32 ORB_MIN_SCALE = 0.15f;
static constexpr f32 ORB_MAX_SCALE = 0.7f;
static constexpr f32 ORB_PULSE_AMOUNT = 0.2f;
static constexpr s16 ORB_MIN_LIGHT_RADIUS = 60;
static constexpr s16 ORB_MAX_LIGHT_RADIUS = 200;

struct OrbColors {
    Color_RGB8 prim;
    Color_RGB8 charging;
    Color_RGB8 charged;
};

// Gold, or the Power Beam's orange and green from the Master Sword's and Biggoron's Sword's power.
static constexpr OrbColors GOLD_ORB = { { 255, 255, 220 }, { 255, 140, 0 }, { 255, 230, 60 } };
static constexpr OrbColors MASTER_SWORD_ORB = { { 255, 230, 190 }, { 255, 80, 0 }, { 255, 130, 20 } };
static constexpr OrbColors BIG_SWORD_ORB = { { 230, 255, 220 }, { 30, 200, 40 }, { 90, 255, 90 } };
static constexpr OrbColors ICE_ORB = { { 235, 250, 255 }, { 60, 140, 255 }, { 120, 210, 255 } };
static constexpr OrbColors FIRE_ORB = { { 255, 235, 170 }, { 255, 50, 0 }, { 255, 120, 20 } };
static constexpr OrbColors LIGHT_ORB = { { 255, 255, 240 }, { 230, 200, 80 }, { 255, 245, 160 } };

// The orb takes the colors of the shot the charge will fire.
[[nodiscard]] static const OrbColors& GetOrbColors() {
    switch (ArmCannon_GetChargedShotBeam()) {
        case SamusBeamKind::Ice:
            return ICE_ORB;
        case SamusBeamKind::Fire:
            return FIRE_ORB;
        case SamusBeamKind::Light:
            return LIGHT_ORB;
        default:
            break;
    }
    switch (SamusAbilities_GetSwordPower()) {
        case SamusSwordPower::MasterSword:
            return MASTER_SWORD_ORB;
        case SamusSwordPower::BigSword:
            return BIG_SWORD_ORB;
        default:
            return GOLD_ORB;
    }
}

typedef struct SamusChargeOrb {
    Actor actor;
    LightNode* lightNode;
    LightInfo lightInfo;
} SamusChargeOrb;

static void SamusChargeOrb_UpdateLight(SamusChargeOrb& orb, f32 progress) {
    const f32 flicker = 0.7f + Rand_ZeroOne() * 0.3f;
    const s16 radius =
        static_cast<s16>((ORB_MIN_LIGHT_RADIUS + (ORB_MAX_LIGHT_RADIUS - ORB_MIN_LIGHT_RADIUS) * progress) * flicker);
    LightPoint& point = orb.lightInfo.params.point;

    point.x = static_cast<s16>(orb.actor.world.pos.x);
    point.y = static_cast<s16>(orb.actor.world.pos.y);
    point.z = static_cast<s16>(orb.actor.world.pos.z);
    const Color_RGB8& color = (progress >= 1.0f) ? GetOrbColors().charged : GetOrbColors().charging;
    Lights_PointSetColorAndRadius(&orb.lightInfo, static_cast<u8>(color.r * flicker),
                                  static_cast<u8>(color.g * flicker), static_cast<u8>(color.b * flicker), radius);
}

static void SamusChargeOrb_Init(Actor* thisx, PlayState* play) {
    SamusChargeOrb& orb = *reinterpret_cast<SamusChargeOrb*>(thisx);

    Lights_PointGlowSetInfo(&orb.lightInfo, 0, 0, 0, 255, 150, 40, 0);
    orb.lightNode = LightContext_InsertLight(play, &play->lightCtx, &orb.lightInfo);
}

static void SamusChargeOrb_Destroy(Actor* thisx, PlayState* play) {
    SamusChargeOrb& orb = *reinterpret_cast<SamusChargeOrb*>(thisx);

    LightContext_RemoveLight(play, &play->lightCtx, orb.lightNode);
}

static void SamusChargeOrb_Update(Actor* thisx, PlayState* play) {
    if (!ArmCannon_IsCharging()) {
        Actor_Kill(thisx);
    }
}

static void SamusChargeOrb_Draw(Actor* thisx, PlayState* play) {
    const f32 progress = ArmCannon_GetChargeProgress();
    const bool fullyCharged = progress >= 1.0f;
    const f32 pulse = 1.0f + ORB_PULSE_AMOUNT * sinf(play->gameplayFrames * (fullyCharged ? 1.2f : 0.6f));
    const f32 scale = (ORB_MIN_SCALE + (ORB_MAX_SCALE - ORB_MIN_SCALE) * progress) * pulse;
    const s32 spinSpeed = fullyCharged ? 9000 : 4000;

    thisx->world.pos = ArmCannon_GetCannonTip(*GET_PLAYER(play));
    SamusChargeOrb_UpdateLight(*reinterpret_cast<SamusChargeOrb*>(thisx), progress);

    OPEN_DISPS(play->state.gfxCtx);

    Gfx_SetupDL_25Xlu2(play->state.gfxCtx);
    const OrbColors& colors = GetOrbColors();
    const Color_RGB8& env = fullyCharged ? colors.charged : colors.charging;
    gDPSetPrimColor(POLY_XLU_DISP++, 0, 0, colors.prim.r, colors.prim.g, colors.prim.b, 255);
    gDPSetEnvColor(POLY_XLU_DISP++, env.r, env.g, env.b, 255);

    Matrix_Translate(thisx->world.pos.x, thisx->world.pos.y, thisx->world.pos.z, MTXMODE_NEW);
    Matrix_Mult(&play->billboardMtxF, MTXMODE_APPLY);
    Matrix_RotateZ(((play->gameplayFrames * spinSpeed) & 0xFFFF) * (M_PI / 0x8000), MTXMODE_APPLY);
    Matrix_Scale(scale, scale, scale, MTXMODE_APPLY);
    gSPMatrix(POLY_XLU_DISP++, MATRIX_NEWMTX(play->state.gfxCtx), G_MTX_NOPUSH | G_MTX_LOAD | G_MTX_MODELVIEW);
    gSPDisplayList(POLY_XLU_DISP++, ResourceMgr_LoadGfxByName(gEffSparklesDL));

    CLOSE_DISPS(play->state.gfxCtx);
}

s16 SamusChargeOrb_GetActorId() {
    static std::optional<s16> sActorId;

    if (!sActorId.has_value()) {
        ActorDBInit init;
        init.name = "En_Samus_Charge";
        init.desc = "Samus Charge Beam Orb";
        init.category = ACTORCAT_ITEMACTION;
        init.flags = ACTOR_FLAG_UPDATE_CULLING_DISABLED | ACTOR_FLAG_DRAW_CULLING_DISABLED;
        init.objectId = OBJECT_GAMEPLAY_KEEP;
        init.instanceSize = sizeof(SamusChargeOrb);
        init.init = SamusChargeOrb_Init;
        init.destroy = SamusChargeOrb_Destroy;
        init.update = SamusChargeOrb_Update;
        init.draw = SamusChargeOrb_Draw;
        sActorId = static_cast<s16>(ActorDB::Instance->AddEntry(init).entry.id);
    }

    return *sActorId;
}
