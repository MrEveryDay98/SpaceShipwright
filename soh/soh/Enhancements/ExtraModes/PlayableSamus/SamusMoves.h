#pragma once

struct Player;

[[nodiscard]] bool SamusJump_IsScrewAttacking();
[[nodiscard]] bool SamusSpeedBooster_IsBoosting();
// A shot fired midair ends the spin, for the falling pose, and the space jump until landing.
void SamusJump_OnShot(Player& player);
