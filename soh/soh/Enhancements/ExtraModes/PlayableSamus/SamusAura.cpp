#include <array>
#include <cmath>
#include <optional>

#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/ActorDB.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusAura.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusMoves.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ShipInit.hpp"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
extern PlayState* gPlayState;
void EffectBlure_InitElements(EffectBlure* thisx);
}

static constexpr s16 LIGHT_RADIUS = 160;
// Ribbons fade out over this long after the move ends, before the field goes away.
static constexpr s16 LINGER_FRAMES = 8;
// A ribbon that would jump further than this (a new jump, a warp) starts over instead of joining up.
static constexpr f32 RIBBON_MAX_GAP = 60.0f;
// The screw attack's arcs run along the head and feet, from halfway out from the waist to a bit past them.
static constexpr f32 SCREW_RIBBON_INNER = 0.5f;
static constexpr f32 SCREW_RIBBON_OUTER = 1.3f;

enum class Ribbon : u8 {
    ScrewFeet,
    ScrewHead,
    Boost,
    Count,
};

// Smooth, sword-style ribbons: yellow fading to green for the screw attack, blue for the speed booster.
static EffectBlureInit2 sScrewRibbonInit = {
    0, 8, 0, { 255, 255, 180, 255 }, { 60, 255, 60, 200 },  { 230, 255, 120, 0 }, { 30, 200, 30, 0 }, 6,
    0, 2, 0, { 255, 255, 255, 255 }, { 255, 255, 255, 64 }, TRAIL_TYPE_REST,
};
static EffectBlureInit2 sBoostRibbonInit = {
    0, 8, 0, { 200, 230, 255, 220 }, { 40, 110, 255, 160 }, { 120, 180, 255, 0 }, { 20, 60, 255, 0 }, 8,
    0, 2, 0, { 255, 255, 255, 255 }, { 255, 255, 255, 64 }, TRAIL_TYPE_REST,
};

typedef struct SamusAura {
    Actor actor;
    ColliderCylinder collider;
    LightNode* lightNode;
    LightInfo lightInfo;
    std::array<s32, static_cast<size_t>(Ribbon::Count)> ribbons;
    u32 lastRibbonFrame;
    s16 lingerTimer;
} SamusAura;

static ColliderCylinderInit sColliderInit = {
    {
        COLTYPE_NONE,
        AT_ON | AT_TYPE_PLAYER,
        AC_NONE,
        OC1_NONE,
        OC2_TYPE_PLAYER,
        COLSHAPE_CYLINDER,
    },
    {
        ELEMTYPE_UNK0,
        { DMG_SPIN_MASTER, 0x00, 0x08 },
        { 0xFFCFFFFF, 0x00, 0x00 },
        TOUCH_ON | TOUCH_SFX_NORMAL,
        BUMP_NONE,
        OCELEM_NONE,
    },
    { 32, 70, -4, { 0, 0, 0 } },
};

SamusAuraMode SamusAura_GetMode() {
    if (SamusJump_IsScrewAttacking()) {
        return SamusAuraMode::ScrewAttack;
    }
    if (SamusSpeedBooster_IsBoosting()) {
        return SamusAuraMode::SpeedBooster;
    }
    return SamusAuraMode::None;
}

[[nodiscard]] static Vec3f Lerp(const Vec3f& from, const Vec3f& to, f32 t) {
    return { from.x + (to.x - from.x) * t, from.y + (to.y - from.y) * t, from.z + (to.z - from.z) * t };
}

[[nodiscard]] static Vec3f Midpoint(const Vec3f& a, const Vec3f& b) {
    return Lerp(a, b, 0.5f);
}

static void AddRibbonPoint(const SamusAura& aura, Ribbon ribbon, Vec3f p1, Vec3f p2) {
    auto* trail = static_cast<EffectBlure*>(Effect_GetByIndex(aura.ribbons[static_cast<size_t>(ribbon)]));
    if (trail == nullptr) {
        return;
    }

    if (trail->numElements > 0) {
        const EffectBlureElement& last = trail->elements[trail->numElements - 1];
        Vec3f lastMid = { (last.p1.x + last.p2.x) * 0.5f, (last.p1.y + last.p2.y) * 0.5f,
                          (last.p1.z + last.p2.z) * 0.5f };
        Vec3f mid = Midpoint(p1, p2);
        if (Math_Vec3f_DistXYZ(&lastMid, &mid) > RIBBON_MAX_GAP) {
            EffectBlure_InitElements(trail);
        }
    }
    EffectBlure_AddVertex(trail, &p1, &p2);
}

// Uses the body part positions from the player's draw this frame, so the ribbons follow the spin exactly.
static void AddRibbonPoints(const SamusAura& aura, const Player& player, SamusAuraMode mode) {
    const Vec3f& waist = player.bodyPartsPos[PLAYER_BODYPART_WAIST];
    const Vec3f& head = player.bodyPartsPos[PLAYER_BODYPART_HEAD];
    const Vec3f feet =
        Midpoint(player.bodyPartsPos[PLAYER_BODYPART_L_FOOT], player.bodyPartsPos[PLAYER_BODYPART_R_FOOT]);

    if (mode == SamusAuraMode::ScrewAttack) {
        AddRibbonPoint(aura, Ribbon::ScrewFeet, Lerp(waist, feet, SCREW_RIBBON_INNER),
                       Lerp(waist, feet, SCREW_RIBBON_OUTER));
        AddRibbonPoint(aura, Ribbon::ScrewHead, Lerp(waist, head, SCREW_RIBBON_INNER),
                       Lerp(waist, head, SCREW_RIBBON_OUTER));
    } else if (mode == SamusAuraMode::SpeedBooster) {
        AddRibbonPoint(aura, Ribbon::Boost, head, feet);
    }
}

