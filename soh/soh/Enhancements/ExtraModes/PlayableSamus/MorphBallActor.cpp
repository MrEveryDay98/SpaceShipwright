#include <cmath>
#include <optional>

#include "soh/ActorDB.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/MorphBall.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/MorphBallActor.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/ResourceManagerHelpers.h"
#include "soh/frame_interpolation.h"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
void EffectBlure_InitElements(EffectBlure* thisx);
}

// The exported ball is centered on the origin with a radius of about 98 units.
static constexpr f32 BALL_MODEL_RADIUS = 98.0f;
static constexpr f32 MORPH_START_SCALE = 0.3f;
static constexpr f32 UNMORPH_END_SCALE = 1.25f;
static constexpr s32 WHITE_FOG_FAR_MIN = 1500;
static constexpr s32 WHITE_FOG_FAR_RANGE = 6000;
static constexpr f32 TRAIL_MIN_SPEED = 2.0f;
static constexpr f32 TRAIL_MAX_GAP = 40.0f;
static constexpr f32 TRAIL_HALF_WIDTH = 0.45f * MORPH_BALL_RADIUS;
// How far behind the ball center the ribbon starts, so it trails off the back of the ball.
static constexpr f32 TRAIL_START_BEHIND = MORPH_BALL_RADIUS;
static constexpr s16 FLASH_FRAMES = 8;
static constexpr f32 SHADOW_SCALE = 14.0f;
static constexpr s16 FLASH_LIGHT_RADIUS = 300;
static constexpr s16 LINGER_FRAMES = 16;
static constexpr s32 BURST_SPARKLES = 10;

typedef struct MorphBallActor {
    Actor actor;
    LightNode* lightNode;
    LightInfo lightInfo;
    s32 trailIndex;
    MorphBallPhase prevPhase;
    s16 flashTimer;
    s16 lingerTimer;
} MorphBallActor;

static EffectBlureInit2 sTrailInit = {
    0, 4, 0, { 255, 220, 120, 255 }, { 255, 120, 0, 255 }, { 255, 220, 120, 0 }, { 255, 120, 0, 0 }, 12,
    0, 1, 0, { 255, 200, 40, 255 },  { 255, 40, 0, 0 },    TRAIL_TYPE_REST,
};

[[nodiscard]] static f32 EaseOutBack(f32 t) {
    constexpr f32 c1 = 1.70158f;
    constexpr f32 c3 = c1 + 1.0f;
    const f32 u = t - 1.0f;
    return 1.0f + c3 * u * u * u + c1 * u * u;
}

static void MorphBallActor_SpawnBurst(PlayState* play, const Vec3f& center) {
    Vec3f pos = center;
    Vec3f zero = { 0.0f, 0.0f, 0.0f };
    Color_RGBA8 primColor = { 255, 255, 255, 255 };
    Color_RGBA8 envColor = { 255, 150, 40, 255 };

    EffectSsHitMark_SpawnCustomScale(play, 0, 250, &pos);
    EffectSsBlast_Spawn(play, &pos, &zero, &zero, &primColor, &envColor, 30, 300, 40, 8);
    for (s32 i = 0; i < BURST_SPARKLES; i++) {
        const s16 yaw = static_cast<s16>(i * (0x10000 / BURST_SPARKLES));
        Vec3f velocity = { 6.0f * Math_SinS(yaw), Rand_CenteredFloat(4.0f), 6.0f * Math_CosS(yaw) };
        Vec3f accel = { 0.0f, -0.2f, 0.0f };
        EffectSsKiraKira_SpawnDispersed(play, &pos, &velocity, &accel, &primColor, &envColor, 1500, 10);
    }
}

