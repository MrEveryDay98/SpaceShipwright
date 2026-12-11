#include <algorithm>
#include <array>
#include <cfloat>
#include <cmath>
#include <memory>
#include <string>
#include <vector>

#include <fast/resource/type/DisplayList.h>
#include <libultraship/bridge/consolevariablebridge.h>
#include <ship/Context.h>
#include <ship/resource/ResourceManager.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/ArmCannon.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusFinalBattle.h"
#include "soh/Enhancements/custom-message/CustomMessageManager.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ShipInit.hpp"
#include "soh/frame_interpolation.h"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "variables.h"
#include "soh/framebuffer_effects.h"
#include <objects/object_ganon_anime3/object_ganon_anime3.h>
#include "objects/gameplay_keep/gameplay_keep.h"
#include "src/overlays/actors/ovl_Boss_Ganon2/z_boss_ganon2.h"
extern PlayState* gPlayState;
extern GameState* gGameState;
void BossGanon2_SetObjectSegment(BossGanon2* ganon, PlayState* play, s32 objectId, u8 setRSPSegment);
int16_t OTRGetRectDimensionFromLeftEdge(float v);
int16_t OTRGetRectDimensionFromRightEdge(float v);
uint32_t OTRGetGameRenderWidth();
uint32_t OTRGetGameRenderHeight();
int gfx_create_framebuffer(uint32_t width, uint32_t height, uint32_t native_width, uint32_t native_height,
                           uint8_t resize, bool forceFixedAspect);
}

// Samus's last fight (docs/samus-mod/PLAN.md, final battle rework): Ganon doesn't knock the Master Sword away, the
// sword manifests in her hand for the final blow, and the frame it pierces his head melts away in green into her own
// ending.
static constexpr f32 HALF_TURN = static_cast<f32>(M_PI);
// Ganondorf floats up out of the rubble in state 14, where Link draws his sword at 20; Samus aims her cannon at him
// from then until Ganon lands and she takes her guard (state 22 at 215).
static constexpr s16 GANONDORF_RISES_CS_STATE = 14;
static constexpr u32 GANONDORF_RISES_AIM_CS_TIMER = 20;
static constexpr s16 GANON_LANDS_CS_STATE = 22;
static constexpr u32 GANON_GUARD_CS_TIMER = 215;
static constexpr s16 MAX_GANON_AIM_PITCH = 0x3000;
static constexpr s16 MAX_GANON_AIM_YAW = 0x4000;
static constexpr s16 GANON_FIGHT_START_CS_STATE = 29;
static constexpr s16 GANON_FINAL_BLOW_CS_STATE = 7;
// The final blow's last strike lands at 72; the frame after it shows the blood it spills.
static constexpr u32 PIERCE_CAPTURE_CS_TIMER = 73;

static constexpr const char* MASTER_SWORD_DL = "overlays/ovl_Boss_Ganon2/gGanonMasterSwordDL";
// Link's sword runs along the hand's x axis, from the grip at the origin to its tip 4000 units out, 400 units up.
static constexpr Vec3f HAND_GRIP = { 0.0f, 400.0f, 0.0f };
static constexpr f32 HAND_BLADE_LENGTH = 4000.0f;
static constexpr f32 GRIP_FRACTION = 0.1f;
static constexpr f32 GLOW_LENGTH_SCALE = 1.04f;
static constexpr f32 GLOW_WIDTH_SCALE = 1.6f;
static constexpr Color_RGBA8 SWORD_CORE_COLOR = { 200, 245, 255, 150 };
static constexpr Color_RGBA8 SWORD_GLOW_COLOR = { 110, 210, 255, 60 };
static constexpr f32 SWORD_GLOW_PULSE = 30.0f;
// The sword fades in at the start of the final blow, whole by its first strike at 20.
static constexpr f32 SWORD_FADE_IN_FRAMES = 20.0f;
// Her parry swing, at the speed it has in play.
static constexpr f32 PARRY_SWING_FRAMES = 16.0f;
static constexpr f32 PARRY_SETTLE_MORPH_FRAMES = -8.0f;

// The melt is laid out in the captured frame's own pixels: 2-pixel columns that fall in whole pixels. Its pace is
// counted in N64 screen lines, so it takes as long at any resolution.
static constexpr s32 MELT_COLUMN_PX = 2;
static constexpr f32 MELT_LINES = SCREEN_HEIGHT;
static constexpr s32 MELT_DELAY_BLOCK_COLUMNS = 8;
static constexpr f32 MELT_MAX_DELAY = 8.0f;
static constexpr f32 MELT_COLUMN_JITTER = 1.5f;
static constexpr f32 MELT_ACCEL = 0.2f;
static constexpr f32 MELT_MAX_SPEED = 6.0f;
static constexpr f32 MELT_GREEN_START = 0.4f;
static constexpr f32 MELT_GREEN_RATE = 1.5f;
static constexpr Color_RGB8 MELT_GREEN = { 40, 255, 90 };
static constexpr Color_RGB8 MELT_EDGE_COLOR = { 170, 255, 190 };
static constexpr s32 MELT_EDGE_PX = 2;
static constexpr s32 RAIN_GROUP_COLUMNS = 2;
static constexpr s32 RAIN_BIT_PX = 4;
static constexpr f32 RAIN_LENGTH = 0.08f;
static constexpr u8 RAIN_ALPHA = 210;
static constexpr u32 RAIN_DENSITY_PERCENT = 55;
static constexpr u32 RAIN_BRIGHT_ONE_IN = 8;
static constexpr s32 SCANLINE_PERIOD_PX = 3;
static constexpr u8 SCANLINE_ALPHA = 90;
static constexpr s32 DATA_SPARKS = 8;
static constexpr s32 DATA_SPARK_MAX_PX = 12;
static constexpr u8 DATA_SPARK_ALPHA = 170;
// Before it melts, the frozen frame glitches: horizontal slices jump sideways in green, with tear lines across it.
static constexpr s16 GLITCH_FRAMES = 10;
static constexpr s32 GLITCH_BANDS = 6;
static constexpr f32 GLITCH_BAND_MAX_HEIGHT = 0.05f;
static constexpr f32 GLITCH_BAND_MAX_SHIFT = 0.05f;
static constexpr u8 GLITCH_GREEN_LERP = 180;
static constexpr s32 GLITCH_TEARS = 3;
static constexpr s32 GLITCH_TEAR_PX = 2;
static constexpr s16 BLACK_HOLD_FRAMES = 20;
static constexpr s16 CAPTURE_WAIT_FRAMES = 3;
// Time to close the menu after asking for the demo.
static constexpr s16 DEMO_DELAY_FRAMES = 40;
// Rectangles and the scissor are given in 10.2 units of the target's size, which the scissor holds only up to 1023.
static constexpr s32 MAX_TARGET_UNITS = 1023;

