#pragma once

struct PlayState;

// True while a Farore's Wind warp point is waiting in this era.
[[nodiscard]] bool SamusFaroresWind_IsSet();

// Sets the warp point where Samus stands, from the pause menu; false where it can't be set.
[[nodiscard]] bool SamusFaroresWind_SetWarpPoint(PlayState* play);

// Closes the pause menu and warps to the warp point once it has closed; false where she can't warp.
[[nodiscard]] bool SamusFaroresWind_RequestReturn(PlayState* play);
