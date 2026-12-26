#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusSaveStations.h"

#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusMissiles.h"
#include "soh/Enhancements/custom-message/CustomMessageManager.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/Enhancements/game-interactor/GameInteractor_Hooks.h"
#include "soh/ResourceManagerHelpers.h"
#include "soh/SaveManager.h"
#include "soh/ShipInit.hpp"
#include "soh/frame_interpolation.h"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "variables.h"
#include "objects/gameplay_keep/gameplay_keep.h"
#include "overlays/actors/ovl_Bg_Breakwall/z_bg_breakwall.h"
extern PlayState* gPlayState;
}

// Samus saves only at Gossip Stones, and a game over reloads her last save. Checking a stone asks to save before it
// speaks (its randomizer hint included); once the Mask of Truth is unlocked, saving also restores energy and ammo.
static constexpr const char* STATION_SAVE_SECTION = "playableSamusSaveStation";
static constexpr u16 SAVE_PROMPT_TEXT_ID = 0x7E10;
static constexpr u16 STONE_TEXT_ID = 0x2053;
static constexpr u16 STONE_TRUTH_TEXT_ID = 0x2054;
static constexpr s16 SPAWN_PLAYER_PARAMS = 0xD00;
static constexpr s16 NO_START_CAMERA = 0xFF;
static constexpr s16 GLOW_FRAMES = 30;
static constexpr f32 RING_SCALE = 6.0f;
static constexpr f32 RING_LIFT = 2.0f;
static constexpr u8 RING_ALPHA = 110;
static constexpr u8 RING_GLOW_ALPHA = 255;
static constexpr Color_RGB8 RING_COLOR = { 90, 220, 255 };
static constexpr Color_RGB8 RING_EDGE_COLOR = { 20, 90, 200 };
static constexpr f32 SPARKLE_RADIUS = 30.0f;
static constexpr f32 SPARKLE_HEIGHT = 60.0f;
#define SAVE_STATION_DL_PATH "objects/object_savestation/gSaveStationDL"

namespace {

struct StationSpawn {
    bool valid = false;
    s16 entranceIndex = 0;
    u8 roomIndex = 0;
    Vec3f pos = {};
    s16 yaw = 0;
};

} // namespace

static StationSpawn sSpawn;
static bool sStationSaving = false;
static bool sSpawnPending = false;
static const Actor* sPromptStone = nullptr;
static u16 sStoneTextId = STONE_TEXT_ID;
static bool sShowStoneText = false;
static const Actor* sGlowStone = nullptr;
static s16 sGlowFrames = 0;
static bool sReloadedOnDeath = false;
static s16 sReloadedScene = -1;
static SavedSceneFlags sReloadedSceneFlags;

[[nodiscard]] static bool IsActive() {
    return CVAR_PLAYABLE_SAMUS_VALUE && CVAR_PLAYABLE_SAMUS_SAVE_STATIONS_VALUE && !IS_BOSS_RUSH;
}

[[nodiscard]] static bool OwnsMaskOfTruth() {
    return Flags_GetItemGetInf(ITEMGETINF_3F) ||
           (IS_RANDO && Flags_GetRandomizerInf(RAND_INF_CHILD_TRADES_HAS_MASK_TRUTH));
}

[[nodiscard]] static bool SaveExistsOnDisk() {
    return SaveManager::Instance->SaveFile_Exist(gSaveContext.fileNum);
}

// Inside a grotto she spawns outside its hole instead, since loading inside one loses the way back out.
static void RecordSpawn(const Player& player) {
    if (gPlayState->sceneNum == SCENE_GROTTOS) {
        const RespawnData& outside = gSaveContext.respawn[RESPAWN_MODE_RETURN];
        sSpawn = { true, outside.entranceIndex, outside.roomIndex, outside.pos, outside.yaw };
        return;
    }
    sSpawn = { true, static_cast<s16>(gSaveContext.entranceIndex), static_cast<u8>(gPlayState->roomCtx.curRoom.num),
               player.actor.world.pos, player.actor.shape.rot.y };
}

