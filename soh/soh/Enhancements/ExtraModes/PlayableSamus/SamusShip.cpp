#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusShip.h"

#include <algorithm>
#include <array>

#include <libultraship/bridge/consolevariablebridge.h>
#include <spdlog/spdlog.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusReflection.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ResourceManagerHelpers.h"
#include "soh/ShipInit.hpp"
#include "soh/frame_interpolation.h"

extern "C" {
#include "macros.h"
#include "functions.h"
#include "variables.h"
}

static constexpr const char* VRECS_DL = "__OTR__objects/object_vrecs/gVRECSDL";
static constexpr const char* SITTING_ANIM = "__OTR__objects/object_samus/gSamusIntroSittingAnim";
static constexpr const char* STAND_UP_ANIM = "__OTR__objects/object_samus/gSamusEndingStandUpAnim";
static constexpr const char* SAMUS_SKELETON = "__OTR__" PLAYABLE_SAMUS_ADULT_SKEL_PATH;

// The layout comes from the user's Blender scene (docs/samus-mod/PLAN.md, intro scene assets). The scene and the
// models are 100 units to a Blender unit, where Samus stands 2.56 times her game size. The scene export is relative to
// its Scene empty, 12 Blender units up, so the room's floor is at -1200.
static constexpr Vec3f SHIP_ORIGIN = { 0.0f, SAMUS_SHIP_FLOOR_Y, 0.0f };
static constexpr f32 ROOM_SCALE = 1.0f;
static constexpr f32 SAMUS_SCALE = 0.0256f;
// Fast64 exports the animations' root positions with the armature's scale applied, unlike their rotations, so they're
// scaled back to model units before she's drawn. The two came out ten times apart.
static constexpr f32 SITTING_ROOT_SCALE = 1.0f / 0.256f;
static constexpr f32 STAND_UP_ROOT_SCALE = 1.0f / 2.56f;
// Positions in export units (Blender x, z, -y, times 100) and Samus's turn, from the .blend.
static constexpr Vec3f VRECS_POS = { 35.9f, 55.8f, 237.7f };
static constexpr Vec3f SAMUS_POS = { 41.5f, 0.0f, 139.3f };
static constexpr f32 SAMUS_YAW_DEGREES = -73.32f;
// The Blender camera: its position and view direction in export units, and its 80-degree vertical field of view.
static constexpr Vec3f CAMERA_EYE = { -103.98f, 136.95f, 119.04f };
static constexpr Vec3f CAMERA_DIR = { 0.8143f, -0.2992f, 0.4974f };
static constexpr f32 CAMERA_FOV = 80.0f;
// Blender plays the animations at 24 frames a second; the game updates at 20.
static constexpr f32 ANIM_SPEED = 1.2f;
// Once she's up, her idle repeats every 20 frames to the end of the animation, which can go around for as long as
// needed.
static constexpr f32 IDLE_LOOP_FRAMES = 20.0f;
static constexpr f32 IDLE_LOOP_MARGIN = 2.0f;

// While a cutscene plays here, the player and Navi stay out of sight; the Samus on screen is the ship's.
static bool sOccupied = false;

bool SamusShip_IsInstalled() {
    return ResourceMgr_FileExists(VRECS_DL) && ResourceMgr_FileExists(SITTING_ANIM) &&
           ResourceMgr_FileExists(SAMUS_SKELETON);
}

bool SamusShip_CanStandUp() {
    return SamusShip_IsInstalled() && ResourceMgr_FileExists(STAND_UP_ANIM);
}

Vec3f SamusShip_Place(const Vec3f& exportPos) {
    return { SHIP_ORIGIN.x + exportPos.x * ROOM_SCALE, SHIP_ORIGIN.y + exportPos.y * ROOM_SCALE,
             SHIP_ORIGIN.z + exportPos.z * ROOM_SCALE };
}

bool SamusShip_SpawnDirector(PlayState* play, s16 actorId) {
    Actor* actor = Actor_Spawn(&play->actorCtx, play, actorId, SHIP_ORIGIN.x, SHIP_ORIGIN.y, SHIP_ORIGIN.z, 0, 0, 0, 0);
    if (actor == nullptr) {
        return false;
    }
    actor->room = -1;
    return true;
}

static void StartCamera(SamusShip& ship, PlayState* play) {
    if ((ship.subCamId == CAM_ID_NONE) || (play->cameraPtrs[ship.subCamId] == nullptr)) {
        ship.subCamId = Play_CreateSubCamera(play);
    }
    Play_ChangeCameraStatus(play, CAM_ID_MAIN, CAM_STAT_WAIT);
    Play_ChangeCameraStatus(play, ship.subCamId, CAM_STAT_ACTIVE);
}

// A sub-camera still runs its default behavior, following the player, so it's set to the ship's view every frame, as
// the bosses set theirs.
static void AimCamera(const SamusShip& ship, PlayState* play) {
    Vec3f eye = SamusShip_Place(CAMERA_EYE);
    Vec3f at = { eye.x + CAMERA_DIR.x * 100.0f, eye.y + CAMERA_DIR.y * 100.0f, eye.z + CAMERA_DIR.z * 100.0f };
    Play_CameraSetAtEye(play, ship.subCamId, &at, &eye);
    Play_CameraSetFov(play, ship.subCamId, CAMERA_FOV);
}

void SamusShip_Init(SamusShip& ship, PlayState* play) {
    SkelAnime_InitFlex(play, &ship.skelAnime, reinterpret_cast<FlexSkeletonHeader*>(const_cast<char*>(SAMUS_SKELETON)),
                       reinterpret_cast<AnimationHeader*>(const_cast<char*>(SITTING_ANIM)), ship.jointTable,
                       ship.morphTable, PLAYER_LIMB_MAX);
    ship.skelAnime.playSpeed = ANIM_SPEED;
    ship.rootScale = SITTING_ROOT_SCALE;
    ship.subCamId = CAM_ID_NONE;
    ship.started = false;
    sOccupied = true;
}