static void MorphBallActor_UpdateTrail(MorphBallActor& ball, PlayState* play, const MorphBallView& view) {
    auto* trail = static_cast<EffectBlure*>(Effect_GetByIndex(ball.trailIndex));
    const f32 speed = sqrtf(view.velocity.x * view.velocity.x + view.velocity.z * view.velocity.z);
    const bool rolling = (view.phase == MorphBallPhase::Morphing) || (view.phase == MorphBallPhase::Rolling);

    if ((trail == nullptr) || !rolling || view.lowCeiling || (speed < TRAIL_MIN_SPEED)) {
        return;
    }

    const Vec3f dir = { view.velocity.x / speed, 0.0f, view.velocity.z / speed };
    const Vec3f start = { view.center.x - dir.x * TRAIL_START_BEHIND, view.center.y,
                          view.center.z - dir.z * TRAIL_START_BEHIND };

    // The simple blure draw joins every element, so a far-off tail (after a pause or a warp) is cleared instead.
    if (trail->numElements > 0) {
        const EffectBlureElement& last = trail->elements[trail->numElements - 1];
        const f32 dx = (last.p1.x + last.p2.x) * 0.5f - start.x;
        const f32 dy = (last.p1.y + last.p2.y) * 0.5f - start.y;
        const f32 dz = (last.p1.z + last.p2.z) * 0.5f - start.z;
        if (sqrtf(dx * dx + dy * dy + dz * dz) > TRAIL_MAX_GAP) {
            EffectBlure_InitElements(trail);
        }
    }

    // The ribbon faces the camera so it reads as a streak from any angle.
    const Vec3f toCamera = { play->view.eye.x - start.x, play->view.eye.y - start.y, play->view.eye.z - start.z };
    Vec3f side = { dir.y * toCamera.z - dir.z * toCamera.y, dir.z * toCamera.x - dir.x * toCamera.z,
                   dir.x * toCamera.y - dir.y * toCamera.x };
    const f32 sideLength = sqrtf(side.x * side.x + side.y * side.y + side.z * side.z);
    if (sideLength < 0.001f) {
        side = { dir.z, 0.0f, -dir.x };
    } else {
        side = { side.x / sideLength, side.y / sideLength, side.z / sideLength };
    }

    Vec3f p1 = { start.x + side.x * TRAIL_HALF_WIDTH, start.y + side.y * TRAIL_HALF_WIDTH,
                 start.z + side.z * TRAIL_HALF_WIDTH };
    Vec3f p2 = { start.x - side.x * TRAIL_HALF_WIDTH, start.y - side.y * TRAIL_HALF_WIDTH,
                 start.z - side.z * TRAIL_HALF_WIDTH };
    EffectBlure_AddVertex(trail, &p1, &p2);
}

// A round shadow on the floor straight below the ball.
static void MorphBallActor_UpdateShadow(MorphBallActor& ball, PlayState* play, const MorphBallView& view) {
    Actor& actor = ball.actor;
    Vec3f probe = view.center;
    actor.floorHeight = BgCheck_EntityRaycastFloor1(&play->colCtx, &actor.floorPoly, &probe);
    if ((view.phase == MorphBallPhase::Off) || (actor.floorHeight <= BGCHECK_Y_MIN)) {
        actor.floorPoly = nullptr;
    }
    actor.shape.shadowDraw = ActorShadow_DrawCircle;
    actor.shape.shadowScale = SHADOW_SCALE;
    actor.shape.shadowAlpha = 255;
}

// Only the morph flash lights the scene: a steady glow from inside the ball flickered across its shading.
static void MorphBallActor_UpdateLight(MorphBallActor& ball, const MorphBallView& view) {
    LightPoint& point = ball.lightInfo.params.point;
    point.x = static_cast<s16>(view.center.x);
    point.y = static_cast<s16>(view.center.y);
    point.z = static_cast<s16>(view.center.z);

    if (ball.flashTimer > 0) {
        const f32 strength = static_cast<f32>(ball.flashTimer) / FLASH_FRAMES;
        Lights_PointSetColorAndRadius(&ball.lightInfo, 255, static_cast<u8>(200 + 55 * strength),
                                      static_cast<u8>(120 + 135 * strength),
                                      static_cast<s16>(FLASH_LIGHT_RADIUS * strength));
    } else {
        Lights_PointSetColorAndRadius(&ball.lightInfo, 0, 0, 0, 0);
    }
}

static void MorphBallActor_Init(Actor* thisx, PlayState* play) {
    MorphBallActor& ball = *reinterpret_cast<MorphBallActor*>(thisx);

    // Room -1 keeps the ball alive through room transitions.
    ball.actor.room = -1;
    ball.prevPhase = MorphBallPhase::Off;
    ball.flashTimer = 0;
    ball.lingerTimer = 0;
    Lights_PointGlowSetInfo(&ball.lightInfo, 0, 0, 0, 0, 0, 0, 0);
    ball.lightNode = LightContext_InsertLight(play, &play->lightCtx, &ball.lightInfo);
    Effect_Add(play, &ball.trailIndex, EFFECT_BLURE2, 0, 0, &sTrailInit);
}

static void MorphBallActor_Destroy(Actor* thisx, PlayState* play) {
    MorphBallActor& ball = *reinterpret_cast<MorphBallActor*>(thisx);

    LightContext_RemoveLight(play, &play->lightCtx, ball.lightNode);
    Effect_Delete(play, ball.trailIndex);
}

