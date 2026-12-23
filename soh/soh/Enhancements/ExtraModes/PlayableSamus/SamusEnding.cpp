#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusEnding.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <memory>
#include <optional>
#include <tuple>
#include <vector>

#include <fast/resource/type/DisplayList.h>
#include <libultraship/bridge/consolevariablebridge.h>
#include <libultraship/bridge/resourcebridge.h>
#include <ship/Context.h>
#include <ship/resource/ResourceManager.h>

#include "soh/ActorDB.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusIvan.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusShip.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ResourceManagerHelpers.h"
#include "soh/ShipInit.hpp"
#include "soh/frame_interpolation.h"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "seqcmd.h"
#include "variables.h"
extern PlayState* gPlayState;
extern GameState* gGameState;
extern SaveContext gSaveContext;
}

// Samus's own ending, after Ganon's final blow melts away: back in her ship, still plugged into the VRECS. The headset
// blows up, the ship's monitor cuts to static, she gets up, and Ivan explains.
static constexpr s16 SITTING_FRAMES = 70;
// She's on her feet after about 35, then has a moment before Ivan speaks.
static constexpr s16 STANDING_FRAMES = 70;
static constexpr s16 CLOSING_HOLD_FRAMES = 50;
static constexpr s16 FADE_OUT_FRAMES = 40;
static constexpr s16 FLASH_FRAMES = 6;
static constexpr Color_RGB8 FLASH_COLOR = { 255, 240, 205 };
static constexpr f32 FLASH_ALPHA = 210.0f;
// A new file's time of day, which the intro plays at, so the ship is lit the same.
static constexpr u16 INTRO_DAY_TIME = 0x6AAB;

static constexpr u16 IVAN_TEXT_ID = 0x7E03;
// ^ starts a new box.
static constexpr const char* IVAN_TEXT =
    "Samus, your completion of the game killed the process that was keeping you from disconnecting.^"
    "This seems to have had a violent effect on the MindLink controller...^"
    "I would recommend that you discontinue use of the VRECS^"
    "until I have destroyed any remnants of whatever malicious software caused this whole predicament.";

static constexpr s16 BLAST_SCALE = 60;
static constexpr s16 BLAST_SCALE_STEP = 10;
static constexpr s32 BLAST_SPARKS = 24;
static constexpr s32 BLAST_SMOKE = 6;
static constexpr f32 PIECE_GRAVITY = 1.4f;
static constexpr f32 PIECE_BOUNCE = 0.35f;
static constexpr f32 PIECE_FLOOR_CLEARANCE = 3.0f;
static constexpr f32 PIECE_REST_SPEED = 2.5f;
// The headset is split along this grid of its bounds, a piece to each cell.
static constexpr std::array<s32, 3> PIECE_GRID = { 2, 2, 3 };

static constexpr const char* MONITOR_DL = "scenes/shared/besitu_scene/besitu_room_0_dl_monitor_mesh_layer_Opaque";
static constexpr const char* MONITOR_MATERIAL =
    "scenes/shared/besitu_scene/mat_besitu_room_0_dl_f3dlite_material_002_layerOpaque";
static constexpr const char* STATIC_PATCH = "SamusEndingStatic";
// The size of the monitor's own texture.
static constexpr s32 STATIC_WIDTH = 64;
static constexpr s32 STATIC_HEIGHT = 32;
static constexpr s32 STATIC_FRAMES = 2;
static constexpr s32 STATIC_FRAME_LENGTH = 2;
static constexpr Color_RGB8 STATIC_COLOR = { 70, 255, 110 };
static constexpr size_t STATIC_MATERIAL_LENGTH = 24;
static constexpr size_t VERTEX_BUFFER_SIZE = 64;

enum class EndingStep : u8 {
    Sitting,
    Standing,
    Talking,
    Closing,
    FadingOut,
    Over,
};

typedef struct {
    Actor actor;
    SamusShip ship;
    EndingStep step;
    s16 timer;
    s16 flash;
} SamusEnding;

