#include <algorithm>
#include <array>
#include <cmath>

#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ResourceManagerHelpers.h"
#include "soh/ShipInit.hpp"
#include "soh/frame_interpolation.h"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "objects/gameplay_keep/gameplay_keep.h"
#include "overlays/actors/ovl_En_Boom/z_en_boom.h"
extern PlayState* gPlayState;
}

// Samus's boomerang is the Plasma Lasso. The vanilla boomerang still flies, hits, stuns and fetches, so randomizer
// logic is unchanged; it's drawn as a pink energy tip on a rope of sparkles from her left palm that whips as it flies.
namespace {

constexpr Color_RGB8 CORE_COLOR = { 255, 175, 225 };
constexpr Color_RGB8 GLOW_COLOR = { 255, 70, 175 };
constexpr Color_RGBA8 TRAIL_HEAD = { 255, 150, 215, 255 };
constexpr Color_RGBA8 TRAIL_EDGE = { 255, 60, 170, 64 };
constexpr Color_RGBA8 TRAIL_FADE_HEAD = { 255, 60, 170, 0 };
constexpr Color_RGBA8 TRAIL_FADE_EDGE = { 255, 60, 170, 0 };

// A fixed count, so each sparkle keeps its place along the rope and frame interpolation glides it smoothly.
constexpr s32 ROPE_PARTICLES = 40;
constexpr f32 ROPE_MIN_LENGTH = 12.0f;
constexpr f32 PARTICLE_SCALE = 0.22f;
constexpr s32 SPIN_PER_PARTICLE = 5000;
// Her palm is this far past the wrist joint, along her forearm.
constexpr f32 PALM_REACH = 5.0f;

// The whip: a wave running out along the rope, big as it's cast and settling to a ripple, larger again as it's reeled
// in, plus a bow where the rope lags behind the tip's motion.
constexpr f32 CAST_WAVE = 14.0f;
constexpr f32 RIPPLE_WAVE = 3.0f;
constexpr f32 REEL_WAVE = 6.0f;
constexpr s32 CAST_SETTLE_FRAMES = 12;
constexpr f32 WAVES_ALONG = 1.5f;
constexpr s16 WAVE_STEP = 0x1200;
constexpr f32 TRAIL_BOW = 2.5f;
// How much of the tip's latest step the bow takes on each frame, so sharp turns ease in.
constexpr f32 BOW_EASE = 0.3f;

constexpr f32 TIP_SCALE = 0.45f;
constexpr f32 HELD_SCALE = 0.25f;
constexpr s16 TIP_SPIN = 0x1400;

// The blade-shaped edge vanilla traces its hit quad and trail along, half its length to each side.
constexpr Vec3f EDGE_LEFT = { -960.0f, 0.0f, 0.0f };
constexpr Vec3f EDGE_RIGHT = { 960.0f, 0.0f, 0.0f };
constexpr s16 EDGE_TILT = 0x1F40;

} // namespace

static Vec3f sBow;

[[nodiscard]] static bool IsSamus() {
    return (gPlayState != nullptr) && PlayableSamus_UsesSamusSkeleton(GET_PLAYER(gPlayState)->skelAnime);
}

[[nodiscard]] static Vec3f Add(const Vec3f& a, const Vec3f& b) {
    return { a.x + b.x, a.y + b.y, a.z + b.z };
}

[[nodiscard]] static Vec3f Sub(const Vec3f& a, const Vec3f& b) {
    return { a.x - b.x, a.y - b.y, a.z - b.z };
}

[[nodiscard]] static Vec3f Scale(const Vec3f& v, f32 s) {
    return { v.x * s, v.y * s, v.z * s };
}

[[nodiscard]] static Vec3f Cross(const Vec3f& a, const Vec3f& b) {
    return { a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x };
}

[[nodiscard]] static Vec3f Normalized(const Vec3f& v, const Vec3f& fallback) {
    const f32 length = sqrtf(SQ(v.x) + SQ(v.y) + SQ(v.z));
    return (length > 0.001f) ? Scale(v, 1.0f / length) : fallback;
}

