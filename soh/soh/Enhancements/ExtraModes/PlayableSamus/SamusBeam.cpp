#include <optional>

#include "soh/ActorDB.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusBeam.h"
#include "soh/ResourceManagerHelpers.h"
#include "soh/frame_interpolation.h"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "objects/gameplay_keep/gameplay_keep.h"
}

typedef struct SamusBeam {
    Actor actor;
    ColliderQuad collider;
    ColliderCylinder blastCollider;
    LightNode* lightNode;
    LightInfo lightInfo;
    s16 timer;
    s16 age;
    s16 impactTimer;
    bool blastActive;
} SamusBeam;

struct SamusShotInfo {
    u32 dmgFlags;
    f32 colliderHalfHeight;
    f32 drawScale;
    Color_RGB8 primColor;
    Color_RGB8 envColor;
    s16 flashLightRadius;
    s16 flightLightRadius;
    s16 impactLightRadius;
};

static constexpr SamusShotInfo sShotInfo[SAMUS_SHOT_MAX] = {
    { DMG_ARROW_NORMAL, 10.0f, 80.0f, { 255, 255, 200 }, { 255, 140, 0 }, 220, 90, 160 },
    { DMG_SPIN_MASTER, 25.0f, 200.0f, { 255, 255, 255 }, { 255, 210, 40 }, 320, 160, 420 },
    { DMG_EXPLOSIVE, 10.0f, 70.0f, { 255, 230, 200 }, { 255, 30, 0 }, 200, 100, 360 },
    { DMG_EXPLOSIVE, 14.0f, 100.0f, { 230, 255, 200 }, { 80, 255, 40 }, 260, 130, 480 },
    { DMG_ARROW_ICE, 10.0f, 80.0f, { 230, 250, 255 }, { 60, 160, 255 }, 220, 90, 160 },
    { DMG_ARROW_ICE, 25.0f, 200.0f, { 255, 255, 255 }, { 110, 200, 255 }, 320, 160, 420 },
};

static constexpr f32 BEAM_SPEED = 40.0f;
static constexpr f32 MUZZLE_FLASH_SCALE = 1.6f;
static constexpr s16 BEAM_LIFETIME = 20;
static constexpr s16 MUZZLE_FLASH_FRAMES = 4;
static constexpr s16 IMPACT_LIGHT_FRAMES = 10;
static constexpr s16 MISSILE_BLAST_FRAMES = 2;
static constexpr s32 CHARGED_IMPACT_SPARKLES = 12;
static constexpr f32 MISSILE_MODEL_SCALE = 0.2f;
static constexpr f32 SUPER_MISSILE_MODEL_SCALE = 0.3f;
static constexpr f32 MISSILE_MODEL_TIP_Y = 98.0f;
static constexpr f32 MISSILE_MODEL_LENGTH = 126.0f;
static constexpr s32 MISSILE_SMOKE_PUFFS = 3;

static ColliderQuadInit sColliderInit = {
    {
        COLTYPE_NONE,
        AT_ON | AT_TYPE_PLAYER,
        AC_NONE,
        OC1_NONE,
        OC2_TYPE_PLAYER,
        COLSHAPE_QUAD,
    },
    {
        ELEMTYPE_UNK2,
        { DMG_ARROW_NORMAL, 0x00, 0x01 },
        { 0xFFCFFFFF, 0x00, 0x00 },
        TOUCH_ON | TOUCH_NEAREST | TOUCH_SFX_NONE,
        BUMP_NONE,
        OCELEM_NONE,
    },
    { { { 0.0f, 0.0f, 0.0f }, { 0.0f, 0.0f, 0.0f }, { 0.0f, 0.0f, 0.0f }, { 0.0f, 0.0f, 0.0f } } },
};

static ColliderCylinderInit sBlastColliderInit = {
    {
        COLTYPE_NONE,
        AT_ON | AT_TYPE_PLAYER,
        AC_NONE,
        OC1_NONE,
        OC2_TYPE_PLAYER,
        COLSHAPE_CYLINDER,
    },
    {
        ELEMTYPE_UNK0,
        { DMG_EXPLOSIVE, 0x00, 0x08 },
        { 0xFFCFFFFF, 0x00, 0x00 },
        TOUCH_ON | TOUCH_SFX_NONE,
        BUMP_NONE,
        OCELEM_NONE,
    },
    { 60, 60, -30, { 0, 0, 0 } },
};

