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
    MtxF rotation = {};
    // Under a ceiling too low for Samus to stand, such as in a crawlspace.
    bool lowCeiling = false;
};

[[nodiscard]] bool MorphBall_IsActive();
[[nodiscard]] const MorphBallView& MorphBall_GetView();
