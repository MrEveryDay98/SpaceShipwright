#include <algorithm>
#include <array>
#include <cmath>
#include <optional>

#include "soh/ActorDB.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusAbilities.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusAudio.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusMissiles.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusPowerBomb.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ResourceManagerHelpers.h"
#include "soh/ShipInit.hpp"
#include "soh/frame_interpolation.h"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "variables.h"
#include "objects/gameplay_keep/gameplay_keep.h"
#include "overlays/actors/ovl_Bg_Heavy_Block/z_bg_heavy_block.h"
#include "overlays/effects/ovl_Effect_Ss_Hahen/z_eff_ss_hahen.h"
void BgHeavyBlock_SpawnPieces(BgHeavyBlock* thisx, PlayState* play);
void BgHeavyBlock_SpawnDust(PlayState* play, f32 posX, f32 posY, f32 posZ, f32 velX, f32 velY, f32 velZ, u8 dustParams);
extern PlayState* gPlayState;
}

// A power bomb: a long fuse, then a blast that swells to fill the room around it, hurting enemies, setting off
// anything a bomb would and shattering the pillars the Golden Gauntlets used to lift.
static constexpr s16 FUSE_FRAMES = 50;
static constexpr s16 EXPAND_FRAMES = 24;
static constexpr s16 FADE_FRAMES = 36;
static constexpr f32 BLAST_RADIUS = 300.0f;
static constexpr f32 BLAST_START_RADIUS = 30.0f;
static constexpr f32 FLARE_HEIGHT = 12.0f;
static constexpr f32 FUSE_GLOW_SCALE = 0.026f;
// gEffFlash1DL's glow is about a thousand units across at scale 1.
static constexpr f32 GLOW_SCALE_PER_UNIT = 0.0012f;
// The glow fills the inner part of the sphere.
static constexpr f32 BLAST_GLOW_SIZE = 0.6f;
static constexpr s16 FUSE_BEEP_INTERVAL = 10;
static constexpr s16 FUSE_LIGHT_RADIUS = 120;
static constexpr s16 BLAST_LIGHT_RADIUS = 900;
// Darkens the room like a charged spin attack.
static constexpr f32 DIM_FOG_NEAR = 850.0f;
static constexpr f32 DIM_FOG_THRESHOLD = 0.2f;
static constexpr f32 DIM_STEP = 0.15f;
static constexpr s32 SPHERE_RINGS = 10;
static constexpr s32 SPHERE_SEGMENTS = 12;
static constexpr s32 SPHERE_RING_SIZE = SPHERE_SEGMENTS + 1;
static constexpr f32 SPHERE_MODEL_RADIUS = 100.0f;
// The sphere keeps spreading past the blast as it fades.
static constexpr f32 SPHERE_SPREAD = 0.35f;
static constexpr u8 SPHERE_ALPHA = 110;
// The pillars stand about 300 units tall from their base.
static constexpr f32 HEAVY_BLOCK_CENTER_HEIGHT = 150.0f;
static constexpr f32 HEAVY_BLOCK_REACH = 100.0f;
static constexpr f32 HEAVY_BLOCK_HEIGHT = 300.0f;
static constexpr s32 RUBBLE_BURSTS = 6;

enum class PowerBombPhase : s16 {
    Fuse,
    Blast,
};

typedef struct SamusPowerBomb {
    Actor actor;
    ColliderJntSph collider;
    ColliderJntSphElement colliderElements[1];
    LightNode* lightNode;
    LightInfo lightInfo;
    PowerBombPhase phase;
    s16 timer;
    f32 radius;
    f32 sphereRadius;
    f32 dimming;
} SamusPowerBomb;

static ColliderJntSphElementInit sColliderElementsInit[1] = {
    {
        {
            ELEMTYPE_UNK0,
            { 0x00000008, 0x00, 0x10 },
            { 0x00000000, 0x00, 0x00 },
            TOUCH_ON | TOUCH_SFX_NONE,
            BUMP_NONE,
            OCELEM_NONE,
        },
        { 0, { { 0, 0, 0 }, 0 }, 100 },
    },
};

// Player-owned, so the blast hits enemies and walls but never Samus.
static ColliderJntSphInit sColliderInit = {
    {
        COLTYPE_HIT0,
        AT_ON | AT_TYPE_PLAYER | AT_TYPE_OTHER,
        AC_NONE,
        OC1_NONE,
        OC2_NONE,
        COLSHAPE_JNTSPH,
    },
    1,
    sColliderElementsInit,
};

