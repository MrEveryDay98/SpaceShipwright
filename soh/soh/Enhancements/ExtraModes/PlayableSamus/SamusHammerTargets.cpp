#include <optional>

#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/ActorDB.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusHammerTargets.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ShipInit.hpp"
#include "soh/frame_interpolation.h"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "variables.h"
#include "objects/gameplay_dangeon_keep/gameplay_dangeon_keep.h"
#include "objects/gameplay_field_keep/gameplay_field_keep.h"
#include "overlays/actors/ovl_Bg_Hidan_Dalm/z_bg_hidan_dalm.h"
#include "overlays/actors/ovl_Obj_Switch/z_obj_switch.h"
#include "overlays/effects/ovl_Effect_Ss_Kakera/z_eff_ss_kakera.h"
extern PlayState* gPlayState;
}

// Samus has no hammer: super missiles count as hammer hits instead. Rusted floor switches become plain ones under a
// bronze rock that only the hammer, or a super missile, can break.
static constexpr s16 SWITCH_TYPE_MASK = 0x7;
static constexpr s16 SWITCH_SUBTYPE_MASK = 0x70;
static constexpr f32 ROCK_SCALE = 0.4f;
static constexpr f32 ROCK_Y_OFFSET = 80.0f;
static constexpr s16 ROCK_FRAGMENT_SCALES[] = { 145, 135, 115, 85, 75, 53, 45, 40, 35 };
static constexpr f32 TOTEM_PIECE_HALF_HEIGHT = 30.0f;
static constexpr f32 TOTEM_PIECE_HALF_WIDTH = 30.0f;
static constexpr s32 TOTEM_FRAGMENTS = 18;

typedef struct SamusHammerRock {
    Actor actor;
    ColliderCylinder collider;
} SamusHammerRock;

static ColliderCylinderInit sRockColliderInit = {
    {
        COLTYPE_HARD,
        AT_NONE,
        AC_ON | AC_HARD | AC_TYPE_PLAYER,
        OC1_ON | OC1_TYPE_ALL,
        OC2_TYPE_2,
        COLSHAPE_CYLINDER,
    },
    {
        ELEMTYPE_UNK0,
        { 0x00000000, 0x00, 0x00 },
        { DMG_HAMMER, 0x00, 0x00 },
        TOUCH_NONE,
        BUMP_ON,
        OCELEM_ON,
    },
    { 50, 70, 0, { 0, 0, 0 } },
};

static s16 HammerRock_GetActorId();

[[nodiscard]] static s32 SwitchFlag(const Actor& actor) {
    return (actor.params >> 8) & 0x3F;
}

static void HammerRock_Init(Actor* thisx, PlayState* play) {
    SamusHammerRock& rock = *reinterpret_cast<SamusHammerRock*>(thisx);

    if (Flags_GetSwitch(play, rock.actor.params & 0x3F)) {
        Actor_Kill(&rock.actor);
        return;
    }
    Actor_SetScale(&rock.actor, ROCK_SCALE);
    rock.actor.shape.yOffset = ROCK_Y_OFFSET;
    rock.actor.shape.rot.y = rock.actor.world.rot.y = static_cast<s16>(Rand_ZeroFloat(65536.0f));
    rock.actor.colChkInfo.mass = MASS_IMMOVABLE;
    Collider_InitCylinder(play, &rock.collider);
    Collider_SetCylinder(play, &rock.collider, &rock.actor, &sRockColliderInit);
    Collider_UpdateCylinder(&rock.actor, &rock.collider);
}

static void HammerRock_Destroy(Actor* thisx, PlayState* play) {
    Collider_DestroyCylinder(play, &reinterpret_cast<SamusHammerRock*>(thisx)->collider);
}