namespace {
struct Piece {
    std::vector<Gfx> instructions;
    Vec3f center = {};
    Vec3f pos = {};
    Vec3f velocity = {};
    Vec3s rot = {};
    Vec3s spin = {};
};

struct HeadsetWreck {
    // Kept loaded: the pieces' instructions point into it.
    std::shared_ptr<Fast::DisplayList> source;
    std::vector<Piece> pieces;
};

struct StaticScreen {
    std::optional<s32> materialIndex;
    std::optional<s32> restoreIndex;
    std::array<std::array<Gfx, STATIC_MATERIAL_LENGTH>, STATIC_FRAMES> materials;
};
} // namespace

static bool sEndingPending = false;
static HeadsetWreck sHeadset;
static StaticScreen sStatic;

[[nodiscard]] static u8 Opcode(const Gfx& cmd) {
    return static_cast<u8>(cmd.words.w0 >> 24);
}

[[nodiscard]] static std::shared_ptr<Fast::DisplayList> LoadDisplayList(const char* path) {
    return std::static_pointer_cast<Fast::DisplayList>(
        Ship::Context::GetRawInstance()->GetResourceManager()->LoadResource(path));
}

// ---- The headset's pieces ----

[[nodiscard]] static Vec3f TriangleCenter(uintptr_t indices, const std::array<Vec3f, VERTEX_BUFFER_SIZE>& buffer) {
    Vec3f center = { 0.0f, 0.0f, 0.0f };
    for (const s32 shift : { 16, 8, 0 }) {
        const Vec3f& point = buffer[((indices >> shift) & 0xFF) / 2 % VERTEX_BUFFER_SIZE];
        center.x += point.x / 3.0f;
        center.y += point.y / 3.0f;
        center.z += point.z / 3.0f;
    }
    return center;
}

// Each piece is the headset's own display list with the other pieces' triangles left out, so it keeps its materials.
static void SplitHeadset() {
    sHeadset = HeadsetWreck{};
    sHeadset.source = LoadDisplayList(SAMUS_SHIP_CONTROLLER_DL);
    if (sHeadset.source == nullptr) {
        return;
    }
    const std::vector<Gfx>& source = sHeadset.source->Instructions;

    std::array<Vec3f, VERTEX_BUFFER_SIZE> buffer = {};
    std::vector<std::pair<size_t, Vec3f>> triangles;
    Vec3f min = { 0.0f, 0.0f, 0.0f };
    Vec3f max = { 0.0f, 0.0f, 0.0f };
    for (size_t i = 0; i < source.size(); i++) {
        const u8 opcode = Opcode(source[i]);
        if ((opcode == G_VTX_OTR_FILEPATH) && (i + 1 < source.size())) {
            const auto* vertices =
                static_cast<const Vtx*>(ResourceGetDataByName(reinterpret_cast<const char*>(source[i].words.w1)));
            i++;
            const size_t first = (source[i].words.w1 >> 16) & 0xFFFF;
            const size_t offset = source[i].words.w1 & 0xFFFF;
            for (size_t v = 0; (vertices != nullptr) && (v < source[i].words.w0); v++) {
                const Vtx& vtx = vertices[offset + v];
                buffer[(first + v) % VERTEX_BUFFER_SIZE] = { static_cast<f32>(vtx.v.ob[0]),
                                                             static_cast<f32>(vtx.v.ob[1]),
                                                             static_cast<f32>(vtx.v.ob[2]) };
            }
        } else if ((opcode == G_TRI1) || (opcode == G_TRI2)) {
            const Vec3f center = TriangleCenter(source[i].words.w0, buffer);
            triangles.emplace_back(i, center);
            min = { std::min(min.x, center.x), std::min(min.y, center.y), std::min(min.z, center.z) };
            max = { std::max(max.x, center.x), std::max(max.y, center.y), std::max(max.z, center.z) };
        }
    }

    const auto cell = [](f32 value, f32 low, f32 high, s32 cells) {
        const f32 share = (high > low) ? (value - low) / (high - low) : 0.0f;
        return std::clamp(static_cast<s32>(share * cells), 0, cells - 1);
    };
    std::map<std::tuple<s32, s32, s32>, std::vector<std::pair<size_t, Vec3f>>> cells;
    for (const auto& triangle : triangles) {
        const Vec3f& center = triangle.second;
        cells[{ cell(center.x, min.x, max.x, PIECE_GRID[0]), cell(center.y, min.y, max.y, PIECE_GRID[1]),
                cell(center.z, min.z, max.z, PIECE_GRID[2]) }]
            .push_back(triangle);
    }

    for (const auto& [key, owned] : cells) {
        Piece piece;
        for (const auto& [index, center] : owned) {
            piece.center.x += center.x / owned.size();
            piece.center.y += center.y / owned.size();
            piece.center.z += center.z / owned.size();
        }
        size_t next = 0;
        for (size_t i = 0; i < source.size(); i++) {
            const u8 opcode = Opcode(source[i]);
            if ((opcode == G_VTX_OTR_FILEPATH) && (i + 1 < source.size())) {
                piece.instructions.push_back(source[i]);
                piece.instructions.push_back(source[++i]);
                continue;
            }
            if ((opcode == G_TRI1) || (opcode == G_TRI2)) {
                if ((next >= owned.size()) || (owned[next].first != i)) {
                    continue;
                }
                next++;
            }
            piece.instructions.push_back(source[i]);
            if (opcode == G_DL_OTR_FILEPATH) {
                // The pieces are open shells, so their insides show too.
                piece.instructions.push_back(gsSPClearGeometryMode(G_CULL_BACK));
            }
        }
        sHeadset.pieces.push_back(std::move(piece));
    }
}

