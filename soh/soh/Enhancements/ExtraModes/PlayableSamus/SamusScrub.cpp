#include <algorithm>
#include <unordered_map>

#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusAudio.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusDamageRules.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusFirstPerson.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ShipInit.hpp"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "overlays/actors/ovl_En_Dekunuts/z_en_dekunuts.h"
#include "overlays/actors/ovl_En_Nutsball/z_en_nutsball.h"
#include "overlays/effects/ovl_Effect_Ss_HitMark/z_eff_ss_hitmark.h"
extern PlayState* gPlayState;
void EnDekunuts_SetupBurrow(EnDekunuts* scrub);
void EnDekunuts_Wait(EnDekunuts* scrub, PlayState* play);
void EnDekunuts_LookAround(EnDekunuts* scrub, PlayState* play);
void EnDekunuts_Stand(EnDekunuts* scrub, PlayState* play);
void EnDekunuts_ThrowNut(EnDekunuts* scrub, PlayState* play);
void EnDekunuts_Burrow(EnDekunuts* scrub, PlayState* play);
}

// Mad Scrubs only; their nuts' speed and lead are in SamusProjectileLead.cpp, where the shop and hint scrubs' are too.
static constexpr s16 FLOWER_PARAMS = 10;
static constexpr s16 VOLLEY_SHOTS = 2;
// It ducks while she aims at it in first person within this angle and range (not while she's only locked on).
static constexpr s16 AIM_HALF_ARC = 0x1000;
static constexpr f32 AIM_RANGE = 800.0f;
// Kept down this long, it rises anyway and doesn't duck again until its volley is out.
static constexpr s16 MAX_HELD_FRAMES = 40;
// Vanilla rises only after the up animation's first frame; a slower one is still waiting underground.
static constexpr f32 RISING_PLAY_SPEED = 0.5f;
static constexpr s16 HIDDEN_HEIGHT = 15;

struct ScrubState {
    bool committed = false;
    bool wasThrowing = false;
    s16 heldFrames = 0;
    // Its hidden flower took hits in the collision check this frame's hits came from.
    bool guarded = false;
};

static std::unordered_map<const Actor*, ScrubState> sStates;

[[nodiscard]] static bool IsActive() {
    return CVAR_PLAYABLE_SAMUS_VALUE && CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_VALUE;
}

[[nodiscard]] static bool IsMadScrub(const EnDekunuts& scrub) {
    return (scrub.actor.params != FLOWER_PARAMS) && (scrub.actor.update != nullptr) &&
           (scrub.actor.colChkInfo.health > 0);
}

[[nodiscard]] static bool IsAimedAt(const Actor& scrub, const Player& player) {
    s16 lookYaw;
    if (SamusFirstPerson_IsEngaged()) {
        lookYaw = SamusFirstPerson_GetLookYaw();
    } else if ((player.unk_6AD == 1) || (player.unk_6AD == 2)) {
        lookYaw = player.actor.focus.rot.y;
    } else {
        return false;
    }
    Actor& playerActor = const_cast<Actor&>(player.actor);
    Actor& scrubActor = const_cast<Actor&>(scrub);
    if (Actor_WorldDistXZToActor(&playerActor, &scrubActor) > AIM_RANGE) {
        return false;
    }
    return ABS(static_cast<s16>(Actor_WorldYawTowardActor(&playerActor, &scrubActor) - lookYaw)) < AIM_HALF_ARC;
}

[[nodiscard]] static bool IsHidden(const EnDekunuts& scrub) {
    return ((scrub.actionFunc == EnDekunuts_Wait) || (scrub.actionFunc == EnDekunuts_Burrow)) &&
           !(scrub.collider.base.acFlags & AC_ON);
}

// Explosions and anything that isn't Samus's (her parried nut) still flush it out; her shots glance off.
[[nodiscard]] static bool FlushesOut(const ColliderInfo& info) {
    switch (SamusDamageRules_GetWeapon(info.acHit).value_or(SamusWeapon::Count)) {
        case SamusWeapon::Beam:
        case SamusWeapon::ChargedBeam:
        case SamusWeapon::Body:
            return false;
        default:
            return true;
    }
}