// A super missile's bigger blast also goes off on a direct hit, so a hit enemy takes both.
static constexpr Cylinder16 SUPER_MISSILE_BLAST_DIM = { 90, 90, -45, { 0, 0, 0 } };
static constexpr u8 SUPER_MISSILE_BLAST_DAMAGE = 0x10;

[[nodiscard]] static const SamusShotInfo& GetShotInfo(const SamusBeam& beam) {
    return sShotInfo[beam.actor.params];
}

[[nodiscard]] static bool IsMissile(const SamusBeam& beam) {
    return (beam.actor.params == SAMUS_SHOT_MISSILE) || (beam.actor.params == SAMUS_SHOT_SUPER_MISSILE);
}

static void SamusBeam_SetLight(SamusBeam& beam, s16 radius) {
    const Color_RGB8& color = GetShotInfo(beam).envColor;
    LightPoint& point = beam.lightInfo.params.point;

    point.x = static_cast<s16>(beam.actor.world.pos.x);
    point.y = static_cast<s16>(beam.actor.world.pos.y);
    point.z = static_cast<s16>(beam.actor.world.pos.z);
    Lights_PointSetColorAndRadius(&beam.lightInfo, color.r, color.g, color.b, radius);
}

static void SamusBeam_SpawnChargedImpactEffects(SamusBeam& beam, PlayState* play) {
    const bool ice = beam.actor.params == SAMUS_SHOT_CHARGED_ICE_BEAM;
    Vec3f zero = { 0.0f, 0.0f, 0.0f };
    Color_RGBA8 primColor = ice ? Color_RGBA8{ 240, 250, 255, 255 } : Color_RGBA8{ 255, 255, 230, 255 };
    Color_RGBA8 envColor = ice ? Color_RGBA8{ 80, 170, 255, 255 } : Color_RGBA8{ 255, 200, 0, 255 };

    EffectSsHitMark_SpawnCustomScale(play, 0, 400, &beam.actor.world.pos);
    EffectSsBlast_Spawn(play, &beam.actor.world.pos, &zero, &zero, &primColor, &envColor, 100, 450, 35, 10);

    for (s32 i = 0; i < CHARGED_IMPACT_SPARKLES; i++) {
        Vec3f velocity = { Rand_CenteredFloat(12.0f), Rand_CenteredFloat(12.0f), Rand_CenteredFloat(12.0f) };
        Vec3f accel = { 0.0f, -0.4f, 0.0f };
        EffectSsKiraKira_SpawnDispersed(play, &beam.actor.world.pos, &velocity, &accel, &primColor, &envColor, 2000,
                                        14);
    }

    SoundSource_PlaySfxAtFixedWorldPos(play, &beam.actor.world.pos, 40, NA_SE_IT_EXPLOSION_LIGHT);
}

static void SamusBeam_SpawnMissileExplosion(SamusBeam& beam, PlayState* play) {
    Vec3f velocity = { 0.0f, 0.0f, 0.0f };
    Vec3f accel = { 0.0f, 0.1f, 0.0f };

    EffectSsBomb2_SpawnLayered(play, &beam.actor.world.pos, &velocity, &accel,
                               (beam.actor.params == SAMUS_SHOT_SUPER_MISSILE) ? 160 : 100, 19);
    SoundSource_PlaySfxAtFixedWorldPos(play, &beam.actor.world.pos, 40, NA_SE_IT_BOMB_EXPLOSION);
}

