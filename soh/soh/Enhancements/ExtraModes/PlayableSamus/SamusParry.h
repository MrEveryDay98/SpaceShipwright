#pragma once

// True while Samus is in her shield-button parry swing.
[[nodiscard]] bool SamusParry_IsActive();

// True during the opening frames of the swing, when a parry lands.
[[nodiscard]] bool SamusParry_IsWindowOpen();

// True while R is held with the stance chosen over the parry, leaving Samus in the vanilla shield stance: crouched, or
// with the Prism Lens (SamusPrismLens).
[[nodiscard]] bool SamusParry_IsStanceRaised();
[[nodiscard]] bool SamusParry_IsMirrorRaised();
