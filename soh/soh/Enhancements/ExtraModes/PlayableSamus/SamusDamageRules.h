#pragma once

#include <span>

extern "C" {
#include "z64.h"
}

// Applies an enemy's armor and poise to the hits its hurtboxes took this frame. Called just before its update, after
// the other changes to Samus's hits.
void SamusDamageRules_Apply(Actor& actor, std::span<Collider* const> hitHurtboxes);