static void SamusBeam_SpawnMissileTrail(SamusBeam& beam, PlayState* play) {
    static Vec3f smokeVelocity = { 0.0f, 0.6f, 0.0f };
    static Vec3f smokeAccel = { 0.0f, 0.1f, 0.0f };
    static Color_RGBA8 smokePrimColor = { 200, 200, 200, 255 };
    static Color_RGBA8 smokeEnvColor = { 90, 90, 90, 255 };
    static Vec3f flameVelocity = { 0.0f, 0.0f, 0.0f };
    static Color_RGBA8 flamePrimColor = { 255, 255, 100, 255 };
    static Color_RGBA8 flameEnvColor = { 255, 50, 0, 0 };
    const f32 tailOffset = MISSILE_MODEL_LENGTH * MISSILE_MODEL_SCALE / BEAM_SPEED;
    Vec3f tail;

    for (s32 i = 0; i < MISSILE_SMOKE_PUFFS; i++) {
        const f32 t = -(static_cast<f32>(i) / MISSILE_SMOKE_PUFFS + tailOffset);
        Vec3f pos = {
            beam.actor.world.pos.x + beam.actor.velocity.x * t + Rand_CenteredFloat(4.0f),
            beam.actor.world.pos.y + beam.actor.velocity.y * t + Rand_CenteredFloat(4.0f),
            beam.actor.world.pos.z + beam.actor.velocity.z * t + Rand_CenteredFloat(4.0f),
        };
        func_8002836C(play, &pos, &smokeVelocity, &smokeAccel, &smokePrimColor, &smokeEnvColor, 120, 20, 12);
    }

    tail.x = beam.actor.world.pos.x - beam.actor.velocity.x * tailOffset;
    tail.y = beam.actor.world.pos.y - beam.actor.velocity.y * tailOffset;
    tail.z = beam.actor.world.pos.z - beam.actor.velocity.z * tailOffset;
    func_8002836C(play, &tail, &flameVelocity, &flameVelocity, &flamePrimColor, &flameEnvColor, 80, 0, 6);
}

static void SamusBeam_Impact(SamusBeam& beam, PlayState* play, bool hitActor) {
    switch (beam.actor.params) {
        case SAMUS_SHOT_CHARGED_BEAM:
        case SAMUS_SHOT_CHARGED_ICE_BEAM:
            SamusBeam_SpawnChargedImpactEffects(beam, play);
            break;
        case SAMUS_SHOT_MISSILE:
            SamusBeam_SpawnMissileExplosion(beam, play);
            beam.blastActive = !hitActor;
            break;
        case SAMUS_SHOT_SUPER_MISSILE:
            SamusBeam_SpawnMissileExplosion(beam, play);
            beam.blastActive = true;
            break;
        default:
            EffectSsHitMark_SpawnCustomScale(play, 0, 150, &beam.actor.world.pos);
            SoundSource_PlaySfxAtFixedWorldPos(play, &beam.actor.world.pos, 20, NA_SE_IT_SLING_REFLECT);
            break;
    }

    beam.impactTimer = IMPACT_LIGHT_FRAMES;
    beam.actor.speedXZ = 0.0f;
    beam.actor.velocity = { 0.0f, 0.0f, 0.0f };
    beam.actor.draw = nullptr;
    SamusBeam_SetLight(beam, GetShotInfo(beam).impactLightRadius);
}

static void SamusBeam_UpdateImpact(SamusBeam& beam, PlayState* play) {
    if (DECR(beam.impactTimer) == 0) {
        Actor_Kill(&beam.actor);
        return;
    }

    SamusBeam_SetLight(beam, GetShotInfo(beam).impactLightRadius * beam.impactTimer / IMPACT_LIGHT_FRAMES);

    if (beam.blastActive && (beam.impactTimer > IMPACT_LIGHT_FRAMES - MISSILE_BLAST_FRAMES)) {
        Collider_UpdateCylinder(&beam.actor, &beam.blastCollider);
        CollisionCheck_SetAT(play, &play->colChkCtx, &beam.blastCollider.base);
    }
}

static void SamusBeam_UpdateCollider(SamusBeam& beam, PlayState* play) {
    const f32 halfHeight = GetShotInfo(beam).colliderHalfHeight;
    Vec3f prevTop = beam.actor.prevPos;
    Vec3f prevBottom = beam.actor.prevPos;
    Vec3f top = beam.actor.world.pos;
    Vec3f bottom = beam.actor.world.pos;

    prevTop.y += halfHeight;
    prevBottom.y -= halfHeight;
    top.y += halfHeight;
    bottom.y -= halfHeight;

    Collider_SetQuadVertices(&beam.collider, &bottom, &top, &prevBottom, &prevTop);
    CollisionCheck_SetAT(play, &play->colChkCtx, &beam.collider.base);
}

