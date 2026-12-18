#pragma once

#include <libultraship/libultra/types.h>

extern "C" {
#include "z64math.h"
}

inline constexpr f32 MORPH_BALL_RADIUS = 12.0f;

enum class MorphBallPhase : u8 {
    Off,
    Morphing,
    Rolling,
    Unmorphing,
};

struct MorphBallView {
    MorphBallPhase phase = MorphBallPhase::Off;
    // 0 to 1 through the morph or unmorph transition.
    f32 transition = 0.0f;
    Vec3f center = { 0.0f, 0.0f, 0.0f };
    Vec3f velocity = { 0.0f, 0.0f, 0.0f };
    // The ball's orientation in radians, applied about Y, then Z, then X (the axis through its band).
    f32 yaw = 0.0f;
    f32 tilt = 0.0f;
    f32 roll = 0.0f;
    // Under a ceiling too low for Samus to stand, such as in a crawlspace.
    bool lowCeiling = false;
};

[[nodiscard]] bool MorphBall_IsActive();
// Holds the rolling ball still with its center here on the next frame, as when something swallows it. It can still lay
// bombs, but can't unmorph.
void MorphBall_HoldAt(const Vec3f& center);
// The same, while an enemy grips her: she can morph inside the grip and the ball stays held while it forms.
void MorphBall_GripAt(const Vec3f& center);
[[nodiscard]] const MorphBallView& MorphBall_GetView();
