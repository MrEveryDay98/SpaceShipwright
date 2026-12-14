#pragma once

extern "C" {
#include "z64.h"
}

// How a lightning arc is broken up: segment length, how far its joints stray, its most segments, how long each bolt
// lasts, and how many sparks burst where it ends, at what size.
struct SamusLightningArcStyle {
    f32 segmentLength;
    f32 jitter;
    s32 maxSegments;
    s16 life;
    s32 endSparks;
    s16 endSparkScale;
};

[[nodiscard]] s16 SamusLightningArc_RandomYaw();

// One of vanilla's white-blue lightning sparks.
void SamusLightningArc_Spark(PlayState* play, const Vec3f& pos, s16 yaw, s16 scale, s16 life, s16 bolts);

// A chain of lightning bolts along the line, each turned on screen to meet the next, as vanilla's branching bolts do.
void SamusLightningArc_Draw(PlayState* play, const Vec3f& from, const Vec3f& to, const SamusLightningArcStyle& style);