static void DrawSparkle(PlayState* play, const Vec3f& pos, f32 scale, s16 spin) {
    OPEN_DISPS(play->state.gfxCtx);

    Gfx_SetupDL_25Xlu2(play->state.gfxCtx);
    gDPSetPrimColor(POLY_XLU_DISP++, 0, 0, CORE_COLOR.r, CORE_COLOR.g, CORE_COLOR.b, 255);
    gDPSetEnvColor(POLY_XLU_DISP++, GLOW_COLOR.r, GLOW_COLOR.g, GLOW_COLOR.b, 255);
    Matrix_Translate(pos.x, pos.y, pos.z, MTXMODE_NEW);
    Matrix_Mult(&play->billboardMtxF, MTXMODE_APPLY);
    Matrix_RotateZ(BINANG_TO_RAD(spin), MTXMODE_APPLY);
    Matrix_Scale(scale, scale, scale, MTXMODE_APPLY);
    gSPMatrix(POLY_XLU_DISP++, MATRIX_NEWMTX(play->state.gfxCtx), G_MTX_NOPUSH | G_MTX_LOAD | G_MTX_MODELVIEW);
    gSPDisplayList(POLY_XLU_DISP++, ResourceMgr_LoadGfxByName(gEffSparklesDL));

    CLOSE_DISPS(play->state.gfxCtx);
}

[[nodiscard]] static Vec3f Palm(const Player& player) {
    const Vec3f& wrist = player.bodyPartsPos[PLAYER_BODYPART_L_HAND];
    const Vec3f& forearm = player.bodyPartsPos[PLAYER_BODYPART_L_FOREARM];
    return Add(wrist, Scale(Normalized(Sub(wrist, forearm), { 0.0f, 0.0f, 0.0f }), PALM_REACH));
}

[[nodiscard]] static f32 WaveSize(const EnBoom& lasso, const Player& player) {
    if (lasso.moveTo == &player.actor) {
        return REEL_WAVE;
    }
    const f32 settled = std::min(static_cast<f32>(lasso.activeTimer) / CAST_SETTLE_FRAMES, 1.0f);
    return CAST_WAVE + (RIPPLE_WAVE - CAST_WAVE) * settled;
}

[[nodiscard]] static std::array<Vec3f, ROPE_PARTICLES + 1> RopePoints(const EnBoom& lasso, const Player& player,
                                                                      const Vec3f& hand, const Vec3f& tip) {
    const Vec3f dir = Normalized(Sub(tip, hand), { 0.0f, 0.0f, 1.0f });
    const Vec3f side = Normalized(Cross(dir, { 0.0f, 1.0f, 0.0f }), { 1.0f, 0.0f, 0.0f });
    const Vec3f lift = Cross(side, dir);
    // A quadratic curve whose middle trails the tip's recent motion.
    const Vec3f control = Sub(Scale(Add(hand, tip), 0.5f), Scale(sBow, 2.0f * TRAIL_BOW));
    const f32 wave = WaveSize(lasso, player);
    const s32 clock = static_cast<s32>(gPlayState->gameplayFrames) * WAVE_STEP;

    std::array<Vec3f, ROPE_PARTICLES + 1> points;
    for (s32 i = 0; i <= ROPE_PARTICLES; i++) {
        const f32 t = static_cast<f32>(i) / ROPE_PARTICLES;
        const f32 u = 1.0f - t;
        Vec3f point = Add(Add(Scale(hand, u * u), Scale(control, 2.0f * u * t)), Scale(tip, t * t));
        const f32 envelope = sinf(t * M_PI) * wave;
        const s16 phase = static_cast<s16>(static_cast<s32>(t * WAVES_ALONG * 0x10000) - clock);
        point = Add(point, Scale(side, Math_SinS(phase) * envelope));
        point = Add(point, Scale(lift, Math_CosS(phase) * envelope * 0.5f));
        points[i] = point;
    }
    return points;
}