static s16 SamusPowerBomb_GetActorId();

[[nodiscard]] static SamusPowerBomb* FindPowerBomb(PlayState* play) {
    for (Actor* actor = play->actorCtx.actorLists[ACTORCAT_MISC].head; actor != nullptr; actor = actor->next) {
        if (SamusPowerBomb_IsPowerBomb(*actor) && (actor->update != nullptr)) {
            return reinterpret_cast<SamusPowerBomb*>(actor);
        }
    }
    return nullptr;
}

bool SamusPowerBomb_IsPowerBomb(const Actor& actor) {
    return actor.id == SamusPowerBomb_GetActorId();
}

bool SamusPowerBomb_CanLay(PlayState* play) {
    return SamusAbilities_IsOn(SamusAbility::PowerBomb) && (SamusPowerBombs_GetCount() > 0) &&
           (FindPowerBomb(play) == nullptr);
}

void SamusPowerBomb_Lay(Player& player, PlayState* play) {
    if (!SamusPowerBomb_CanLay(play)) {
        return;
    }
    Actor* actor = Actor_Spawn(&play->actorCtx, play, SamusPowerBomb_GetActorId(), player.actor.world.pos.x,
                               player.actor.world.pos.y, player.actor.world.pos.z, 0, 0, 0, 0);
    if (actor == nullptr) {
        return;
    }
    static_cast<void>(SamusPowerBombs_Consume());
    Audio_PlayActorSound2(actor, NA_SE_PL_TAKE_OUT_SHIELD);
    Audio_PlayActorSound2(actor, NA_SE_IT_SWORD_PICKOUT);
}

[[nodiscard]] static Vec3f BlastCenter(const SamusPowerBomb& bomb) {
    return { bomb.actor.world.pos.x, bomb.actor.world.pos.y + FLARE_HEIGHT, bomb.actor.world.pos.z };
}

bool SamusPowerBomb_BlastReaches(PlayState* play, const Vec3f& pos) {
    const SamusPowerBomb* bomb = FindPowerBomb(play);
    if ((bomb == nullptr) || (bomb->phase != PowerBombPhase::Blast)) {
        return false;
    }
    Vec3f center = BlastCenter(*bomb);
    Vec3f point = pos;
    return Math_Vec3f_DistXYZ(&center, &point) < bomb->radius;
}

static void SetLight(SamusPowerBomb& bomb, u8 r, u8 g, u8 b, s16 radius) {
    const Vec3f center = BlastCenter(bomb);
    Lights_PointGlowSetInfo(&bomb.lightInfo, static_cast<s16>(center.x), static_cast<s16>(center.y),
                            static_cast<s16>(center.z), r, g, b, radius);
}

static void SamusPowerBomb_Init(Actor* thisx, PlayState* play) {
    SamusPowerBomb& bomb = *reinterpret_cast<SamusPowerBomb*>(thisx);

    bomb.phase = PowerBombPhase::Fuse;
    bomb.timer = FUSE_FRAMES;
    bomb.radius = 0.0f;
    bomb.sphereRadius = 0.0f;
    bomb.dimming = 0.0f;
    Collider_InitJntSph(play, &bomb.collider);
    Collider_SetJntSph(play, &bomb.collider, thisx, &sColliderInit, bomb.colliderElements);
    SetLight(bomb, 0, 0, 0, 0);
    bomb.lightNode = LightContext_InsertLight(play, &play->lightCtx, &bomb.lightInfo);
}

static void SamusPowerBomb_Destroy(Actor* thisx, PlayState* play) {
    SamusPowerBomb& bomb = *reinterpret_cast<SamusPowerBomb*>(thisx);

    Collider_DestroyJntSph(play, &bomb.collider);
    if (bomb.phase == PowerBombPhase::Blast) {
        Environment_AdjustLights(play, 0.0f, DIM_FOG_NEAR, DIM_FOG_THRESHOLD, 0.0f);
    }
    LightContext_RemoveLight(play, &play->lightCtx, bomb.lightNode);
}

static void ShakeCamera(PlayState* play, s16 strength, s16 countdown) {
    const s16 quake = Quake_Add(GET_ACTIVE_CAM(play), 3);
    Quake_SetSpeed(quake, 28000);
    Quake_SetQuakeValues(quake, strength, 2, 100, 0);
    Quake_SetCountdown(quake, countdown);
}

