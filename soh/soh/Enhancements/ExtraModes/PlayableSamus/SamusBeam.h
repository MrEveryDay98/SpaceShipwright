#pragma once

#include <libultraship/color.h>
#include <libultraship/libultra/types.h>

extern "C" {
#include "z64math.h"
}

struct PlayState;

enum SamusShotType : s16 {
    SAMUS_SHOT_POWER_BEAM,
    SAMUS_SHOT_CHARGED_BEAM,
    SAMUS_SHOT_MISSILE,
    SAMUS_SHOT_SUPER_MISSILE,
    SAMUS_SHOT_ICE_BEAM,
    SAMUS_SHOT_CHARGED_ICE_BEAM,
    SAMUS_SHOT_FIRE_BEAM,
    SAMUS_SHOT_CHARGED_FIRE_BEAM,
    SAMUS_SHOT_LIGHT_BEAM,
    // An Ice Beam shot an enemy turned back; it hits only Samus, and freezes her.
    SAMUS_SHOT_REFLECTED_ICE_BEAM,
    SAMUS_SHOT_MAX,
};

inline constexpr u8 SAMUS_SUPER_MISSILE_DAMAGE_MULTIPLIER = 4;

[[nodiscard]] s16 SamusBeam_GetActorId();
// Fires a reflected Ice Beam shot from `from` at `target`, at the Power Beam's speed.
void SamusBeam_SpawnReflectedIce(const Vec3f& from, const Vec3f& target);
// The Light Beam's ray: a noise-scrolled glow strip with a brighter core, faded in from the tail, facing the camera.
void SamusBeam_DrawRay(PlayState* play, const Vec3f& tail, const Vec3f& head, f32 coreHalfWidth, f32 glowHalfWidth,
                       const Color_RGB8& core, const Color_RGB8& glow, u8 alpha);