static constexpr u16 ENDING_PLACEHOLDER_TEXT_ID = 0x7E02;
static constexpr const char* ENDING_PLACEHOLDER_TEXT = "%gEnding placeholder: Samus's escape from VRECS plays here.";

enum class EndingStage { None, DemoWait, Capturing, Glitching, Melting, Black, Placeholder };

struct Ending {
    EndingStage stage = EndingStage::None;
    u8 captured = false;
    s16 timer = 0;
    u32 frame = 0;
    bool demo = false;
    std::vector<f32> drop;
};

// A framebuffer to draw the melt in, sized in units that land on whole or half pixels of the game's frame.
struct MeltTarget {
    s32 fb;
    s32 width;
    s32 height;
};

static Ending sEnding;
static s32 sMeltFrameBuffer = -1;
static std::vector<MeltTarget> sMeltTargets;

[[nodiscard]] static bool PlayingAsSamus() {
    return (gPlayState != nullptr) && PlayableSamus_UsesSamusSkeleton(GET_PLAYER(gPlayState)->skelAnime);
}

[[nodiscard]] static const BossGanon2* FindGanon() {
    return reinterpret_cast<const BossGanon2*>(Actor_Find(&gPlayState->actorCtx, ACTOR_BOSS_GANON2, ACTORCAT_BOSS));
}

// Samus parries Ganon's blow instead of losing the sword, and the intro picks up where he roars before the fight.
[[nodiscard]] static LinkAnimationHeader* KeepAnim(const char* anim) {
    return reinterpret_cast<LinkAnimationHeader*>(const_cast<char*>(anim));
}

static bool sSettlingFromParry = false;

static void ParryGanonsBlow(BossGanon2* ganon, bool* should) {
    if (!PlayingAsSamus()) {
        return;
    }
    *should = false;
    Sfx_PlaySfxCentered(NA_SE_IT_SHIELD_REFLECT_SW);
    func_800A9F6C(0.0f, 0xFF, 0xA, 0x32);
    // The cutscene's guard pose only plays its animation on, so the parry swing replaces it.
    Player* player = GET_PLAYER(gPlayState);
    LinkAnimationHeader* swing = KeepAnim(gPlayerAnim_link_fighter_normal_kiru_finsh);
    LinkAnimation_PlayOnceSetSpeed(gPlayState, &player->skelAnime, swing,
                                   static_cast<f32>(Animation_GetLastFrame(swing)) / PARRY_SWING_FRAMES);
    sSettlingFromParry = true;
    Sfx_PlaySfxCentered(NA_SE_IT_SWORD_SWING_HARD);

    BossGanon2_SetObjectSegment(ganon, gPlayState, OBJECT_GANON_ANIME3, false);
    Animation_MorphToPlayOnce(&ganon->skelAnime, (AnimationHeader*)gGanonRoarAnim, 0.0f);
    ganon->unk_194 = Animation_GetLastFrame((AnimationHeader*)gGanonRoarAnim);
    ganon->actor.shape.yOffset = 0.0f;
    ganon->actor.world.pos.y = 1086.0f;
    ganon->actor.gravity = -1.0f;
    ganon->unk_335 = 1;
    ganon->unk_224 = 1.0f;
    // Ganon fights as he does once Link has the sword back.
    ganon->unk_334 = 1;
    ganon->csState = GANON_FIGHT_START_CS_STATE;
    ganon->csTimer = 0;
}

// Once the parry swing ends, Samus eases back into her standing idle until the fight hands her control.
static void SettleFromParry() {
    if (!sSettlingFromParry) {
        return;
    }
    SkelAnime& skelAnime = GET_PLAYER(gPlayState)->skelAnime;
    LinkAnimationHeader* swing = KeepAnim(gPlayerAnim_link_fighter_normal_kiru_finsh);
    if (skelAnime.animation != swing) {
        sSettlingFromParry = false;
        return;
    }
    if (skelAnime.curFrame < skelAnime.endFrame) {
        return;
    }
    LinkAnimationHeader* idle = KeepAnim(gPlayerAnim_link_normal_wait);
    LinkAnimation_Change(gPlayState, &skelAnime, idle, 1.0f, 0.0f, Animation_GetLastFrame(idle), ANIMMODE_LOOP,
                         PARRY_SETTLE_MORPH_FRAMES);
    sSettlingFromParry = false;
}