static void SamusBeam_UpdateFlightLight(SamusBeam& beam) {
    const SamusShotInfo& info = GetShotInfo(beam);
    const s16 flashFrames = MAX(MUZZLE_FLASH_FRAMES - beam.age, 0);

    SamusBeam_SetLight(beam, info.flightLightRadius +
                                 (info.flashLightRadius - info.flightLightRadius) * flashFrames / MUZZLE_FLASH_FRAMES);
}

static void SamusBeam_Init(Actor* thisx, PlayState* play) {
    SamusBeam& beam = *reinterpret_cast<SamusBeam*>(thisx);

    if ((beam.actor.params < 0) || (beam.actor.params >= SAMUS_SHOT_MAX)) {
        beam.actor.params = SAMUS_SHOT_POWER_BEAM;
    }

    Collider_InitQuad(play, &beam.collider);
    Collider_SetQuad(play, &beam.collider, &beam.actor, &sColliderInit);
    beam.collider.info.toucher.dmgFlags = GetShotInfo(beam).dmgFlags;
    Collider_InitCylinder(play, &beam.blastCollider);
    Collider_SetCylinder(play, &beam.blastCollider, &beam.actor, &sBlastColliderInit);
    if (beam.actor.params == SAMUS_SHOT_SUPER_MISSILE) {
        beam.blastCollider.dim = SUPER_MISSILE_BLAST_DIM;
        beam.blastCollider.info.toucher.damage = SUPER_MISSILE_BLAST_DAMAGE;
    }

    Lights_PointGlowSetInfo(&beam.lightInfo, 0, 0, 0, 255, 255, 255, 0);
    beam.lightNode = LightContext_InsertLight(play, &play->lightCtx, &beam.lightInfo);
    SamusBeam_UpdateFlightLight(beam);

    beam.timer = BEAM_LIFETIME;
    beam.age = 0;
    beam.impactTimer = 0;
    beam.blastActive = false;
    beam.actor.gravity = 0.0f;
    Actor_SetProjectileSpeed(&beam.actor, BEAM_SPEED);
    beam.actor.shape.rot = { 0, 0, 0 };
}

static void SamusBeam_Destroy(Actor* thisx, PlayState* play) {
    SamusBeam& beam = *reinterpret_cast<SamusBeam*>(thisx);

    LightContext_RemoveLight(play, &play->lightCtx, beam.lightNode);
    Collider_DestroyQuad(play, &beam.collider);
    Collider_DestroyCylinder(play, &beam.blastCollider);
}

static void SamusBeam_Update(Actor* thisx, PlayState* play) {
    SamusBeam& beam = *reinterpret_cast<SamusBeam*>(thisx);

    if (beam.impactTimer != 0) {
        SamusBeam_UpdateImpact(beam, play);
        return;
    }

    if (beam.collider.base.atFlags & AT_HIT) {
        SamusBeam_Impact(beam, play, true);
        return;
    }

    if (DECR(beam.timer) == 0) {
        Actor_Kill(&beam.actor);
        return;
    }

    // The first frame holds at the muzzle so the flash is drawn at the gun.
    if (beam.age++ == 0) {
        SamusBeam_UpdateFlightLight(beam);
        return;
    }

    Actor_MoveXZGravity(&beam.actor);

    Vec3f hitPoint;
    CollisionPoly* hitPoly = nullptr;
    s32 bgId = 0;
    if (BgCheck_ProjectileLineTest(&play->colCtx, &beam.actor.prevPos, &beam.actor.world.pos, &hitPoint, &hitPoly, true,
                                   true, true, true, &bgId)) {
        beam.actor.world.pos = hitPoint;
        SamusBeam_Impact(beam, play, false);
        return;
    }

    if (IsMissile(beam)) {
        SamusBeam_SpawnMissileTrail(beam, play);
    }
    SamusBeam_UpdateFlightLight(beam);
    SamusBeam_UpdateCollider(beam, play);
}

