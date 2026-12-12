#pragma once

#include <libultraship/libultra/types.h>

struct Actor;

enum class SamusAuraMode : u8 {
    None,
    ScrewAttack,
    SpeedBooster,
};

// The energy field of the screw attack and speed booster, which hurts enemies Samus touches.
[[nodiscard]] SamusAuraMode SamusAura_GetMode();
[[nodiscard]] bool SamusAura_IsAura(const Actor& actor);
