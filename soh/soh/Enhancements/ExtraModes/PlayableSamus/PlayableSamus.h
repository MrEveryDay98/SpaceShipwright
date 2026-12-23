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
#define CVAR_PLAYABLE_SAMUS_IVAN_NAME CVAR_ENHANCEMENT("PlayableSamus.Ivan")
#define CVAR_PLAYABLE_SAMUS_IVAN_DEFAULT 0
#define CVAR_PLAYABLE_SAMUS_IVAN_VALUE CVarGetInteger(CVAR_PLAYABLE_SAMUS_IVAN_NAME, CVAR_PLAYABLE_SAMUS_IVAN_DEFAULT)
#define CVAR_PLAYABLE_SAMUS_METROIDS_NAME CVAR_ENHANCEMENT("PlayableSamus.MetroidSpawns")
#define CVAR_PLAYABLE_SAMUS_METROIDS_DEFAULT 1
#define CVAR_PLAYABLE_SAMUS_METROIDS_VALUE \
    CVarGetInteger(CVAR_PLAYABLE_SAMUS_METROIDS_NAME, CVAR_PLAYABLE_SAMUS_METROIDS_DEFAULT)
#define CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_NAME CVAR_ENHANCEMENT("PlayableSamus.TougherEnemies")
#define CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_DEFAULT 1
#define CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_VALUE \
    CVarGetInteger(CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_NAME, CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_DEFAULT)
#define CVAR_PLAYABLE_SAMUS_SAVE_STATIONS_NAME CVAR_ENHANCEMENT("PlayableSamus.SaveStations")
#define CVAR_PLAYABLE_SAMUS_SAVE_STATIONS_DEFAULT 1
#define CVAR_PLAYABLE_SAMUS_SAVE_STATIONS_VALUE \
    CVarGetInteger(CVAR_PLAYABLE_SAMUS_SAVE_STATIONS_NAME, CVAR_PLAYABLE_SAMUS_SAVE_STATIONS_DEFAULT)

#define PLAYABLE_SAMUS_ADULT_SKEL_PATH "objects/object_samus/gSamusAdultSkel"
#define PLAYABLE_SAMUS_ADULT_GORON_SKEL_PATH "objects/object_samus/gSamusAdultGoronTunicSkel"
#define PLAYABLE_SAMUS_ADULT_ZORA_SKEL_PATH "objects/object_samus/gSamusAdultZoraTunicSkel"
#define PLAYABLE_SAMUS_LEFT_FIST_DL_PATH "objects/object_samus/gSamusLeftHandClosedDL"
#define PLAYABLE_SAMUS_MISSILE_DL_PATH "objects/object_missile/gMissileDL"
#define PLAYABLE_SAMUS_SUPER_MISSILE_DL_PATH "objects/object_supermissile/gSuperMissileDL"
#define PLAYABLE_SAMUS_ENERGY_TANK_DL_PATH "objects/object_energytank/gEnergyTank"
#define PLAYABLE_SAMUS_ENERGY_TANK_PART_DL_PATH "objects/object_energytank/gEnergyTankPart"
#define PLAYABLE_SAMUS_ENERGY_TANK_GLASS_MATERIAL_PATH "objects/object_energytank/mat_gEnergyTank_tank1_layerOpaque"
#define PLAYABLE_SAMUS_IVAN_DL_PATH "objects/object_ivan/gIvanDL"
#define PLAYABLE_SAMUS_IVAN_MATERIAL_PATH "objects/object_ivan/mat_gIvanDL_ivan1_layerOpaque"
#define PLAYABLE_SAMUS_IVAN_TEXTURE_PATH "objects/object_ivan/Ivan1"
#define PLAYABLE_SAMUS_MORPH_BALL_DL_PATH "objects/object_morphball/gMorphBallDL"
#define PLAYABLE_SAMUS_GRAVITY_MORPH_BALL_DL_PATH "object_morphballgrav/gSamusGravBallSkel_gSamusBall_mesh_layer_Opaque"
#define PLAYABLE_SAMUS_ENERGY_DL_PATH "objects/object_healthpickup/gHealthPickupDL"
#define PLAYABLE_SAMUS_SHADOW_VISOR_DL_PATH "objects/object_shadowvisor/gShadowVisorDL"
#define PLAYABLE_SAMUS_ENERGY_SHELL_MATERIAL_PATH "objects/object_healthpickup/mat_gHealthPickupDL_health_layerOpaque"

struct SkelAnime;

[[nodiscard]] bool PlayableSamus_UsesSamusSkeleton(const SkelAnime& skelAnime);
[[nodiscard]] bool PlayableSamus_IsSamusSkeleton(const void* skeleton);
// Whether her head was drawn this frame (it isn't in first person).
[[nodiscard]] bool PlayableSamus_IsHeadDrawn();
// Falls back to the base suit when the tunic's suit isn't in the mod archive.
[[nodiscard]] const char* PlayableSamus_GetAdultSkeletonPath(int tunic);
