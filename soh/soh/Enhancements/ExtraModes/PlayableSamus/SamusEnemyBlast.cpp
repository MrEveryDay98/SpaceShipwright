#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusEnemyBlast.h"

#include <algorithm>
#include <array>
#include <optional>

#include "soh/ActorDB.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusPowerBomb.h"
#include "soh/ShipInit.hpp"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
}

static constexpr f32 START_RADIUS = 20.0f;
static constexpr s16 EXPAND_FRAMES = 10;
static constexpr s16 FADE_FRAMES = 20;
static constexpr f32 SHELL_SPREAD = 0.2f;
static constexpr u8 SHELL_ALPHA = 120;
static constexpr s16 LIGHT_RADIUS = 600;
static constexpr s16 CORE_SCALE = 100;
static constexpr s16 CORE_SCALE_STEP = 45;
static constexpr s16 PUFF_SCALE_STEP = 25;
static constexpr s16 QUAKE_FRAMES = 20;

namespace {

struct BlastSize {
    f32 radius;
    f32 height;
    u8 damage;
    s32 puffs;
};

struct EnemyBlast {
    Actor actor;
    ColliderJntSph collider;
    ColliderJntSphElement colliderElements[1];
    LightNode* lightNode;
    LightInfo lightInfo;
    const BlastSize* size;
    s16 timer;
    f32 radius;
};

} // namespace

// The Armos blast is the full size; the others are shrunk to their vanilla bombs' reach. 16 damage is one energy tank.
static constexpr std::array<BlastSize, 3> BLAST_SIZES = { {
    { 180.0f, 40.0f, 96, 6 },
    { 140.0f, 30.0f, 64, 5 },
    { 120.0f, 15.0f, 48, 4 },
} };
static constexpr f32 FULL_RADIUS = BLAST_SIZES[0].radius;

// Hits everything, as vanilla's bombs did: Samus, other enemies (the same enemy nearby goes off too) and bomb targets.
static ColliderJntSphElementInit sBlastElementsInit[1] = {
    {
        {
            ELEMTYPE_UNK0,
            { DMG_EXPLOSIVE, 0x00, 0 },
            { 0x00000000, 0x00, 0x00 },
            TOUCH_ON | TOUCH_SFX_NONE,
            BUMP_NONE,
            OCELEM_NONE,
        },
        { 0, { { 0, 0, 0 }, 0 }, 100 },
    },
};

static ColliderJntSphInit sBlastInit = {
    {
        COLTYPE_HIT0,
        AT_ON | AT_TYPE_ALL,
        AC_NONE,
        OC1_NONE,
        OC2_NONE,
        COLSHAPE_JNTSPH,
    },
    1,
    sBlastElementsInit,
};

[[nodiscard]] static f32 SizeScale(const EnemyBlast& blast) {
    return blast.size->radius / FULL_RADIUS;
}

[[nodiscard]] static Vec3f BlastCenter(const EnemyBlast& blast) {
    return { blast.actor.world.pos.x, blast.actor.world.pos.y + blast.size->height, blast.actor.world.pos.z };
}

static void SetBlastLight(EnemyBlast& blast, f32 strength) {
    const Vec3f center = BlastCenter(blast);
    Lights_PointGlowSetInfo(&blast.lightInfo, static_cast<s16>(center.x), static_cast<s16>(center.y),
                            static_cast<s16>(center.z), static_cast<u8>(255 * strength),
                            static_cast<u8>(150 * strength), static_cast<u8>(60 * strength),
                            static_cast<s16>(LIGHT_RADIUS * SizeScale(blast)));
}

static void EnemyBlast_Init(Actor* thisx, PlayState* play) {
    EnemyBlast& blast = *reinterpret_cast<EnemyBlast*>(thisx);
    const size_t kind = static_cast<size_t>(thisx->params);
    blast.size = &BLAST_SIZES[(kind < BLAST_SIZES.size()) ? kind : 0];
    const f32 scale = SizeScale(blast);
    blast.timer = EXPAND_FRAMES + FADE_FRAMES;
    blast.radius = START_RADIUS * scale;
    Collider_InitJntSph(play, &blast.collider);
    Collider_SetJntSph(play, &blast.collider, thisx, &sBlastInit, blast.colliderElements);
    blast.collider.elements[0].info.toucher.damage = blast.size->damage;
    SetBlastLight(blast, 1.0f);
    blast.lightNode = LightContext_InsertLight(play, &play->lightCtx, &blast.lightInfo);

    Vec3f zero = { 0.0f, 0.0f, 0.0f };
    Vec3f floorPos = thisx->world.pos;
    EffectSsBlast_SpawnWhiteShockwave(play, &floorPos, &zero, &zero);
    Vec3f center = BlastCenter(blast);
    EffectSsBomb2_SpawnLayered(play, &center, &zero, &zero, static_cast<s16>(CORE_SCALE * scale),
                               static_cast<s16>(CORE_SCALE_STEP * scale));
    for (s32 i = 0; i < blast.size->puffs; i++) {
        const s16 yaw = static_cast<s16>(i * (0x10000 / blast.size->puffs) + Rand_CenteredFloat(0x1000));
        const f32 dist = blast.size->radius * (0.35f + Rand_ZeroFloat(0.25f));
        Vec3f pos = { center.x + Math_SinS(yaw) * dist, center.y + Rand_CenteredFloat(40.0f * scale),
                      center.z + Math_CosS(yaw) * dist };
        EffectSsBomb2_SpawnLayered(play, &pos, &zero, &zero, static_cast<s16>(CORE_SCALE * scale),
                                   static_cast<s16>(PUFF_SCALE_STEP * scale));
    }
    Audio_PlayActorSound2(thisx, NA_SE_IT_BOMB_EXPLOSION);
    Camera_AddQuake(&play->mainCamera, 2, static_cast<s16>(QUAKE_FRAMES * scale), 12);
    Rumble_Request(Actor_WorldDistXZToActor(thisx, &GET_PLAYER(play)->actor), 0xFF, 0x14, 0x96);
}

