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
// Its shadow is fullest and darkest on the floor, and at its smallest and faintest this high above it or more.
static constexpr f32 SHADOW_FADE_HEIGHT = 350.0f;
static constexpr f32 SHADOW_HIGH_SIZE = 0.6f;
static constexpr f32 SHADOW_SOFT_EDGE = 0.2f;
static constexpr u8 SHADOW_HIGH_ALPHA = 100;
static constexpr u8 SHADOW_LOW_ALPHA = 230;

static void MarkLandingSpot(const Vec3f& target, PlayState* play) {
    static Color_RGBA8 emberPrim = { 255, 255, 0, 255 };
    static Color_RGBA8 emberEnv = { 255, 10, 0, 255 };
    Vec3f pos = { target.x + Rand_CenteredFloat(EMBER_SPREAD), target.y, target.z + Rand_CenteredFloat(EMBER_SPREAD) };
    Vec3f velocity = { 0.0f, EMBER_MIN_RISE + Rand_ZeroOne() * EMBER_EXTRA_RISE, 0.0f };
    Vec3f accel = { 0.0f, 0.0f, 0.0f };
    func_8002836C(play, &pos, &velocity, &accel, &emberPrim, &emberEnv, EMBER_SCALE, EMBER_SCALE_STEP, EMBER_LIFE);
}

[[nodiscard]] static Vec3f ArcPosition(const SamusArcShot& shot) {
    const f32 t = std::fmin(static_cast<f32>(shot.frame) / shot.duration, 1.0f);
    return { shot.start.x + (shot.target.x - shot.start.x) * t,
             shot.start.y + (shot.target.y - shot.start.y) * t + 4.0f * shot.arcHeight * t * (1.0f - t),
             shot.start.z + (shot.target.z - shot.start.z) * t };
}

bool SamusArcShot_Update(SamusArcShot& shot, Actor& projectile, PlayState* play) {
    shot.frame++;
    projectile.world.pos = ArcPosition(shot);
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

void SamusArcShot_DrawShadow(const SamusArcShot& shot, PlayState* play) {
    Vec3f pos = ArcPosition(shot);
    CollisionPoly* floorPoly = nullptr;
    const f32 floorY = BgCheck_EntityRaycastFloor1(&play->colCtx, &floorPoly, &pos);
    if (floorPoly == nullptr) {
        return;
    }
    const f32 nearness = 1.0f - std::fmin(std::fmax(pos.y - floorY, 0.0f) / SHADOW_FADE_HEIGHT, 1.0f);
    const f32 size = shot.shadowRadius * (SHADOW_HIGH_SIZE + (1.0f - SHADOW_HIGH_SIZE) * nearness);
    const SamusFloorRing shadow = {
        .inner = 0.0f,
        .peak = size * (1.0f - SHADOW_SOFT_EDGE),
        .outer = size,
        .color = { 0, 0, 0, static_cast<u8>(SHADOW_HIGH_ALPHA + (SHADOW_LOW_ALPHA - SHADOW_HIGH_ALPHA) * nearness) },
        .filled = true,
    };
    SamusFloorRing_Draw(play, { pos.x, floorY, pos.z }, shadow);
}