void SamusHammerRock_Shatter(PlayState* play, const Vec3f& rockPos) {
    Vec3f center = rockPos;
    s16 angle = 1000;
    for (size_t i = 0; i < ARRAY_COUNT(ROCK_FRAGMENT_SCALES); i++) {
        angle += 20000;
        const f32 spread = Rand_ZeroOne() * 10.0f;
        Vec3f pos = { center.x + Math_SinS(angle) * spread, center.y + Rand_ZeroOne() * 40.0f + 5.0f,
                      center.z + Math_CosS(angle) * spread };
        const f32 speed = Rand_ZeroOne() * 10.0f + 2.0f;
        Vec3f velocity = { Math_SinS(angle) * speed, Rand_ZeroOne() * i * 2.5f + Rand_ZeroOne() * 15.0f,
                           Math_CosS(angle) * speed };
        const s16 gravity = (i == 0) ? -450 : (i < 4) ? -380 : -320;
        const s16 arg5 = (i == 0) ? 41 : (i < 4) ? 37 : 69;
        EffectSsKakera_Spawn(play, &pos, &velocity, &center, gravity, arg5, 30, 5, 0, ROCK_FRAGMENT_SCALES[i], 3, 0, 70,
                             1, OBJECT_GAMEPLAY_FIELD_KEEP,
                             const_cast<Gfx*>(reinterpret_cast<const Gfx*>(gSilverRockFragmentsDL)));
    }
    func_80033480(play, &center, 140.0f, 6, 180, 90, 1);
    func_80033480(play, &center, 140.0f, 12, 80, 90, 1);
    SoundSource_PlaySfxAtFixedWorldPos(play, &center, 40, NA_SE_EV_WALL_BROKEN);
}

static void HammerRock_Update(Actor* thisx, PlayState* play) {
    SamusHammerRock& rock = *reinterpret_cast<SamusHammerRock*>(thisx);

    if (rock.collider.base.acFlags & AC_HIT) {
        SamusHammerRock_Shatter(play, rock.actor.world.pos);
        Actor_Kill(&rock.actor);
        return;
    }
    CollisionCheck_SetAC(play, &play->colChkCtx, &rock.collider.base);
    CollisionCheck_SetOC(play, &play->colChkCtx, &rock.collider.base);
}

void SamusHammerRock_DrawModel(PlayState* play) {
    OPEN_DISPS(play->state.gfxCtx);

    Gfx_SetupDL_25Opa(play->state.gfxCtx);
    gSPMatrix(POLY_OPA_DISP++, MATRIX_NEWMTX(play->state.gfxCtx), G_MTX_NOPUSH | G_MTX_LOAD | G_MTX_MODELVIEW);
    gDPSetPrimColor(POLY_OPA_DISP++, 0, 0, 255, 170, 130, 255);
    gSPDisplayList(POLY_OPA_DISP++, const_cast<Gfx*>(reinterpret_cast<const Gfx*>(gSilverRockDL)));

    CLOSE_DISPS(play->state.gfxCtx);
}

static void HammerRock_Draw(Actor* thisx, PlayState* play) {
    SamusHammerRock_DrawModel(play);
}

static s16 HammerRock_GetActorId() {
    static std::optional<s16> sActorId;

    if (!sActorId.has_value()) {
        ActorDBInit init;
        init.name = "En_Samus_Hammer_Rock";
        init.desc = "Samus Hammer Rock";
        init.category = ACTORCAT_PROP;
        init.flags = 0;
        init.objectId = OBJECT_GAMEPLAY_KEEP;
        init.instanceSize = sizeof(SamusHammerRock);
        init.init = HammerRock_Init;
        init.destroy = HammerRock_Destroy;
        init.update = HammerRock_Update;
        init.draw = HammerRock_Draw;
        sActorId = static_cast<s16>(ActorDB::Instance->AddEntry(init).entry.id);
    }

    return *sActorId;
}