[[nodiscard]] static bool AimsAtGanon(const BossGanon2& ganon) {
    if (ganon.csState == GANONDORF_RISES_CS_STATE) {
        return ganon.csTimer >= GANONDORF_RISES_AIM_CS_TIMER;
    }
    return ((ganon.csState > GANONDORF_RISES_CS_STATE) && (ganon.csState < GANON_LANDS_CS_STATE)) ||
           ((ganon.csState == GANON_LANDS_CS_STATE) && (ganon.csTimer < GANON_GUARD_CS_TIMER));
}

// Instead of drawing the sword as Ganondorf rises, Samus holds her cannon on his head through his transformation.
static void AimCannonAtGanon() {
    Player* player = GET_PLAYER(gPlayState);
    if (!PlayableSamus_UsesSamusSkeleton(player->skelAnime)) {
        return;
    }
    const BossGanon2* ganon = FindGanon();
    if ((ganon == nullptr) || !AimsAtGanon(*ganon)) {
        return;
    }
    ArmCannon_ApplyAimPose(player);
    Vec3f from = player->bodyPartsPos[PLAYER_BODYPART_R_SHOULDER];
    Vec3f head = ganon->unk_1B8;
    player->upperLimbRot.x = std::clamp<s16>(Math_Vec3f_Pitch(&from, &head), -MAX_GANON_AIM_PITCH, MAX_GANON_AIM_PITCH);
    player->upperLimbRot.y = std::clamp<s16>(static_cast<s16>(Math_Vec3f_Yaw(&from, &head) - player->actor.shape.rot.y),
                                             -MAX_GANON_AIM_YAW, MAX_GANON_AIM_YAW);
    player->upperLimbYawSecondary = 0;
    player->unk_6AE_rotFlags |= UNK6AE_ROT_UPPER_X | UNK6AE_ROT_UPPER_Y;
}

// The sword's triangles without its material, so it can be drawn as light, and how it fits Samus's hand.
struct ManifestedSword {
    std::shared_ptr<Fast::DisplayList> source;
    std::vector<Gfx> instructions;
    s32 axis = 1;
    f32 tipSign = -1.0f;
    Vec3f grip{};
    f32 scale = 1.0f;
    bool valid = false;
};

static void IncludeVertices(const Vtx* vtx, size_t count, Vec3f& min, Vec3f& max, std::vector<Vec3f>& points) {
    for (size_t i = 0; i < count; i++) {
        const Vec3f p = { static_cast<f32>(vtx[i].v.ob[0]), static_cast<f32>(vtx[i].v.ob[1]),
                          static_cast<f32>(vtx[i].v.ob[2]) };
        min = { std::min(min.x, p.x), std::min(min.y, p.y), std::min(min.z, p.z) };
        max = { std::max(max.x, p.x), std::max(max.y, p.y), std::max(max.z, p.z) };
        points.push_back(p);
    }
}

[[nodiscard]] static f32 Axis(const Vec3f& v, s32 axis) {
    return (axis == 0) ? v.x : ((axis == 1) ? v.y : v.z);
}

static void SetAxis(Vec3f& v, s32 axis, f32 value) {
    (axis == 0 ? v.x : (axis == 1 ? v.y : v.z)) = value;
}

// The blade is the sword's longest extent; its tip is the end that is narrower than the guard at the other end.
static void FitSword(ManifestedSword& sword, const Vec3f& min, const Vec3f& max, const std::vector<Vec3f>& points) {
    const Vec3f size = { max.x - min.x, max.y - min.y, max.z - min.z };
    sword.axis = (size.x >= size.y && size.x >= size.z) ? 0 : ((size.y >= size.z) ? 1 : 2);
    const f32 lo = Axis(min, sword.axis);
    const f32 length = Axis(size, sword.axis);
    if (length <= 0.0f) {
        return;
    }
    const Vec3f center = { (min.x + max.x) * 0.5f, (min.y + max.y) * 0.5f, (min.z + max.z) * 0.5f };
    f32 widthLow = 0.0f;
    f32 widthHigh = 0.0f;
    for (const Vec3f& p : points) {
        const f32 along = (Axis(p, sword.axis) - lo) / length;
        Vec3f off = { p.x - center.x, p.y - center.y, p.z - center.z };
        SetAxis(off, sword.axis, 0.0f);
        const f32 width = sqrtf(SQ(off.x) + SQ(off.y) + SQ(off.z));
        if (along < 0.35f) {
            widthLow = std::max(widthLow, width);
        } else if (along > 0.65f) {
            widthHigh = std::max(widthHigh, width);
        }
    }
    sword.tipSign = (widthHigh < widthLow) ? 1.0f : -1.0f;
    const f32 hiltEnd = (sword.tipSign > 0.0f) ? lo : (lo + length);
    sword.grip = center;
    SetAxis(sword.grip, sword.axis, hiltEnd + sword.tipSign * GRIP_FRACTION * length);
    sword.scale = HAND_BLADE_LENGTH / ((1.0f - GRIP_FRACTION) * length);
    sword.valid = true;
}