static void SamusBeam_DrawMissileModel(const SamusBeam& beam, PlayState* play, Gfx* dList) {
    OPEN_DISPS(play->state.gfxCtx);

    Gfx_SetupDL_25Opa(play->state.gfxCtx);
    Matrix_Translate(beam.actor.world.pos.x, beam.actor.world.pos.y, beam.actor.world.pos.z, MTXMODE_NEW);
    Matrix_RotateY(BINANG_TO_RAD(beam.actor.world.rot.y), MTXMODE_APPLY);
    Matrix_RotateX(BINANG_TO_RAD(beam.actor.world.rot.x), MTXMODE_APPLY);
    // The model points along +Y; turn it to face +Z and put its tip at the actor.
    Matrix_RotateX(M_PI / 2, MTXMODE_APPLY);
    const f32 scale = (beam.actor.params == SAMUS_SHOT_SUPER_MISSILE) ? SUPER_MISSILE_MODEL_SCALE : MISSILE_MODEL_SCALE;
    Matrix_Scale(scale, scale, scale, MTXMODE_APPLY);
    Matrix_Translate(0.0f, -MISSILE_MODEL_TIP_Y, 0.0f, MTXMODE_APPLY);
    gSPMatrix(POLY_OPA_DISP++, MATRIX_NEWMTX(play->state.gfxCtx), G_MTX_NOPUSH | G_MTX_LOAD | G_MTX_MODELVIEW);
    gSPDisplayList(POLY_OPA_DISP++, dList);

    CLOSE_DISPS(play->state.gfxCtx);
}

static void SamusBeam_Draw(Actor* thisx, PlayState* play) {
    const SamusBeam& beam = *reinterpret_cast<SamusBeam*>(thisx);

    if (IsMissile(beam)) {
        Gfx* missileDL = ResourceMgr_LoadGfxByName(PLAYABLE_SAMUS_MISSILE_DL_PATH);
        if (missileDL != nullptr) {
            SamusBeam_DrawMissileModel(beam, play, missileDL);
            return;
        }
    }

    const SamusShotInfo& info = GetShotInfo(beam);
    const f32 scale = info.drawScale * ((beam.age <= 1) ? MUZZLE_FLASH_SCALE : 1.0f);

    OPEN_DISPS(play->state.gfxCtx);

    Gfx_SetupDL_25Xlu2(play->state.gfxCtx);
    gDPSetPrimColor(POLY_XLU_DISP++, 0, 0, info.primColor.r, info.primColor.g, info.primColor.b, 255);
    gDPSetEnvColor(POLY_XLU_DISP++, info.envColor.r, info.envColor.g, info.envColor.b, 255);

    Matrix_Mult(&play->billboardMtxF, MTXMODE_APPLY);
    Matrix_RotateZ(((play->gameplayFrames & 0xFF) * 4000) * (M_PI / 0x8000), MTXMODE_APPLY);
    Matrix_Scale(scale, scale, scale, MTXMODE_APPLY);
    gSPMatrix(POLY_XLU_DISP++, MATRIX_NEWMTX(play->state.gfxCtx), G_MTX_NOPUSH | G_MTX_LOAD | G_MTX_MODELVIEW);
    gSPDisplayList(POLY_XLU_DISP++, ResourceMgr_LoadGfxByName(gEffSparklesDL));

    CLOSE_DISPS(play->state.gfxCtx);
}

s16 SamusBeam_GetActorId() {
    static std::optional<s16> sActorId;

    if (!sActorId.has_value()) {
        ActorDBInit init;
        init.name = "En_Samus_Beam";
        init.desc = "Samus Arm Cannon Shot";
        init.category = ACTORCAT_ITEMACTION;
        init.flags = ACTOR_FLAG_UPDATE_CULLING_DISABLED | ACTOR_FLAG_DRAW_CULLING_DISABLED;
        init.objectId = OBJECT_GAMEPLAY_KEEP;
        init.instanceSize = sizeof(SamusBeam);
        init.init = SamusBeam_Init;
        init.destroy = SamusBeam_Destroy;
        init.update = SamusBeam_Update;
        init.draw = SamusBeam_Draw;
        sActorId = static_cast<s16>(ActorDB::Instance->AddEntry(init).entry.id);
    }

    return *sActorId;
}
