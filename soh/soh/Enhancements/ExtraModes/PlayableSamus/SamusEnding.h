#pragma once

// Whether the ending can be started: in gameplay, not paused, with the ship's assets installed.
[[nodiscard]] bool SamusEnding_CanStart();
// Leaves for the ship, where the VRECS headset blows up, Samus stands up and Ivan speaks, then the title screen.
void SamusEnding_Start();
void SamusEnding_ReturnToTitle();
