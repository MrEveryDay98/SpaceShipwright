#pragma once

// Whether D-Up has switched on moving through water in the Gravity Suit.
[[nodiscard]] bool SamusSuits_IsWaterWalking();
// Switches water walking on, if she's wearing the Gravity Suit.
void SamusSuits_StartWaterWalking();
// With the mod on, randomizer seeds leave out the Iron Boots and their logic counts the Gravity Suit instead.
[[nodiscard]] bool SamusSuits_GravitySuitReplacesIronBoots();