static void MorphBallActor_Update(Actor* thisx, PlayState* play) {
    MorphBallActor& ball = *reinterpret_cast<MorphBallActor*>(thisx);
    const MorphBallView& view = MorphBall_GetView();

    if (view.phase != ball.prevPhase) {
        // Flash as the ball forms and again as Samus stands back up.
        if ((view.phase == MorphBallPhase::Morphing) ||
            ((view.phase == MorphBallPhase::Off) && (ball.prevPhase == MorphBallPhase::Unmorphing))) {
            MorphBallActor_SpawnBurst(play, view.center);
            ball.flashTimer = FLASH_FRAMES;
        }
        ball.prevPhase = view.phase;
    }

    DECR(ball.flashTimer);
    ball.actor.world.pos = view.center;
    MorphBallActor_UpdateTrail(ball, play, view);
    MorphBallActor_UpdateLight(ball, view);
    MorphBallActor_UpdateShadow(ball, play, view);

    if (view.phase != MorphBallPhase::Off) {
        ball.lingerTimer = LINGER_FRAMES;
    } else if (DECR(ball.lingerTimer) == 0) {
        Actor_Kill(&ball.actor);
    }
}

static void MorphBallActor_Draw(Actor* thisx, PlayState* play) {
    const MorphBallView& view = MorphBall_GetView();
    const Player* player = GET_PLAYER(play);

    if (view.phase == MorphBallPhase::Off) {
        return;
    }

    Gfx* dList = ResourceMgr_LoadGfxByName(PLAYABLE_SAMUS_MORPH_BALL_DL_PATH);
    if (dList == nullptr) {
        return;
    }

    f32 scale = MORPH_BALL_RADIUS / BALL_MODEL_RADIUS;
    f32 whiteness = 0.0f;
    if (view.phase == MorphBallPhase::Morphing) {
        scale *= MORPH_START_SCALE + (1.0f - MORPH_START_SCALE) * EaseOutBack(view.transition);
        whiteness = 1.0f - view.transition;
    } else if (view.phase == MorphBallPhase::Unmorphing) {
        scale *= 1.0f + (UNMORPH_END_SCALE - 1.0f) * view.transition;
        whiteness = view.transition;
    }

    OPEN_DISPS(play->state.gfxCtx);

    Gfx_SetupDL_25Opa(play->state.gfxCtx);
    const bool fogged = (whiteness > 0.0f) || (player->invincibilityTimer > 0);
    if (whiteness > 0.0f) {
        POLY_OPA_DISP = Gfx_SetFog2(POLY_OPA_DISP, 255, 255, 255, 0, 0,
                                    WHITE_FOG_FAR_MIN + static_cast<s32>(WHITE_FOG_FAR_RANGE * (1.0f - whiteness)));
    } else if (player->invincibilityTimer > 0) {
        POLY_OPA_DISP =
            Gfx_SetFog2(POLY_OPA_DISP, 255, 0, 0, 0, 0,
                        4000 - static_cast<s32>(Math_CosS(static_cast<s16>(play->gameplayFrames * 0x2000)) * 2000.0f));
    }

    Matrix_Translate(view.center.x, view.center.y, view.center.z, MTXMODE_NEW);
    Matrix_Mult(const_cast<MtxF*>(&view.rotation), MTXMODE_APPLY);
    Matrix_Scale(scale, scale, scale, MTXMODE_APPLY);
    gSPMatrix(POLY_OPA_DISP++, MATRIX_NEWMTX(play->state.gfxCtx), G_MTX_NOPUSH | G_MTX_LOAD | G_MTX_MODELVIEW);
    gSPDisplayList(POLY_OPA_DISP++, dList);

    if (fogged) {
        POLY_OPA_DISP = Play_SetFog(play, POLY_OPA_DISP);
    }

    CLOSE_DISPS(play->state.gfxCtx);
}

s16 MorphBallActor_GetActorId() {
    static std::optional<s16> sActorId;

    if (!sActorId.has_value()) {
        ActorDBInit init;
        init.name = "En_Samus_Morph_Ball";
        init.desc = "Samus Morph Ball";
        init.category = ACTORCAT_ITEMACTION;
        init.flags = ACTOR_FLAG_UPDATE_CULLING_DISABLED | ACTOR_FLAG_DRAW_CULLING_DISABLED;
        init.objectId = OBJECT_GAMEPLAY_KEEP;
        init.instanceSize = sizeof(MorphBallActor);
        init.init = MorphBallActor_Init;
        init.destroy = MorphBallActor_Destroy;
        init.update = MorphBallActor_Update;
        init.draw = MorphBallActor_Draw;
        sActorId = static_cast<s16>(ActorDB::Instance->AddEntry(init).entry.id);
    }

    return *sActorId;
}