// Outside Ganon's Castle every heavy block is made a whole pillar, pieces included, so it gets rubble effects instead.
static void SpawnRubble(BgHeavyBlock& block, PlayState* play) {
    const Actor& actor = block.dyna.actor;
    for (s32 i = 0; i < RUBBLE_BURSTS; i++) {
        const f32 along = HEAVY_BLOCK_HEIGHT * i / (RUBBLE_BURSTS - 1);
        Vec3f pos = { actor.world.pos.x + along * Math_SinS(actor.world.rot.x) * Math_SinS(actor.world.rot.y),
                      actor.world.pos.y + along * Math_CosS(actor.world.rot.x),
                      actor.world.pos.z + along * Math_SinS(actor.world.rot.x) * Math_CosS(actor.world.rot.y) };
        BgHeavyBlock_SpawnDust(play, pos.x, pos.y, pos.z, 0.0f, 0.0f, 0.0f, 0);
        EffectSsHahen_SpawnBurst(play, &pos, 10.0f, 0, 50, 30, 8, HAHEN_OBJECT_DEFAULT, 20, nullptr);
    }
}

static void ShatterHeavyBlock(BgHeavyBlock& block, PlayState* play) {
    if (play->sceneNum == SCENE_OUTSIDE_GANONS_CASTLE) {
        SpawnRubble(block, play);
    } else {
        BgHeavyBlock_SpawnPieces(&block, play);
    }
    if ((block.dyna.actor.params & 0xFF) != HEAVYBLOCK_UNBREAKABLE) {
        Flags_SetSwitch(play, (block.dyna.actor.params >> 8) & 0x3F);
    }
    ShakeCamera(play, 14, 30);
    SoundSource_PlaySfxAtFixedWorldPos(play, &block.dyna.actor.world.pos, 30, NA_SE_EV_ELECTRIC_EXPLOSION);
    Actor_Kill(&block.dyna.actor);
}

static void ShatterHeavyBlocksInReach(SamusPowerBomb& bomb, PlayState* play) {
    Vec3f center = BlastCenter(bomb);
    for (Actor* actor = play->actorCtx.actorLists[ACTORCAT_BG].head; actor != nullptr; actor = actor->next) {
        const s16 type = actor->params & 0xFF;
        if ((actor->id != ACTOR_BG_HEAVY_BLOCK) || (actor->update == nullptr) || (type == HEAVYBLOCK_BIG_PIECE) ||
            (type == HEAVYBLOCK_SMALL_PIECE)) {
            continue;
        }
        Vec3f blockCenter = actor->world.pos;
        blockCenter.y += HEAVY_BLOCK_CENTER_HEIGHT;
        if (Math_Vec3f_DistXYZ(&center, &blockCenter) < bomb.radius + HEAVY_BLOCK_REACH) {
            ShatterHeavyBlock(*reinterpret_cast<BgHeavyBlock*>(actor), play);
        }
    }
}

static void SpawnBlastPuffs(SamusPowerBomb& bomb, PlayState* play, s32 count) {
    const Vec3f center = BlastCenter(bomb);
    Vec3f velocity = { 0.0f, 0.0f, 0.0f };
    Vec3f accel = { 0.0f, 0.1f, 0.0f };
    for (s32 i = 0; i < count; i++) {
        const s16 yaw = static_cast<s16>(Rand_CenteredFloat(65536.0f));
        const f32 dist = Rand_ZeroFloat(bomb.radius * 0.7f);
        Vec3f pos = { center.x + Math_SinS(yaw) * dist, center.y + Rand_CenteredFloat(bomb.radius * 0.5f),
                      center.z + Math_CosS(yaw) * dist };
        EffectSsBomb2_SpawnLayered(play, &pos, &velocity, &accel, 100, 19);
    }
}

static void Detonate(SamusPowerBomb& bomb, PlayState* play) {
    bomb.phase = PowerBombPhase::Blast;
    bomb.timer = EXPAND_FRAMES + FADE_FRAMES;
    bomb.radius = BLAST_START_RADIUS;

    Vec3f velocity = { 0.0f, 0.0f, 0.0f };
    Vec3f accel = { 0.0f, 0.0f, 0.0f };
    Vec3f floorPos = { bomb.actor.world.pos.x, bomb.actor.floorHeight, bomb.actor.world.pos.z };
    if (bomb.actor.floorHeight > BGCHECK_Y_MIN) {
        EffectSsBlast_SpawnWhiteShockwave(play, &floorPos, &velocity, &accel);
    }
    SpawnBlastPuffs(bomb, play, 3);

    Audio_PlayActorSound2(&bomb.actor, NA_SE_IT_BOMB_EXPLOSION);
    SoundSource_PlaySfxAtFixedWorldPos(play, &bomb.actor.world.pos, 40, NA_SE_EV_ELECTRIC_EXPLOSION);
    SamusAudio_Play(SamusSfx::PowerBombExplosion);
    ShakeCamera(play, 10, 30);
    Rumble_Request(0.0f, 0xFF, 0x28, 0x96);
}