[[nodiscard]] static ManifestedSword& GetManifestedSword() {
    static ManifestedSword sSword;
    if (sSword.source != nullptr) {
        return sSword;
    }
    sSword.source = std::static_pointer_cast<Fast::DisplayList>(
        Ship::Context::GetRawInstance()->GetResourceManager()->LoadResource(MASTER_SWORD_DL));
    if (sSword.source == nullptr) {
        return sSword;
    }

    auto* resources = Ship::Context::GetRawInstance()->GetResourceManager().get();
    Vec3f min = { FLT_MAX, FLT_MAX, FLT_MAX };
    Vec3f max = { -FLT_MAX, -FLT_MAX, -FLT_MAX };
    std::vector<Vec3f> points;
    sSword.instructions = sSword.source->Instructions;
    for (size_t i = 0; i < sSword.instructions.size(); i++) {
        Gfx& cmd = sSword.instructions[i];
        switch (static_cast<u8>(cmd.words.w0 >> 24)) {
            case G_SETCOMBINE:
            case G_SETOTHERMODE_L:
            case G_SETOTHERMODE_H:
            case G_RDPSETOTHERMODE:
            case G_SETPRIMCOLOR:
            case G_SETENVCOLOR:
            case G_GEOMETRYMODE:
                cmd = gsDPNoOp();
                break;
            case G_VTX_OTR_FILEPATH:
                if (i + 1 < sSword.instructions.size()) {
                    const Gfx& counts = sSword.instructions[i + 1];
                    const auto* vtx = static_cast<const Vtx*>(
                        resources->GetResourceRawPointer(reinterpret_cast<const char*>(cmd.words.w1)));
                    if (vtx != nullptr) {
                        IncludeVertices(vtx + (counts.words.w1 & 0xFFFF), counts.words.w0, min, max, points);
                    }
                }
                i++;
                break;
            case G_VTX_OTR_HASH:
                if (i + 1 < sSword.instructions.size()) {
                    const Gfx& hashCmd = sSword.instructions[i + 1];
                    const uint64_t hash = (static_cast<uint64_t>(hashCmd.words.w0) << 32) + hashCmd.words.w1;
                    const auto* base = static_cast<const char*>(resources->GetResourceRawPointer(hash));
                    if ((base != nullptr) && (cmd.words.w1 <= 0xFFFFF)) {
                        IncludeVertices(reinterpret_cast<const Vtx*>(base + cmd.words.w1), (cmd.words.w0 >> 12) & 0xFF,
                                        min, max, points);
                    }
                }
                i++;
                break;
            case G_DL_OTR_HASH:
            case G_SETTIMG_OTR_HASH:
            case G_MARKER:
            case G_MTX_OTR:
            case G_BRANCH_Z_OTR:
                // Their second entry is data, not a command.
                i++;
                break;
            default:
                break;
        }
    }
    if (!points.empty()) {
        FitSword(sSword, min, max, points);
    }
    return sSword;
}

static void DrawSwordPass(PlayState* play, MtxF* hand, const ManifestedSword& sword, f32 widthScale, f32 lengthScale,
                          Color_RGBA8 color) {
    Vec3f scale = { widthScale, widthScale, widthScale };
    SetAxis(scale, sword.axis, lengthScale);

    OPEN_DISPS(play->state.gfxCtx);
    Matrix_Put(hand);
    Matrix_Translate(HAND_GRIP.x, HAND_GRIP.y, HAND_GRIP.z, MTXMODE_APPLY);
    if (sword.axis == 0) {
        Matrix_RotateZ((sword.tipSign > 0.0f) ? 0.0f : HALF_TURN, MTXMODE_APPLY);
    } else if (sword.axis == 1) {
        Matrix_RotateZ(-sword.tipSign * HALF_TURN / 2.0f, MTXMODE_APPLY);
    } else {
        Matrix_RotateY(sword.tipSign * HALF_TURN / 2.0f, MTXMODE_APPLY);
    }
    Matrix_Scale(sword.scale * scale.x, sword.scale * scale.y, sword.scale * scale.z, MTXMODE_APPLY);
    Matrix_Translate(-sword.grip.x, -sword.grip.y, -sword.grip.z, MTXMODE_APPLY);

    gDPSetPrimColor(POLY_XLU_DISP++, 0, 0, color.r, color.g, color.b, color.a);
    gSPMatrix(POLY_XLU_DISP++, MATRIX_NEWMTX(play->state.gfxCtx), G_MTX_NOPUSH | G_MTX_LOAD | G_MTX_MODELVIEW);
    gSPDisplayList(POLY_XLU_DISP++, const_cast<Gfx*>(sword.instructions.data()));
    CLOSE_DISPS(play->state.gfxCtx);
}

