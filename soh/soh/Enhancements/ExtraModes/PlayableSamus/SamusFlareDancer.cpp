#include <algorithm>
#include <array>
#include <unordered_map>

#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusBeam.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ShipInit.hpp"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
// Their headers name a parameter `this`, which C++ reserves.
#define this thisx
#include "overlays/actors/ovl_En_Fd/z_en_fd.h"
#include "overlays/actors/ovl_En_Fd_Fire/z_en_fd_fire.h"
#include "overlays/actors/ovl_En_Fw/z_en_fw.h"
#undef this
extern PlayState* gPlayState;
void EnFd_Run(EnFd* dancer, PlayState* play);
void EnFd_Reappear(EnFd* dancer, PlayState* play);
void EnFd_WaitForCore(EnFd* dancer, PlayState* play);
void EnFw_Run(EnFw* core, PlayState* play);
void func_80A0E70C(EnFdFire* fire, PlayState* play);
void EnFdFire_Disappear(EnFdFire* fire, PlayState* play);
}

// Both dash 1.5x as fast: vanilla moves them, then they step half as far again.
static constexpr f32 EXTRA_STEP_FRACTION = 0.5f;
static constexpr f32 RUN_ANIM_SPEED = 1.5f;
static constexpr f32 WALL_CHECK_HEIGHT = 20.0f;
static constexpr f32 MAX_STEP_DROP = 40.0f;
static constexpr std::array<f32, 3> KICK_FRAMES = { 6.0f, 13.0f, 28.0f };
// Its core waits 200-300 frames instead of 300-450 before it goes back to re-ignite.
static constexpr f32 CORE_RETURN_TIME_SCALE = 2.0f / 3.0f;
// Its thrown flames fly out at 7.5 instead of 5, so they reach 1.5x as far (about 300) before they land.
static constexpr f32 VANILLA_FLAME_SPEED = 5.0f;
static constexpr f32 FLAME_SPEED = 7.5f;
// Beams are Master Sword slashes, which its flaming body ignores; it takes them here and decides what each does.
static constexpr u32 BEAM_DMG_FLAG = DMG_SLASH_MASTER;
// Uncharged Power or Light Beam hits in a row, each no more than DOUSE_RESET_FRAMES apart, put its flames out.
static constexpr u8 DOUSE_HITS = 4;
static constexpr u32 DOUSE_RESET_FRAMES = 60;
static constexpr f32 FULL_FLAME_ALPHA = 255.0f;
static constexpr f32 DOUSE_DIM_PER_HIT = 45.0f;
static constexpr f32 FLAME_RECOVER_STEP = 6.0f;
// Samus's shot colliders' half heights (SamusBeam.cpp), used as their reach when passing through a floor flame.
static constexpr f32 ICE_SHOT_RADIUS = 10.0f;
static constexpr f32 CHARGED_ICE_SHOT_RADIUS = 25.0f;
static constexpr s32 ICE_SHARDS = 8;
static constexpr f32 SHARD_SPREAD = 40.0f;

enum class BeamHit : u8 { None, Douse, Fire, Expose };

struct DancerState {
    u8 douseHits = 0;
    u32 lastDouseFrame = 0;
    bool coreWasActive = false;
    bool iceHit = false;
    bool wasRunning = false;
    f32 prevFrame = 0.0f;
};

static std::unordered_map<const Actor*, DancerState> sDancers;
static std::unordered_map<const Actor*, bool> sCoresShortened;

[[nodiscard]] static bool IsActive() {
    return CVAR_PLAYABLE_SAMUS_VALUE && CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_VALUE;
}

[[nodiscard]] static bool IsIceShot(const Actor& shot) {
    return (shot.params == SAMUS_SHOT_ICE_BEAM) || (shot.params == SAMUS_SHOT_CHARGED_ICE_BEAM);
}

[[nodiscard]] static BeamHit ClassifyShot(const Actor& shot) {
    switch (shot.params) {
        case SAMUS_SHOT_POWER_BEAM:
        case SAMUS_SHOT_LIGHT_BEAM:
            return BeamHit::Douse;
        case SAMUS_SHOT_FIRE_BEAM:
        case SAMUS_SHOT_CHARGED_FIRE_BEAM:
            return BeamHit::Fire;
        case SAMUS_SHOT_CHARGED_BEAM:
        case SAMUS_SHOT_ICE_BEAM:
        case SAMUS_SHOT_CHARGED_ICE_BEAM:
            return BeamHit::Expose;
        default:
            return BeamHit::None;
    }
}