static void SaveAtStation(const Actor& stone) {
    if (OwnsMaskOfTruth()) {
        gSaveContext.health = gSaveContext.healthCapacity;
        SamusMissiles_Add(SamusMissiles_GetCapacity());
        SamusPowerBombs_Add(UINT8_MAX);
    }
    RecordSpawn(*GET_PLAYER(gPlayState));
    sStationSaving = true;
    Play_PerformSave(gPlayState);
    sStationSaving = false;
    Audio_PlaySfxGeneral(NA_SE_SY_PIECE_OF_HEART, &gSfxDefaultPos, 4, &gSfxDefaultFreqAndVolScale,
                         &gSfxDefaultFreqAndVolScale, &gSfxDefaultReverb);
    sGlowStone = &stone;
    sGlowFrames = GLOW_FRAMES;
}

// Unfiltered text hooks run before ID-filtered ones, so swapping the ID here keeps the stone's hint for later.
static void PromptAtStone(uint16_t* textId, bool* loadFromMessageTable) {
    if ((gPlayState == nullptr) || !IsActive() || ((*textId != STONE_TEXT_ID) && (*textId != STONE_TRUTH_TEXT_ID))) {
        return;
    }
    const Actor* stone = GET_PLAYER(gPlayState)->talkActor;
    if ((stone == nullptr) || (stone->id != ACTOR_EN_GS)) {
        return;
    }
    if (sShowStoneText) {
        sShowStoneText = false;
        return;
    }
    sPromptStone = stone;
    sStoneTextId = *textId;
    *textId = SAVE_PROMPT_TEXT_ID;
    CustomMessage msg("\x08Save your progress?&&" + CustomMessage::TWO_WAY_CHOICE() + "%gYes&No%w\x09",
                      TEXTBOX_TYPE_BLUE);
    msg.AutoFormat();
    msg.LoadIntoFont();
    *loadFromMessageTable = false;
}

static void SparkleAround(const Actor& stone) {
    Vec3f pos = { stone.world.pos.x + Rand_CenteredFloat(SPARKLE_RADIUS * 2.0f),
                  stone.world.pos.y + Rand_ZeroFloat(SPARKLE_HEIGHT),
                  stone.world.pos.z + Rand_CenteredFloat(SPARKLE_RADIUS * 2.0f) };
    Vec3f velocity = { 0.0f, 2.0f, 0.0f };
    Vec3f accel = { 0.0f, 0.1f, 0.0f };
    Color_RGBA8 primColor = { 255, 255, 255, 255 };
    Color_RGBA8 envColor = { RING_COLOR.r, RING_COLOR.g, RING_COLOR.b, 255 };
    EffectSsKiraKira_SpawnDispersed(gPlayState, &pos, &velocity, &accel, &primColor, &envColor, 1500, 15);
}

// The stone's own talk flow waits through the choice, then carries on with the text continued here.
static void UpdateStone(void* actorPtr) {
    const Actor& stone = *static_cast<Actor*>(actorPtr);
    if ((&stone == sGlowStone) && (sGlowFrames > 0)) {
        sGlowFrames--;
        SparkleAround(stone);
    }
    if (&stone != sPromptStone) {
        return;
    }
    PlayState* play = gPlayState;
    if (play->msgCtx.msgMode == MSGMODE_NONE) {
        sPromptStone = nullptr;
        return;
    }
    if ((Message_GetState(&play->msgCtx) != TEXT_STATE_CHOICE) || !Message_ShouldAdvance(play)) {
        return;
    }
    if (play->msgCtx.choiceIndex == 0) {
        SaveAtStation(stone);
    }
    sPromptStone = nullptr;
    sShowStoneText = true;
    Message_ContinueTextbox(play, sStoneTextId);
}