// During the final blow, a glowing Master Sword of light fades into Samus's hand.
static void DrawManifestedSword(void* actor) {
    Player* player = static_cast<Player*>(actor);
    if ((gPlayState == nullptr) || !PlayableSamus_UsesSamusSkeleton(player->skelAnime) ||
        (sEnding.stage != EndingStage::None) || (player->actor.scale.y < 0.0f)) {
        return;
    }
    const BossGanon2* ganon = FindGanon();
    if ((ganon == nullptr) || (ganon->csState != GANON_FINAL_BLOW_CS_STATE)) {
        return;
    }
    const ManifestedSword& sword = GetManifestedSword();
    if (!sword.valid) {
        return;
    }
    PlayState* play = gPlayState;
    const f32 pulse = sinf(play->gameplayFrames * 0.5f);
    const f32 fade = std::min(static_cast<f32>(ganon->csTimer) / SWORD_FADE_IN_FRAMES, 1.0f);
    Color_RGBA8 glow = SWORD_GLOW_COLOR;
    glow.a = static_cast<u8>(std::clamp(glow.a + SWORD_GLOW_PULSE * pulse, 0.0f, 255.0f) * fade);
    Color_RGBA8 core = SWORD_CORE_COLOR;
    core.a = static_cast<u8>(core.a * fade);

    OPEN_DISPS(play->state.gfxCtx);
    Gfx_SetupDL_25Xlu(play->state.gfxCtx);
    gSPSegment(POLY_XLU_DISP++, 0x08,
               reinterpret_cast<uintptr_t>(
                   Gfx_TexScrollEx(play->state.gfxCtx, 0, 0 - (play->gameplayFrames & 0x7F), 32, 32, 0, -1)));
    gDPSetCombineMode(POLY_XLU_DISP++, G_CC_PRIMITIVE, G_CC_PRIMITIVE);
    gDPSetRenderMode(POLY_XLU_DISP++, G_RM_FOG_SHADE_A, G_RM_AA_ZB_XLU_SURF2);
    gSPClearGeometryMode(POLY_XLU_DISP++, G_TEXTURE_GEN | G_TEXTURE_GEN_LINEAR | G_LIGHTING | G_CULL_FRONT);
    gSPSetGeometryMode(POLY_XLU_DISP++, G_CULL_BACK);
    CLOSE_DISPS(play->state.gfxCtx);

    DrawSwordPass(play, &player->mf_9E0, sword, GLOW_WIDTH_SCALE, GLOW_LENGTH_SCALE, glow);
    DrawSwordPass(play, &player->mf_9E0, sword, 1.0f, 1.0f, core);
}

static void StartMelt(bool demo) {
    if (sMeltFrameBuffer == -1) {
        sMeltFrameBuffer =
            gfx_create_framebuffer(SCREEN_WIDTH, SCREEN_HEIGHT, SCREEN_WIDTH, SCREEN_HEIGHT, true, false);
    }
    sEnding = Ending{};
    sEnding.stage = EndingStage::Capturing;
    sEnding.demo = demo;
    // Each column waits a few frames before falling, close to its neighbors' wait, as in Doom's screen melt.
    const s32 columns = (static_cast<s32>(OTRGetGameRenderWidth()) + MELT_COLUMN_PX - 1) / MELT_COLUMN_PX;
    sEnding.drop.resize(std::max(columns, 1));
    f32 blockDelay = Rand_ZeroFloat(MELT_MAX_DELAY);
    for (size_t i = 0; i < sEnding.drop.size(); i++) {
        if ((i % MELT_DELAY_BLOCK_COLUMNS) == 0) {
            blockDelay = std::clamp(blockDelay + Rand_CenteredFloat(3.0f), 0.0f, MELT_MAX_DELAY);
        }
        sEnding.drop[i] = -(blockDelay + Rand_ZeroFloat(MELT_COLUMN_JITTER));
    }
    if (!demo) {
        Audio_QueueSeqCmd(0x1 << 28 | SEQ_PLAYER_BGM_MAIN << 24 | 0x100FF);
    }
}

static void WatchForPierce(void* actor) {
    const BossGanon2* ganon = static_cast<BossGanon2*>(actor);
    if ((sEnding.stage == EndingStage::None) && (ganon->csState == GANON_FINAL_BLOW_CS_STATE) &&
        (ganon->csTimer == PIERCE_CAPTURE_CS_TIMER) && PlayingAsSamus() && !IS_BOSS_RUSH) {
        StartMelt(false);
    }
}

static void FreezeWorld(void* actor, bool* result) {
    if ((sEnding.stage != EndingStage::None) && (sEnding.stage != EndingStage::DemoWait)) {
        *result = false;
    }
}

static void ReturnToTitle() {
    sEnding = Ending{};
    SET_NEXT_GAMESTATE(gGameState, TitleSetup_Init, GameState);
    gGameState->running = false;
    GameInteractor::Instance->ExecuteHooks<GameInteractor::OnExitGame>(gSaveContext.fileNum);
}

static void UpdateEnding() {
    if ((sEnding.stage == EndingStage::None) || (gPlayState == nullptr)) {
        return;
    }
    sEnding.frame++;
    switch (sEnding.stage) {
        case EndingStage::DemoWait:
            if (--sEnding.timer <= 0) {
                StartMelt(true);
            }
            break;
        case EndingStage::Capturing:
            if (sEnding.captured || (++sEnding.timer > CAPTURE_WAIT_FRAMES)) {
                sEnding.stage = EndingStage::Glitching;
                sEnding.timer = GLITCH_FRAMES;
            }
            break;
        case EndingStage::Glitching:
            if (--sEnding.timer <= 0) {
                sEnding.stage = EndingStage::Melting;
            }
            break;
        case EndingStage::Melting: {
            bool done = true;
            for (f32& drop : sEnding.drop) {
                if (drop < 0.0f) {
                    drop = std::min(drop + 1.0f, 0.0f);
                } else if (drop < MELT_LINES) {
                    drop += std::min(1.0f + MELT_ACCEL * drop, MELT_MAX_SPEED);
                }
                done = done && (drop >= MELT_LINES);
            }
            if (done) {
                sEnding.stage = EndingStage::Black;
                sEnding.timer = BLACK_HOLD_FRAMES;
            }
            break;
        }
        case EndingStage::Black:
            if ((--sEnding.timer <= 0) && sEnding.demo) {
                sEnding = Ending{};
            } else if (sEnding.timer <= 0) {
                sEnding.stage = EndingStage::Placeholder;
                Message_StartTextbox(gPlayState, ENDING_PLACEHOLDER_TEXT_ID, nullptr);
            }
            break;
        case EndingStage::Placeholder:
            if (gPlayState->msgCtx.msgMode == MSGMODE_NONE) {
                ReturnToTitle();
            }
            break;
        default:
            break;
    }
}

