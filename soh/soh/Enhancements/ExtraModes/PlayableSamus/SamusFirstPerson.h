#pragma once

extern "C" {
#include "z64math.h"
}

// True while the first-person view is on and nothing calls for the third-person camera.
[[nodiscard]] bool SamusFirstPerson_IsEngaged();
[[nodiscard]] s16 SamusFirstPerson_GetLookYaw();
