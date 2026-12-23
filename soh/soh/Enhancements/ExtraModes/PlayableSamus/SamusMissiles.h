#pragma once

#include <libultraship/libultra/types.h>

inline constexpr u8 SAMUS_MISSILE_BASE_CAPACITY = 10;
inline constexpr u8 SAMUS_MISSILE_EXPANSION = 10;
inline constexpr u8 SAMUS_SUPER_MISSILE_COST = 5;
inline constexpr u8 SAMUS_POWER_BOMB_CAPACITY = 3;

[[nodiscard]] u8 SamusMissiles_GetCount();
[[nodiscard]] u8 SamusMissiles_GetCapacity();
[[nodiscard]] bool SamusMissiles_IsFull();
// Returns false, spending nothing, when there aren't enough missiles left.
bool SamusMissiles_Consume(u8 amount);
// Super Missiles share the missile supply, each spending SAMUS_SUPER_MISSILE_COST of it.
[[nodiscard]] u8 SamusMissiles_GetSuperCount();
[[nodiscard]] bool SamusMissiles_IsSuperFull();
void SamusMissiles_Add(u8 amount);
[[nodiscard]] u8 SamusMissiles_GetBoughtExpansions();
// Raises the capacity by one expansion and refills the missiles.
void SamusMissiles_BuyExpansion();

[[nodiscard]] u8 SamusPowerBombs_GetCount();
[[nodiscard]] bool SamusPowerBombs_IsFull();
bool SamusPowerBombs_Consume();
void SamusPowerBombs_Add(u8 amount);
