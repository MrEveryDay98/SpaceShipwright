#pragma once

// Whether the green screen melt from the end of the Ganon fight can be shown now: in gameplay, not paused.
[[nodiscard]] bool SamusFinalBattle_CanDemoMelt();
// Melts the current frame away as the final blow does, then gives the game back.
void SamusFinalBattle_DemoMelt();
