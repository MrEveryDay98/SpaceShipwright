#pragma once

struct Player;
struct PlayState;

// True while Samus is slamming her cannon into the ground for Din's Fire.
[[nodiscard]] bool SamusDinsFire_IsActive();

// Starts Din's Fire from a released Fire Beam charge; false where it can't be cast, so the charge fires a shot instead.
[[nodiscard]] bool SamusDinsFire_TryStart(Player& player, PlayState* play);
