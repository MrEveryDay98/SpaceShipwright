#pragma once

#include <libultraship/libultra/types.h>

struct BossGanon;
struct PlayState;

// Ganondorf's own attacks between his light balls: a dark punch, a pound whose shockwave crosses the room, a lightning
// sweep, a rain of dark spears and quicker homing bolts. He roams the room between them, and adds more as he weakens.

void SamusBossGanondorfAttacks_BeforeUpdate(BossGanon& dorf, PlayState* play);
void SamusBossGanondorfAttacks_AfterUpdate(BossGanon& dorf, PlayState* play);
void SamusBossGanondorfAttacks_Draw(const BossGanon& dorf, PlayState* play);
// Scales a hit on him while he's down by Samus's weapon, and limits what one knockdown takes. `lands` is vanilla's
// answer to whether it hurts him; returns the new one.
[[nodiscard]] bool SamusBossGanondorfAttacks_TakeDamage(BossGanon& dorf, u8& damage, bool lands);
void SamusBossGanondorfAttacks_Reset();
