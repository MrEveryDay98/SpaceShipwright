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
// Get-item models, drawn at the current matrix.
// More than one missile is drawn as a bundle.
void SamusPickup_DrawMissileModel(PlayState* play, s32 count = 1);
void SamusPickup_DrawLargeEnergyModel(PlayState* play);
// A large energy pickup that stays until collected, then sets the collectible flag (none if 0).
void SamusPickup_SpawnPlacedEnergy(PlayState* play, f32 x, f32 y, f32 z, s32 collectibleFlag);
void SamusPickup_DrawMissileExpansion(PlayState* play);