static void UpdateFuse(SamusPowerBomb& bomb, PlayState* play) {
    if ((bomb.timer % FUSE_BEEP_INTERVAL) == 0) {
        Audio_PlayActorSound2(&bomb.actor, NA_SE_SY_WARNING_COUNT_N);
    }
    const u8 pulse = static_cast<u8>(155 + 100 * ((bomb.timer / 4) & 1));
    SetLight(bomb, pulse, pulse, static_cast<u8>(pulse / 2), FUSE_LIGHT_RADIUS);
    if (DECR(bomb.timer) == 0) {
        Detonate(bomb, play);
    }
}

static void UpdateBlast(SamusPowerBomb& bomb, PlayState* play) {
    const s16 elapsed = static_cast<s16>(EXPAND_FRAMES + FADE_FRAMES - bomb.timer);
    const f32 grow = std::min(static_cast<f32>(elapsed) / EXPAND_FRAMES, 1.0f);
    bomb.radius = BLAST_START_RADIUS + (BLAST_RADIUS - BLAST_START_RADIUS) * (1.0f - (1.0f - grow) * (1.0f - grow));

    const Vec3f center = BlastCenter(bomb);
    ColliderJntSphElementDim& dim = bomb.collider.elements[0].dim;
    dim.worldSphere.center = { static_cast<s16>(center.x), static_cast<s16>(center.y), static_cast<s16>(center.z) };
    dim.worldSphere.radius = static_cast<s16>(bomb.radius);
    if (elapsed < EXPAND_FRAMES) {
        CollisionCheck_SetAT(play, &play->colChkCtx, &bomb.collider.base);
        ShatterHeavyBlocksInReach(bomb, play);
        if ((elapsed % 3) == 0) {
            SpawnBlastPuffs(bomb, play, 1);
        }
    }

    const f32 fade = std::min(static_cast<f32>(bomb.timer) / FADE_FRAMES, 1.0f);
    bomb.sphereRadius = bomb.radius * (1.0f + SPHERE_SPREAD * (1.0f - fade));
    SetLight(bomb, static_cast<u8>(255 * fade), static_cast<u8>(240 * fade), static_cast<u8>(150 * fade),
             BLAST_LIGHT_RADIUS);
    const f32 dimTarget = (elapsed < EXPAND_FRAMES) ? 1.0f : fade;
    bomb.dimming += (dimTarget - bomb.dimming) * DIM_STEP;
    Environment_AdjustLights(play, bomb.dimming, DIM_FOG_NEAR, DIM_FOG_THRESHOLD, 0.0f);
    if (DECR(bomb.timer) == 0) {
        Actor_Kill(&bomb.actor);
    }
}

static void SamusPowerBomb_Update(Actor* thisx, PlayState* play) {
    SamusPowerBomb& bomb = *reinterpret_cast<SamusPowerBomb*>(thisx);

    if (bomb.phase == PowerBombPhase::Fuse) {
        Actor_UpdateBgCheckInfo(play, thisx, 0.0f, 0.0f, 0.0f, 4);
        UpdateFuse(bomb, play);
    } else {
        UpdateBlast(bomb, play);
    }
}

static void DrawGlow(SamusPowerBomb& bomb, PlayState* play, s32 layer, f32 scale, s16 spin, const Color_RGBA8& prim,
                     const Color_RGB8& env) {
    FrameInterpolation_RecordOpenChild(&bomb, layer);
    OPEN_DISPS(play->state.gfxCtx);

    Matrix_Push();
    Matrix_RotateZ(BINANG_TO_RAD(spin), MTXMODE_APPLY);
    Matrix_Scale(scale, scale, scale, MTXMODE_APPLY);
    gDPPipeSync(POLY_XLU_DISP++);
    gDPSetPrimColor(POLY_XLU_DISP++, 128, 128, prim.r, prim.g, prim.b, prim.a);
    gDPSetEnvColor(POLY_XLU_DISP++, env.r, env.g, env.b, 255);
    gSPMatrix(POLY_XLU_DISP++, MATRIX_NEWMTX(play->state.gfxCtx), G_MTX_NOPUSH | G_MTX_LOAD | G_MTX_MODELVIEW);
    gSPDisplayList(POLY_XLU_DISP++, ResourceMgr_LoadGfxByName(gEffFlash1DL));
    Matrix_Pop();

    CLOSE_DISPS(play->state.gfxCtx);
    FrameInterpolation_RecordCloseChild();
}