static void ReplaceRustedSwitch(void* actorPtr, bool* result) {
    Actor& actor = *static_cast<Actor*>(actorPtr);
    if ((actor.id != ACTOR_OBJ_SWITCH) || ((actor.params & SWITCH_TYPE_MASK) != OBJSWITCH_TYPE_FLOOR_RUSTY)) {
        return;
    }

    actor.params = static_cast<s16>(actor.params & ~(SWITCH_TYPE_MASK | SWITCH_SUBTYPE_MASK));
    if (!Flags_GetSwitch(gPlayState, SwitchFlag(actor))) {
        Actor_Spawn(&gPlayState->actorCtx, gPlayState, HammerRock_GetActorId(), actor.home.pos.x, actor.home.pos.y,
                    actor.home.pos.z, 0, 0, 0, static_cast<s16>(SwitchFlag(actor)));
    }
}

static void ExplodeTotemPiece(BgHidanDalm& totem, PlayState* play) {
    Actor& actor = totem.dyna.actor;
    Vec3f center = { actor.world.pos.x, actor.world.pos.y + TOTEM_PIECE_HALF_HEIGHT, actor.world.pos.z };
    Vec3f zero = { 0.0f, 0.0f, 0.0f };
    Vec3f accel = { 0.0f, 0.1f, 0.0f };

    EffectSsBomb2_SpawnLayered(play, &center, &zero, &accel, 160, 19);
    for (s32 i = 0; i < TOTEM_FRAGMENTS; i++) {
        Vec3f pos = { center.x + Rand_CenteredFloat(TOTEM_PIECE_HALF_WIDTH * 2.0f),
                      center.y + Rand_CenteredFloat(TOTEM_PIECE_HALF_HEIGHT * 2.0f),
                      center.z + Rand_CenteredFloat(TOTEM_PIECE_HALF_WIDTH * 2.0f) };
        Vec3f velocity = { Rand_CenteredFloat(16.0f), Rand_ZeroFloat(20.0f) + 8.0f, Rand_CenteredFloat(16.0f) };
        const s16 scale = static_cast<s16>(Rand_ZeroFloat(15.0f) + 11.0f);
        EffectSsKakera_Spawn(play, &pos, &velocity, &center, -550, (i % 3 == 0) ? 65 : 64, 15, 15, 0, scale, 2, 16, 100,
                             KAKERA_COLOR_NONE, OBJECT_GAMEPLAY_DANGEON_KEEP,
                             const_cast<Gfx*>(reinterpret_cast<const Gfx*>(gBrownFragmentDL)));
    }
    SoundSource_PlaySfxAtFixedWorldPos(play, &center, 40, NA_SE_IT_BOMB_EXPLOSION);
    SoundSource_PlaySfxAtFixedWorldPos(play, &center, 40, NA_SE_EV_WALL_BROKEN);
    Flags_SetSwitch(play, totem.switchFlag);
    Actor_Kill(&actor);
}

// A super missile blows a totem piece apart instead of sliding it out under a frozen-player cutscene; the pieces above
// fall into its place.
static void ExplodeTotemOnHammerHit(va_list args, bool* should) {
    BgHidanDalm* totem = va_arg(args, BgHidanDalm*);
    if (!PlayableSamus_UsesSamusSkeleton(GET_PLAYER(gPlayState)->skelAnime)) {
        return;
    }
    *should = false;
    if ((totem->collider.base.acFlags & AC_HIT) && !Player_InCsMode(gPlayState)) {
        totem->collider.base.acFlags &= ~AC_HIT;
        ExplodeTotemPiece(*totem, gPlayState);
    }
}

static void RegisterSamusHammerTargets() {
    HammerRock_GetActorId();
    COND_HOOK(ShouldActorInit, CVAR_PLAYABLE_SAMUS_VALUE, ReplaceRustedSwitch);
    COND_VB_SHOULD(VB_HAMMER_TOTEM_BREAK, CVAR_PLAYABLE_SAMUS_VALUE, { ExplodeTotemOnHammerHit(args, should); });
}

static RegisterShipInitFunc initFunc(RegisterSamusHammerTargets, { CVAR_PLAYABLE_SAMUS_NAME });