// Steps it further along its heading, unless a wall is in the way or the floor drops away.
static void StepForward(Actor& actor, f32 distance) {
    if (distance <= 0.0f) {
        return;
    }
    const Vec3f& pos = actor.world.pos;
    const f32 dx = Math_SinS(actor.world.rot.y) * distance;
    const f32 dz = Math_CosS(actor.world.rot.y) * distance;
    Vec3f from = { pos.x, pos.y + WALL_CHECK_HEIGHT, pos.z };
    Vec3f to = { pos.x + dx, from.y, pos.z + dz };
    Vec3f hit;
    CollisionPoly* poly;
    s32 bgId;
    if (BgCheck_EntityLineTest1(&gPlayState->colCtx, &from, &to, &hit, &poly, true, false, false, true, &bgId)) {
        return;
    }
    const f32 floorY = BgCheck_EntityRaycastFloor4(&gPlayState->colCtx, &poly, &bgId, &actor, &to);
    if ((floorY == BGCHECK_Y_MIN) || ((pos.y - floorY) > MAX_STEP_DROP)) {
        return;
    }
    actor.world.pos.x += dx;
    actor.world.pos.z += dz;
}

static void PutOutFlame(EnFdFire& flame, bool playSound) {
    flame.actionFunc = EnFdFire_Disappear;
    if (playSound) {
        Audio_PlayActorSound2(&flame.actor, NA_SE_EN_EXTINCT);
    }
}

static void PutOutFloorFlames(const EnFd& dancer) {
    for (Actor* actor = gPlayState->actorCtx.actorLists[ACTORCAT_ENEMY].head; actor != nullptr; actor = actor->next) {
        EnFdFire& flame = *reinterpret_cast<EnFdFire*>(actor);
        if ((actor->id == ACTOR_EN_FD_FIRE) && (actor->parent == &dancer.actor) &&
            (flame.actionFunc != EnFdFire_Disappear)) {
            PutOutFlame(flame, false);
        }
    }
}

static void SpawnIceShards(Actor& actor) {
    const f32 height = std::max(actor.focus.pos.y - actor.world.pos.y, 10.0f);
    for (s32 i = 0; i < ICE_SHARDS; i++) {
        Vec3f pos = { actor.focus.pos.x + Rand_CenteredFloat(SHARD_SPREAD),
                      actor.world.pos.y + Rand_ZeroOne() * height * 1.2f,
                      actor.focus.pos.z + Rand_CenteredFloat(SHARD_SPREAD) };
        EffectSsEnIce_SpawnFlyingVec3f(gPlayState, &actor, &pos, 150, 150, 150, 250, 235, 245, 255,
                                       1.2f + Rand_ZeroOne() * 0.6f);
    }
}

static void SetBeamFlag(EnFd& dancer, bool accept) {
    for (s32 i = 0; i < dancer.collider.count; i++) {
        u32& flags = dancer.collider.elements[i].info.bumper.dmgFlags;
        flags = accept ? (flags | BEAM_DMG_FLAG) : (flags & ~BEAM_DMG_FLAG);
    }
}

static void DropHits(EnFd& dancer) {
    dancer.collider.base.acFlags &= ~AC_HIT;
    for (s32 i = 0; i < dancer.collider.count; i++) {
        dancer.collider.elements[i].info.bumperFlags &= ~BUMP_HIT;
    }
}

// Sorts this frame's hits on its flaming body. Anything vanilla takes, a charged Power Beam shot or an Ice Beam shot
// knocks its flames off as the hookshot does; Fire Beam shots feed them; Power and Light Beam shots wear them down.
static void SortHits(EnFd& dancer, DancerState& state) {
    const s16 beamId = SamusBeam_GetActorId();
    bool expose = false;
    bool ice = false;
    bool fire = false;
    std::array<const Actor*, 4> dousers{};
    size_t douseCount = 0;
    for (s32 i = 0; i < dancer.collider.count; i++) {
        const ColliderInfo& info = dancer.collider.elements[i].info;
        if (!(info.bumperFlags & BUMP_HIT) || (info.acHitInfo == nullptr)) {
            continue;
        }
        if (info.acHitInfo->toucher.dmgFlags & (info.bumper.dmgFlags & ~BEAM_DMG_FLAG)) {
            expose = true;
            continue;
        }
        const Actor* attacker = (info.acHit != nullptr) ? info.acHit->actor : nullptr;
        if ((attacker == nullptr) || (attacker->id != beamId)) {
            continue;
        }
        switch (ClassifyShot(*attacker)) {
            case BeamHit::Expose:
                expose = true;
                ice = ice || IsIceShot(*attacker);
                break;
            case BeamHit::Fire:
                fire = true;
                break;
            case BeamHit::Douse:
                if ((douseCount < dousers.size()) && (std::find(dousers.begin(), dousers.begin() + douseCount,
                                                                attacker) == dousers.begin() + douseCount)) {
                    dousers[douseCount++] = attacker;
                }
                break;
            case BeamHit::None:
                break;
        }
    }
    if (expose) {
        state.iceHit = ice;
        state.douseHits = 0;
        return;
    }
    const u32 frame = gPlayState->gameplayFrames;
    if (douseCount > 0) {
        if ((frame - state.lastDouseFrame) > DOUSE_RESET_FRAMES) {
            state.douseHits = 0;
        }
        state.lastDouseFrame = frame;
        state.douseHits = static_cast<u8>(std::min<size_t>(state.douseHits + douseCount, DOUSE_HITS));
        if (state.douseHits >= DOUSE_HITS) {
            state.douseHits = 0;
            return;
        }
        dancer.fadeAlpha = std::min(dancer.fadeAlpha, FULL_FLAME_ALPHA - state.douseHits * DOUSE_DIM_PER_HIT);
        Audio_PlayActorSound2(&dancer.actor, NA_SE_EN_EXTINCT);
    } else if (fire) {
        state.douseHits = 0;
        dancer.fadeAlpha = FULL_FLAME_ALPHA;
        Audio_PlayActorSound2(&dancer.actor, NA_SE_EN_FLAME_LAUGH);
    }
    DropHits(dancer);
}

