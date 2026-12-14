#pragma once

extern "C" {
#include "z64.h"
}

using SamusContactHarmlessCheck = bool (*)(const Actor& enemy);

// Lets an enemy touch Samus without hurting her while the check holds, such as a boss lying stunned. nullptr clears it.
void SamusContactDamage_SetHarmlessCheck(s16 actorId, SamusContactHarmlessCheck check);
