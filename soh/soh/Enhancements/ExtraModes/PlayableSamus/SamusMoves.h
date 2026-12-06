#pragma once

struct Player;

[[nodiscard]] bool SamusJump_IsScrewAttacking();
[[nodiscard]] bool SamusSpeedBooster_IsBoosting();
// How much faster than running the boost makes Samus: 1 without it, up to 2.
[[nodiscard]] float SamusSpeedBooster_SpeedFactor();
// A shot fired midair ends the spin, for the falling pose, and the space jump until landing.
void SamusJump_OnShot(Player& player);
