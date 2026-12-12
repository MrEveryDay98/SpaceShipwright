#pragma once

#include <optional>
#include <span>

extern "C" {
#include "z64.h"
}

enum class SamusWeapon : u8 {
    Beam, // Uncharged shots of any beam.
    ChargedBeam,
    Missile,
    SuperMissile,
    Bomb,
    PowerBomb,
    Body, // The Screw Attack and Speed Booster.
    Count,
};

// Applies an enemy's armor and poise to the hits its hurtboxes took this frame. Called just before its update, after
// the other changes to Samus's hits.
void SamusDamageRules_Apply(Actor& actor, std::span<Collider* const> hitHurtboxes);

// Applies only the armor to the hits on an enemy Samus has frozen, which takes them without updating. If it updates
// this frame anyway, SamusDamageRules_Apply leaves those hits alone.
void SamusDamageRules_ApplyToFrozen(Actor& actor, std::span<Collider* const> hitHurtboxes);

// Whether the enemy's armor or guard ricochets this hit on one of its hurtbox elements.
[[nodiscard]] bool SamusDamageRules_RicochetsHit(const Actor& actor, const ColliderInfo& hurtboxInfo);

// The Samus weapon behind a hit, if it was one.
[[nodiscard]] std::optional<SamusWeapon> SamusDamageRules_GetWeapon(const Collider* attacker);

// Charged shots and missiles, which knock an enemy's guard aside for a moment.
[[nodiscard]] bool SamusDamageRules_BreaksGuard(const Actor* attacker);
