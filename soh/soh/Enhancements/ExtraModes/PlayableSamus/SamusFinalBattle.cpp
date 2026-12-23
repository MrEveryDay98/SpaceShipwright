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
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusEnding.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusFinalBattle.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusScreenMelt.h"
#include "soh/Enhancements/custom-message/CustomMessageManager.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ShipInit.hpp"
#include "soh/frame_interpolation.h"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "variables.h"
#include <objects/object_ganon_anime3/object_ganon_anime3.h>
#include "objects/gameplay_keep/gameplay_keep.h"
#include "src/overlays/actors/ovl_Boss_Ganon2/z_boss_ganon2.h"
extern PlayState* gPlayState;
void BossGanon2_SetObjectSegment(BossGanon2* ganon, PlayState* play, s32 objectId, u8 setRSPSegment);
int16_t OTRGetRectDimensionFromLeftEdge(float v);
int16_t OTRGetRectDimensionFromRightEdge(float v);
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

static constexpr s16 BLACK_HOLD_FRAMES = 20;
// Time to close the menu after asking for the demo.
static constexpr s16 DEMO_DELAY_FRAMES = 40;

// Shown instead of her ending when its assets aren't installed.
static constexpr u16 ENDING_PLACEHOLDER_TEXT_ID = 0x7E02;
static constexpr const char* ENDING_PLACEHOLDER_TEXT = "%gEnding placeholder: Samus's escape from VRECS plays here.";

enum class EndingStage { None, DemoWait, Melting, Black, Leaving, Placeholder };

struct Ending {
    EndingStage stage = EndingStage::None;
    s16 timer = 0;
    bool demo = false;
};

static Ending sEnding;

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
    sEnding = Ending{};
    sEnding.stage = EndingStage::Melting;
    sEnding.demo = demo;
    SamusScreenMelt_Start(SAMUS_MELT_GREEN, false);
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
    SamusScreenMelt_Stop();
    SamusEnding_ReturnToTitle();
}

static void UpdateEnding() {
    if ((sEnding.stage == EndingStage::None) || (gPlayState == nullptr)) {
        return;
    }
    switch (sEnding.stage) {
        case EndingStage::DemoWait:
            if (--sEnding.timer <= 0) {
                StartMelt(true);
            }
            break;
        case EndingStage::Melting:
            if (SamusScreenMelt_GetStage() == SamusMeltStage::Black) {
                sEnding.stage = EndingStage::Black;
                sEnding.timer = BLACK_HOLD_FRAMES;
            }
            break;
        case EndingStage::Black:
            if ((--sEnding.timer <= 0) && sEnding.demo) {
                sEnding = Ending{};
                SamusScreenMelt_Stop();
            } else if ((sEnding.timer <= 0) && SamusEnding_CanStart()) {
                // The screen stays black until her ship's scene loads.
                sEnding.stage = EndingStage::Leaving;
                SamusEnding_Start();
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
    COND_HOOK(OnOpenText, active, WriteEndingPlaceholder);
    COND_HOOK(OnSceneInit, active, [](int16_t) {
        sEnding = Ending{};
        sSettlingFromParry = false;
    });
}

static RegisterShipInitFunc initFunc(RegisterSamusFinalBattle, { CVAR_PLAYABLE_SAMUS_NAME });