static void SetGuarded(EnDekunuts& scrub, ScrubState& state, bool guarded) {
    if (guarded == state.guarded) {
        return;
    }
    state.guarded = guarded;
    ColliderCylinder& collider = scrub.collider;
    if (guarded) {
        collider.base.acFlags |= AC_ON | AC_HARD;
        collider.info.bumperFlags |= BUMP_NO_HITMARK;
    } else {
        collider.base.acFlags &= ~(AC_ON | AC_HARD);
        collider.info.bumperFlags &= ~BUMP_NO_HITMARK;
    }
}

static void DeflectFromFlower(EnDekunuts& scrub) {
    ColliderCylinder& collider = scrub.collider;
    if (!(collider.base.acFlags & AC_HIT)) {
        return;
    }
    collider.base.acFlags &= ~AC_BOUNCED;
    if ((collider.info.acHitInfo != nullptr) && FlushesOut(collider.info)) {
        return;
    }
    Vec3f hitPos = { static_cast<f32>(collider.info.bumper.hitPos.x), static_cast<f32>(collider.info.bumper.hitPos.y),
                     static_cast<f32>(collider.info.bumper.hitPos.z) };
    collider.base.acFlags &= ~AC_HIT;
    collider.info.bumperFlags &= ~BUMP_HIT;
    scrub.actor.colChkInfo.damage = 0;
    scrub.actor.colChkInfo.damageEffect = 0;
    EffectSsHitMark_SpawnFixedScale(gPlayState, EFFECT_HITMARK_METAL, &hitPos);
    if (!SamusAudio_Play(SamusSfx::DudShot)) {
        Audio_PlayActorSound2(&scrub.actor, NA_SE_IT_SHIELD_REFLECT_SW);
    }
}

static void BeforeScrubUpdate(void* actorPtr, [[maybe_unused]] bool* result) {
    EnDekunuts& scrub = *static_cast<EnDekunuts*>(actorPtr);
    if (scrub.actor.params == FLOWER_PARAMS) {
        return;
    }
    ScrubState& state = sStates[&scrub.actor];
    if (state.guarded) {
        SetGuarded(scrub, state, false);
        DeflectFromFlower(scrub);
    }
}

// Popping up while she aims at it, it drops back down, unless it's been held down too long or is mid-volley.
static void DuckFromAim(EnDekunuts& scrub, ScrubState& state, const Player& player) {
    const bool throwing = scrub.actionFunc == EnDekunuts_ThrowNut;
    if (throwing && !state.wasThrowing) {
        scrub.animFlagAndTimer = std::max<s16>(scrub.animFlagAndTimer, VOLLEY_SHOTS);
    }
    if ((!throwing && state.wasThrowing) ||
        ((scrub.actionFunc != EnDekunuts_Wait) && (scrub.actionFunc != EnDekunuts_Stand) && !throwing)) {
        state.committed = false;
    }
    state.wasThrowing = throwing;
    if (state.committed || throwing || !IsAimedAt(scrub.actor, player)) {
        return;
    }
    if (scrub.actionFunc == EnDekunuts_Wait) {
        if (scrub.skelAnime.playSpeed < RISING_PLAY_SPEED) {
            return;
        }
        if (scrub.skelAnime.curFrame >= 1.0f) {
            EnDekunuts_SetupBurrow(&scrub);
        } else if (state.heldFrames < MAX_HELD_FRAMES) {
            state.heldFrames++;
            scrub.skelAnime.playSpeed = 0.0f;
        } else {
            state.heldFrames = 0;
            state.committed = true;
        }
    } else if ((scrub.actionFunc == EnDekunuts_Stand) || (scrub.actionFunc == EnDekunuts_LookAround)) {
        EnDekunuts_SetupBurrow(&scrub);
    }
}