static void EnemyBlast_Destroy(Actor* thisx, PlayState* play) {
    EnemyBlast& blast = *reinterpret_cast<EnemyBlast*>(thisx);
    Collider_DestroyJntSph(play, &blast.collider);
    LightContext_RemoveLight(play, &play->lightCtx, blast.lightNode);
}

// It swells to full size over its first frames, hurting whatever it reaches meanwhile, then fades.
static void EnemyBlast_Update(Actor* thisx, PlayState* play) {
    EnemyBlast& blast = *reinterpret_cast<EnemyBlast*>(thisx);
    const s16 elapsed = static_cast<s16>(EXPAND_FRAMES + FADE_FRAMES - blast.timer);
    const f32 grow = std::min(static_cast<f32>(elapsed) / EXPAND_FRAMES, 1.0f);
    const f32 startRadius = START_RADIUS * SizeScale(blast);
    blast.radius = startRadius + (blast.size->radius - startRadius) * (1.0f - (1.0f - grow) * (1.0f - grow));

    const Vec3f center = BlastCenter(blast);
    ColliderJntSphElementDim& dim = blast.collider.elements[0].dim;
    dim.worldSphere.center = { static_cast<s16>(center.x), static_cast<s16>(center.y), static_cast<s16>(center.z) };
    dim.worldSphere.radius = static_cast<s16>(blast.radius);
    if (elapsed < EXPAND_FRAMES) {
        CollisionCheck_SetAT(play, &play->colChkCtx, &blast.collider.base);
    }
    SetBlastLight(blast, std::min(static_cast<f32>(blast.timer) / FADE_FRAMES, 1.0f));
    if (DECR(blast.timer) == 0) {
        Actor_Kill(thisx);
    }
}

static void EnemyBlast_Draw(Actor* thisx, PlayState* play) {
    const EnemyBlast& blast = *reinterpret_cast<EnemyBlast*>(thisx);
    const f32 fade = std::min(static_cast<f32>(blast.timer) / FADE_FRAMES, 1.0f);
    Gfx_SetupDL_25Xlu(play->state.gfxCtx);
    SamusPowerBomb_DrawShell(play, thisx, BlastCenter(blast), blast.radius * (1.0f + SHELL_SPREAD * (1.0f - fade)),
                             { 255, 110, 30, static_cast<u8>(SHELL_ALPHA * fade) });
}

static s16 EnemyBlast_GetActorId() {
    static std::optional<s16> sActorId;
    if (!sActorId.has_value()) {
        ActorDBInit init;
        init.name = "En_Samus_Enemy_Blast";
        init.desc = "Enemy Death Blast";
        init.category = ACTORCAT_MISC;
        init.flags = ACTOR_FLAG_UPDATE_CULLING_DISABLED | ACTOR_FLAG_DRAW_CULLING_DISABLED;
        init.objectId = OBJECT_GAMEPLAY_KEEP;
        init.instanceSize = sizeof(EnemyBlast);
        init.init = EnemyBlast_Init;
        init.destroy = EnemyBlast_Destroy;
        init.update = EnemyBlast_Update;
        init.draw = EnemyBlast_Draw;
        sActorId = static_cast<s16>(ActorDB::Instance->AddEntry(init).entry.id);
    }
    return *sActorId;
}

// Registered at boot so the Actor Viewer can spawn it.
static RegisterShipInitFunc blastInitFunc([] { static_cast<void>(EnemyBlast_GetActorId()); });

void SamusEnemyBlast_Spawn(PlayState* play, const Vec3f& pos, SamusEnemyBlastKind kind) {
    Actor_Spawn(&play->actorCtx, play, EnemyBlast_GetActorId(), pos.x, pos.y, pos.z, 0, 0, 0, static_cast<s16>(kind));
}