[[nodiscard]] static const std::array<Vtx, (SPHERE_RINGS + 1) * SPHERE_RING_SIZE>& SphereVertices() {
    static std::array<Vtx, (SPHERE_RINGS + 1) * SPHERE_RING_SIZE> sVertices;
    static bool sBuilt = false;

    if (!sBuilt) {
        sBuilt = true;
        for (s32 ring = 0; ring <= SPHERE_RINGS; ring++) {
            const f32 pitch = static_cast<f32>(M_PI) * ring / SPHERE_RINGS;
            for (s32 segment = 0; segment < SPHERE_RING_SIZE; segment++) {
                const f32 yaw = 2.0f * static_cast<f32>(M_PI) * segment / SPHERE_SEGMENTS;
                Vtx_t& v = sVertices.at(static_cast<size_t>(ring * SPHERE_RING_SIZE + segment)).v;
                v.ob[0] = static_cast<s16>(SPHERE_MODEL_RADIUS * sinf(pitch) * sinf(yaw));
                v.ob[1] = static_cast<s16>(SPHERE_MODEL_RADIUS * cosf(pitch));
                v.ob[2] = static_cast<s16>(SPHERE_MODEL_RADIUS * sinf(pitch) * cosf(yaw));
                v.flag = 0;
                v.tc[0] = v.tc[1] = 0;
                v.cn[0] = v.cn[1] = v.cn[2] = v.cn[3] = 255;
            }
        }
    }
    return sVertices;
}

void SamusPowerBomb_DrawShell(PlayState* play, const void* owner, const Vec3f& center, f32 radius,
                              const Color_RGBA8& color) {
    const auto& vertices = SphereVertices();
    const f32 scale = radius / SPHERE_MODEL_RADIUS;

    FrameInterpolation_RecordOpenChild(owner, 2);
    OPEN_DISPS(play->state.gfxCtx);

    Matrix_Push();
    Matrix_Translate(center.x, center.y, center.z, MTXMODE_NEW);
    Matrix_Scale(scale, scale, scale, MTXMODE_APPLY);
    gDPPipeSync(POLY_XLU_DISP++);
    gDPSetCombineMode(POLY_XLU_DISP++, G_CC_PRIMITIVE, G_CC_PRIMITIVE);
    gDPSetRenderMode(POLY_XLU_DISP++, G_RM_ZB_XLU_SURF, G_RM_ZB_XLU_SURF2);
    gSPClearGeometryMode(POLY_XLU_DISP++, G_CULL_BOTH | G_LIGHTING | G_FOG);
    gDPSetPrimColor(POLY_XLU_DISP++, 0, 0, color.r, color.g, color.b, color.a);
    gSPMatrix(POLY_XLU_DISP++, MATRIX_NEWMTX(play->state.gfxCtx), G_MTX_NOPUSH | G_MTX_LOAD | G_MTX_MODELVIEW);
    for (s32 ring = 0; ring < SPHERE_RINGS; ring++) {
        gSPVertex(POLY_XLU_DISP++,
                  reinterpret_cast<uintptr_t>(&vertices.at(static_cast<size_t>(ring * SPHERE_RING_SIZE))),
                  2 * SPHERE_RING_SIZE, 0);
        for (s32 i = 0; i < SPHERE_SEGMENTS; i++) {
            gSP2Triangles(POLY_XLU_DISP++, i, i + SPHERE_RING_SIZE, i + 1, 0, i + 1, i + SPHERE_RING_SIZE,
                          i + SPHERE_RING_SIZE + 1, 0);
        }
    }
    Matrix_Pop();

    CLOSE_DISPS(play->state.gfxCtx);
    FrameInterpolation_RecordCloseChild();
}

