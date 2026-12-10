#pragma once

#include <array>

extern "C" {
#include "z64.h"
}

// Samus's pose as the player draw last showed it, to draw her shape again later or elsewhere.
struct SamusGhostPose {
    Vec3f pos;
    Vec3s rot;
    Vec3f scale;
    f32 yOffset;
    s16 spin;
    f32 rootDrop;
    Vec3s upperLimbRot;
    s16 upperLimbYawSecondary;
    Vec3s headLimbRot;
    std::array<Vec3s, PLAYER_LIMB_BUF_COUNT> joints;
};

[[nodiscard]] SamusGhostPose SamusGhost_Capture(const Player& player);
// Samus's shape in one translucent color, lit like her model.
void SamusGhost_DrawSilhouette(PlayState* play, const Player& player, const SamusGhostPose& pose, Color_RGBA8 color);
// A copy of Samus's mesh standing slightly off her surface, drawn in `material` with its primitive color swapped for
// `color`.
void SamusGhost_DrawShell(PlayState* play, const Player& player, const SamusGhostPose& pose, Gfx* material,
                          Color_RGBA8 color);