static void DrawStation(void* actorPtr) {
    Actor& stone = *static_cast<Actor*>(actorPtr);
    const bool glowing = (&stone == sGlowStone) && (sGlowFrames > 0);

    OPEN_DISPS(gPlayState->state.gfxCtx);
    FrameInterpolation_RecordOpenChild(&stone, 0);
    if (ResourceMgr_FileExists(SAVE_STATION_DL_PATH)) {
        Gfx_SetupDL_25Opa(gPlayState->state.gfxCtx);
        Matrix_SetTranslateRotateYXZ(stone.world.pos.x, stone.world.pos.y, stone.world.pos.z, &stone.shape.rot);
        gSPMatrix(POLY_OPA_DISP++, MATRIX_NEWMTX(gPlayState->state.gfxCtx),
                  G_MTX_NOPUSH | G_MTX_LOAD | G_MTX_MODELVIEW);
        gSPDisplayList(POLY_OPA_DISP++, ResourceMgr_LoadGfxByName(SAVE_STATION_DL_PATH));
    } else {
        Gfx_SetupDL_25Xlu(gPlayState->state.gfxCtx);
        Matrix_Translate(stone.world.pos.x, stone.world.pos.y + RING_LIFT, stone.world.pos.z, MTXMODE_NEW);
        Matrix_Scale(RING_SCALE, RING_SCALE, RING_SCALE, MTXMODE_APPLY);
        gSPMatrix(POLY_XLU_DISP++, MATRIX_NEWMTX(gPlayState->state.gfxCtx),
                  G_MTX_NOPUSH | G_MTX_LOAD | G_MTX_MODELVIEW);
        Gfx* scroll = Gfx_TwoTexScrollEx(gPlayState->state.gfxCtx, 0, 0, 0, 16, 32, 1, 0,
                                         (gPlayState->gameplayFrames * -15) % 128, 16, 32, 0, 0, 0, -15);
        gSPSegment(POLY_XLU_DISP++, 0x08, reinterpret_cast<uintptr_t>(scroll));
        gDPSetPrimColor(POLY_XLU_DISP++, 0x80, 0x80, RING_COLOR.r, RING_COLOR.g, RING_COLOR.b,
                        glowing ? RING_GLOW_ALPHA : RING_ALPHA);
        gDPSetEnvColor(POLY_XLU_DISP++, RING_EDGE_COLOR.r, RING_EDGE_COLOR.g, RING_EDGE_COLOR.b, 128);
        gSPDisplayList(POLY_XLU_DISP++, ResourceMgr_LoadGfxByName(gHoverBootsCircleDL));
    }
    FrameInterpolation_RecordCloseChild();
    CLOSE_DISPS(gPlayState->state.gfxCtx);
}

void SamusSaveStations_ApplyLoadSpawn() {
    if (!IsActive() || !sSpawn.valid) {
        return;
    }
    gSaveContext.entranceIndex = sSpawn.entranceIndex;
    RespawnData& respawn = gSaveContext.respawn[RESPAWN_MODE_DOWN];
    respawn.entranceIndex = sSpawn.entranceIndex;
    respawn.roomIndex = sSpawn.roomIndex;
    respawn.pos = sSpawn.pos;
    respawn.yaw = sSpawn.yaw;
    respawn.playerParams = SPAWN_PLAYER_PARAMS | NO_START_CAMERA;
    respawn.data = 0;
    respawn.tempSwchFlags = 0;
    respawn.tempCollectFlags = 0;
    gSaveContext.respawnFlag = 1;
    sSpawnPending = true;
}

// The Temple of Time's exterior is the only painted area with Gossip Stones, and its backdrop only draws under its
// fixed camera, which a spawn has to ask for.
[[nodiscard]] static s16 FindStartCamera(PlayState* play) {
    if ((play->sceneNum < SCENE_TEMPLE_OF_TIME_EXTERIOR_DAY) ||
        (play->sceneNum > SCENE_TEMPLE_OF_TIME_EXTERIOR_RUINS)) {
        return NO_START_CAMERA;
    }
    const CollisionHeader* colHeader = BgCheck_GetCollisionHeader(&play->colCtx, BGCHECK_SCENE);
    if ((colHeader == nullptr) || (colHeader->cameraDataList == nullptr)) {
        return NO_START_CAMERA;
    }
    for (size_t i = 0; i < colHeader->cameraDataListLen; i++) {
        if (colHeader->cameraDataList[i].cameraSType == CAM_SET_PREREND_FIXED) {
            return static_cast<s16>(i);
        }
    }
    return NO_START_CAMERA;
}