static void ThrowPieces() {
    SplitHeadset();
    const Vec3f origin = SamusShip_Place(SAMUS_SHIP_CONTROLLER_POS);
    for (Piece& piece : sHeadset.pieces) {
        const f32 length = std::max(
            sqrtf(piece.center.x * piece.center.x + piece.center.y * piece.center.y + piece.center.z * piece.center.z),
            1.0f);
        const f32 speed = 6.0f + Rand_ZeroFloat(5.0f);
        piece.pos = { origin.x + piece.center.x, origin.y + piece.center.y, origin.z + piece.center.z };
        piece.velocity = { piece.center.x / length * speed + Rand_CenteredFloat(3.0f),
                           std::max(piece.center.y / length, 0.0f) * speed + 5.0f + Rand_ZeroFloat(5.0f),
                           piece.center.z / length * speed + Rand_CenteredFloat(3.0f) };
        piece.spin = { static_cast<s16>(Rand_CenteredFloat(0x2800)), static_cast<s16>(Rand_CenteredFloat(0x2800)),
                       static_cast<s16>(Rand_CenteredFloat(0x2800)) };
    }
}

static void UpdatePieces() {
    constexpr f32 floor = SAMUS_SHIP_FLOOR_Y + PIECE_FLOOR_CLEARANCE;
    for (Piece& piece : sHeadset.pieces) {
        piece.velocity.y -= PIECE_GRAVITY;
        piece.pos.x += piece.velocity.x;
        piece.pos.y += piece.velocity.y;
        piece.pos.z += piece.velocity.z;
        piece.rot.x += piece.spin.x;
        piece.rot.y += piece.spin.y;
        piece.rot.z += piece.spin.z;
        if (piece.pos.y > floor) {
            continue;
        }
        piece.pos.y = floor;
        piece.velocity.x *= 0.5f;
        piece.velocity.y *= -PIECE_BOUNCE;
        piece.velocity.z *= 0.5f;
        piece.spin = { static_cast<s16>(piece.spin.x / 2), static_cast<s16>(piece.spin.y / 2),
                       static_cast<s16>(piece.spin.z / 2) };
        if (piece.velocity.y < PIECE_REST_SPEED) {
            piece.velocity = { 0.0f, 0.0f, 0.0f };
            piece.spin = { 0, 0, 0 };
        }
    }
}

static void DrawPieces(PlayState* play) {
    OPEN_DISPS(play->state.gfxCtx);
    Gfx_SetupDL_25Opa(play->state.gfxCtx);
    for (size_t i = 0; i < sHeadset.pieces.size(); i++) {
        const Piece& piece = sHeadset.pieces[i];
        FrameInterpolation_RecordOpenChild(&sHeadset, static_cast<int>(i));
        Matrix_Push();
        Matrix_Translate(piece.pos.x, piece.pos.y, piece.pos.z, MTXMODE_NEW);
        Matrix_RotateZYX(piece.rot.x, piece.rot.y, piece.rot.z, MTXMODE_APPLY);
        Matrix_Translate(-piece.center.x, -piece.center.y, -piece.center.z, MTXMODE_APPLY);
        gSPMatrix(POLY_OPA_DISP++, MATRIX_NEWMTX(play->state.gfxCtx), G_MTX_NOPUSH | G_MTX_LOAD | G_MTX_MODELVIEW);
        gSPDisplayList(POLY_OPA_DISP++, const_cast<Gfx*>(piece.instructions.data()));
        Matrix_Pop();
        FrameInterpolation_RecordCloseChild();
    }
    CLOSE_DISPS(play->state.gfxCtx);
}