static void DrawRope(PlayState* play, const EnBoom& lasso, const Player& player) {
    const Vec3f tipStep = Sub(lasso.actor.world.pos, lasso.actor.prevPos);
    sBow = Add(sBow, Scale(Sub(tipStep, sBow), BOW_EASE));
    Vec3f hand = Palm(player);
    Vec3f tip = lasso.actor.world.pos;
    if (Math_Vec3f_DistXYZ(&hand, &tip) < ROPE_MIN_LENGTH) {
        return;
    }
    const auto points = RopePoints(lasso, player, hand, tip);
    const s32 frames = static_cast<s32>(play->gameplayFrames);
    // The tip's own sparkle sits at the last point.
    for (s32 i = 0; i < ROPE_PARTICLES; i++) {
        const f32 twinkle = 0.75f + 0.25f * sinf((frames + i * 3) * 0.9f);
        DrawSparkle(play, points[i], PARTICLE_SCALE * twinkle, static_cast<s16>(frames * 3000 + i * SPIN_PER_PARTICLE));
    }
}

// Vanilla's draw also places the hit quad and trail, so those steps are kept; only the model is swapped.
static void DrawLasso(Actor* actor, PlayState* play) {
    EnBoom& lasso = *reinterpret_cast<EnBoom*>(actor);
    Player& player = *GET_PLAYER(play);

    Matrix_RotateY(BINANG_TO_RAD(lasso.actor.world.rot.y), MTXMODE_APPLY);
    Matrix_RotateZ(BINANG_TO_RAD(EDGE_TILT), MTXMODE_APPLY);
    Matrix_RotateX(BINANG_TO_RAD(lasso.actor.world.rot.x), MTXMODE_APPLY);
    Vec3f left = EDGE_LEFT;
    Vec3f right = EDGE_RIGHT;
    Vec3f edgeLeft;
    Vec3f edgeRight;
    Matrix_MultVec3f(&left, &edgeLeft);
    Matrix_MultVec3f(&right, &edgeRight);
    if (func_80090480(play, &lasso.collider, &lasso.boomerangInfo, &edgeLeft, &edgeRight) != 0) {
        EffectBlure_AddVertex(static_cast<EffectBlure*>(Effect_GetByIndex(lasso.effectIndex)), &edgeLeft, &edgeRight);
    }

    DrawRope(play, lasso, player);
    DrawSparkle(play, lasso.actor.world.pos, TIP_SCALE, static_cast<s16>(lasso.activeTimer * TIP_SPIN));
}

static void TintTrail(EffectBlure& trail) {
    trail.p1StartColor = TRAIL_HEAD;
    trail.p2StartColor = TRAIL_EDGE;
    trail.p1EndColor = TRAIL_FADE_HEAD;
    trail.p2EndColor = TRAIL_FADE_EDGE;
}

static void DressLasso(void* actorPtr) {
    if (!IsSamus()) {
        return;
    }
    EnBoom& lasso = *static_cast<EnBoom*>(actorPtr);
    lasso.actor.draw = DrawLasso;
    sBow = { 0.0f, 0.0f, 0.0f };
    if (auto* trail = static_cast<EffectBlure*>(Effect_GetByIndex(lasso.effectIndex))) {
        TintTrail(*trail);
    }
}

// Held ready, the lasso glows in her closed left hand.
static void DrawHeldLasso(void* actorPtr) {
    const Player& player = *static_cast<Player*>(actorPtr);
    if ((player.leftHandType != PLAYER_MODELTYPE_LH_BOOMERANG) || !PlayableSamus_UsesSamusSkeleton(player.skelAnime)) {
        return;
    }
    DrawSparkle(gPlayState, Palm(player), HELD_SCALE, static_cast<s16>(gPlayState->gameplayFrames * TIP_SPIN));
}

static void RegisterSamusLasso() {
    const bool active = CVAR_PLAYABLE_SAMUS_VALUE;
    COND_ID_HOOK(OnActorInit, ACTOR_EN_BOOM, active, DressLasso);
    COND_ID_HOOK(OnActorDraw, ACTOR_PLAYER, active, DrawHeldLasso);
}

static RegisterShipInitFunc initFunc(RegisterSamusLasso, { CVAR_PLAYABLE_SAMUS_NAME });