// What FileChoose_LoadGame resets after loading a file, since Continue now starts from the save on disk.
static void ResetForFreshLoad() {
    gSaveContext.respawn[RESPAWN_MODE_DOWN].entranceIndex = ENTR_LOAD_OPENING;
    gSaveContext.respawnFlag = 0;
    gSaveContext.seqId = static_cast<u8>(NA_BGM_DISABLED);
    gSaveContext.natureAmbienceId = 0xFF;
    gSaveContext.showTitleCard = true;
    if (!CVarGetInteger(CVAR_ENHANCEMENT("DogFollowsEverywhere"), 0)) {
        gSaveContext.dogParams = 0;
    }
    gSaveContext.timerState = TIMER_STATE_OFF;
    gSaveContext.subTimerState = SUBTIMER_STATE_OFF;
    for (u16& inf : gSaveContext.eventInf) {
        inf = 0;
    }
    gSaveContext.prevHudVisibilityMode = 0x32;
    gSaveContext.nayrusLoveTimer = 0;
    gSaveContext.healthAccumulator = 0;
    gSaveContext.magicState = MAGIC_STATE_IDLE;
    gSaveContext.prevMagicState = MAGIC_STATE_IDLE;
    gSaveContext.forcedSeqId = NA_BGM_GENERAL_SFX;
    gSaveContext.skyboxTime = 0;
    gSaveContext.nextTransitionType = TRANS_NEXT_TYPE_DEFAULT;
    gSaveContext.nextCutsceneIndex = 0xFFEF;
    gSaveContext.cutsceneTrigger = 0;
    gSaveContext.chamberCutsceneNum = 0;
    gSaveContext.nextDayTime = 0xFFFF;
    gSaveContext.retainWeatherMode = 0;
    for (u8& status : gSaveContext.buttonStatus) {
        status = BTN_ENABLED;
    }
    gSaveContext.forceRisingButtonAlphas = 0;
    gSaveContext.nextHudVisibilityMode = 0;
    gSaveContext.hudVisibilityMode = 0;
    gSaveContext.hudVisibilityModeTimer = 0;
    gSaveContext.magicCapacity = 0;
    gSaveContext.magicFillTarget = gSaveContext.magic;
    gSaveContext.magic = 0;
    gSaveContext.magicLevel = gSaveContext.magic;
    gSaveContext.naviTimer = 0;
}

// Play_Destroy writes the old scene's flags and age back over the save, so they're matched to the reloaded ones.
static void MatchSceneToReloadedSave(PlayState* play) {
    if (sReloadedScene == play->sceneNum) {
        gSaveContext.sceneFlags[sReloadedScene] = sReloadedSceneFlags;
        play->actorCtx.flags.chest = sReloadedSceneFlags.chest;
        play->actorCtx.flags.swch = sReloadedSceneFlags.swch;
        play->actorCtx.flags.clear = sReloadedSceneFlags.clear;
        play->actorCtx.flags.collect = sReloadedSceneFlags.collect;
    }
    play->linkAgeOnLoad = gSaveContext.linkAge;
}

// The file is reloaded where "Save?" would have shown, well before this; loading and switching on one frame crashes.
static void ContinueFromSave(PlayState* play) {
    MatchSceneToReloadedSave(play);
    sReloadedScene = -1;
    ResetForFreshLoad();
    play->gameplayFrames = 0;
    gSaveContext.nextTransitionType = TRANS_TYPE_FADE_BLACK;
    Audio_QueueSeqCmd(0xF << 28 | SEQ_PLAYER_BGM_MAIN << 24 | 0xA);
    play->state.running = 0;
    SET_NEXT_GAMESTATE(&play->state, Play_Init, PlayState);
    GameInteractor_ExecuteOnLoadGame(gSaveContext.fileNum);
}

static void ClosePauseMenu() {
    PauseContext& pauseCtx = gPlayState->pauseCtx;
    Interface_SetDoAction(gPlayState, DO_ACTION_NONE);
    pauseCtx.state = 0x12;
    WREG(2) = -6240;
    func_800F64E0(0);
    pauseCtx.unk_1E4 = 0;
}

// Repairs saves where a game over kept this wall broken but lost its flag, which left the big skull's jaw invisible.
static void RestoreDodongosCavernFlag(void* actorPtr) {
    const Actor& wall = *static_cast<Actor*>(actorPtr);
    if (IsActive() && (gPlayState->sceneNum == SCENE_DODONGOS_CAVERN) &&
        (((wall.params >> 13) & 3) == BWALL_DC_ENTRANCE) && Flags_GetSwitch(gPlayState, wall.params & 0x3F)) {
        Flags_SetEventChkInf(EVENTCHKINF_ENTERED_DODONGOS_CAVERN);
    }
}

static void ResetStations() {
    sPromptStone = nullptr;
    sShowStoneText = false;
    sGlowStone = nullptr;
    sGlowFrames = 0;
}