[[nodiscard]] static u32 Hash(u32 a, u32 b, u32 c) {
    u32 h = (a * 0x9E3779B1u) ^ ((b + 0x7F4A7C15u) * 0x85EBCA77u) ^ ((c + 0x165667B1u) * 0xC2B2AE3Du);
    h ^= h >> 15;
    h *= 0x2C1B3C6Du;
    h ^= h >> 12;
    return h;
}

[[nodiscard]] static f32 HashUnit(u32 a, u32 b, u32 c) {
    return static_cast<f32>(Hash(a, b, c) & 0xFFFF) / 65535.0f;
}

[[nodiscard]] static const MeltTarget& GetMeltTarget(s32 renderWidth, s32 renderHeight) {
    s32 step = 1;
    while ((renderWidth / step > MAX_TARGET_UNITS) || (renderHeight / step > MAX_TARGET_UNITS)) {
        step *= 2;
    }
    const s32 width = std::max((renderWidth / step) & ~1, 2);
    const s32 height = std::max((renderHeight / step) & ~1, 2);
    for (const MeltTarget& target : sMeltTargets) {
        if ((target.width == width) && (target.height == height)) {
            return target;
        }
    }
    // Resized with the game's frame, at a fixed aspect, so its units stay a fixed number of pixels.
    sMeltTargets.push_back({ gfx_create_framebuffer(width, height, width, height, true, true), width, height });
    return sMeltTargets.back();
}

// Pixel positions in the captured frame, as 10.2 units of the target.
struct MeltCanvas {
    const MeltTarget& target;
    s32 width;
    s32 height;

    [[nodiscard]] s32 X(s32 px) const {
        return static_cast<s32>(lroundf(4.0f * px * target.width / width));
    }
    [[nodiscard]] s32 Y(s32 py) const {
        return static_cast<s32>(lroundf(4.0f * py * target.height / height));
    }
};

static Gfx* SolidRect(Gfx* gfx, const MeltCanvas& canvas, s32 x0, s32 y0, s32 x1, s32 y1, Color_RGBA8 color) {
    x0 = std::max(x0, 0);
    y0 = std::max(y0, 0);
    x1 = std::min(x1, canvas.width);
    y1 = std::min(y1, canvas.height);
    if ((x1 <= x0) || (y1 <= y0)) {
        return gfx;
    }
    gDPSetPrimColor(gfx++, 0, 0, color.r, color.g, color.b, color.a);
    gSPTextureRectangle(gfx++, canvas.X(x0), canvas.Y(y0), canvas.X(x1), canvas.Y(y1), G_TX_RENDERTILE, 0, 0, 0, 0);
    return gfx;
}

// Part of the captured frame, from (sx, sy), drawn at (x0, y0) to (x1, y1), turned green by `greenLerp`.
static Gfx* FrameRect(Gfx* gfx, const MeltCanvas& canvas, s32 x0, s32 y0, s32 x1, s32 y1, s32 sx, s32 sy,
                      u8 greenLerp) {
    const s32 clipLeft = std::max(-x0, 0);
    const s32 clipRight = std::max(x1 - canvas.width, 0);
    x0 += clipLeft;
    sx += clipLeft;
    x1 -= clipRight;
    y1 = std::min(y1, canvas.height);
    if ((x1 <= x0) || (y1 <= y0)) {
        return gfx;
    }
    gDPSetGrayscaleColor(gfx++, MELT_GREEN.r, MELT_GREEN.g, MELT_GREEN.b, greenLerp);
    gDPImageRectangle(gfx++, canvas.X(x0), canvas.Y(y0), sx, sy, canvas.X(x1), canvas.Y(y1), sx + (x1 - x0),
                      sy + (y1 - y0), G_TX_RENDERTILE, canvas.width, canvas.height);
    return gfx;
}

static Gfx* SetupFrameRects(Gfx* gfx) {
    gDPSetOtherMode(gfx++,
                    G_AD_DISABLE | G_CD_DISABLE | G_CK_NONE | G_TC_FILT | G_TF_POINT | G_TT_NONE | G_TL_TILE |
                        G_TD_CLAMP | G_TP_NONE | G_CYC_1CYCLE | G_PM_NPRIMITIVE,
                    G_AC_NONE | G_ZS_PRIM | G_RM_OPA_SURF | G_RM_OPA_SURF2);
    gDPSetEnvColor(gfx++, 255, 255, 255, 255);
    gDPSetCombineLERP(gfx++, TEXEL0, 0, ENVIRONMENT, 0, 0, 0, 0, ENVIRONMENT, TEXEL0, 0, ENVIRONMENT, 0, 0, 0, 0,
                      ENVIRONMENT);
    gDPSetTextureImageFB(gfx++, 0, 0, 0, sMeltFrameBuffer);
    gSPGrayscale(gfx++, true);
    return gfx;
}

static Gfx* SetupSolidRects(Gfx* gfx) {
    gSPGrayscale(gfx++, false);
    gfx = Gfx_SetupDL_57(gfx);
    gDPSetRenderMode(gfx++, G_RM_XLU_SURF, G_RM_XLU_SURF2);
    gDPSetAlphaDither(gfx++, G_AD_DISABLE);
    gDPSetColorDither(gfx++, G_CD_DISABLE);
    return gfx;
}

