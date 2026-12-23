#pragma once

extern "C" {
#include "z64.h"
}

// Samus's ship, where her story opens and ends: the VRECS rig, Samus's own model playing the user's cutscene
// animations, and the fixed camera. The ship itself is the unused Ganondorf test room (Besitu), which the user's
// exported scene replaces.
struct SamusShip {
    SkelAnime skelAnime;
    Vec3s jointTable[PLAYER_LIMB_MAX];
    Vec3s morphTable[PLAYER_LIMB_MAX];
    f32 rootScale;
    s16 subCamId;
    bool started;
};

inline constexpr f32 SAMUS_SHIP_FLOOR_Y = -1200.0f;
// The headset she wears, in the export's units.
inline constexpr Vec3f SAMUS_SHIP_CONTROLLER_POS = { 94.5f, 136.7f, 133.5f };
inline constexpr const char* SAMUS_SHIP_CONTROLLER_DL = "__OTR__objects/object_vrecs/gVRECSControllerDL";

[[nodiscard]] bool SamusShip_CanStandUp();
[[nodiscard]] bool SamusShip_IsInstalled();
// Where a point in the export's units is in the scene.
[[nodiscard]] Vec3f SamusShip_Place(const Vec3f& exportPos);

// Spawns the actor that runs a cutscene there. The scene has no actors of its own to do it.
bool SamusShip_SpawnDirector(PlayState* play, s16 actorId);
// Seats her in the ship, with the player and Navi hidden until SamusShip_Destroy.
void SamusShip_Init(SamusShip& ship, PlayState* play);
void SamusShip_Destroy(SamusShip& ship, PlayState* play);
// Plays her animation and holds the camera; run every update. True on the first one, once the cutscene has started.
bool SamusShip_Update(SamusShip& ship, Actor& director, PlayState* play);
void SamusShip_StandUp(SamusShip& ship, PlayState* play);
void SamusShip_Draw(const SamusShip& ship, Actor& director, PlayState* play, bool drawController);
