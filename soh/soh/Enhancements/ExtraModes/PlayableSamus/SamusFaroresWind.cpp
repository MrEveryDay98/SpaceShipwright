#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/ArmCannon.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusDinsFire.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusFaroresWind.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ShipInit.hpp"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "variables.h"
extern PlayState* gPlayState;
void Play_SetRespawnData(PlayState* play, s32 respawnMode, s16 entranceIndex, s32 roomIndex, s32 playerParams,
                         Vec3f* pos, s16 yaw);
}

static constexpr s16 FARORES_WIND_MAGIC_COST = 12;
static constexpr s32 WARP_PLAYER_PARAMS = 0x600;
static constexpr s32 NO_START_CAMERA = 0xFF;
// The respawn flag that brings Samus in through the Farore's Wind warp.
static constexpr s32 FARORES_WIND_RESPAWN_FLAG = 3;

static constexpr u32 WARP_BLOCKING_STATE1 = PLAYER_STATE1_TALKING | PLAYER_STATE1_DEAD | PLAYER_STATE1_GETTING_ITEM |
                                            PLAYER_STATE1_IN_ITEM_CS | PLAYER_STATE1_IN_CUTSCENE |
                                            PLAYER_STATE1_ON_HORSE;

static bool sClosePause = false;
static bool sReturnPending = false;

bool SamusFaroresWind_IsSet() {
    return gSaveContext.respawn[RESPAWN_MODE_TOP].data > 0;
}

[[nodiscard]] static bool IsBossOrEscape(s16 sceneNum) {
    switch (sceneNum) {
        case SCENE_GANONS_TOWER_COLLAPSE_INTERIOR:
        case SCENE_INSIDE_GANONS_CASTLE_COLLAPSE:
        case SCENE_GANONS_TOWER_COLLAPSE_EXTERIOR:
        case SCENE_GANON_BOSS:
            return true;
        default:
            return (sceneNum >= SCENE_DEKU_TREE_BOSS) && (sceneNum <= SCENE_GANONDORF_BOSS);
    }
}

// Unlike the vanilla spell, it works in every scene but the boss rooms and Ganon's Castle's collapse, as long as Samus
// stands on the ground.
[[nodiscard]] static bool CanWarp(const Player& player, PlayState* play) {
    return !IsBossOrEscape(play->sceneNum) && (player.actor.bgCheckFlags & BGCHECKFLAG_GROUND) &&
           !(player.stateFlags1 & WARP_BLOCKING_STATE1) && (player.csAction == 0) &&
           (play->msgCtx.msgMode == MSGMODE_NONE) && !Player_InCsMode(play) &&
           (play->transitionTrigger == TRANS_TRIGGER_OFF) && !SamusDinsFire_IsActive();
}

[[nodiscard]] static bool CanSet(const Player& player, PlayState* play) {
    return CanWarp(player, play) && gSaveContext.isMagicAcquired && (gSaveContext.magicState == MAGIC_STATE_IDLE) &&
           (gSaveContext.magic >= FARORES_WIND_MAGIC_COST);
}

// Painted areas only draw their backdrop under their fixed camera, so the warp point brings it back.
[[nodiscard]] static s32 WarpPlayerParams(const Camera& camera) {
    const bool fixed = camera.setting == CAM_SET_PREREND_FIXED;
    return WARP_PLAYER_PARAMS | (fixed ? (camera.camDataIdx & NO_START_CAMERA) : NO_START_CAMERA);
}

bool SamusFaroresWind_SetWarpPoint(PlayState* play) {
    if (!CanSet(*GET_PLAYER(play), play) || !ArmCannon_SpendMagic(FARORES_WIND_MAGIC_COST)) {
        return false;
    }
    // Set directly, since Play_SetupRespawnPoint skips fairy fountains and grottos.
    Player* player = GET_PLAYER(play);
    Play_SetRespawnData(play, RESPAWN_MODE_TOP, gSaveContext.entranceIndex, play->roomCtx.curRoom.num,
                        WarpPlayerParams(play->mainCamera), &player->actor.world.pos, player->actor.shape.rot.y);
    gSaveContext.respawn[RESPAWN_MODE_TOP].data = 1;

    const RespawnData& point = gSaveContext.respawn[RESPAWN_MODE_TOP];
    FaroresWindData& fw = gSaveContext.fw;
    fw.set = 1;
    fw.pos = { static_cast<s32>(point.pos.x), static_cast<s32>(point.pos.y), static_cast<s32>(point.pos.z) };
    fw.yaw = point.yaw;
    fw.playerParams = point.playerParams;
    fw.entranceIndex = point.entranceIndex;
    fw.roomIndex = point.roomIndex;
    fw.tempSwchFlags = point.tempSwchFlags;
    fw.tempCollectFlags = point.tempCollectFlags;
    return true;
}

bool SamusFaroresWind_RequestReturn(PlayState* play) {
    if (!SamusFaroresWind_IsSet() || !CanWarp(*GET_PLAYER(play), play)) {
        return false;
    }
    sClosePause = true;
    sReturnPending = true;
    return true;
}

// The vanilla spell's return, once the pause menu has closed.
static void ReturnToWarpPoint() {
    PlayState* play = gPlayState;
    Player* player = GET_PLAYER(play);
    if (!sReturnPending || (play->pauseCtx.state != 0)) {
        return;
    }
    sReturnPending = false;
    if (!SamusFaroresWind_IsSet() || !CanWarp(*player, play)) {
        Sfx_PlaySfxCentered(NA_SE_SY_ERROR);
        return;
    }
    Player_SetCsAction(play, nullptr, PLAYER_CSACTION_1);
    Player_PlaySfx(&player->actor, NA_SE_PL_MAGIC_WIND_WARP);
    gSaveContext.respawnFlag = FARORES_WIND_RESPAWN_FLAG;
    play->transitionTrigger = TRANS_TRIGGER_START;
    play->nextEntranceIndex = gSaveContext.respawn[RESPAWN_MODE_TOP].entranceIndex;
    play->transitionType = TRANS_TYPE_FADE_WHITE_FAST;
    Interface_SetSubTimerToFinalSecond(play);
}

static void RegisterSamusFaroresWind() {
    sClosePause = false;
    sReturnPending = false;
    COND_HOOK(OnPlayerUpdate, CVAR_PLAYABLE_SAMUS_VALUE, ReturnToWarpPoint);
    COND_HOOK(OnSceneInit, CVAR_PLAYABLE_SAMUS_VALUE, [](int16_t) {
        sClosePause = false;
        sReturnPending = false;
    });
    COND_VB_SHOULD(VB_CLOSE_PAUSE_MENU, CVAR_PLAYABLE_SAMUS_VALUE, {
        if (sClosePause) {
            sClosePause = false;
            *should = true;
        }
    });
    // Each era keeps its own warp point, as with Better Farore's Wind.
    COND_VB_SHOULD(VB_CLEAR_FARORES_WIND_ON_TIME_TRAVEL, CVAR_PLAYABLE_SAMUS_VALUE, { *should = false; });
}

static RegisterShipInitFunc initFunc(RegisterSamusFaroresWind, { CVAR_PLAYABLE_SAMUS_NAME });