// The frozen frame with slices of it jumping sideways, and bright tear lines.
static Gfx* DrawGlitch(Gfx* gfx, const MeltCanvas& canvas) {
    gfx = SetupFrameRects(gfx);
    gfx = FrameRect(gfx, canvas, 0, 0, canvas.width, canvas.height, 0, 0, 0);
    for (s32 i = 0; i < GLITCH_BANDS; i++) {
        const s32 y = static_cast<s32>(HashUnit(sEnding.frame, i, 1) * canvas.height);
        const s32 h = 1 + static_cast<s32>(HashUnit(sEnding.frame, i, 2) * GLITCH_BAND_MAX_HEIGHT * canvas.height);
        const s32 shift =
            static_cast<s32>((HashUnit(sEnding.frame, i, 3) * 2.0f - 1.0f) * GLITCH_BAND_MAX_SHIFT * canvas.width);
        gfx = FrameRect(gfx, canvas, shift, y, canvas.width + shift, y + h, 0, y, GLITCH_GREEN_LERP);
    }
    gfx = SetupSolidRects(gfx);
    for (s32 i = 0; i < GLITCH_TEARS; i++) {
        const s32 y = static_cast<s32>(HashUnit(sEnding.frame, i, 4) * canvas.height);
        gfx = SolidRect(gfx, canvas, 0, y, canvas.width, y + GLITCH_TEAR_PX,
                        { MELT_EDGE_COLOR.r, MELT_EDGE_COLOR.g, MELT_EDGE_COLOR.b, 200 });
    }
    return gfx;
}

[[nodiscard]] static s32 ColumnDrop(const MeltCanvas& canvas, s32 column) {
    const s32 columns = (canvas.width + MELT_COLUMN_PX - 1) / MELT_COLUMN_PX;
    const size_t index =
        std::min(static_cast<size_t>(column) * sEnding.drop.size() / std::max(columns, 1), sEnding.drop.size() - 1);
    return static_cast<s32>(std::max(sEnding.drop[index], 0.0f) * canvas.height / MELT_LINES);
}

// Columns of the frozen frame fall and turn green; data streams off their bright top edges, over CRT scanlines.
static Gfx* DrawMeltingFrame(Gfx* gfx, const MeltCanvas& canvas) {
    const s32 columns = (canvas.width + MELT_COLUMN_PX - 1) / MELT_COLUMN_PX;
    gfx = SetupFrameRects(gfx);
    for (s32 c = 0; c < columns; c++) {
        const s32 drop = ColumnDrop(canvas, c);
        if (drop >= canvas.height) {
            continue;
        }
        const f32 green = (drop > 0) ? std::min(MELT_GREEN_START + MELT_GREEN_RATE * drop / canvas.height, 1.0f) : 0.0f;
        const s32 x = c * MELT_COLUMN_PX;
        gfx = FrameRect(gfx, canvas, x, drop, x + MELT_COLUMN_PX, canvas.height, x, 0, static_cast<u8>(255 * green));
    }

    gfx = SetupSolidRects(gfx);
    for (s32 y = 0; y < canvas.height; y += SCANLINE_PERIOD_PX) {
        gfx = SolidRect(gfx, canvas, 0, y, canvas.width, y + 1, { 0, 0, 0, SCANLINE_ALPHA });
    }

    const s32 rainLength = static_cast<s32>(RAIN_LENGTH * canvas.height);
    const s32 groupPx = RAIN_GROUP_COLUMNS * MELT_COLUMN_PX;
    for (s32 g = 0; g * RAIN_GROUP_COLUMNS < columns; g++) {
        const s32 drop = ColumnDrop(canvas, g * RAIN_GROUP_COLUMNS);
        if ((drop <= 0) || (drop >= canvas.height)) {
            continue;
        }
        const s32 length = std::min(drop, rainLength);
        for (s32 j = 0; j * RAIN_BIT_PX < length; j++) {
            const u32 bit = Hash(g, j + sEnding.frame, 5);
            if ((bit % 100) >= RAIN_DENSITY_PERCENT) {
                continue;
            }
            const u8 alpha = static_cast<u8>(RAIN_ALPHA * (1.0f - static_cast<f32>(j * RAIN_BIT_PX) / length));
            const Color_RGB8 color = ((bit / 100) % RAIN_BRIGHT_ONE_IN == 0) ? MELT_EDGE_COLOR : MELT_GREEN;
            const s32 bottom = drop - MELT_EDGE_PX - j * RAIN_BIT_PX;
            gfx = SolidRect(gfx, canvas, g * groupPx, bottom - RAIN_BIT_PX + 1, (g + 1) * groupPx - 1, bottom,
                            { color.r, color.g, color.b, alpha });
        }
    }

    for (s32 c = 0; c < columns; c++) {
        const s32 drop = ColumnDrop(canvas, c);
        if ((drop > 0) && (drop < canvas.height)) {
            gfx = SolidRect(gfx, canvas, c * MELT_COLUMN_PX, drop - MELT_EDGE_PX, (c + 1) * MELT_COLUMN_PX, drop,
                            { MELT_EDGE_COLOR.r, MELT_EDGE_COLOR.g, MELT_EDGE_COLOR.b, 255 });
        }
    }

    for (s32 i = 0; i < DATA_SPARKS; i++) {
        const s32 x = static_cast<s32>(HashUnit(sEnding.frame, i, 6) * canvas.width);
        const s32 y = static_cast<s32>(HashUnit(sEnding.frame, i, 7) * canvas.height);
        const s32 size = 2 + static_cast<s32>(HashUnit(sEnding.frame, i, 8) * (DATA_SPARK_MAX_PX - 2));
        gfx = SolidRect(gfx, canvas, x, y, x + size, y + size,
                        { MELT_GREEN.r, MELT_GREEN.g, MELT_GREEN.b, DATA_SPARK_ALPHA });
    }
    return gfx;
}

