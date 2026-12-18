#pragma once

#include <libultraship/libultra/types.h>

struct BossSst;
struct PlayState;

// The shadow shots the hands flick at Samus between attacks, and the drum curse that burns her while she stands on it.
void SamusBossBongoAttacks_Update(PlayState* play, BossSst& head, BossSst* hands[2]);
void SamusBossBongoAttacks_Draw(PlayState* play, const BossSst& hand);
void SamusBossBongoAttacks_Reset();
// While the drum is cursed, the hands drumming it can't be hurt.
[[nodiscard]] bool SamusBossBongoAttacks_IsDrumCursed();
// How strongly the drum is cursed, 0 to 1, rising and fading with the crown.
[[nodiscard]] f32 SamusBossBongoAttacks_CurseStrength();
// Glowing noise over the eye: green while it charges its beam, a lighter yellow while it's exposed.
void SamusBossBongoAttacks_DrawEyeOverlay(PlayState* play, const BossSst& head, bool exposed);
