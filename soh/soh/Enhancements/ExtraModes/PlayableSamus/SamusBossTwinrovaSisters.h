#pragma once

extern "C" {
#include "z64math.h"
}

struct BossTw;
struct PlayState;

// Koume's and Kotake's own attacks: a broom charge inside a cone of their element, and a beam that scythes across the
// platform. Neither can be caught with the Prism Lens.

// Called when a sister has finished flying somewhere. Starts one of the attacks, or leaves her to vanilla.
void SamusBossTwinrovaSisters_TryStartAttack(BossTw& sister, PlayState* play);
// Twinrova splits into both sisters at `from`. They fight from neighboring pillars until two beams have been returned.
void SamusBossTwinrovaSisters_StartCrossfire(const Vec3f& from, PlayState* play);
// Returns true once they have merged again at the platform's center and left.
[[nodiscard]] bool SamusBossTwinrovaSisters_StepCrossfire(PlayState* play);
void SamusBossTwinrovaSisters_BeforeUpdate(BossTw& sister, PlayState* play);
void SamusBossTwinrovaSisters_AfterUpdate(BossTw& sister, PlayState* play);
void SamusBossTwinrovaSisters_Draw(BossTw& sister, PlayState* play);
void SamusBossTwinrovaSisters_Reset();
