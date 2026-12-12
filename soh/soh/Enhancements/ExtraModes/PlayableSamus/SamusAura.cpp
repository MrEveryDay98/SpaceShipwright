#include <algorithm>
#include <array>
#include <cmath>
#include <optional>

#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/ActorDB.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusAura.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusGhost.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusMoves.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ResourceManagerHelpers.h"
#include "soh/ShipInit.hpp"
#include "soh/frame_interpolation.h"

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
// Samus takes on the move's color: a light blue in a speed boost, the ribbons' green in a screw attack.
static constexpr Color_RGBA8 BOOST_TINT = { 170, 215, 255, 90 };
static constexpr Color_RGBA8 SCREW_TINT = { 90, 255, 90, 170 };
// A speed boost leaves fading copies of Samus behind her, one every few frames.
static constexpr size_t AFTERIMAGE_COUNT = 3;
static constexpr u32 AFTERIMAGE_INTERVAL = 3;
static constexpr Color_RGBA8 AFTERIMAGE_COLOR = { 120, 190, 255, 110 };
static constexpr f32 AFTERIMAGE_MIN_DIST = 20.0f;
// A screw attack wraps her in a translucent copy of her own mesh, a little bigger than her, in the Energy Tank's glass
// turned green, and sheds sparkles.
static constexpr Color_RGBA8 SCREW_SHELL_COLOR = { 60, 255, 60, 90 };
static constexpr s32 SCREW_SPARKLES_PER_FRAME = 2;
static constexpr f32 SCREW_SPARKLE_RADIUS = 35.0f;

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
    std::array<SamusGhostPose, AFTERIMAGE_COUNT> afterImages;
    std::array<u32, AFTERIMAGE_COUNT> afterImageFrames;
    size_t afterImageCount;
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

static void SpawnScrewSparkles(PlayState* play, const Vec3f& waist) {
    Color_RGBA8 primColor = { 220, 255, 200, 255 };
    Color_RGBA8 envColor = { 60, 255, 60, 255 };
    Vec3f accel = { 0.0f, -0.1f, 0.0f };
    for (s32 i = 0; i < SCREW_SPARKLES_PER_FRAME; i++) {
        Vec3f pos = { waist.x + Rand_CenteredFloat(2.0f * SCREW_SPARKLE_RADIUS),
                      waist.y + Rand_CenteredFloat(2.0f * SCREW_SPARKLE_RADIUS),
                      waist.z + Rand_CenteredFloat(2.0f * SCREW_SPARKLE_RADIUS) };
        Vec3f velocity = { Rand_CenteredFloat(3.0f), Rand_CenteredFloat(3.0f) + 1.0f, Rand_CenteredFloat(3.0f) };
        EffectSsKiraKira_SpawnDispersed(play, &pos, &velocity, &accel, &primColor, &envColor, 1200, 12);
    }
}

static bool sTinted = false;

// Tints Samus's own draw (both display lists) in the move's color; undone right after it.
static void TintSamus(void* actor, bool* result) {
    const Player& player = *static_cast<Player*>(actor);
    const SamusAuraMode mode = SamusAura_GetMode();
    sTinted = false;
    if (!*result || (mode == SamusAuraMode::None) || !PlayableSamus_UsesSamusSkeleton(player.skelAnime)) {
        return;
    }
    const Color_RGBA8& tint = (mode == SamusAuraMode::ScrewAttack) ? SCREW_TINT : BOOST_TINT;

    OPEN_DISPS(gPlayState->state.gfxCtx);
    gDPSetGrayscaleColor(POLY_OPA_DISP++, tint.r, tint.g, tint.b, tint.a);
    gSPGrayscale(POLY_OPA_DISP++, true);
    gDPSetGrayscaleColor(POLY_XLU_DISP++, tint.r, tint.g, tint.b, tint.a);
    gSPGrayscale(POLY_XLU_DISP++, true);
    CLOSE_DISPS(gPlayState->state.gfxCtx);
    sTinted = true;
}

static void UntintSamus(void* actor) {
    if (!sTinted) {
        return;
    }
    sTinted = false;
    OPEN_DISPS(gPlayState->state.gfxCtx);
    gSPGrayscale(POLY_OPA_DISP++, false);
    gSPGrayscale(POLY_XLU_DISP++, false);
    CLOSE_DISPS(gPlayState->state.gfxCtx);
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
    aura.afterImageCount = 0;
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
    if (screw) {
        SpawnScrewSparkles(play, waist);
    }
}

