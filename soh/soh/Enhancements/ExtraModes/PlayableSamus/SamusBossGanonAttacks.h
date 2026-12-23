#pragma once

#include <libultraship/libultra/types.h>

struct Actor;
struct BossGanon2;
struct PlayState;

// Ganon's stomp, charge, fire blades and leaping slam, and what hurts his tail.

void SamusBossGanonAttacks_BeforeUpdate(BossGanon2& ganon, PlayState* play);
void SamusBossGanonAttacks_AfterUpdate(BossGanon2& ganon, PlayState* play);
void SamusBossGanonAttacks_Draw(const BossGanon2& ganon, PlayState* play);
// Records where a sword is while its limb is being drawn.
void SamusBossGanonAttacks_NoteSword(s32 limbIndex);
// Whether his guard still takes a hit he's facing.
[[nodiscard]] bool SamusBossGanonAttacks_Guards(const BossGanon2& ganon, bool facing);
void SamusBossGanonAttacks_TakeTailDamage(const BossGanon2& ganon, u8& damage);
// She can pass through him: in Morph Ball between his legs, or while his own attack does the hitting.
[[nodiscard]] bool SamusBossGanonAttacks_IsPassable(const Actor& actor);
void SamusBossGanonAttacks_Reset();