static void BeforeDancerUpdate(void* actorPtr, bool* result) {
    if (!*result) {
        return;
    }
    EnFd& dancer = *static_cast<EnFd*>(actorPtr);
    DancerState& state = sDancers[&dancer.actor];
    SetBeamFlag(dancer, true);
    state.coreWasActive = dancer.coreActive;
    state.iceHit = false;
    state.wasRunning = dancer.actionFunc == EnFd_Run;
    state.prevFrame = dancer.skelAnime.curFrame;
    if ((dancer.collider.base.acFlags & AC_HIT) && (dancer.invincibilityTimer == 0)) {
        SortHits(dancer, state);
    }
}

// Its flames dim with each hit that wears them down and flare back up once it's left alone.
static void UpdateFlameAlpha(EnFd& dancer, DancerState& state) {
    if ((dancer.invincibilityTimer != 0) || (dancer.actionFunc == EnFd_WaitForCore) ||
        (dancer.actionFunc == EnFd_Reappear)) {
        state.douseHits = 0;
        return;
    }
    if ((gPlayState->gameplayFrames - state.lastDouseFrame) > DOUSE_RESET_FRAMES) {
        state.douseHits = 0;
    }
    Math_StepToF(&dancer.fadeAlpha, FULL_FLAME_ALPHA - state.douseHits * DOUSE_DIM_PER_HIT, FLAME_RECOVER_STEP);
}

// Vanilla kicks on exact frames, which the faster run steps over.
static void PlayMissedKicks(EnFd& dancer, f32 prevFrame) {
    const f32 frame = dancer.skelAnime.curFrame;
    for (const f32 kick : KICK_FRAMES) {
        const bool crossed =
            (frame >= prevFrame) ? ((prevFrame < kick) && (kick < frame)) : ((prevFrame < kick) || (kick < frame));
        if (crossed) {
            Audio_PlayActorSound2(&dancer.actor, NA_SE_EN_FLAME_KICK);
        }
    }
}

static void AfterDancerUpdate(void* actorPtr) {
    auto entry = sDancers.find(static_cast<const Actor*>(actorPtr));
    if (entry == sDancers.end()) {
        return;
    }
    EnFd& dancer = *static_cast<EnFd*>(actorPtr);
    DancerState& state = entry->second;
    if (!state.coreWasActive && dancer.coreActive && state.iceHit) {
        PutOutFloorFlames(dancer);
        SpawnIceShards(dancer.actor);
        Audio_PlayActorSound2(&dancer.actor, NA_SE_EN_EXTINCT);
    }
    state.iceHit = false;
    state.coreWasActive = dancer.coreActive;
    UpdateFlameAlpha(dancer, state);
    if (dancer.actionFunc != EnFd_Run) {
        return;
    }
    if (dancer.invincibilityTimer == 0) {
        StepForward(dancer.actor, dancer.actor.speedXZ * EXTRA_STEP_FRACTION);
    }
    dancer.skelAnime.playSpeed = RUN_ANIM_SPEED;
    if (state.wasRunning) {
        PlayMissedKicks(dancer, state.prevFrame);
    }
}