// Keeps a copy of Samus's pose every few frames of a speed boost, newest first.
static void RecordAfterImage(SamusAura& aura, const Player& player, PlayState* play) {
    if ((play->gameplayFrames % AFTERIMAGE_INTERVAL) != 0) {
        return;
    }
    for (size_t i = AFTERIMAGE_COUNT - 1; i > 0; i--) {
        aura.afterImages[i] = aura.afterImages[i - 1];
        aura.afterImageFrames[i] = aura.afterImageFrames[i - 1];
    }
    aura.afterImages[0] = SamusGhost_Capture(player);
    aura.afterImageFrames[0] = play->gameplayFrames;
    aura.afterImageCount = std::min(aura.afterImageCount + 1, AFTERIMAGE_COUNT);
}

static void DrawAfterImages(SamusAura& aura, const Player& player, PlayState* play) {
    for (size_t i = 0; i < aura.afterImageCount; i++) {
        const SamusGhostPose& pose = aura.afterImages[i];
        Vec3f ghostPos = pose.pos;
        Vec3f playerPos = player.actor.world.pos;
        if (Math_Vec3f_DistXYZ(&ghostPos, &playerPos) < AFTERIMAGE_MIN_DIST) {
            continue;
        }
        Color_RGBA8 color = AFTERIMAGE_COLOR;
        color.a = static_cast<u8>(color.a * (AFTERIMAGE_COUNT - i) / AFTERIMAGE_COUNT);
        FrameInterpolation_RecordOpenChild(&aura.afterImages, static_cast<int>(aura.afterImageFrames[i]));
        SamusGhost_DrawSilhouette(play, player, pose, color);
        FrameInterpolation_RecordCloseChild();
    }
}

static void DrawScrewShell(const Player& player, PlayState* play) {
    if (ResourceMgr_FileExists("__OTR__" PLAYABLE_SAMUS_ENERGY_TANK_GLASS_MATERIAL_PATH) == 0) {
        return;
    }
    Gfx* material = ResourceMgr_LoadGfxByName(PLAYABLE_SAMUS_ENERGY_TANK_GLASS_MATERIAL_PATH);
    if (material != nullptr) {
        SamusGhost_DrawShell(play, player, SamusGhost_Capture(player), material, SCREW_SHELL_COLOR);
    }
}

// Drawn after the player, so its body parts and pose are where they were just drawn. Ribbons and after-images are
// recorded once per game frame.
static void SamusAura_Draw(Actor* thisx, PlayState* play) {
    SamusAura& aura = *reinterpret_cast<SamusAura*>(thisx);
    const SamusAuraMode mode = SamusAura_GetMode();
    const Player& player = *GET_PLAYER(play);

    if (mode != SamusAuraMode::SpeedBooster) {
        aura.afterImageCount = 0;
    }
    if (mode == SamusAuraMode::None) {
        return;
    }
    if (play->gameplayFrames != aura.lastRibbonFrame) {
        aura.lastRibbonFrame = play->gameplayFrames;
        AddRibbonPoints(aura, player, mode);
        if (mode == SamusAuraMode::SpeedBooster) {
            RecordAfterImage(aura, player, play);
        }
    }

    if (!PlayableSamus_UsesSamusSkeleton(player.skelAnime) || (player.stateFlags2 & PLAYER_STATE2_DISABLE_DRAW)) {
        return;
    }
    if (mode == SamusAuraMode::SpeedBooster) {
        DrawAfterImages(aura, player, play);
    } else {
        DrawScrewShell(player, play);
    }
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

bool SamusAura_IsAura(const Actor& actor) {
    return actor.id == SamusAura_GetActorId();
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
    COND_ID_HOOK(ShouldActorDraw, ACTOR_PLAYER, CVAR_PLAYABLE_SAMUS_VALUE, TintSamus);
    COND_ID_HOOK(OnActorDraw, ACTOR_PLAYER, CVAR_PLAYABLE_SAMUS_VALUE, UntintSamus);
}

static RegisterShipInitFunc initFunc(RegisterSamusAura, { CVAR_PLAYABLE_SAMUS_NAME });
