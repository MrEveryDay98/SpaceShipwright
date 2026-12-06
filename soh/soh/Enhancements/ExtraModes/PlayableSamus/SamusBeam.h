#pragma once

#include <libultraship/libultra/types.h>

enum SamusShotType : s16 {
    SAMUS_SHOT_POWER_BEAM,
    SAMUS_SHOT_CHARGED_BEAM,
    SAMUS_SHOT_MISSILE,
    SAMUS_SHOT_SUPER_MISSILE,
    SAMUS_SHOT_ICE_BEAM,
    SAMUS_SHOT_CHARGED_ICE_BEAM,
    SAMUS_SHOT_FIRE_BEAM,
    SAMUS_SHOT_CHARGED_FIRE_BEAM,
    SAMUS_SHOT_MAX,
};

[[nodiscard]] s16 SamusBeam_GetActorId();