void SamusShip_Destroy(SamusShip& ship, PlayState* play) {
    sOccupied = false;
    SkelAnime_Free(&ship.skelAnime, play);
}

// The scene sets up its own cameras and HUD after its actors spawn, so the ship takes over on its first update, and
// takes the camera back if anything hands it to the main one again.
bool SamusShip_Update(SamusShip& ship, Actor& director, PlayState* play) {
    SkelAnime_Update(&ship.skelAnime);
    if ((ship.skelAnime.mode == ANIMMODE_ONCE) &&
        (ship.skelAnime.curFrame >= ship.skelAnime.endFrame - IDLE_LOOP_MARGIN)) {
        ship.skelAnime.curFrame -= IDLE_LOOP_FRAMES;
    }

    if (!ship.started) {
        ship.started = true;
        // A manual cutscene, as the bosses start theirs: the HUD steps aside and the player waits on this actor.
        func_80064520(play, &play->csCtx);
        Player_SetCsActionWithHaltedActors(play, &director, PLAYER_CSACTION_1);
        StartCamera(ship, play);
        AimCamera(ship, play);
        Interface_ChangeHudVisibilityMode(HUD_VISIBILITY_NOTHING);
        SPDLOG_INFO("Samus's ship: started, sub camera {}, active camera {}", ship.subCamId, play->activeCamera);
        return true;
    }
    if (play->activeCamera != ship.subCamId) {
        SPDLOG_INFO("Samus's ship: camera {} took over from {}, taking it back", play->activeCamera, ship.subCamId);
        StartCamera(ship, play);
    }
    AimCamera(ship, play);
    return false;
}

void SamusShip_StandUp(SamusShip& ship, PlayState* play) {
    AnimationHeader* anim = reinterpret_cast<AnimationHeader*>(const_cast<char*>(STAND_UP_ANIM));
    Animation_Change(&ship.skelAnime, anim, ANIM_SPEED, 0.0f, Animation_GetLastFrame(anim), ANIMMODE_ONCE, 0.0f);
    ship.rootScale = STAND_UP_ROOT_SCALE;
}

static void DrawRoomPiece(PlayState* play, const char* dl, const Vec3f& exportPos) {
    if (!ResourceMgr_FileExists(dl)) {
        return;
    }
    OPEN_DISPS(play->state.gfxCtx);
    Matrix_Push();
    const Vec3f pos = SamusShip_Place(exportPos);
    Matrix_Translate(pos.x, pos.y, pos.z, MTXMODE_NEW);
    Matrix_Scale(ROOM_SCALE, ROOM_SCALE, ROOM_SCALE, MTXMODE_APPLY);
    gSPMatrix(POLY_OPA_DISP++, MATRIX_NEWMTX(play->state.gfxCtx), G_MTX_NOPUSH | G_MTX_LOAD | G_MTX_MODELVIEW);
    gSPDisplayList(POLY_OPA_DISP++, const_cast<Gfx*>(reinterpret_cast<const Gfx*>(dl)));
    Matrix_Pop();
    CLOSE_DISPS(play->state.gfxCtx);
}

void SamusShip_Draw(const SamusShip& ship, Actor& director, PlayState* play, bool drawController) {
    OPEN_DISPS(play->state.gfxCtx);
    Gfx_SetupDL_25Opa(play->state.gfxCtx);
    POLY_OPA_DISP = SamusReflection_Aim(play, POLY_OPA_DISP, SamusShip_Place(SAMUS_POS));
    CLOSE_DISPS(play->state.gfxCtx);

    DrawRoomPiece(play, VRECS_DL, VRECS_POS);
    if (drawController) {
        DrawRoomPiece(play, SAMUS_SHIP_CONTROLLER_DL, SAMUS_SHIP_CONTROLLER_POS);
    }

    const Vec3f samus = SamusShip_Place(SAMUS_POS);
    Matrix_Translate(samus.x, samus.y, samus.z, MTXMODE_NEW);
    Matrix_RotateY(DEG_TO_RAD(SAMUS_YAW_DEGREES), MTXMODE_APPLY);
    Matrix_Scale(SAMUS_SCALE, SAMUS_SCALE, SAMUS_SCALE, MTXMODE_APPLY);
    Gfx_SetupDL_25Opa(play->state.gfxCtx);
    std::array<Vec3s, PLAYER_LIMB_MAX> joints;
    std::copy(std::begin(ship.jointTable), std::end(ship.jointTable), joints.begin());
    joints[0] = { static_cast<s16>(joints[0].x * ship.rootScale), static_cast<s16>(joints[0].y * ship.rootScale),
                  static_cast<s16>(joints[0].z * ship.rootScale) };
    SkelAnime_DrawFlexOpa(play, ship.skelAnime.skeleton, joints.data(), ship.skelAnime.dListCount, nullptr, nullptr,
                          &director);
}

static void HidePlayer(void* actorPtr, bool* result) {
    const Actor& actor = *static_cast<Actor*>(actorPtr);
    if (sOccupied && ((actor.id == ACTOR_PLAYER) || (actor.id == ACTOR_EN_ELF))) {
        *result = false;
    }
}

static void RegisterSamusShip() {
    COND_HOOK(ShouldActorDraw, CVAR_PLAYABLE_SAMUS_VALUE, HidePlayer);
}

static RegisterShipInitFunc initFunc(RegisterSamusShip, { CVAR_PLAYABLE_SAMUS_NAME });
