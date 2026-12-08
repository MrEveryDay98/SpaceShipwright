#pragma once

struct PlayState;

// How many Metroid larvae are latched onto the player, at most 4.
[[nodiscard]] int MetroidLarva_LatchedCount(PlayState* play);