// ---- The monitor's static ----

[[nodiscard]] static std::optional<s32> FindCommand(const char* path, u8 opcode) {
    const std::shared_ptr<Fast::DisplayList> dl = LoadDisplayList(path);
    if (dl == nullptr) {
        return std::nullopt;
    }
    const auto& instructions = dl->Instructions;
    const auto it =
        std::find_if(instructions.begin(), instructions.end(), [&](const Gfx& cmd) { return Opcode(cmd) == opcode; });
    return (it != instructions.end()) ? std::optional(static_cast<s32>(it - instructions.begin())) : std::nullopt;
}

// Two frames of noise, generated once: the renderer caches textures by address, so they never change after.
[[nodiscard]] static u8* StaticTexture(s32 frame) {
    alignas(8) static std::array<std::array<u8, STATIC_WIDTH * STATIC_HEIGHT>, STATIC_FRAMES> sTextures;
    static bool sGenerated = false;
    if (!sGenerated) {
        u32 seed = 0x2F6B1D93u;
        for (auto& texture : sTextures) {
            for (u8& texel : texture) {
                seed = seed * 1664525u + 1013904223u;
                texel = static_cast<u8>(seed >> 24);
            }
        }
        sGenerated = true;
    }
    return sTextures[frame].data();
}

// The monitor's material ends by setting its color. A call to one of these lists takes that command's place, loading
// the static over the monitor's texture. Point sampling is set back at the end of the monitor's mesh, where its next
// geometry mode command is a no-op, so the rest of the ship keeps its filtering.
static void StartStatic() {
    sStatic.materialIndex = FindCommand(MONITOR_MATERIAL, G_SETPRIMCOLOR);
    sStatic.restoreIndex = FindCommand(MONITOR_DL, G_GEOMETRYMODE);
    for (s32 frame = 0; frame < STATIC_FRAMES; frame++) {
        Gfx* gfx = sStatic.materials[frame].data();
        gDPPipeSync(gfx++);
        gDPLoadTextureBlock(gfx++, StaticTexture(frame), G_IM_FMT_I, G_IM_SIZ_8b, STATIC_WIDTH, STATIC_HEIGHT, 0,
                            G_TX_NOMIRROR | G_TX_WRAP, G_TX_NOMIRROR | G_TX_WRAP, 6, 5, G_TX_NOLOD, G_TX_NOLOD);
        gDPSetTextureFilter(gfx++, G_TF_POINT);
        gDPSetPrimColor(gfx++, 0, 0, STATIC_COLOR.r, STATIC_COLOR.g, STATIC_COLOR.b, 255);
        gSPEndDisplayList(gfx++);
    }
}

static void ShowStatic(const PlayState* play) {
    if (!sStatic.materialIndex.has_value() || !sStatic.restoreIndex.has_value()) {
        return;
    }
    const s32 frame = (play->gameplayFrames / STATIC_FRAME_LENGTH) % STATIC_FRAMES;
    const Gfx material = gsSPDisplayList(sStatic.materials[frame].data());
    const Gfx restore = gsDPSetTextureFilter(G_TF_BILERP);
    ResourceMgr_PatchCustomGfxByName(MONITOR_MATERIAL, STATIC_PATCH, *sStatic.materialIndex, material);
    ResourceMgr_PatchCustomGfxByName(MONITOR_DL, STATIC_PATCH, *sStatic.restoreIndex, restore);
}

static void StopStatic() {
    ResourceMgr_UnpatchGfxByName(MONITOR_MATERIAL, STATIC_PATCH);
    ResourceMgr_UnpatchGfxByName(MONITOR_DL, STATIC_PATCH);
}

// ---- The cutscene ----

