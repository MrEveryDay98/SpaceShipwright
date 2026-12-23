#pragma once

extern "C" {
#include "z64math.h"
}

struct Actor;
struct PlayState;

// Freezes an enemy hit by the Ice Beam unless it's a boss or has its own Ice Arrow freeze. Does nothing with Tougher
// Enemies on, where SamusFreeze_FreezeBeforeReaction does all the freezing.
void SamusFreeze_TryFreeze(Actor& target, PlayState* play);
// Freezes an enemy an ice shot hit this frame before its own update sees the hit, so the freezing shot does nothing
// else: no damage, recoil or self-kill. Shots on it once it's frozen deal their damage. With Tougher Enemies on, medium
// and heavy enemies take 2 and 3 ice hits to freeze, and heavy ones freeze for half as long.
void SamusFreeze_FreezeBeforeReaction(Actor& target, PlayState* play);
// Deals this frame's hits on frozen enemies and keeps their hurtboxes registered; called once a frame by the beam.
void SamusFreeze_UpdateFrozenEnemies(PlayState* play);
[[nodiscard]] bool SamusFreeze_IsFrozen(const Actor& actor);
// A charged Ice Beam shot's burst: every enemy within the radius and in sight of the center takes a charged ice hit
// toward its freeze, except the one the shot itself struck.
void SamusFreeze_FreezeArea(PlayState* play, const Vec3f& center, f32 radius, const Actor* struck);