static void UpdateScrub(void* actorPtr) {
    EnDekunuts& scrub = *static_cast<EnDekunuts*>(actorPtr);
    if (!IsMadScrub(scrub)) {
        return;
    }
    ScrubState& state = sStates[&scrub.actor];
    Player& player = *GET_PLAYER(gPlayState);
    if (!Player_InBlockingCsMode(gPlayState, &player)) {
        DuckFromAim(scrub, state, player);
    }
    if (IsHidden(scrub)) {
        SetGuarded(scrub, state, true);
        scrub.collider.dim.height = std::max<s16>(scrub.collider.dim.height, HIDDEN_HEIGHT);
        CollisionCheck_SetAC(gPlayState, &gPlayState->colChkCtx, &scrub.collider.base);
    }
}

static void RestoreAllFlowers() {
    for (auto& [actor, state] : sStates) {
        SetGuarded(*reinterpret_cast<EnDekunuts*>(const_cast<Actor*>(actor)), state, false);
    }
    sStates.clear();
}

static void RegisterSamusScrub() {
    const bool active = IsActive();
    // Hidden scrubs still in the scene stop catching shots when this turns off.
    RestoreAllFlowers();
    COND_ID_HOOK(ShouldActorUpdate, ACTOR_EN_DEKUNUTS, active, BeforeScrubUpdate);
    COND_ID_HOOK(OnActorUpdate, ACTOR_EN_DEKUNUTS, active, UpdateScrub);
    COND_ID_HOOK(OnActorDestroy, ACTOR_EN_DEKUNUTS, active,
                 [](void* actor) { sStates.erase(static_cast<const Actor*>(actor)); });
    COND_HOOK(OnSceneInit, active, [](int16_t) { sStates.clear(); });
}

static RegisterShipInitFunc initFunc(RegisterSamusScrub,
                                     { CVAR_PLAYABLE_SAMUS_NAME, CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_NAME });

// Vanilla sends a reflected nut off the way the shield faces; hers goes straight back along the path it came in on.
static struct {
    const Actor* nut = nullptr;
    Vec3f pos;
    s16 yaw;
    f32 riseSpeed;
    bool hostile;
} sIncomingNut;

static void BeforeNutUpdate(void* actorPtr, [[maybe_unused]] bool* result) {
    const EnNutsball& nut = *static_cast<EnNutsball*>(actorPtr);
    sIncomingNut = { &nut.actor, nut.actor.world.pos, nut.actor.world.rot.y, nut.actor.velocity.y,
                     (nut.collider.base.atFlags & AT_TYPE_ENEMY) != 0 };
}

static void SendNutBack(void* actorPtr) {
    EnNutsball& nut = *static_cast<EnNutsball*>(actorPtr);
    Actor& actor = nut.actor;
    if ((sIncomingNut.nut != &actor) || !sIncomingNut.hostile || !(nut.collider.base.atFlags & AT_TYPE_PLAYER)) {
        return;
    }
    sIncomingNut.nut = nullptr;
    actor.world.rot.y = static_cast<s16>(sIncomingNut.yaw + 0x8000);
    actor.gravity = 0.0f;
    actor.velocity = { Math_SinS(actor.world.rot.y) * actor.speedXZ, -sIncomingNut.riseSpeed,
                       Math_CosS(actor.world.rot.y) * actor.speedXZ };
    actor.world.pos = { sIncomingNut.pos.x + actor.velocity.x, sIncomingNut.pos.y + actor.velocity.y,
                        sIncomingNut.pos.z + actor.velocity.z };
    Collider_UpdateCylinder(&actor, &nut.collider);
}

static void RegisterNutReflection() {
    const bool active = CVAR_PLAYABLE_SAMUS_VALUE;
    COND_ID_HOOK(ShouldActorUpdate, ACTOR_EN_NUTSBALL, active, BeforeNutUpdate);
    COND_ID_HOOK(OnActorUpdate, ACTOR_EN_NUTSBALL, active, SendNutBack);
}

static RegisterShipInitFunc nutReflectionInit(RegisterNutReflection, { CVAR_PLAYABLE_SAMUS_NAME });