static void SpawnBlast(PlayState* play) {
    Vec3f center = SamusShip_Place(SAMUS_SHIP_CONTROLLER_POS);
    Vec3f still = { 0.0f, 0.0f, 0.0f };
    EffectSsBomb2_SpawnLayered(play, &center, &still, &still, BLAST_SCALE, BLAST_SCALE_STEP);

    Color_RGBA8 sparkPrim = { 255, 245, 190, 255 };
    Color_RGBA8 sparkEnv = { 255, 120, 20, 255 };
    Vec3f sparkFall = { 0.0f, -0.7f, 0.0f };
    for (s32 i = 0; i < BLAST_SPARKS; i++) {
        Vec3f velocity = { Rand_CenteredFloat(22.0f), Rand_ZeroFloat(14.0f) - 2.0f, Rand_CenteredFloat(22.0f) };
        EffectSsKiraKira_SpawnDispersed(play, &center, &velocity, &sparkFall, &sparkPrim, &sparkEnv, 3000, 18);
    }

    Color_RGBA8 smokePrim = { 90, 90, 90, 160 };
    Color_RGBA8 smokeEnv = { 40, 40, 40, 160 };
    Vec3f smokeRise = { 0.0f, 0.1f, 0.0f };
    for (s32 i = 0; i < BLAST_SMOKE; i++) {
        Vec3f velocity = { Rand_CenteredFloat(3.0f), 1.0f + Rand_ZeroFloat(1.5f), Rand_CenteredFloat(3.0f) };
        func_8002836C(play, &center, &velocity, &smokeRise, &smokePrim, &smokeEnv, 200, 18, 30);
    }
}

static void ExplodeHeadset(SamusEnding& ending, PlayState* play) {
    ThrowPieces();
    SpawnBlast(play);
    StartStatic();
    SamusShip_StandUp(ending.ship, play);
    Sfx_PlaySfxCentered(NA_SE_IT_BOMB_EXPLOSION);

    const s16 quake = Quake_Add(GET_ACTIVE_CAM(play), 3);
    Quake_SetSpeed(quake, 25000);
    Quake_SetQuakeValues(quake, 4, 1, 0, 0);
    Quake_SetCountdown(quake, 16);
    ending.flash = FLASH_FRAMES;
}

static void FillScreen(PlayState* play, const Color_RGB8& color, f32 alpha) {
    play->envCtx.fillScreen = true;
    play->envCtx.screenFillColor[0] = color.r;
    play->envCtx.screenFillColor[1] = color.g;
    play->envCtx.screenFillColor[2] = color.b;
    play->envCtx.screenFillColor[3] = static_cast<u8>(std::clamp(alpha, 0.0f, 255.0f));
}

static void SamusEnding_Init(Actor* thisx, PlayState* play) {
    SamusEnding& ending = *reinterpret_cast<SamusEnding*>(thisx);
    SamusShip_Init(ending.ship, play);
    ending.step = EndingStep::Sitting;
    ending.timer = SITTING_FRAMES;
    ending.flash = 0;
}

static void SamusEnding_Destroy(Actor* thisx, PlayState* play) {
    StopStatic();
    SamusShip_Destroy(reinterpret_cast<SamusEnding*>(thisx)->ship, play);
}

static void SamusEnding_Update(Actor* thisx, PlayState* play) {
    SamusEnding& ending = *reinterpret_cast<SamusEnding*>(thisx);
    if (SamusShip_Update(ending.ship, ending.actor, play)) {
        // The scene's own music is Hyrule Field's.
        SEQCMD_STOP_SEQUENCE(SEQ_PLAYER_BGM_MAIN, 0);
    }
    if (ending.step != EndingStep::Sitting) {
        UpdatePieces();
        ShowStatic(play);
    }
    if (ending.flash > 0) {
        FillScreen(play, FLASH_COLOR, FLASH_ALPHA * ending.flash / FLASH_FRAMES);
        if (--ending.flash == 0) {
            play->envCtx.fillScreen = false;
        }
    }

    switch (ending.step) {
        case EndingStep::Sitting:
            // Her standing up starts from the first frame of the sitting loop.
            if ((DECR(ending.timer) == 0) && (ending.ship.skelAnime.curFrame < ending.ship.skelAnime.playSpeed)) {
                ExplodeHeadset(ending, play);
                ShowStatic(play);
                ending.step = EndingStep::Standing;
                ending.timer = STANDING_FRAMES;
            }
            break;
        case EndingStep::Standing:
            if (DECR(ending.timer) == 0) {
                Message_StartTextbox(play, IVAN_TEXT_ID, &ending.actor);
                ending.step = EndingStep::Talking;
            }
            break;
        case EndingStep::Talking:
            if (play->msgCtx.msgMode == MSGMODE_NONE) {
                ending.step = EndingStep::Closing;
                ending.timer = CLOSING_HOLD_FRAMES;
            }
            break;
        case EndingStep::Closing:
            if (DECR(ending.timer) == 0) {
                ending.step = EndingStep::FadingOut;
            }
            break;
        case EndingStep::FadingOut:
            ending.timer++;
            FillScreen(play, { 0, 0, 0 }, 255.0f * ending.timer / FADE_OUT_FRAMES);
            if (ending.timer > FADE_OUT_FRAMES) {
                ending.step = EndingStep::Over;
                SamusEnding_ReturnToTitle();
            }
            break;
        case EndingStep::Over:
            break;
    }
}

