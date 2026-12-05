#pragma once

#include "soh/cvar_prefixes.h"

#define CVAR_PLAYABLE_SAMUS_NAME CVAR_ENHANCEMENT("PlayableSamus.Enabled")
#define CVAR_PLAYABLE_SAMUS_DEFAULT 0
#define CVAR_PLAYABLE_SAMUS_VALUE CVarGetInteger(CVAR_PLAYABLE_SAMUS_NAME, CVAR_PLAYABLE_SAMUS_DEFAULT)

#define PLAYABLE_SAMUS_ADULT_SKEL_PATH "objects/object_samus/gSamusAdultSkel"
#define PLAYABLE_SAMUS_MISSILE_DL_PATH "objects/object_missile/gMissileDL"

struct SkelAnime;

[[nodiscard]] bool PlayableSamus_UsesSamusSkeleton(const SkelAnime& skelAnime);
