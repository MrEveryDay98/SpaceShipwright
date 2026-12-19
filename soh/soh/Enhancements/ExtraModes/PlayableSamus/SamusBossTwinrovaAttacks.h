#pragma once

struct BossTw;
struct PlayState;

// Twinrova's own attacks between the blasts the Prism Lens can catch: ice lances, meteors, a spinning dive, and, below
// half health, a platform half on fire and half iced over. At half health she splits into the sisters for a crossfire.

[[nodiscard]] bool SamusBossTwinrovaAttacks_IsSecondHalf(const BossTw& twinrova);
// Called when she starts one of vanilla's actions, which may be replaced here.
void SamusBossTwinrovaAttacks_OnNewAction(BossTw& twinrova, PlayState* play);
void SamusBossTwinrovaAttacks_OnBlastThrown(bool fire);
void SamusBossTwinrovaAttacks_BeforeUpdate(BossTw& twinrova, PlayState* play);
void SamusBossTwinrovaAttacks_AfterUpdate(BossTw& twinrova, PlayState* play);
void SamusBossTwinrovaAttacks_Draw(BossTw& twinrova, PlayState* play);
void SamusBossTwinrovaAttacks_Reset();