static void AfterCoreUpdate(void* actorPtr) {
    EnFw& core = *static_cast<EnFw*>(actorPtr);
    Actor& actor = core.actor;
    if (core.actionFunc != EnFw_Run) {
        return;
    }
    bool& shortened = sCoresShortened[&actor];
    if (!shortened) {
        core.returnToParentTimer = static_cast<s16>(core.returnToParentTimer * CORE_RETURN_TIME_SCALE);
        shortened = true;
    }
    // Only its plain run: not while hooked, bursting, airborne, skidding or turning round.
    if (CHECK_FLAG_ALL(actor.flags, ACTOR_FLAG_HOOKSHOT_ATTACHED) || (core.explosionTimer != 0) ||
        !(actor.bgCheckFlags & BGCHECKFLAG_GROUND) || (actor.velocity.y > 0.0f) || (core.slideTimer != 0) ||
        core.turnAround) {
        return;
    }
    StepForward(actor, actor.speedXZ * EXTRA_STEP_FRACTION);
    core.skelAnime.playSpeed = RUN_ANIM_SPEED;
}

// An ice shot's last step passes through this flame's cylinder.
[[nodiscard]] static bool IceShotPassesThrough(const EnFdFire& flame, const Actor& shot) {
    const f32 reach = (shot.params == SAMUS_SHOT_CHARGED_ICE_BEAM) ? CHARGED_ICE_SHOT_RADIUS : ICE_SHOT_RADIUS;
    const Vec3f& center = flame.actor.world.pos;
    const Vec3f& a = shot.prevPos;
    const Vec3f& b = shot.world.pos;
    const f32 dx = b.x - a.x;
    const f32 dz = b.z - a.z;
    const f32 lengthSq = SQ(dx) + SQ(dz);
    f32 t = 0.0f;
    if (lengthSq > 0.0f) {
        t = std::clamp(((center.x - a.x) * dx + (center.z - a.z) * dz) / lengthSq, 0.0f, 1.0f);
    }
    const Vec3f closest = { a.x + dx * t, a.y + (b.y - a.y) * t, a.z + dz * t };
    const f32 radius = flame.collider.dim.radius + reach;
    return ((SQ(closest.x - center.x) + SQ(closest.z - center.z)) <= SQ(radius)) && (closest.y >= (center.y - reach)) &&
           (closest.y <= (center.y + flame.collider.dim.height + reach));
}

// Only a Flare Dancer's flames; the ones Poes throw are SamusPoe's.
static void AfterFlameUpdate(void* actorPtr) {
    EnFdFire& flame = *static_cast<EnFdFire*>(actorPtr);
    if ((flame.actionFunc == EnFdFire_Disappear) || (flame.actor.parent == nullptr) ||
        (flame.actor.parent->id != ACTOR_EN_FD)) {
        return;
    }
    if ((flame.actionFunc == func_80A0E70C) && (flame.actor.speedXZ == VANILLA_FLAME_SPEED)) {
        flame.actor.speedXZ = FLAME_SPEED;
    }
    const s16 beamId = SamusBeam_GetActorId();
    for (Actor* shot = gPlayState->actorCtx.actorLists[ACTORCAT_ITEMACTION].head; shot != nullptr; shot = shot->next) {
        if ((shot->id == beamId) && IsIceShot(*shot) && (shot->speedXZ > 0.0f) && IceShotPassesThrough(flame, *shot)) {
            PutOutFlame(flame, true);
            return;
        }
    }
}

// Turned off, a Flare Dancer goes back to ignoring beams, its flames at full strength.
static void RestoreAll() {
    for (auto& [actor, state] : sDancers) {
        EnFd& dancer = *reinterpret_cast<EnFd*>(const_cast<Actor*>(actor));
        SetBeamFlag(dancer, false);
        if ((dancer.invincibilityTimer == 0) && (dancer.fadeAlpha >= 0.9f)) {
            dancer.fadeAlpha = FULL_FLAME_ALPHA;
        }
    }
    sDancers.clear();
    sCoresShortened.clear();
}

static void RegisterSamusFlareDancer() {
    const bool active = IsActive();
    RestoreAll();
    COND_ID_HOOK(ShouldActorUpdate, ACTOR_EN_FD, active, BeforeDancerUpdate);
    COND_ID_HOOK(OnActorUpdate, ACTOR_EN_FD, active, AfterDancerUpdate);
    COND_ID_HOOK(OnActorUpdate, ACTOR_EN_FW, active, AfterCoreUpdate);
    COND_ID_HOOK(OnActorUpdate, ACTOR_EN_FD_FIRE, active, AfterFlameUpdate);
    COND_ID_HOOK(OnActorDestroy, ACTOR_EN_FD, active,
                 [](void* actor) { sDancers.erase(static_cast<const Actor*>(actor)); });
    COND_ID_HOOK(OnActorDestroy, ACTOR_EN_FW, active,
                 [](void* actor) { sCoresShortened.erase(static_cast<const Actor*>(actor)); });
    COND_HOOK(OnSceneInit, active, [](int16_t) {
        sDancers.clear();
        sCoresShortened.clear();
    });
}

static RegisterShipInitFunc initFunc(RegisterSamusFlareDancer,
                                     { CVAR_PLAYABLE_SAMUS_NAME, CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_NAME });
