#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusArcShot.h"

#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusFloorRing.h"

#include <cmath>

extern "C" {
#include "macros.h"
#include "functions.h"
}

static constexpr s16 EMBER_EVERY = 3;
static constexpr f32 EMBER_SPREAD = 30.0f;
static constexpr f32 EMBER_MIN_RISE = 2.0f;
static constexpr f32 EMBER_EXTRA_RISE = 2.0f;
static constexpr s16 EMBER_SCALE = 250;
static constexpr s16 EMBER_SCALE_STEP = 10;
static constexpr s16 EMBER_LIFE = 12;
static constexpr f32 SHADOW_START_SIZE = 0.3f;
static constexpr f32 SHADOW_SOFT_EDGE = 0.35f;
static constexpr u8 SHADOW_START_ALPHA = 70;
static constexpr u8 SHADOW_END_ALPHA = 210;
static constexpr f32 RIM_HALF_WIDTH = 10.0f;
static constexpr u8 RIM_MIN_ALPHA = 110;
static constexpr u8 RIM_MAX_ALPHA = 230;
static constexpr s16 RIM_PULSE_STEP = 0x1800;
static constexpr Color_RGB8 RIM_COLOR = { 255, 110, 20 };

static void MarkLandingSpot(const Vec3f& target, PlayState* play) {
    static Color_RGBA8 emberPrim = { 255, 255, 0, 255 };
    static Color_RGBA8 emberEnv = { 255, 10, 0, 255 };
    Vec3f pos = { target.x + Rand_CenteredFloat(EMBER_SPREAD), target.y, target.z + Rand_CenteredFloat(EMBER_SPREAD) };
    Vec3f velocity = { 0.0f, EMBER_MIN_RISE + Rand_ZeroOne() * EMBER_EXTRA_RISE, 0.0f };
    Vec3f accel = { 0.0f, 0.0f, 0.0f };
    func_8002836C(play, &pos, &velocity, &accel, &emberPrim, &emberEnv, EMBER_SCALE, EMBER_SCALE_STEP, EMBER_LIFE);
}

bool SamusArcShot_Update(SamusArcShot& shot, Actor& projectile, PlayState* play) {
    shot.frame++;
    const f32 t = static_cast<f32>(shot.frame) / shot.duration;
    projectile.world.pos.x = shot.start.x + (shot.target.x - shot.start.x) * t;
    projectile.world.pos.z = shot.start.z + (shot.target.z - shot.start.z) * t;
    projectile.world.pos.y = shot.start.y + (shot.target.y - shot.start.y) * t + 4.0f * shot.arcHeight * t * (1.0f - t);
    projectile.velocity = { 0.0f, 0.0f, 0.0f };
    projectile.speedXZ = 0.0f;
    projectile.gravity = 0.0f;
    if ((shot.frame % EMBER_EVERY) == 0) {
        MarkLandingSpot(shot.target, play);
    }
    if (shot.frame < shot.duration) {
        return false;
    }
    projectile.world.pos = shot.target;
    return true;
}

void SamusArcShot_DrawMark(const SamusArcShot& shot, PlayState* play) {
    const f32 t = std::fmin(static_cast<f32>(shot.frame) / shot.duration, 1.0f);
    const f32 shadowSize = shot.markRadius * (SHADOW_START_SIZE + (1.0f - SHADOW_START_SIZE) * t);
    const SamusFloorRing shadow = {
        .inner = 0.0f,
        .peak = shadowSize * (1.0f - SHADOW_SOFT_EDGE),
        .outer = shadowSize,
        .color = { 0, 0, 0, static_cast<u8>(SHADOW_START_ALPHA + (SHADOW_END_ALPHA - SHADOW_START_ALPHA) * t) },
        .filled = true,
    };
    SamusFloorRing_Draw(play, shot.target, shadow);
    const f32 pulse = 0.5f + 0.5f * Math_SinS(static_cast<s16>(play->gameplayFrames * RIM_PULSE_STEP));
    const SamusFloorRing rim = {
        .inner = shot.markRadius - RIM_HALF_WIDTH,
        .peak = shot.markRadius,
        .outer = shot.markRadius + RIM_HALF_WIDTH,
        .color = { RIM_COLOR.r, RIM_COLOR.g, RIM_COLOR.b,
                   static_cast<u8>(RIM_MIN_ALPHA + (RIM_MAX_ALPHA - RIM_MIN_ALPHA) * pulse) },
    };
    SamusFloorRing_Draw(play, shot.target, rim);
}
