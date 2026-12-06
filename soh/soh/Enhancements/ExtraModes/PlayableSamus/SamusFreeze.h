#pragma once

struct Actor;
struct PlayState;

// Freezes an enemy hit by the Ice Beam unless it's a boss or has its own Ice Arrow freeze.
void SamusFreeze_TryFreeze(Actor& target, PlayState* play);
