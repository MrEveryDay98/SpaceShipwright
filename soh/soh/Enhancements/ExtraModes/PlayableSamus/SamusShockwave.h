#pragma once

#include <optional>

extern "C" {
#include "z64.h"
}

struct SamusShockwaveStyle {
    f32 speed;
    f32 maxRadius;
    f32 halfWidth;
    f32 hitHeight;
    u8 damage;
    f32 knockbackSpeed;
    f32 knockbackYVelocity;
    Color_RGB8 color;
};

// A glowing ring of dust running out along the floor from a landing, drawn as wide as it hits. It knocks Samus back
// once if she's on the ground as it passes, so she jumps it.
struct SamusShockwave {
    Vec3f center;
    f32 radius = 0.0f;
    bool hit = false;
};

// Grows the ring one step, raising dust along it at the source's floor, and ends it at its full size.
void SamusShockwave_Update(std::optional<SamusShockwave>& wave, Actor& source, PlayState* play,
                           const SamusShockwaveStyle& style);

// Draws the ring on the floor, fading as it nears its full size. Call it from the source's draw.
void SamusShockwave_Draw(const std::optional<SamusShockwave>& wave, PlayState* play, const SamusShockwaveStyle& style);