static void SamusAura_Init(Actor* thisx, PlayState* play) {
    SamusAura& aura = *reinterpret_cast<SamusAura*>(thisx);

    // Room -1 keeps the field alive through room transitions.
    aura.actor.room = -1;
    Collider_InitCylinder(play, &aura.collider);
    Collider_SetCylinder(play, &aura.collider, &aura.actor, &sColliderInit);
    Lights_PointGlowSetInfo(&aura.lightInfo, 0, 0, 0, 0, 0, 0, 0);
    aura.lightNode = LightContext_InsertLight(play, &play->lightCtx, &aura.lightInfo);
    Effect_Add(play, &aura.ribbons[static_cast<size_t>(Ribbon::ScrewFeet)], EFFECT_BLURE2, 0, 0, &sScrewRibbonInit);
    Effect_Add(play, &aura.ribbons[static_cast<size_t>(Ribbon::ScrewHead)], EFFECT_BLURE2, 0, 0, &sScrewRibbonInit);
    Effect_Add(play, &aura.ribbons[static_cast<size_t>(Ribbon::Boost)], EFFECT_BLURE2, 0, 0, &sBoostRibbonInit);
    aura.lastRibbonFrame = play->gameplayFrames;
    aura.lingerTimer = LINGER_FRAMES;
}

static void SamusAura_Destroy(Actor* thisx, PlayState* play) {
    SamusAura& aura = *reinterpret_cast<SamusAura*>(thisx);

    Collider_DestroyCylinder(play, &aura.collider);
    LightContext_RemoveLight(play, &play->lightCtx, aura.lightNode);
    for (const s32 ribbon : aura.ribbons) {
        Effect_Delete(play, ribbon);
    }
}

static void SamusAura_Update(Actor* thisx, PlayState* play) {
    SamusAura& aura = *reinterpret_cast<SamusAura*>(thisx);
    const Player& player = *GET_PLAYER(play);
    const SamusAuraMode mode = SamusAura_GetMode();

    aura.actor.world.pos = player.actor.world.pos;
    if (mode == SamusAuraMode::None) {
        Lights_PointSetColorAndRadius(&aura.lightInfo, 0, 0, 0, 0);
        if (DECR(aura.lingerTimer) == 0) {
            Actor_Kill(thisx);
        }
        return;
    }

    aura.lingerTimer = LINGER_FRAMES;
    Collider_UpdateCylinder(&aura.actor, &aura.collider);
    CollisionCheck_SetAT(play, &play->colChkCtx, &aura.collider.base);

    const bool screw = mode == SamusAuraMode::ScrewAttack;
    const f32 flicker = 0.75f + Rand_ZeroOne() * 0.25f;
    const Vec3f& waist = player.bodyPartsPos[PLAYER_BODYPART_WAIST];
    LightPoint& point = aura.lightInfo.params.point;
    point.x = static_cast<s16>(waist.x);
    point.y = static_cast<s16>(waist.y);
    point.z = static_cast<s16>(waist.z);
    Lights_PointSetColorAndRadius(&aura.lightInfo, screw ? 120 : 40, screw ? 255 : 110, screw ? 80 : 255,
                                  static_cast<s16>(LIGHT_RADIUS * flicker));
}

// Drawn after the player, so its body parts are where they were just drawn; once per game frame.
static void SamusAura_Draw(Actor* thisx, PlayState* play) {
    SamusAura& aura = *reinterpret_cast<SamusAura*>(thisx);
    const SamusAuraMode mode = SamusAura_GetMode();

    if ((mode == SamusAuraMode::None) || (play->gameplayFrames == aura.lastRibbonFrame)) {
        return;
    }
    aura.lastRibbonFrame = play->gameplayFrames;
    AddRibbonPoints(aura, *GET_PLAYER(play), mode);
}

static s16 SamusAura_GetActorId() {
    static std::optional<s16> sActorId;

    if (!sActorId.has_value()) {
        ActorDBInit init;
        init.name = "En_Samus_Aura";
        init.desc = "Samus Screw Attack and Speed Booster Field";
        init.category = ACTORCAT_ITEMACTION;
        init.flags = ACTOR_FLAG_UPDATE_CULLING_DISABLED | ACTOR_FLAG_DRAW_CULLING_DISABLED;
        init.objectId = OBJECT_GAMEPLAY_KEEP;
        init.instanceSize = sizeof(SamusAura);
        init.init = SamusAura_Init;
        init.destroy = SamusAura_Destroy;
        init.update = SamusAura_Update;
        init.draw = SamusAura_Draw;
        sActorId = static_cast<s16>(ActorDB::Instance->AddEntry(init).entry.id);
    }

    return *sActorId;
}

static void SpawnAuraWhenActive() {
    if ((SamusAura_GetMode() == SamusAuraMode::None) ||
        (Actor_Find(&gPlayState->actorCtx, SamusAura_GetActorId(), ACTORCAT_ITEMACTION) != nullptr)) {
        return;
    }

    const Player& player = *GET_PLAYER(gPlayState);
    Actor_Spawn(&gPlayState->actorCtx, gPlayState, SamusAura_GetActorId(), player.actor.world.pos.x,
                player.actor.world.pos.y, player.actor.world.pos.z, 0, 0, 0, 0);
}

static void RegisterSamusAura() {
    COND_HOOK(OnPlayerUpdate, CVAR_PLAYABLE_SAMUS_VALUE, SpawnAuraWhenActive);
}

static RegisterShipInitFunc initFunc(RegisterSamusAura, { CVAR_PLAYABLE_SAMUS_NAME });
