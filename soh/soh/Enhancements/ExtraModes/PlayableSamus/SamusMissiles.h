#pragma once

#include <libultraship/libultra/types.h>

inline constexpr u8 SAMUS_MISSILE_CAPACITY = 25;

[[nodiscard]] u8 SamusMissiles_GetCount();
[[nodiscard]] bool SamusMissiles_IsFull();
// Returns false when there are no missiles left.
bool SamusMissiles_Consume();
void SamusMissiles_Add(u8 amount);