// A pulsing gold flare on the fuse, then a white-hot glow inside a yellow sphere that swells and fades.
static void SamusPowerBomb_Draw(Actor* thisx, PlayState* play) {
    SamusPowerBomb& bomb = *reinterpret_cast<SamusPowerBomb*>(thisx);
    const Vec3f center = BlastCenter(bomb);
    const s16 spin = static_cast<s16>(play->gameplayFrames * 0x500);

    Matrix_Translate(center.x, center.y, center.z, MTXMODE_NEW);
    Matrix_Mult(&play->billboardMtxF, MTXMODE_APPLY);
    Gfx_SetupDL_25Xlu(play->state.gfxCtx);

    if (bomb.phase == PowerBombPhase::Fuse) {
        const f32 fuseLeft = static_cast<f32>(bomb.timer) / FUSE_FRAMES;
        const f32 pulse = 0.5f + 0.5f * sinf(play->gameplayFrames * (0.8f + 1.8f * (1.0f - fuseLeft)));
        const f32 scale = FUSE_GLOW_SCALE * (0.8f + 0.4f * pulse);
        DrawGlow(bomb, play, 0, scale, spin, { 255, 250, 200, static_cast<u8>(180 + 75 * pulse) }, { 255, 170, 0 });
        DrawGlow(bomb, play, 1, scale * 0.6f, static_cast<s16>(-spin), { 255, 255, 255, 255 }, { 255, 220, 120 });
        return;
    }

    const f32 fade = std::min(static_cast<f32>(bomb.timer) / FADE_FRAMES, 1.0f);
    const f32 scale = bomb.radius * GLOW_SCALE_PER_UNIT * BLAST_GLOW_SIZE;
    DrawGlow(bomb, play, 0, scale, spin, { 255, 230, 120, static_cast<u8>(200 * fade) }, { 255, 120, 0 });
    DrawGlow(bomb, play, 1, scale * 0.7f, static_cast<s16>(-spin), { 255, 255, 255, static_cast<u8>(230 * fade) },
             { 255, 230, 160 });
    SamusPowerBomb_DrawShell(play, &bomb, center, bomb.sphereRadius,
                             { 255, 225, 60, static_cast<u8>(SPHERE_ALPHA * fade) });
}

static s16 SamusPowerBomb_GetActorId() {
    static std::optional<s16> sActorId;

    if (!sActorId.has_value()) {
        ActorDBInit init;
        init.name = "En_Samus_Power_Bomb";
        init.desc = "Samus Power Bomb";
        init.category = ACTORCAT_MISC;
        init.flags = ACTOR_FLAG_UPDATE_CULLING_DISABLED | ACTOR_FLAG_DRAW_CULLING_DISABLED;
        init.objectId = OBJECT_GAMEPLAY_KEEP;
        init.instanceSize = sizeof(SamusPowerBomb);
        init.init = SamusPowerBomb_Init;
        init.destroy = SamusPowerBomb_Destroy;
        init.update = SamusPowerBomb_Update;
        init.draw = SamusPowerBomb_Draw;
        sActorId = static_cast<s16>(ActorDB::Instance->AddEntry(init).entry.id);
    }

    return *sActorId;
}

// Registered at boot so the Actor Viewer can spawn it.
static void RegisterSamusPowerBombActor() {
    static_cast<void>(SamusPowerBomb_GetActorId());
}

static RegisterShipInitFunc actorInitFunc(RegisterSamusPowerBombActor);

// A shattered pillar outside Ganon's Castle would otherwise come back lying where a thrown one lands.
static void RemoveShatteredPillar(void* actorPtr) {
    Actor& actor = *static_cast<Actor*>(actorPtr);
    if ((gPlayState->sceneNum == SCENE_OUTSIDE_GANONS_CASTLE) &&
        Flags_GetSwitch(gPlayState, (actor.params >> 8) & 0x3F)) {
        Actor_Kill(&actor);
    }
}

// Samus can't lift the pillars; power bombs break them instead.
static void RegisterHeavyBlockLift() {
    COND_ID_HOOK(OnActorInit, ACTOR_BG_HEAVY_BLOCK, CVAR_PLAYABLE_SAMUS_VALUE, RemoveShatteredPillar);
    COND_VB_SHOULD(VB_LIFT_HEAVY_BLOCK, CVAR_PLAYABLE_SAMUS_VALUE, {
        const Player* player = va_arg(args, Player*);
        if (PlayableSamus_UsesSamusSkeleton(player->skelAnime)) {
            *should = false;
        }
    });
}

static RegisterShipInitFunc liftInitFunc(RegisterHeavyBlockLift, { CVAR_PLAYABLE_SAMUS_NAME });
