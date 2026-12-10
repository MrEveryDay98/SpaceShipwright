#pragma once

// True while Samus is in her shield-button parry swing.
[[nodiscard]] bool SamusParry_IsActive();

// True during the opening frames of the swing, when a parry lands.
[[nodiscard]] bool SamusParry_IsWindowOpen();

// True while R is held with the Prism Lens chosen, leaving Samus in the vanilla shield stance with the lens
// (SamusPrismLens).
[[nodiscard]] bool SamusParry_IsMirrorRaised();
