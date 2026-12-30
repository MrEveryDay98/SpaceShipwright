#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <optional>
#include <vector>

#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/ActorDB.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusReflection.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusAbilities.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusSwordPower.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusBeam.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusFreeze.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ResourceManagerHelpers.h"
#include "soh/ShipInit.hpp"
#include "soh/frame_interpolation.h"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "objects/gameplay_keep/gameplay_keep.h"
#include "overlays/actors/ovl_En_Okuta/z_en_okuta.h"
#include "overlays/actors/ovl_En_Wood02/z_en_wood02.h"
#include "overlays/actors/ovl_Obj_Syokudai/z_obj_syokudai.h"
extern PlayState* gPlayState;
}

typedef struct SamusBeam {
    Actor actor;
    ColliderQuad collider;
    ColliderQuad crossCollider;
    ColliderCylinder blastCollider;
    LightNode* lightNode;
    LightInfo lightInfo;
    const Actor* passedTorch;
    s16 timer;
    s16 age;
    s16 impactTimer;
    bool blastActive;
    bool missileAlight;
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

// Beams are also Master Sword slashes, so whatever only a sword can hit accepts them, and slingshot shots, so slingshot
// targets react. Damage tables use the highest flag: the Power Beam does slash damage, the others keep their element.
// Fire shots leave out the slingshot, like the Fire Arrows: shells that deflect slingshot shots, such as a Freezard's,
// would otherwise block them. Super missiles also count as hammer hits; enemies take a multiple of the explosive damage
// instead (SamusMissileHits).
static constexpr u32 BEAM_FLAGS = DMG_SLASH_MASTER | DMG_SLINGSHOT;
static constexpr u32 FIRE_BEAM_FLAGS = DMG_ARROW_FIRE | DMG_SLASH_MASTER;
static constexpr SamusShotInfo sShotInfo[SAMUS_SHOT_MAX] = {
    { DMG_ARROW_NORMAL | BEAM_FLAGS, 10.0f, 80.0f, { 255, 255, 200 }, { 255, 140, 0 }, 220, 90, 160 },
    { DMG_SPIN_MASTER | BEAM_FLAGS, 25.0f, 200.0f, { 255, 255, 255 }, { 255, 210, 40 }, 320, 160, 420 },
    { DMG_EXPLOSIVE, 10.0f, 70.0f, { 255, 230, 200 }, { 255, 30, 0 }, 200, 100, 360 },
    { DMG_EXPLOSIVE | DMG_HAMMER_SWING, 14.0f, 100.0f, { 230, 255, 200 }, { 80, 255, 40 }, 260, 130, 480 },
    { DMG_ARROW_ICE | BEAM_FLAGS, 10.0f, 80.0f, { 230, 250, 255 }, { 60, 160, 255 }, 220, 90, 160 },
    { DMG_ARROW_ICE | BEAM_FLAGS, 25.0f, 200.0f, { 255, 255, 255 }, { 110, 200, 255 }, 320, 160, 420 },
    { FIRE_BEAM_FLAGS, 10.0f, 50.0f, { 255, 220, 90 }, { 255, 40, 0 }, 220, 110, 200 },
    { FIRE_BEAM_FLAGS, 25.0f, 120.0f, { 255, 245, 170 }, { 255, 80, 0 }, 320, 180, 450 },
    { DMG_ARROW_LIGHT | BEAM_FLAGS, 8.0f, 60.0f, { 255, 255, 240 }, { 255, 230, 120 }, 260, 140, 220 },
    { DMG_UNBLOCKABLE, 10.0f, 80.0f, { 230, 250, 255 }, { 60, 160, 255 }, 220, 90, 160 },
};

[[nodiscard]] static constexpr SamusShotInfo WithColors(SamusShotInfo info, Color_RGB8 primColor, Color_RGB8 envColor) {
    info.primColor = primColor;
    info.envColor = envColor;
    return info;
}

// The Power Beam turns orange with the Master Sword's power and green with the Biggoron's Sword's.
static constexpr SamusShotInfo sMasterPowerBeamInfo =
    WithColors(sShotInfo[SAMUS_SHOT_POWER_BEAM], { 255, 215, 150 }, { 255, 80, 0 });
static constexpr SamusShotInfo sMasterChargedBeamInfo =
    WithColors(sShotInfo[SAMUS_SHOT_CHARGED_BEAM], { 255, 245, 220 }, { 255, 110, 0 });
static constexpr SamusShotInfo sBigSwordPowerBeamInfo =
    WithColors(sShotInfo[SAMUS_SHOT_POWER_BEAM], { 220, 255, 200 }, { 30, 255, 40 });
static constexpr SamusShotInfo sBigSwordChargedBeamInfo =
    WithColors(sShotInfo[SAMUS_SHOT_CHARGED_BEAM], { 240, 255, 230 }, { 70, 255, 70 });

static constexpr f32 BEAM_SPEED = 40.0f;
static constexpr f32 LIGHT_BEAM_SPEED = 240.0f;
static constexpr f32 LIGHT_RAY_WIDTH = 2.0f;
static constexpr f32 LIGHT_RAY_GLOW_WIDTH = 5.0f;
static constexpr f32 LIGHT_RAY_TEXELS_PER_UNIT = 0.75f;
static constexpr f32 LIGHT_RAY_MAX_TEXELS = 1000.0f;
static constexpr s16 LIGHT_RAY_FADE_FRAMES = 4;
static constexpr f32 MUZZLE_FLASH_SCALE = 1.6f;
static constexpr s16 BEAM_LIFETIME = 20;
static constexpr s16 SHORT_BEAM_LIFETIME = 5;
static constexpr s32 FIZZLE_SPARKLES = 5;
static constexpr f32 WALL_HIT_REACH = 15.0f;
static constexpr s16 MUZZLE_FLASH_FRAMES = 4;
static constexpr s16 IMPACT_LIGHT_FRAMES = 10;
static constexpr s16 MISSILE_BLAST_FRAMES = 2;
static constexpr s32 CHARGED_IMPACT_SPARKLES = 12;
static constexpr f32 MISSILE_MODEL_SCALE = 0.2f;
static constexpr f32 SUPER_MISSILE_MODEL_SCALE = 0.3f;
static constexpr f32 MISSILE_MODEL_TIP_Y = 98.0f;
static constexpr f32 MISSILE_MODEL_LENGTH = 126.0f;
static constexpr s32 MISSILE_SMOKE_PUFFS = 3;
static constexpr s32 MISSILE_LAUNCH_SMOKE_PUFFS = 8;
static constexpr s32 MISSILE_LAUNCH_SPARKS = 10;
static constexpr s32 ICE_TRAIL_SPARKLES = 2;
static constexpr s32 CHARGED_ICE_TRAIL_SPARKLES = 5;
static constexpr s32 ICE_IMPACT_SHARDS = 7;
static constexpr s32 CHARGED_ICE_IMPACT_SHARDS = 16;
// A charged Ice Beam shot bursts where it lands, freezing enemies around it.
static constexpr f32 ICE_BURST_RADIUS = 120.0f;
static constexpr s32 ICE_BURST_RING_SHARDS = 24;
// The burst is centered this far back along the shot, off the wall it hit, so its sight lines start in the open.
static constexpr f32 ICE_BURST_PULLBACK = 10.0f;
static constexpr f32 ICE_HALO_SCALE = 1.7f;
static constexpr u8 ICE_HALO_ALPHA = 110;
// The flame display list points up from its base; it's laid along the shot with the base at the head. Relative to the
// actor's 0.01 scale.
static constexpr f32 FIRE_FLAME_WIDTH = 0.5f;
static constexpr f32 FIRE_FLAME_LENGTH = 1.2f;
static constexpr f32 CHARGED_FIRE_FLAME_SCALE = 1.8f;
static constexpr s32 FIRE_TRAIL_EMBERS = 2;
static constexpr s32 CHARGED_FIRE_TRAIL_EMBERS = 5;
static constexpr s32 FIRE_IMPACT_PUFFS = 5;
static constexpr s32 CHARGED_FIRE_IMPACT_PUFFS = 10;
static constexpr s16 WOUND_FLASH_FRAMES = 8;
// Half a heart, as a Freezard's breath does.
static constexpr u8 REFLECTED_ICE_DAMAGE = 8;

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

[[nodiscard]] static const SamusShotInfo& GetShotInfo(const SamusBeam& beam) {
    const bool charged = beam.actor.params == SAMUS_SHOT_CHARGED_BEAM;
    if ((beam.actor.params == SAMUS_SHOT_POWER_BEAM) || charged) {
        switch (SamusAbilities_GetSwordPower()) {
            case SamusSwordPower::MasterSword:
                return charged ? sMasterChargedBeamInfo : sMasterPowerBeamInfo;
            case SamusSwordPower::BigSword:
                return charged ? sBigSwordChargedBeamInfo : sBigSwordPowerBeamInfo;
            default:
                break;
        }
    }
    return sShotInfo[beam.actor.params];
}

[[nodiscard]] static bool IsMissile(const SamusBeam& beam) {
    return (beam.actor.params == SAMUS_SHOT_MISSILE) || (beam.actor.params == SAMUS_SHOT_SUPER_MISSILE);
}

[[nodiscard]] static bool IsReflected(const SamusBeam& beam) {
    return beam.actor.params == SAMUS_SHOT_REFLECTED_ICE_BEAM;
}

[[nodiscard]] static bool IsIceShot(const SamusBeam& beam) {
    return (beam.actor.params == SAMUS_SHOT_ICE_BEAM) || (beam.actor.params == SAMUS_SHOT_CHARGED_ICE_BEAM) ||
           IsReflected(beam);
}

[[nodiscard]] static bool IsFireShot(const SamusBeam& beam) {
    return (beam.actor.params == SAMUS_SHOT_FIRE_BEAM) || (beam.actor.params == SAMUS_SHOT_CHARGED_FIRE_BEAM);
}

[[nodiscard]] static bool IsLightShot(const SamusBeam& beam) {
    return beam.actor.params == SAMUS_SHOT_LIGHT_BEAM;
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
    const bool fire = beam.actor.params == SAMUS_SHOT_CHARGED_FIRE_BEAM;
    Vec3f zero = { 0.0f, 0.0f, 0.0f };
    const SamusShotInfo& info = GetShotInfo(beam);
    Color_RGBA8 primColor = ice    ? Color_RGBA8{ 240, 250, 255, 255 }
                            : fire ? Color_RGBA8{ 255, 230, 120, 255 }
                                   : Color_RGBA8{ info.primColor.r, info.primColor.g, info.primColor.b, 255 };
    Color_RGBA8 envColor = ice    ? Color_RGBA8{ 80, 170, 255, 255 }
                           : fire ? Color_RGBA8{ 255, 50, 0, 255 }
                                  : Color_RGBA8{ info.envColor.r, info.envColor.g, info.envColor.b, 255 };

    EffectSsHitMark_SpawnCustomScale(play, 0, 400, &beam.actor.world.pos);
    EffectSsBlast_Spawn(play, &beam.actor.world.pos, &zero, &zero, &primColor, &envColor, 100, 450, 35, 10);

    for (s32 i = 0; i < CHARGED_IMPACT_SPARKLES; i++) {
        Vec3f velocity = { Rand_CenteredFloat(12.0f), Rand_CenteredFloat(12.0f), Rand_CenteredFloat(12.0f) };
        Vec3f accel = { 0.0f, -0.4f, 0.0f };
        EffectSsKiraKira_SpawnDispersed(play, &beam.actor.world.pos, &velocity, &accel, &primColor, &envColor, 2000,
                                        14);
    }

    SoundSource_PlaySfxAtFixedWorldPos(play, &beam.actor.world.pos, 40,
                                       ice    ? NA_SE_IT_EXPLOSION_ICE
                                       : fire ? NA_SE_IT_EXPLOSION_FRAME
                                              : NA_SE_IT_EXPLOSION_LIGHT);
}

static void SamusBeam_SpawnFireImpactEffects(SamusBeam& beam, PlayState* play) {
    static Color_RGBA8 flamePrimColor = { 255, 210, 60, 255 };
    static Color_RGBA8 flameEnvColor = { 255, 30, 0, 255 };
    static Color_RGBA8 emberPrimColor = { 255, 240, 150, 255 };
    static Color_RGBA8 emberEnvColor = { 255, 60, 0, 255 };
    const bool charged = beam.actor.params == SAMUS_SHOT_CHARGED_FIRE_BEAM;
    const f32 force = charged ? 1.5f : 1.0f;

    for (s32 i = 0; i < (charged ? CHARGED_FIRE_IMPACT_PUFFS : FIRE_IMPACT_PUFFS); i++) {
        Vec3f velocity = { Rand_CenteredFloat(4.0f) * force, (Rand_ZeroFloat(2.0f) + 1.0f) * force,
                           Rand_CenteredFloat(4.0f) * force };
        Vec3f accel = { 0.0f, 0.2f, 0.0f };
        func_8002836C(play, &beam.actor.world.pos, &velocity, &accel, &flamePrimColor, &flameEnvColor,
                      charged ? 160 : 100, 10, 10);

        Vec3f emberVelocity = { Rand_CenteredFloat(8.0f) * force, (Rand_ZeroFloat(6.0f) + 2.0f) * force,
                                Rand_CenteredFloat(8.0f) * force };
        Vec3f emberAccel = { 0.0f, -0.4f, 0.0f };
        EffectSsKiraKira_SpawnDispersed(play, &beam.actor.world.pos, &emberVelocity, &emberAccel, &emberPrimColor,
                                        &emberEnvColor, 1000, 12);
    }

    if (!charged) {
        SoundSource_PlaySfxAtFixedWorldPos(play, &beam.actor.world.pos, 20, NA_SE_EV_FLAME_IGNITION);
    }
}

static void SamusBeam_SpawnFireTrail(SamusBeam& beam, PlayState* play) {
    static Color_RGBA8 flamePrimColor = { 255, 200, 50, 255 };
    static Color_RGBA8 flameEnvColor = { 255, 30, 0, 0 };
    static Color_RGBA8 emberPrimColor = { 255, 230, 120, 255 };
    static Color_RGBA8 emberEnvColor = { 255, 50, 0, 255 };
    static Vec3f flameVelocity = { 0.0f, 0.5f, 0.0f };
    static Vec3f flameAccel = { 0.0f, 0.1f, 0.0f };
    const bool charged = beam.actor.params == SAMUS_SHOT_CHARGED_FIRE_BEAM;
    const f32 spread = charged ? 16.0f : 8.0f;

    for (s32 i = 0; i < (charged ? CHARGED_FIRE_TRAIL_EMBERS : FIRE_TRAIL_EMBERS); i++) {
        const f32 t = -Rand_ZeroOne();
        Vec3f pos = { beam.actor.world.pos.x + beam.actor.velocity.x * t + Rand_CenteredFloat(spread),
                      beam.actor.world.pos.y + beam.actor.velocity.y * t + Rand_CenteredFloat(spread),
                      beam.actor.world.pos.z + beam.actor.velocity.z * t + Rand_CenteredFloat(spread) };
        Vec3f velocity = { Rand_CenteredFloat(1.5f), Rand_ZeroFloat(1.5f), Rand_CenteredFloat(1.5f) };
        Vec3f accel = { 0.0f, 0.1f, 0.0f };
        EffectSsKiraKira_SpawnDispersed(play, &pos, &velocity, &accel, &emberPrimColor, &emberEnvColor,
                                        charged ? 1400 : 900, charged ? 12 : 8);
    }

    Vec3f flamePos = { beam.actor.world.pos.x - beam.actor.velocity.x * 0.6f,
                       beam.actor.world.pos.y - beam.actor.velocity.y * 0.6f,
                       beam.actor.world.pos.z - beam.actor.velocity.z * 0.6f };
    func_8002836C(play, &flamePos, &flameVelocity, &flameAccel, &flamePrimColor, &flameEnvColor, charged ? 120 : 70, 0,
                  8);
}

static void SamusBeam_SpawnIceImpactEffects(SamusBeam& beam, PlayState* play) {
    static Color_RGBA8 shardPrimColor = { 155, 255, 255, 255 };
    static Color_RGBA8 shardEnvColor = { 200, 200, 200, 255 };
    static Color_RGBA8 sparklePrimColor = { 255, 255, 255, 255 };
    static Color_RGBA8 sparkleEnvColor = { 80, 180, 255, 255 };
    const bool charged = beam.actor.params == SAMUS_SHOT_CHARGED_ICE_BEAM;
    const f32 force = charged ? 1.4f : 1.0f;

    for (s32 i = 0; i < (charged ? CHARGED_ICE_IMPACT_SHARDS : ICE_IMPACT_SHARDS); i++) {
        Vec3f pos = { beam.actor.world.pos.x + Rand_CenteredFloat(10.0f),
                      beam.actor.world.pos.y + Rand_CenteredFloat(10.0f),
                      beam.actor.world.pos.z + Rand_CenteredFloat(10.0f) };
        Vec3f velocity = { Rand_CenteredFloat(10.0f) * force, (Rand_ZeroFloat(8.0f) + 2.0f) * force,
                           Rand_CenteredFloat(10.0f) * force };
        Vec3f accel = { 0.0f, -1.0f, 0.0f };
        EffectSsEnIce_Spawn(play, &pos, Rand_CenteredFloat(0.2f) + (charged ? 0.6f : 0.4f), &velocity, &accel,
                            &shardPrimColor, &shardEnvColor, static_cast<s32>(Rand_CenteredFloat(5.0f)) + 12);
    }

    if (!charged) {
        for (s32 i = 0; i < ICE_IMPACT_SHARDS; i++) {
            Vec3f velocity = { Rand_CenteredFloat(6.0f), Rand_CenteredFloat(6.0f), Rand_CenteredFloat(6.0f) };
            Vec3f accel = { 0.0f, -0.3f, 0.0f };
            EffectSsKiraKira_SpawnDispersed(play, &beam.actor.world.pos, &velocity, &accel, &sparklePrimColor,
                                            &sparkleEnvColor, 1200, 10);
        }
        SoundSource_PlaySfxAtFixedWorldPos(play, &beam.actor.world.pos, 20, NA_SE_EV_ICE_BROKEN);
    }
}

static void SamusBeam_SpawnIceTrail(SamusBeam& beam, PlayState* play) {
    static Color_RGBA8 sparklePrimColor = { 255, 255, 255, 255 };
    static Color_RGBA8 sparkleEnvColor = { 80, 180, 255, 255 };
    static Color_RGBA8 frostPrimColor = { 225, 245, 255, 255 };
    static Color_RGBA8 frostEnvColor = { 110, 180, 255, 255 };
    static Vec3f frostVelocity = { 0.0f, 0.3f, 0.0f };
    static Vec3f frostAccel = { 0.0f, 0.0f, 0.0f };
    const bool charged = beam.actor.params == SAMUS_SHOT_CHARGED_ICE_BEAM;
    const f32 spread = charged ? 24.0f : 12.0f;

    for (s32 i = 0; i < (charged ? CHARGED_ICE_TRAIL_SPARKLES : ICE_TRAIL_SPARKLES); i++) {
        const f32 t = -Rand_ZeroOne();
        Vec3f pos = { beam.actor.world.pos.x + beam.actor.velocity.x * t + Rand_CenteredFloat(spread),
                      beam.actor.world.pos.y + beam.actor.velocity.y * t + Rand_CenteredFloat(spread),
                      beam.actor.world.pos.z + beam.actor.velocity.z * t + Rand_CenteredFloat(spread) };
        Vec3f velocity = { Rand_CenteredFloat(1.5f), Rand_CenteredFloat(1.5f), Rand_CenteredFloat(1.5f) };
        Vec3f accel = { 0.0f, -0.15f, 0.0f };
        EffectSsKiraKira_SpawnDispersed(play, &pos, &velocity, &accel, &sparklePrimColor, &sparkleEnvColor,
                                        charged ? 1600 : 1000, charged ? 14 : 10);
    }

    Vec3f frostPos = { beam.actor.world.pos.x - beam.actor.velocity.x * 0.5f,
                       beam.actor.world.pos.y - beam.actor.velocity.y * 0.5f,
                       beam.actor.world.pos.z - beam.actor.velocity.z * 0.5f };
    func_8002836C(play, &frostPos, &frostVelocity, &frostAccel, &frostPrimColor, &frostEnvColor, charged ? 140 : 80, 10,
                  10);
}

static void SamusBeam_SpawnLightImpactEffects(SamusBeam& beam, PlayState* play) {
    static Color_RGBA8 primColor = { 255, 255, 240, 255 };
    static Color_RGBA8 envColor = { 255, 220, 100, 255 };
    Vec3f zero = { 0.0f, 0.0f, 0.0f };

    EffectSsHitMark_SpawnCustomScale(play, 0, 250, &beam.actor.world.pos);
    EffectSsBlast_Spawn(play, &beam.actor.world.pos, &zero, &zero, &primColor, &envColor, 60, 250, 30, 6);
    SoundSource_PlaySfxAtFixedWorldPos(play, &beam.actor.world.pos, 20, NA_SE_IT_EXPLOSION_LIGHT);
}

static void SamusBeam_SpawnMissileExplosion(SamusBeam& beam, PlayState* play) {
    Vec3f velocity = { 0.0f, 0.0f, 0.0f };
    Vec3f accel = { 0.0f, 0.1f, 0.0f };

    EffectSsBomb2_SpawnLayered(play, &beam.actor.world.pos, &velocity, &accel,
                               (beam.actor.params == SAMUS_SHOT_SUPER_MISSILE) ? 160 : 100, 19);
    SoundSource_PlaySfxAtFixedWorldPos(play, &beam.actor.world.pos, 40, NA_SE_IT_BOMB_EXPLOSION);
}

[[nodiscard]] static Color_RGBA8 MissileSparkPrimColor(const SamusBeam& beam) {
    return (beam.actor.params == SAMUS_SHOT_SUPER_MISSILE) ? Color_RGBA8{ 230, 255, 210, 255 }
                                                           : Color_RGBA8{ 255, 245, 200, 255 };
}

[[nodiscard]] static Color_RGBA8 MissileSparkEnvColor(const SamusBeam& beam) {
    return (beam.actor.params == SAMUS_SHOT_SUPER_MISSILE) ? Color_RGBA8{ 80, 255, 40, 255 }
                                                           : Color_RGBA8{ 255, 110, 0, 255 };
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

    Color_RGBA8 sparkPrimColor = MissileSparkPrimColor(beam);
    Color_RGBA8 sparkEnvColor = MissileSparkEnvColor(beam);
    Vec3f sparkVelocity = { Rand_CenteredFloat(2.0f), Rand_CenteredFloat(2.0f), Rand_CenteredFloat(2.0f) };
    Vec3f sparkAccel = { 0.0f, -0.2f, 0.0f };
    EffectSsKiraKira_SpawnDispersed(play, &tail, &sparkVelocity, &sparkAccel, &sparkPrimColor, &sparkEnvColor,
                                    (beam.actor.params == SAMUS_SHOT_SUPER_MISSILE) ? 1600 : 1100, 8);
}

// A super missile's launch burst is bigger, green and shakes the view.
static void SamusBeam_SpawnMissileLaunch(SamusBeam& beam, PlayState* play) {
    static Vec3f smokeAccel = { 0.0f, 0.08f, 0.0f };
    static Color_RGBA8 smokePrimColor = { 220, 220, 220, 255 };
    static Color_RGBA8 smokeEnvColor = { 100, 100, 100, 255 };
    const bool super = beam.actor.params == SAMUS_SHOT_SUPER_MISSILE;
    Vec3f& pos = beam.actor.world.pos;
    Vec3f zero = { 0.0f, 0.0f, 0.0f };
    Color_RGBA8 primColor = MissileSparkPrimColor(beam);
    Color_RGBA8 envColor = MissileSparkEnvColor(beam);
    const f32 speed = std::max(Math3D_Vec3fMagnitude(&beam.actor.velocity), 1.0f);
    const Vec3f back = { -beam.actor.velocity.x / speed, -beam.actor.velocity.y / speed,
                         -beam.actor.velocity.z / speed };

    EffectSsHitMark_SpawnCustomScale(play, 0, super ? 250 : 150, &pos);
    EffectSsBlast_Spawn(play, &pos, &zero, &zero, &primColor, &envColor, super ? 80 : 50, super ? 350 : 220, 30,
                        super ? 8 : 6);
    for (s32 i = 0; i < MISSILE_LAUNCH_SMOKE_PUFFS; i++) {
        const f32 push = 1.0f + Rand_ZeroFloat(2.5f);
        Vec3f velocity = { back.x * push + Rand_CenteredFloat(2.0f), back.y * push + Rand_CenteredFloat(2.0f) + 0.4f,
                           back.z * push + Rand_CenteredFloat(2.0f) };
        func_8002836C(play, &pos, &velocity, &smokeAccel, &smokePrimColor, &smokeEnvColor, super ? 220 : 150, 15, 16);
    }
    for (s32 i = 0; i < MISSILE_LAUNCH_SPARKS; i++) {
        const f32 push = 2.0f + Rand_ZeroFloat(4.0f);
        Vec3f velocity = { back.x * push + Rand_CenteredFloat(4.0f), back.y * push + Rand_CenteredFloat(4.0f),
                           back.z * push + Rand_CenteredFloat(4.0f) };
        Vec3f accel = { 0.0f, -0.3f, 0.0f };
        EffectSsKiraKira_SpawnDispersed(play, &pos, &velocity, &accel, &primColor, &envColor, super ? 2500 : 1800, 10);
    }
    if (super) {
        const s16 quake = Quake_Add(GET_ACTIVE_CAM(play), 3);
        Quake_SetSpeed(quake, -0x3CB0);
        Quake_SetQuakeValues(quake, 2, 0, 0, 0);
        Quake_SetCountdown(quake, 5);
    }
}

// A beam without the Long Beam fades out at the end of its short range.
static void SamusBeam_Fizzle(SamusBeam& beam, PlayState* play) {
    const SamusShotInfo& info = GetShotInfo(beam);
    Color_RGBA8 primColor = { info.primColor.r, info.primColor.g, info.primColor.b, 255 };
    Color_RGBA8 envColor = { info.envColor.r, info.envColor.g, info.envColor.b, 255 };

    for (s32 i = 0; i < FIZZLE_SPARKLES; i++) {
        Vec3f velocity = { beam.actor.velocity.x * 0.05f + Rand_CenteredFloat(2.0f),
                           beam.actor.velocity.y * 0.05f + Rand_CenteredFloat(2.0f),
                           beam.actor.velocity.z * 0.05f + Rand_CenteredFloat(2.0f) };
        Vec3f accel = { 0.0f, 0.0f, 0.0f };
        EffectSsKiraKira_SpawnDispersed(play, &beam.actor.world.pos, &velocity, &accel, &primColor, &envColor, 1000, 8);
    }
}

static void SamusBeam_IceBurst(SamusBeam& beam, PlayState* play, const Actor* struck) {
    static Color_RGBA8 blastPrimColor = { 235, 250, 255, 255 };
    static Color_RGBA8 blastEnvColor = { 60, 150, 255, 255 };
    static Color_RGBA8 shardPrimColor = { 155, 255, 255, 255 };
    static Color_RGBA8 shardEnvColor = { 200, 200, 200, 255 };
    Vec3f zero = { 0.0f, 0.0f, 0.0f };
    Vec3f center = beam.actor.world.pos;
    const f32 dx = beam.actor.world.pos.x - beam.actor.prevPos.x;
    const f32 dy = beam.actor.world.pos.y - beam.actor.prevPos.y;
    const f32 dz = beam.actor.world.pos.z - beam.actor.prevPos.z;
    const f32 length = sqrtf(dx * dx + dy * dy + dz * dz);
    if (length > ICE_BURST_PULLBACK) {
        center.x -= dx / length * ICE_BURST_PULLBACK;
        center.y -= dy / length * ICE_BURST_PULLBACK;
        center.z -= dz / length * ICE_BURST_PULLBACK;
    }

    EffectSsBlast_Spawn(play, &center, &zero, &zero, &blastPrimColor, &blastEnvColor, 150, 700, 45, 12);
    for (s32 i = 0; i < ICE_BURST_RING_SHARDS; i++) {
        const s16 yaw = static_cast<s16>(i * (0x10000 / ICE_BURST_RING_SHARDS));
        Vec3f velocity = { 12.0f * Math_SinS(yaw), Rand_ZeroFloat(4.0f) + 2.0f, 12.0f * Math_CosS(yaw) };
        Vec3f accel = { 0.0f, -0.8f, 0.0f };
        EffectSsEnIce_Spawn(play, &center, Rand_CenteredFloat(0.2f) + 0.6f, &velocity, &accel, &shardPrimColor,
                            &shardEnvColor, static_cast<s32>(Rand_CenteredFloat(5.0f)) + 14);
    }
    SoundSource_PlaySfxAtFixedWorldPos(play, &center, 20, NA_SE_IT_EXPLOSION_ICE);
    SamusFreeze_FreezeArea(play, center, ICE_BURST_RADIUS, struck);
}

// `struck` is the actor the shot hit, or null when it hit a wall.
static void SamusBeam_Impact(SamusBeam& beam, PlayState* play, const Actor* struck) {
    const bool hitActor = struck != nullptr;
    switch (beam.actor.params) {
        case SAMUS_SHOT_CHARGED_BEAM:
            SamusBeam_SpawnChargedImpactEffects(beam, play);
            break;
        case SAMUS_SHOT_CHARGED_ICE_BEAM:
            SamusBeam_SpawnChargedImpactEffects(beam, play);
            SamusBeam_SpawnIceImpactEffects(beam, play);
            SamusBeam_IceBurst(beam, play, struck);
            break;
        case SAMUS_SHOT_ICE_BEAM:
        case SAMUS_SHOT_REFLECTED_ICE_BEAM:
            EffectSsHitMark_SpawnCustomScale(play, 0, 150, &beam.actor.world.pos);
            SamusBeam_SpawnIceImpactEffects(beam, play);
            break;
        case SAMUS_SHOT_CHARGED_FIRE_BEAM:
            SamusBeam_SpawnChargedImpactEffects(beam, play);
            SamusBeam_SpawnFireImpactEffects(beam, play);
            break;
        case SAMUS_SHOT_FIRE_BEAM:
            EffectSsHitMark_SpawnCustomScale(play, 0, 150, &beam.actor.world.pos);
            SamusBeam_SpawnFireImpactEffects(beam, play);
            break;
        case SAMUS_SHOT_LIGHT_BEAM:
            SamusBeam_SpawnLightImpactEffects(beam, play);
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
    if (!IsLightShot(beam)) {
        beam.actor.draw = nullptr;
    }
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

// A vertical and a horizontal quad swept from the last position to `end`, so the shot has width as well as height.
static void SamusBeam_UpdateCollider(SamusBeam& beam, PlayState* play, const Vec3f& end) {
    const f32 halfSize = GetShotInfo(beam).colliderHalfHeight;
    const Vec3f& start = beam.actor.prevPos;
    const f32 dx = end.x - start.x;
    const f32 dz = end.z - start.z;
    const f32 lengthXZ = sqrtf(SQ(dx) + SQ(dz));
    const f32 sideX = (lengthXZ > 0.0f) ? (-dz / lengthXZ * halfSize) : halfSize;
    const f32 sideZ = (lengthXZ > 0.0f) ? (dx / lengthXZ * halfSize) : 0.0f;

    Vec3f top = { end.x, end.y + halfSize, end.z };
    Vec3f bottom = { end.x, end.y - halfSize, end.z };
    Vec3f prevTop = { start.x, start.y + halfSize, start.z };
    Vec3f prevBottom = { start.x, start.y - halfSize, start.z };
    Collider_SetQuadVertices(&beam.collider, &bottom, &top, &prevBottom, &prevTop);
    CollisionCheck_SetAT(play, &play->colChkCtx, &beam.collider.base);

    Vec3f left = { end.x - sideX, end.y, end.z - sideZ };
    Vec3f right = { end.x + sideX, end.y, end.z + sideZ };
    Vec3f prevLeft = { start.x - sideX, start.y, start.z - sideZ };
    Vec3f prevRight = { start.x + sideX, start.y, start.z + sideZ };
    Collider_SetQuadVertices(&beam.crossCollider, &left, &right, &prevLeft, &prevRight);
    CollisionCheck_SetAT(play, &play->colChkCtx, &beam.crossCollider.base);
}

[[nodiscard]] static bool IsAlight(const SamusBeam& beam) {
    return IsFireShot(beam) || beam.missileAlight;
}

// A lit beam flies its full range even without the Long Beam, so it can reach what the torch is there to burn.
static void SamusBeam_Ignite(SamusBeam& beam, PlayState* play) {
    if (IsMissile(beam)) {
        beam.missileAlight = true;
        for (ColliderInfo* info : { &beam.collider.info, &beam.crossCollider.info, &beam.blastCollider.info }) {
            info->toucher.dmgFlags |= DMG_ARROW_FIRE;
        }
    } else {
        beam.actor.params =
            (beam.actor.params == SAMUS_SHOT_CHARGED_BEAM) ? SAMUS_SHOT_CHARGED_FIRE_BEAM : SAMUS_SHOT_FIRE_BEAM;
        for (ColliderQuad* quad : { &beam.collider, &beam.crossCollider }) {
            quad->info.toucher.dmgFlags = GetShotInfo(beam).dmgFlags;
        }
        beam.timer = BEAM_LIFETIME;
    }
    SoundSource_PlaySfxAtFixedWorldPos(play, &beam.actor.world.pos, 20, NA_SE_EV_FLAME_IGNITION);
}

// A torch's flame sets Power Beam shots and missiles alight, as it does arrows. Returns whether the shot flies on past
// the torch.
static bool SamusBeam_PassTorch(SamusBeam& beam, PlayState* play, const ColliderQuad& quad) {
    if ((quad.base.at == nullptr) || (quad.base.at->id != ACTOR_OBJ_SYOKUDAI)) {
        return false;
    }
    if (quad.base.at == beam.passedTorch) {
        return true;
    }
    const ObjSyokudai& torch = *reinterpret_cast<const ObjSyokudai*>(quad.base.at);
    if (quad.info.atHitInfo != &torch.colliderFlame.info) {
        return false;
    }
    if (torch.litTimer == 0) {
        return !IsAlight(beam);
    }
    beam.passedTorch = &torch.actor;
    if (!IsAlight(beam) && (beam.impactTimer == 0)) {
        SamusBeam_Ignite(beam, play);
    }
    return true;
}

[[nodiscard]] static Actor* SamusBeam_HitActor(SamusBeam& beam, PlayState* play) {
    for (ColliderQuad* quad : { &beam.collider, &beam.crossCollider }) {
        if (quad->base.atFlags & AT_HIT) {
            quad->base.atFlags &= ~AT_HIT;
            if (SamusBeam_PassTorch(beam, play, *quad)) {
                continue;
            }
            return (quad->base.at != nullptr) ? quad->base.at : &beam.actor;
        }
    }
    return nullptr;
}

static void SamusBeam_ApplyHitEffects(SamusBeam& beam, PlayState* play, Actor* target) {
    if (IsIceShot(beam) && !IsReflected(beam) && (target != &beam.actor)) {
        SamusFreeze_TryFreeze(*target, play);
    }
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

    for (ColliderQuad* quad : { &beam.collider, &beam.crossCollider }) {
        Collider_InitQuad(play, quad);
        Collider_SetQuad(play, quad, &beam.actor, &sColliderInit);
        quad->info.toucher.dmgFlags = GetShotInfo(beam).dmgFlags;
        if (beam.actor.params == SAMUS_SHOT_SUPER_MISSILE) {
            quad->info.toucher.damage *= SAMUS_SUPER_MISSILE_DAMAGE_MULTIPLIER;
        }
        if (IsReflected(beam)) {
            quad->base.atFlags = AT_ON | AT_TYPE_ENEMY;
            quad->info.toucher.effect = HIT_SPECIAL_EFFECT_ICE;
            quad->info.toucher.damage = REFLECTED_ICE_DAMAGE;
        }
    }
    Collider_InitCylinder(play, &beam.blastCollider);
    Collider_SetCylinder(play, &beam.blastCollider, &beam.actor, &sBlastColliderInit);
    if (beam.actor.params == SAMUS_SHOT_SUPER_MISSILE) {
        beam.blastCollider.dim = SUPER_MISSILE_BLAST_DIM;
        beam.blastCollider.info.toucher.damage *= SAMUS_SUPER_MISSILE_DAMAGE_MULTIPLIER;
        beam.blastCollider.info.toucher.dmgFlags = GetShotInfo(beam).dmgFlags;
    }

    Lights_PointGlowSetInfo(&beam.lightInfo, 0, 0, 0, 255, 255, 255, 0);
    beam.lightNode = LightContext_InsertLight(play, &play->lightCtx, &beam.lightInfo);
    SamusBeam_UpdateFlightLight(beam);

    beam.timer = (IsMissile(beam) || IsReflected(beam) || SamusAbilities_Owns(SamusAbility::LongBeam))
                     ? BEAM_LIFETIME
                     : SHORT_BEAM_LIFETIME;
    if (IsLightShot(beam)) {
        // The same reach in fewer frames: the first frame holds at the muzzle and the last one ends the shot.
        const f32 flightFrames = static_cast<f32>(beam.timer - 2) * BEAM_SPEED / LIGHT_BEAM_SPEED;
        beam.timer = static_cast<s16>(2 + std::max(1.0f, ceilf(flightFrames)));
    }
    beam.passedTorch = nullptr;
    beam.age = 0;
    beam.impactTimer = 0;
    beam.blastActive = false;
    beam.missileAlight = false;
    beam.actor.gravity = 0.0f;
    Actor_SetProjectileSpeed(&beam.actor, IsLightShot(beam) ? LIGHT_BEAM_SPEED : BEAM_SPEED);
    beam.actor.shape.rot = { 0, 0, 0 };
}

static void SamusBeam_Destroy(Actor* thisx, PlayState* play) {
    SamusBeam& beam = *reinterpret_cast<SamusBeam*>(thisx);

    LightContext_RemoveLight(play, &play->lightCtx, beam.lightNode);
    Collider_DestroyQuad(play, &beam.collider);
    Collider_DestroyQuad(play, &beam.crossCollider);
    Collider_DestroyCylinder(play, &beam.blastCollider);
}

static void SamusBeam_Update(Actor* thisx, PlayState* play) {
    SamusBeam& beam = *reinterpret_cast<SamusBeam*>(thisx);

    // The frame a shot hits a wall still reaches whatever is on that wall, so this can land after the impact.
    if (Actor* target = SamusBeam_HitActor(beam, play)) {
        SamusBeam_ApplyHitEffects(beam, play, target);
        // The Lake Hylia sun's actor stands on the island, not where it's hit.
        if (IsLightShot(beam) && (beam.impactTimer == 0) && (target != &beam.actor) && (target->id != ACTOR_SHOT_SUN)) {
            beam.actor.world.pos = target->focus.pos;
        }
        if (beam.impactTimer == 0) {
            SamusBeam_Impact(beam, play, target);
            return;
        }
    }

    if (beam.impactTimer != 0) {
        SamusBeam_UpdateImpact(beam, play);
        return;
    }

    if (DECR(beam.timer) == 0) {
        if (IsLightShot(beam)) {
            beam.impactTimer = IMPACT_LIGHT_FRAMES;
            beam.actor.velocity = { 0.0f, 0.0f, 0.0f };
            beam.actor.speedXZ = 0.0f;
            return;
        }
        if (!IsMissile(beam)) {
            SamusBeam_Fizzle(beam, play);
        }
        Actor_Kill(&beam.actor);
        return;
    }

    // The first frame holds at the muzzle so the flash is drawn at the gun.
    if (beam.age++ == 0) {
        if (IsMissile(beam)) {
            SamusBeam_SpawnMissileLaunch(beam, play);
        }
        SamusBeam_UpdateFlightLight(beam);
        return;
    }

    Actor_MoveXZGravity(&beam.actor);

    Vec3f hitPoint;
    CollisionPoly* hitPoly = nullptr;
    s32 bgId = 0;
    if (BgCheck_ProjectileLineTest(&play->colCtx, &beam.actor.prevPos, &beam.actor.world.pos, &hitPoint, &hitPoly, true,
                                   true, true, true, &bgId)) {
        // Missiles leave this to their blast.
        if (!IsMissile(beam)) {
            const f32 travelled = Math_Vec3f_DistXYZ(&beam.actor.prevPos, &hitPoint);
            const f32 reach = (travelled > 0.0f) ? (WALL_HIT_REACH / travelled) : 0.0f;
            Vec3f end = { hitPoint.x + (hitPoint.x - beam.actor.prevPos.x) * reach,
                          hitPoint.y + (hitPoint.y - beam.actor.prevPos.y) * reach,
                          hitPoint.z + (hitPoint.z - beam.actor.prevPos.z) * reach };
            SamusBeam_UpdateCollider(beam, play, end);
        }
        beam.actor.world.pos = hitPoint;
        SamusBeam_Impact(beam, play, nullptr);
        return;
    }

    if (IsMissile(beam)) {
        SamusBeam_SpawnMissileTrail(beam, play);
    } else if (IsIceShot(beam)) {
        SamusBeam_SpawnIceTrail(beam, play);
    }
    if (IsAlight(beam)) {
        SamusBeam_SpawnFireTrail(beam, play);
    }
    SamusBeam_UpdateFlightLight(beam);
    SamusBeam_UpdateCollider(beam, play, beam.actor.world.pos);
}

static void SamusBeam_DrawMissileModel(const SamusBeam& beam, PlayState* play, Gfx* dList) {
    OPEN_DISPS(play->state.gfxCtx);

    Gfx_SetupDL_25Opa(play->state.gfxCtx);
    POLY_OPA_DISP = SamusReflection_Aim(play, POLY_OPA_DISP, beam.actor.world.pos);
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

// A flame laid back along the shot as it appears on screen: longer the more the shot crosses the view. The direction
// comes from the aim, since the shot holds still at the muzzle on its first frame.
static void SamusBeam_DrawFireFlame(const SamusBeam& beam, PlayState* play) {
    const SamusShotInfo& info = GetShotInfo(beam);
    const MtxF& billboard = play->billboardMtxF;
    const f32 cosPitch = Math_CosS(beam.actor.world.rot.x);
    const Vec3f dir = { Math_SinS(beam.actor.world.rot.y) * cosPitch, -Math_SinS(beam.actor.world.rot.x),
                        Math_CosS(beam.actor.world.rot.y) * cosPitch };
    const f32 viewX = billboard.xx * dir.x + billboard.yx * dir.y + billboard.zx * dir.z;
    const f32 viewY = billboard.xy * dir.x + billboard.yy * dir.y + billboard.zy * dir.z;
    const f32 crossing = sqrtf(SQ(viewX) + SQ(viewY));
    const f32 size = (beam.actor.params == SAMUS_SHOT_CHARGED_FIRE_BEAM) ? CHARGED_FIRE_FLAME_SCALE : 1.0f;
    const f32 width = FIRE_FLAME_WIDTH * size;
    const f32 length = (FIRE_FLAME_WIDTH + (FIRE_FLAME_LENGTH - FIRE_FLAME_WIDTH) * crossing) * size;

    OPEN_DISPS(play->state.gfxCtx);

    Gfx_SetupDL_25Xlu(play->state.gfxCtx);
    gSPSegment(
        POLY_XLU_DISP++, 0x08,
        reinterpret_cast<uintptr_t>(Gfx_TwoTexScrollEx(play->state.gfxCtx, 0, 0, 0, 32, 64, 1, 0,
                                                       (play->gameplayFrames * -40) & 511, 32, 128, 0, 0, 0, -40)));
    gDPSetPrimColor(POLY_XLU_DISP++, 0x80, 0x80, info.primColor.r, info.primColor.g, info.primColor.b, 255);
    gDPSetEnvColor(POLY_XLU_DISP++, info.envColor.r, info.envColor.g, info.envColor.b, 0);

    Matrix_Push();
    Matrix_Mult(&play->billboardMtxF, MTXMODE_APPLY);
    if (crossing > 0.0f) {
        Matrix_RotateZ(Math_FAtan2F(viewX, -viewY), MTXMODE_APPLY);
    }
    Matrix_Scale(width, length, width, MTXMODE_APPLY);
    gSPMatrix(POLY_XLU_DISP++, MATRIX_NEWMTX(play->state.gfxCtx), G_MTX_NOPUSH | G_MTX_LOAD | G_MTX_MODELVIEW);
    gSPDisplayList(POLY_XLU_DISP++, reinterpret_cast<Gfx*>(const_cast<char*>(gEffFire1DL)));
    Matrix_Pop();

    CLOSE_DISPS(play->state.gfxCtx);
}

// One camera-facing strip from the muzzle to the shot's head, fading in from the tail.
static Gfx* SamusBeam_DrawRayStrip(Gfx* gfx, PlayState* play, const Vec3f& tail, const Vec3f& head, f32 halfWidth,
                                   const Color_RGB8& color, u8 alpha) {
    const Vec3f& eye = play->view.eye;
    const Vec3f axis = { head.x - tail.x, head.y - tail.y, head.z - tail.z };
    const Vec3f toEye = { eye.x - (tail.x + head.x) * 0.5f, eye.y - (tail.y + head.y) * 0.5f,
                          eye.z - (tail.z + head.z) * 0.5f };
    Vec3f side = { axis.y * toEye.z - axis.z * toEye.y, axis.z * toEye.x - axis.x * toEye.z,
                   axis.x * toEye.y - axis.y * toEye.x };
    const f32 sideLength = sqrtf(SQ(side.x) + SQ(side.y) + SQ(side.z));
    if (sideLength <= 0.0f) {
        return gfx;
    }
    side = { side.x / sideLength * halfWidth, side.y / sideLength * halfWidth, side.z / sideLength * halfWidth };
    const f32 length = sqrtf(SQ(axis.x) + SQ(axis.y) + SQ(axis.z));
    const s16 headS = static_cast<s16>(std::min(length * LIGHT_RAY_TEXELS_PER_UNIT, LIGHT_RAY_MAX_TEXELS) * 32);

    Vtx* vtx = static_cast<Vtx*>(Graph_Alloc(play->state.gfxCtx, 4 * sizeof(Vtx)));
    const Vec3f corners[4] = { { tail.x - side.x, tail.y - side.y, tail.z - side.z },
                               { tail.x + side.x, tail.y + side.y, tail.z + side.z },
                               { head.x + side.x, head.y + side.y, head.z + side.z },
                               { head.x - side.x, head.y - side.y, head.z - side.z } };
    for (s32 i = 0; i < 4; i++) {
        vtx[i] = {};
        vtx[i].v.ob[0] = static_cast<s16>(corners[i].x);
        vtx[i].v.ob[1] = static_cast<s16>(corners[i].y);
        vtx[i].v.ob[2] = static_cast<s16>(corners[i].z);
        vtx[i].v.tc[0] = (i < 2) ? 0 : headS;
        vtx[i].v.tc[1] = ((i == 1) || (i == 2)) ? (32 << 5) : 0;
        vtx[i].v.cn[0] = 255;
        vtx[i].v.cn[1] = 255;
        vtx[i].v.cn[2] = 255;
        vtx[i].v.cn[3] = (i < 2) ? 0 : 255;
    }

    gDPPipeSync(gfx++);
    gDPSetPrimColor(gfx++, 0, 0, color.r, color.g, color.b, alpha);
    gSPVertex(gfx++, reinterpret_cast<uintptr_t>(vtx), 4, 0);
    gSP2Triangles(gfx++, 0, 1, 2, 0, 0, 2, 3, 0);
    return gfx;
}

void SamusBeam_DrawRay(PlayState* play, const Vec3f& tail, const Vec3f& head, f32 coreHalfWidth, f32 glowHalfWidth,
                       const Color_RGB8& core, const Color_RGB8& glow, u8 alpha) {
    const u32 frames = play->gameplayFrames;

    OPEN_DISPS(play->state.gfxCtx);

    Gfx_SetupDL_25Xlu(play->state.gfxCtx);
    gSPClearGeometryMode(POLY_XLU_DISP++, G_LIGHTING | G_CULL_BOTH | G_FOG);
    gDPSetRenderMode(POLY_XLU_DISP++, G_RM_PASS, G_RM_AA_ZB_XLU_SURF2);
    gDPLoadTextureBlock(POLY_XLU_DISP++, gEffUnknown12Tex, G_IM_FMT_I, G_IM_SIZ_8b, 32, 32, 0,
                        G_TX_NOMIRROR | G_TX_WRAP, G_TX_NOMIRROR | G_TX_WRAP, 5, 5, G_TX_NOLOD, G_TX_NOLOD);
    gDPLoadMultiBlock(POLY_XLU_DISP++, gEffUnknown12Tex, 0x100, 1, G_IM_FMT_I, G_IM_SIZ_8b, 32, 32, 0,
                      G_TX_NOMIRROR | G_TX_WRAP, G_TX_NOMIRROR | G_TX_WRAP, 5, 5, 1, 1);
    gSPDisplayList(POLY_XLU_DISP++,
                   Gfx_TwoTexScrollEx(play->state.gfxCtx, 0, (frames * -40) & 511, (frames * 8) & 511, 32, 32, 1,
                                      (frames * -24) & 511, (frames * -12) & 511, 32, 32, -40, 8, -24, -12));
    gDPSetEnvColor(POLY_XLU_DISP++, glow.r, glow.g, glow.b, 255);
    Matrix_Translate(0.0f, 0.0f, 0.0f, MTXMODE_NEW);
    gSPMatrix(POLY_XLU_DISP++, MATRIX_NEWMTX(play->state.gfxCtx), G_MTX_NOPUSH | G_MTX_LOAD | G_MTX_MODELVIEW);
    // The glow is broken up by the noise; the core keeps its full alpha and only shimmers in color.
    gDPSetCombineLERP(POLY_XLU_DISP++, TEXEL0, 0, TEXEL1, TEXEL0, TEXEL0, 0, SHADE, 0, PRIMITIVE, ENVIRONMENT, COMBINED,
                      ENVIRONMENT, COMBINED, 0, PRIMITIVE, 0);
    POLY_XLU_DISP = SamusBeam_DrawRayStrip(POLY_XLU_DISP, play, tail, head, glowHalfWidth, glow, alpha / 2);
    gDPSetCombineLERP(POLY_XLU_DISP++, TEXEL0, 0, TEXEL1, TEXEL0, TEXEL0, 0, SHADE, SHADE, PRIMITIVE, ENVIRONMENT,
                      COMBINED, ENVIRONMENT, COMBINED, 0, PRIMITIVE, 0);
    POLY_XLU_DISP = SamusBeam_DrawRayStrip(POLY_XLU_DISP, play, tail, head, coreHalfWidth, core, alpha);

    CLOSE_DISPS(play->state.gfxCtx);
}

static void SamusBeam_DrawLightRay(const SamusBeam& beam, PlayState* play) {
    const SamusShotInfo& info = GetShotInfo(beam);
    const s16 fadeFrames = beam.impactTimer - (IMPACT_LIGHT_FRAMES - LIGHT_RAY_FADE_FRAMES);
    if ((beam.impactTimer != 0) && (fadeFrames <= 0)) {
        return;
    }
    const u8 alpha = (beam.impactTimer == 0) ? 255 : static_cast<u8>(255 * fadeFrames / LIGHT_RAY_FADE_FRAMES);
    SamusBeam_DrawRay(play, beam.actor.home.pos, beam.actor.world.pos, LIGHT_RAY_WIDTH, LIGHT_RAY_GLOW_WIDTH,
                      info.primColor, info.envColor, alpha);
}

static void SamusBeam_Draw(Actor* thisx, PlayState* play) {
    const SamusBeam& beam = *reinterpret_cast<SamusBeam*>(thisx);

    if (IsLightShot(beam)) {
        SamusBeam_DrawLightRay(beam, play);
        if (beam.impactTimer != 0) {
            return;
        }
    }

    if (IsMissile(beam)) {
        Gfx* missileDL = (beam.actor.params == SAMUS_SHOT_SUPER_MISSILE)
                             ? ResourceMgr_LoadGfxByName(PLAYABLE_SAMUS_SUPER_MISSILE_DL_PATH)
                             : nullptr;
        if (missileDL == nullptr) {
            missileDL = ResourceMgr_LoadGfxByName(PLAYABLE_SAMUS_MISSILE_DL_PATH);
        }
        if (missileDL != nullptr) {
            SamusBeam_DrawMissileModel(beam, play, missileDL);
            return;
        }
    }

    if (IsFireShot(beam)) {
        SamusBeam_DrawFireFlame(beam, play);
    }

    const SamusShotInfo& info = GetShotInfo(beam);
    const f32 scale = info.drawScale * ((beam.age <= 1) ? MUZZLE_FLASH_SCALE : 1.0f);

    OPEN_DISPS(play->state.gfxCtx);

    Gfx_SetupDL_25Xlu2(play->state.gfxCtx);
    gDPSetPrimColor(POLY_XLU_DISP++, 0, 0, info.primColor.r, info.primColor.g, info.primColor.b, 255);
    gDPSetEnvColor(POLY_XLU_DISP++, info.envColor.r, info.envColor.g, info.envColor.b, 255);

    Matrix_Mult(&play->billboardMtxF, MTXMODE_APPLY);
    if (IsIceShot(beam)) {
        Matrix_Push();
        Matrix_RotateZ(-static_cast<f32>((play->gameplayFrames & 0xFF) * 2500) * (M_PI / 0x8000), MTXMODE_APPLY);
        Matrix_Scale(scale * ICE_HALO_SCALE, scale * ICE_HALO_SCALE, scale * ICE_HALO_SCALE, MTXMODE_APPLY);
        gDPSetPrimColor(POLY_XLU_DISP++, 0, 0, info.primColor.r, info.primColor.g, info.primColor.b, ICE_HALO_ALPHA);
        gSPMatrix(POLY_XLU_DISP++, MATRIX_NEWMTX(play->state.gfxCtx), G_MTX_NOPUSH | G_MTX_LOAD | G_MTX_MODELVIEW);
        gSPDisplayList(POLY_XLU_DISP++, ResourceMgr_LoadGfxByName(gEffSparklesDL));
        Matrix_Pop();
        gDPSetPrimColor(POLY_XLU_DISP++, 0, 0, info.primColor.r, info.primColor.g, info.primColor.b, 255);
    }
    Matrix_RotateZ(((play->gameplayFrames & 0xFF) * 4000) * (M_PI / 0x8000), MTXMODE_APPLY);
    Matrix_Scale(scale, scale, scale, MTXMODE_APPLY);
    gSPMatrix(POLY_XLU_DISP++, MATRIX_NEWMTX(play->state.gfxCtx), G_MTX_NOPUSH | G_MTX_LOAD | G_MTX_MODELVIEW);
    gSPDisplayList(POLY_XLU_DISP++, ResourceMgr_LoadGfxByName(gEffSparklesDL));

    CLOSE_DISPS(play->state.gfxCtx);
}

// Octoroks only had the one hit point their own code kills them at; they take two half-power Power Beam shots.
static std::vector<Actor*> sWoundedOctoroks;

[[nodiscard]] static bool WoundOctorok(Actor& target) {
    if ((target.id != ACTOR_EN_OKUTA) || (target.params != 0) || SamusFreeze_IsFrozen(target) ||
        (std::find(sWoundedOctoroks.begin(), sWoundedOctoroks.end(), &target) != sWoundedOctoroks.end())) {
        return false;
    }
    sWoundedOctoroks.push_back(&target);
    reinterpret_cast<EnOkuta&>(target).collider.base.acFlags &= ~AC_HIT;
    target.colChkInfo.damage = 0;
    target.colChkInfo.damageEffect = 0;
    Actor_SetColorFilter(&target, 0x4000, 255, 0, WOUND_FLASH_FRAMES);
    return true;
}

// Enemies that shrug off an elemental beam's arrow but not swords, like Redeads, take the shot as a Master Sword slash.
static void TakeShotAsSlash(Actor& target) {
    static constexpr size_t MASTER_SLASH_ENTRY = 9;
    const DamageTable* table = target.colChkInfo.damageTable;
    const bool isEnemy = (target.category == ACTORCAT_ENEMY) || (target.category == ACTORCAT_BOSS);
    if (!isEnemy || (table == nullptr) || (target.colChkInfo.damage != 0) || (target.colChkInfo.damageEffect != 0)) {
        return;
    }
    const u8 entry = table->table[MASTER_SLASH_ENTRY];
    target.colChkInfo.damage = entry & 0xF;
    target.colChkInfo.damageEffect = entry >> 4;
}

// The power beam does half the damage the enemy's damage table gives it, rounded up so it never does nothing, until
// Samus absorbs the Master Sword's power (normal damage) and then the Biggoron's Sword's (double).
// Returns false for a target already scaled this frame.
static bool ScaleDamage(Actor& target, std::vector<Actor*>& scaled) {
    if (std::find(scaled.begin(), scaled.end(), &target) != scaled.end()) {
        return false;
    }
    scaled.push_back(&target);
    switch (SamusAbilities_GetSwordPower()) {
        case SamusSwordPower::None:
            target.colChkInfo.damage = static_cast<u8>((target.colChkInfo.damage + 1) / 2);
            break;
        case SamusSwordPower::BigSword:
            target.colChkInfo.damage = static_cast<u8>(std::min(target.colChkInfo.damage * 2, 0xFF));
            break;
        default:
            break;
    }
    return true;
}

// Run in the player's update: after the collision check worked out each hit's damage, before the enemies apply it.
// Ice shots freeze what they hit before it can react; hits on frozen enemies are dealt last.
// A shot shakes a tree as rolling into it does: the tree takes its home yaw as the bonk flag, dropping what it holds.
static void ShakeTree(Actor& target) {
    if ((target.id == ACTOR_EN_WOOD02) && (target.params <= WOOD_TREE_KAKARIKO_ADULT)) {
        target.home.rot.y = 1;
    }
}

static void ProcessShotHits() {
    const s16 beamId = SamusBeam_GetActorId();
    std::vector<Actor*> scaled;
    for (Actor* actor = gPlayState->actorCtx.actorLists[ACTORCAT_ITEMACTION].head; actor != nullptr;
         actor = actor->next) {
        if ((actor->id != beamId) || (actor->params == SAMUS_SHOT_REFLECTED_ICE_BEAM)) {
            continue;
        }
        const SamusBeam& beam = *reinterpret_cast<SamusBeam*>(actor);
        for (const ColliderQuad* quad : { &beam.collider, &beam.crossCollider }) {
            Actor* target = quad->base.at;
            if (!(quad->base.atFlags & AT_HIT) || (target == nullptr) || (target == actor)) {
                continue;
            }
            ShakeTree(*target);
            if (!IsMissile(beam)) {
                TakeShotAsSlash(*target);
            }
            if (beam.actor.params == SAMUS_SHOT_POWER_BEAM) {
                const bool halfPower = SamusAbilities_GetSwordPower() == SamusSwordPower::None;
                const bool isEnemy = (target->category == ACTORCAT_ENEMY) || (target->category == ACTORCAT_BOSS);
                if ((!halfPower || !WoundOctorok(*target)) && ScaleDamage(*target, scaled) && isEnemy) {
                    SamusSwordPower_OnBeamHit();
                }
            } else if (IsIceShot(beam)) {
                SamusFreeze_FreezeBeforeReaction(*target, gPlayState);
            }
        }
    }
    SamusFreeze_UpdateFrozenEnemies(gPlayState);
}

// Charged shots and missiles aren't arrow hits, so a torch's flame has to be told to notice them.
static void LetShotsTouchFlame(void* actorPtr) {
    static_cast<ObjSyokudai*>(actorPtr)->colliderFlame.info.bumper.dmgFlags |= DMG_SPIN_MASTER | DMG_EXPLOSIVE;
}

static void RegisterSamusBeam() {
    sWoundedOctoroks.clear();
    COND_HOOK(OnPlayerUpdate, CVAR_PLAYABLE_SAMUS_VALUE, ProcessShotHits);
    COND_ID_HOOK(OnActorInit, ACTOR_OBJ_SYOKUDAI, CVAR_PLAYABLE_SAMUS_VALUE, LetShotsTouchFlame);
    COND_HOOK(OnActorDestroy, CVAR_PLAYABLE_SAMUS_VALUE,
              [](void* actor) { std::erase(sWoundedOctoroks, static_cast<Actor*>(actor)); });
    COND_HOOK(OnSceneInit, CVAR_PLAYABLE_SAMUS_VALUE, [](int16_t) { sWoundedOctoroks.clear(); });
}

static RegisterShipInitFunc initFunc(RegisterSamusBeam, { CVAR_PLAYABLE_SAMUS_NAME });

void SamusBeam_SpawnReflectedIce(const Vec3f& from, const Vec3f& target) {
    Vec3f start = from;
    Vec3f end = target;
    Actor_Spawn(&gPlayState->actorCtx, gPlayState, SamusBeam_GetActorId(), from.x, from.y, from.z,
                Math_Vec3f_Pitch(&start, &end), Math_Vec3f_Yaw(&start, &end), 0, SAMUS_SHOT_REFLECTED_ICE_BEAM);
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