// The melt is drawn in its own framebuffer at the game's resolution, then shown over the whole screen.
static Gfx* DrawMelt(Gfx* gfx) {
    const s32 renderWidth = static_cast<s32>(OTRGetGameRenderWidth());
    const s32 renderHeight = static_cast<s32>(OTRGetGameRenderHeight());
    const MeltCanvas canvas = { GetMeltTarget(renderWidth, renderHeight), renderWidth, renderHeight };

    gsSPSetFB(gfx++, canvas.target.fb);
    gDPSetScissor(gfx++, G_SC_NON_INTERLACE, 0, 0, canvas.target.width, canvas.target.height);
    gSPMatrix(gfx++, &gMtxClear, G_MTX_NOPUSH | G_MTX_LOAD | G_MTX_MODELVIEW);
    gSPClearGeometryMode(gfx++, G_CULL_BOTH | G_FOG | G_LIGHTING | G_TEXTURE_GEN | G_TEXTURE_GEN_LINEAR);
    gfx = SetupSolidRects(gfx);
    gDPSetRenderMode(gfx++, G_RM_OPA_SURF, G_RM_OPA_SURF2);
    gfx = SolidRect(gfx, canvas, 0, 0, canvas.width, canvas.height, { 0, 0, 0, 255 });
    if (sEnding.stage == EndingStage::Glitching) {
        gfx = DrawGlitch(gfx, canvas);
    } else if (sEnding.stage == EndingStage::Melting) {
        gfx = DrawMeltingFrame(gfx, canvas);
    }
    gSPGrayscale(gfx++, false);
    gsSPResetFB(gfx++);
    gDPSetScissor(gfx++, G_SC_NON_INTERLACE, 0, 0, SCREEN_WIDTH, SCREEN_HEIGHT);
    FB_DrawFromFramebuffer(&gfx, canvas.target.fb, 255);
    return gfx;
}

static void DrawEnding() {
    if ((sEnding.stage == EndingStage::None) || (sEnding.stage == EndingStage::DemoWait) || (gPlayState == nullptr)) {
        return;
    }
    OPEN_DISPS(gPlayState->state.gfxCtx);
    if (sEnding.stage == EndingStage::Capturing) {
        Gfx* gfx = OVERLAY_DISP;
        FB_CopyToFramebuffer(&gfx, 0, sMeltFrameBuffer, false, &sEnding.captured);
        OVERLAY_DISP = gfx;
    } else {
        OVERLAY_DISP = DrawMelt(OVERLAY_DISP);
    }
    CLOSE_DISPS(gPlayState->state.gfxCtx);
}

static void WriteEndingPlaceholder(uint16_t* textId, bool* loadFromMessageTable) {
    if (*textId != ENDING_PLACEHOLDER_TEXT_ID) {
        return;
    }
    CustomMessage msg(ENDING_PLACEHOLDER_TEXT);
    msg.AutoFormat();
    msg.LoadIntoFont();
    *loadFromMessageTable = false;
}

bool SamusFinalBattle_CanDemoMelt() {
    return (gPlayState != nullptr) && (sEnding.stage == EndingStage::None) && (gPlayState->pauseCtx.state == 0);
}

void SamusFinalBattle_DemoMelt() {
    if (!SamusFinalBattle_CanDemoMelt()) {
        return;
    }
    sEnding = Ending{};
    sEnding.stage = EndingStage::DemoWait;
    sEnding.timer = DEMO_DELAY_FRAMES;
}

static void RegisterSamusFinalBattle() {
    const bool active = CVAR_PLAYABLE_SAMUS_VALUE;
    COND_VB_SHOULD(VB_GANON_INTRO_DRAW_SWORD, active, {
        if (PlayingAsSamus()) {
            *should = false;
        }
    });
    COND_VB_SHOULD(VB_GANON_KNOCK_AWAY_MASTER_SWORD, active, { ParryGanonsBlow(va_arg(args, BossGanon2*), should); });
    COND_ID_HOOK(OnActorDraw, ACTOR_PLAYER, active, DrawManifestedSword);
    COND_HOOK(OnPlayerUpdate, active, AimCannonAtGanon);
    COND_HOOK(OnPlayerUpdate, active, SettleFromParry);
    COND_ID_HOOK(OnActorUpdate, ACTOR_BOSS_GANON2, active, WatchForPierce);
    COND_HOOK(ShouldActorUpdate, active, FreezeWorld);
    COND_HOOK(OnGameFrameUpdate, active, UpdateEnding);
    COND_HOOK(OnPlayDrawEnd, active, DrawEnding);
    COND_HOOK(OnOpenText, active, WriteEndingPlaceholder);
    COND_HOOK(OnSceneInit, active, [](int16_t) {
        sEnding = Ending{};
        sSettlingFromParry = false;
    });
}

static RegisterShipInitFunc initFunc(RegisterSamusFinalBattle, { CVAR_PLAYABLE_SAMUS_NAME });