static void SamusEnding_Draw(Actor* thisx, PlayState* play) {
    SamusEnding& ending = *reinterpret_cast<SamusEnding*>(thisx);
    const bool exploded = (ending.step != EndingStep::Sitting);
    SamusShip_Draw(ending.ship, ending.actor, play, !exploded);
    if (exploded) {
        DrawPieces(play);
    }
}

static s16 SamusEnding_GetActorId() {
    static std::optional<s16> sActorId;

    if (!sActorId.has_value()) {
        ActorDBInit init;
        init.name = "En_Samus_Ending";
        init.desc = "Samus Ending";
        init.category = ACTORCAT_ITEMACTION;
        init.flags = ACTOR_FLAG_UPDATE_CULLING_DISABLED | ACTOR_FLAG_DRAW_CULLING_DISABLED;
        init.objectId = OBJECT_GAMEPLAY_KEEP;
        init.instanceSize = sizeof(SamusEnding);
        init.init = SamusEnding_Init;
        init.destroy = SamusEnding_Destroy;
        init.update = SamusEnding_Update;
        init.draw = SamusEnding_Draw;
        sActorId = static_cast<s16>(ActorDB::Instance->AddEntry(init).entry.id);
    }
    return *sActorId;
}

bool SamusEnding_CanStart() {
    return CVAR_PLAYABLE_SAMUS_VALUE && (gPlayState != nullptr) && (gPlayState->pauseCtx.state == 0) &&
           (gPlayState->transitionTrigger == TRANS_TRIGGER_OFF) && SamusShip_CanStandUp();
}

void SamusEnding_Start() {
    sEndingPending = true;
    gSaveContext.dayTime = INTRO_DAY_TIME;
    gSaveContext.cutsceneIndex = 0;
    gPlayState->nextEntranceIndex = ENTR_BESITU_0;
    gPlayState->transitionTrigger = TRANS_TRIGGER_START;
    gPlayState->transitionType = TRANS_TYPE_FADE_BLACK;
}

void SamusEnding_ReturnToTitle() {
    SET_NEXT_GAMESTATE(gGameState, TitleSetup_Init, GameState);
    gGameState->running = false;
    GameInteractor::Instance->ExecuteHooks<GameInteractor::OnExitGame>(gSaveContext.fileNum);
}

static void SpawnEnding() {
    if (!sEndingPending || (gPlayState == nullptr) || (gPlayState->sceneNum != SCENE_BESITU)) {
        return;
    }
    sEndingPending = false;
    SamusShip_SpawnDirector(gPlayState, SamusEnding_GetActorId());
}

static void WriteIvansText(uint16_t* textId, bool* loadFromMessageTable) {
    if (*textId != IVAN_TEXT_ID) {
        return;
    }
    SamusIvan_LoadSpeech(IVAN_TEXT);
    *loadFromMessageTable = false;
}

static void RegisterSamusEnding() {
    SamusEnding_GetActorId();
    COND_HOOK(OnGameFrameUpdate, CVAR_PLAYABLE_SAMUS_VALUE, SpawnEnding);
    COND_HOOK(OnOpenText, CVAR_PLAYABLE_SAMUS_VALUE, WriteIvansText);
    COND_HOOK(OnExitGame, CVAR_PLAYABLE_SAMUS_VALUE, [](int32_t) { sEndingPending = false; });
}

static RegisterShipInitFunc initFunc(RegisterSamusEnding, { CVAR_PLAYABLE_SAMUS_NAME });
