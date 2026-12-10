#pragma once

#include "soh/cvar_prefixes.h"

#define CVAR_PLAYABLE_SAMUS_NAME CVAR_ENHANCEMENT("PlayableSamus.Enabled")
#define CVAR_PLAYABLE_SAMUS_DEFAULT 0
#define CVAR_PLAYABLE_SAMUS_VALUE CVarGetInteger(CVAR_PLAYABLE_SAMUS_NAME, CVAR_PLAYABLE_SAMUS_DEFAULT)
#define CVAR_PLAYABLE_SAMUS_CHILD_ERA_NAME CVAR_ENHANCEMENT("PlayableSamus.ChildEra")
#define CVAR_PLAYABLE_SAMUS_CHILD_ERA_DEFAULT 1
#define CVAR_PLAYABLE_SAMUS_CHILD_ERA_VALUE \
    CVarGetInteger(CVAR_PLAYABLE_SAMUS_CHILD_ERA_NAME, CVAR_PLAYABLE_SAMUS_CHILD_ERA_DEFAULT)
#define CVAR_PLAYABLE_SAMUS_SKIP_ITEM_TEXT_NAME CVAR_ENHANCEMENT("PlayableSamus.SkipAbsorbedItemText")
#define CVAR_PLAYABLE_SAMUS_SKIP_ITEM_TEXT_DEFAULT 1
#define CVAR_PLAYABLE_SAMUS_SKIP_ITEM_TEXT_VALUE \
    CVarGetInteger(CVAR_PLAYABLE_SAMUS_SKIP_ITEM_TEXT_NAME, CVAR_PLAYABLE_SAMUS_SKIP_ITEM_TEXT_DEFAULT)

#define PLAYABLE_SAMUS_ADULT_SKEL_PATH "objects/object_samus/gSamusAdultSkel"
#define PLAYABLE_SAMUS_ADULT_GORON_SKEL_PATH "objects/object_samus/gSamusAdultGoronTunicSkel"
#define PLAYABLE_SAMUS_ADULT_ZORA_SKEL_PATH "objects/object_samus/gSamusAdultZoraTunicSkel"
#define PLAYABLE_SAMUS_LEFT_FIST_DL_PATH "objects/object_samus/gSamusLeftHandClosedDL"
#define PLAYABLE_SAMUS_MISSILE_DL_PATH "objects/object_missile/gMissileDL"
#define PLAYABLE_SAMUS_SUPER_MISSILE_DL_PATH "objects/object_supermissile/gSuperMissileDL"
#define PLAYABLE_SAMUS_ENERGY_TANK_DL_PATH "objects/object_energytank/gEnergyTank"
#define PLAYABLE_SAMUS_ENERGY_TANK_PART_DL_PATH "objects/object_energytank/gEnergyTankPart"
#define PLAYABLE_SAMUS_MORPH_BALL_DL_PATH "objects/object_morphball/gMorphBallDL"
#define PLAYABLE_SAMUS_ENERGY_DL_PATH "objects/object_healthpickup/gHealthPickupDL"
#define PLAYABLE_SAMUS_ENERGY_SHELL_MATERIAL_PATH "objects/object_healthpickup/mat_gHealthPickupDL_health_layerOpaque"

struct SkelAnime;

[[nodiscard]] bool PlayableSamus_UsesSamusSkeleton(const SkelAnime& skelAnime);
[[nodiscard]] bool PlayableSamus_IsSamusSkeleton(const void* skeleton);
// Falls back to the base suit when the tunic's suit isn't in the mod archive.
[[nodiscard]] const char* PlayableSamus_GetAdultSkeletonPath(int tunic);
