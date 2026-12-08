#pragma once

#include <libultraship/libultra/types.h>

enum SamusPickupType : s16 {
    SAMUS_PICKUP_MISSILE,
    SAMUS_PICKUP_ENERGY_SMALL,
    SAMUS_PICKUP_ENERGY_LARGE,
    SAMUS_PICKUP_POWER_BOMB,
    SAMUS_PICKUP_MAX,
};

struct PlayState;

[[nodiscard]] s16 SamusPickup_GetActorId();
void SamusPickup_DrawMissileExpansion(PlayState* play);
