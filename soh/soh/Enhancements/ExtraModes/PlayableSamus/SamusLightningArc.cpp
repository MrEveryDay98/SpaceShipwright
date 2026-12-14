#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusLightningArc.h"

#include <algorithm>
#include <cmath>

extern "C" {
#include "macros.h"
#include "functions.h"
}

static constexpr Color_RGBA8 SPARK_PRIM = { 255, 255, 255, 255 };
static constexpr Color_RGBA8 SPARK_ENV = { 200, 255, 255, 255 };
static constexpr s16 END_SPARK_LIFE = 6;

s16 SamusLightningArc_RandomYaw() {
    return static_cast<s16>(static_cast<s32>(Rand_ZeroOne() * 0x10000));
}

void SamusLightningArc_Spark(PlayState* play, const Vec3f& pos, s16 yaw, s16 scale, s16 life, s16 bolts) {
    Vec3f sparkPos = pos;
    Color_RGBA8 prim = SPARK_PRIM;
    Color_RGBA8 env = SPARK_ENV;
    EffectSsLightning_Spawn(play, &sparkPos, &prim, &env, scale, yaw, life, bolts);
}

void SamusLightningArc_Draw(PlayState* play, const Vec3f& from, const Vec3f& to, const SamusLightningArcStyle& style) {
    const s16 camYaw = Camera_GetInputDirYaw(GET_ACTIVE_CAM(play));
    const f32 rightX = -Math_CosS(camYaw);
    const f32 rightZ = Math_SinS(camYaw);
    Vec3f start = from;
    Vec3f end = to;
    const f32 length = Math_Vec3f_DistXYZ(&start, &end);
    const s32 segments = std::clamp(static_cast<s32>(std::ceil(length / style.segmentLength)), 2, style.maxSegments);

    Vec3f point = from;
    for (s32 i = 1; i <= segments; i++) {
        const f32 t = static_cast<f32>(i) / segments;
        Vec3f next = { from.x + (to.x - from.x) * t, from.y + (to.y - from.y) * t, from.z + (to.z - from.z) * t };
        if (i < segments) {
            next.x += Rand_CenteredFloat(style.jitter);
            next.y += Rand_CenteredFloat(style.jitter);
            next.z += Rand_CenteredFloat(style.jitter);
        }
        const f32 across = (next.x - point.x) * rightX + (next.z - point.z) * rightZ;
        const f32 up = next.y - point.y;
        const f32 screenLength = std::sqrt(across * across + up * up);
        if (screenLength >= 1.0f) {
            const s16 angle = static_cast<s16>(static_cast<s32>(std::atan2(up, across) * (0x8000 / M_PI)));
            const s16 scale = static_cast<s16>(std::max(1.0f, screenLength / 0.8f));
            SamusLightningArc_Spark(play, point, static_cast<s16>(angle + 0x4000), scale, style.life, 0);
        }
        point = next;
    }
    for (s32 i = 0; i < style.endSparks; i++) {
        SamusLightningArc_Spark(play, to, SamusLightningArc_RandomYaw(), style.endSparkScale, END_SPARK_LIFE, 1);
    }
}
