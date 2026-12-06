#pragma once

#include <libultraship/libultra/types.h>

inline constexpr u8 SAMUS_MISSILE_CAPACITY = 25;
inline constexpr u8 SAMUS_SUPER_MISSILE_COST = 5;

[[nodiscard]] u8 SamusMissiles_GetCount();
[[nodiscard]] bool SamusMissiles_IsFull();
// Returns false, spending nothing, when there aren't enough missiles left.
bool SamusMissiles_Consume(u8 amount);
void SamusMissiles_Add(u8 amount);