static void RegisterSamusSaveStations() {
    const bool samus = CVAR_PLAYABLE_SAMUS_VALUE && CVAR_PLAYABLE_SAMUS_SAVE_STATIONS_VALUE;
    COND_HOOK(OnOpenText, samus, PromptAtStone);
    COND_ID_HOOK(OnActorUpdate, ACTOR_EN_GS, samus, UpdateStone);
    COND_ID_HOOK(OnActorDraw, ACTOR_EN_GS, samus, [](void* actor) {
        if (IsActive()) {
            DrawStation(actor);
        }
    });
    COND_ID_HOOK(OnActorInit, ACTOR_BG_BREAKWALL, samus, RestoreDodongosCavernFlag);
    COND_HOOK(OnSceneInit, samus, [](int16_t) { ResetStations(); });
    COND_HOOK(OnLoadGame, samus, [](int32_t) { SamusSaveStations_ApplyLoadSpawn(); });

    COND_VB_SHOULD(VB_PERFORM_SAVE, samus, {
        if (IsActive() && (gPlayState != nullptr) && !sStationSaving) {
            *should = false;
        }
    });
    COND_VB_SHOULD(VB_OPEN_PAUSE_SAVE_PROMPT, samus, {
        if (IsActive()) {
            *should = false;
            ClosePauseMenu();
        }
    });
    COND_VB_SHOULD(VB_INFLICT_VOID_DAMAGE, samus, {
        if (sSpawnPending) {
            sSpawnPending = false;
            // The player reads these right after this.
            gSaveContext.respawn[RESPAWN_MODE_DOWN].playerParams = SPAWN_PLAYER_PARAMS | FindStartCamera(gPlayState);
            *should = false;
        }
    });
    COND_VB_SHOULD(VB_TRANSITION_TO_SAVE_SCREEN_ON_DEATH, samus, {
        if (!IsActive() || !SaveExistsOnDisk()) {
            return;
        }
        PauseContext* pauseCtx = va_arg(args, PauseContext*);
        Sram_OpenSave();
        sReloadedOnDeath = true;
        sReloadedScene = gPlayState->sceneNum;
        sReloadedSceneFlags = gSaveContext.sceneFlags[sReloadedScene];
        pauseCtx->state = 0x10;
        *should = false;
    });
    COND_VB_SHOULD(VB_CONTINUE_RESPAWNS_IN_PLACE, samus, {
        if (!sReloadedOnDeath) {
            return;
        }
        sReloadedOnDeath = false;
        ContinueFromSave(va_arg(args, PlayState*));
        *should = false;
    });
}

static RegisterShipInitFunc initFunc(RegisterSamusSaveStations,
                                     { CVAR_PLAYABLE_SAMUS_NAME, CVAR_PLAYABLE_SAMUS_SAVE_STATIONS_NAME });

static void InitStation(bool isDebug) {
    sSpawn = {};
}

static void LoadStation() {
    SaveManager::Instance->LoadData("valid", sSpawn.valid, false);
    SaveManager::Instance->LoadData("entranceIndex", sSpawn.entranceIndex, static_cast<s16>(0));
    SaveManager::Instance->LoadData("roomIndex", sSpawn.roomIndex, static_cast<u8>(0));
    SaveManager::Instance->LoadData("posX", sSpawn.pos.x, 0.0f);
    SaveManager::Instance->LoadData("posY", sSpawn.pos.y, 0.0f);
    SaveManager::Instance->LoadData("posZ", sSpawn.pos.z, 0.0f);
    SaveManager::Instance->LoadData("yaw", sSpawn.yaw, static_cast<s16>(0));
}

static void SaveStation(const SaveContext& saveContext, int sectionID, bool fullSave) {
    SaveManager::Instance->SaveData("valid", sSpawn.valid);
    SaveManager::Instance->SaveData("entranceIndex", sSpawn.entranceIndex);
    SaveManager::Instance->SaveData("roomIndex", sSpawn.roomIndex);
    SaveManager::Instance->SaveData("posX", sSpawn.pos.x);
    SaveManager::Instance->SaveData("posY", sSpawn.pos.y);
    SaveManager::Instance->SaveData("posZ", sSpawn.pos.z);
    SaveManager::Instance->SaveData("yaw", sSpawn.yaw);
}

static void RegisterStationSave() {
    static bool sRegistered = false;
    if (sRegistered) {
        return;
    }
    sRegistered = true;
    SaveManager::Instance->AddInitFunction(InitStation);
    SaveManager::Instance->AddSaveFunction(STATION_SAVE_SECTION, 1, SaveStation, true, SECTION_PARENT_NONE);
    SaveManager::Instance->AddLoadFunction(STATION_SAVE_SECTION, 1, LoadStation);
}

static RegisterShipInitFunc saveInitFunc(RegisterStationSave);
