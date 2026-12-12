#include <algorithm>
#include <array>
#include <cmath>
#include <unordered_map>

#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusBeam.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusMissiles.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusPickup.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ShipInit.hpp"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "overlays/actors/ovl_En_Rr/z_en_rr.h"
extern PlayState* gPlayState;
void EnRr_SetupReach(EnRr* likeLike);
void EnRr_Approach(EnRr* likeLike, PlayState* play);
void EnRr_Reach(EnRr* likeLike, PlayState* play);
}

// Its reach state with the body stretched out toward her, and its mouth segment, from z_en_rr.c.
static constexpr u8 REACH_STOP = 2;
static constexpr size_t MOUTH_SEGMENT = 4;
static constexpr size_t SEGMENT_COUNT = 5;

// Every reach becomes an inhale: stretched toward her, it holds its mouth open and pulls her in. It reaches from 250
// instead of vanilla's 160, when it can see her, and not right after spitting her out.
static constexpr f32 INHALE_RANGE = 250.0f;
static constexpr f32 INHALE_MAX_HEIGHT = 100.0f;
static constexpr s16 INHALE_FRAMES = 75;
static constexpr s16 HOLD_REACH_TIMER = 2;
static constexpr f32 INHALE_MOUTH_SCALE = 1.4f;
static constexpr f32 INHALE_PULSE_SPEED = 5000.0f;
static constexpr f32 EYE_HEIGHT = 30.0f;
// Pushed like the Shadow Temple fans push, harder near it; her run still outpaces it.
static constexpr f32 PULL_SPEED_FAR = 1.5f;
static constexpr f32 PULL_SPEED_NEAR = 3.5f;
static constexpr f32 PULL_STOP_DISTANCE = 10.0f;
// Plain Power Beam shots are swallowed and bloat it, except while it inhales, when they hurt.
static constexpr f32 BLOAT_PER_SHOT = 0.15f;
static constexpr f32 MAX_BLOAT = 0.6f;
static constexpr f32 BLOAT_DECAY = 0.008f;
static constexpr std::array<f32, SEGMENT_COUNT> BLOAT_PROFILE = { 0.6f, 1.0f, 1.0f, 0.8f, 0.5f };
// Spitting her out, it keeps 10, 15 or 20 of her missiles, and drops them as missile pickups (5 each) when it dies.
static constexpr u8 STEAL_MIN = 10;
static constexpr u8 STEAL_STEP = 5;
static constexpr s32 STEAL_STEPS = 3;
static constexpr s32 MISSILES_PER_PICKUP = 5;
static constexpr f32 DROP_RADIUS = 30.0f;
static constexpr f32 DROP_HEIGHT = 25.0f;
// Faint white wisps stream into its mouth while it inhales, from around her and the space between. Only two Like
// Likes show them at once, so the 25 shared trail effects stay free for her own.
static constexpr size_t WISP_COUNT = 4;
static constexpr s32 MAX_WISPY_LIKE_LIKES = 2;
static constexpr f32 WISP_BEYOND = 40.0f;
static constexpr f32 WISP_MIN_START = 80.0f;
static constexpr f32 WISP_NEAREST = 0.35f;
static constexpr f32 WISP_SPREAD = 160.0f;
static constexpr f32 WISP_MIN_HEIGHT = 5.0f;
static constexpr f32 WISP_HEIGHT_RANGE = 60.0f;
static constexpr f32 WISP_START_SPEED = 3.0f;
static constexpr f32 WISP_ACCEL = 0.7f;
static constexpr f32 WISP_MAX_SPEED = 14.0f;
static constexpr f32 WISP_ARRIVE_DISTANCE = 12.0f;
static constexpr f32 WISP_WIDTH = 4.0f;
static constexpr f32 WISP_RESPAWN_FRAMES = 8.0f;
static constexpr s16 WISP_FADE_FRAMES = 12;
static EffectBlureInit2 sWispInit = {
    0, 8, 0, { 255, 255, 255, 110 }, { 255, 255, 255, 0 },  { 255, 255, 255, 0 }, { 255, 255, 255, 0 }, 8,
    0, 2, 0, { 255, 255, 255, 255 }, { 255, 255, 255, 64 }, TRAIL_TYPE_REST,
};

namespace {

struct Wisp {
    s32 ribbon = TOTAL_EFFECT_COUNT;
    Vec3f pos{};
    f32 speed = 0.0f;
    s16 delay = 0;
    bool flying = false;
};

struct LikeLikeState {
    bool reachSeen = false;
    s16 inhaleTimer = 0;
    bool mouthOpen = false;
    bool hadPlayer = false;
    s32 stolenMissiles = 0;
    f32 bloat = 0.0f;
    std::array<Wisp, WISP_COUNT> wisps{};
    bool hasWisps = false;
    s16 wispFade = 0;
};

} // namespace

static std::unordered_map<const Actor*, LikeLikeState> sStates;
static u32 sPullFrame = 0;
static f32 sPullX = 0.0f;
static f32 sPullZ = 0.0f;

[[nodiscard]] static bool IsActive() {
    return CVAR_PLAYABLE_SAMUS_VALUE && CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_VALUE;
}

[[nodiscard]] static bool IsSamus(const Player& player) {
    return PlayableSamus_UsesSamusSkeleton(player.skelAnime);
}

[[nodiscard]] static bool CanBePulled(const EnRr& likeLike, const Player& player) {
    return IsSamus(player) && (likeLike.actor.xzDistToPlayer < INHALE_RANGE) &&
           (fabsf(likeLike.actor.yDistToPlayer) < INHALE_MAX_HEIGHT) && !(player.stateFlags1 & PLAYER_STATE1_DEAD) &&
           !(player.stateFlags2 & PLAYER_STATE2_GRABBED_BY_ENEMY) &&
           !Player_InBlockingCsMode(gPlayState, const_cast<Player*>(&player));
}

[[nodiscard]] static bool CanSee(const Actor& likeLike, const Player& player) {
    Vec3f from = likeLike.world.pos;
    Vec3f to = player.actor.world.pos;
    from.y += EYE_HEIGHT;
    to.y += EYE_HEIGHT;
    Vec3f hitPos;
    CollisionPoly* poly;
    return !BgCheck_AnyLineTest1(&gPlayState->colCtx, &from, &to, &hitPos, &poly, true);
}

[[nodiscard]] static bool CanStartInhale(const EnRr& likeLike, const Player& player) {
    return (likeLike.ocTimer == 0) && CanBePulled(likeLike, player) && CanSee(likeLike.actor, player);
}

// Several inhaling at once pull her the sum of their pulls.
static void Pull(const EnRr& likeLike, Player& player) {
    if (!CanBePulled(likeLike, player)) {
        return;
    }
    const f32 dx = likeLike.mouthPos.x - player.actor.world.pos.x;
    const f32 dz = likeLike.mouthPos.z - player.actor.world.pos.z;
    const f32 distance = sqrtf(SQ(dx) + SQ(dz));
    if (distance < PULL_STOP_DISTANCE) {
        return;
    }
    const f32 closeness = std::clamp(1.0f - likeLike.actor.xzDistToPlayer / INHALE_RANGE, 0.0f, 1.0f);
    const f32 speed = PULL_SPEED_FAR + (PULL_SPEED_NEAR - PULL_SPEED_FAR) * closeness;
    if (gPlayState->gameplayFrames != sPullFrame) {
        sPullFrame = gPlayState->gameplayFrames;
        sPullX = 0.0f;
        sPullZ = 0.0f;
    }
    sPullX += dx / distance * speed;
    sPullZ += dz / distance * speed;
    player.pushedSpeed = sqrtf(SQ(sPullX) + SQ(sPullZ));
    player.pushedYaw = Math_Atan2S(sPullZ, sPullX);
}

// Returns whether it's inhaling this frame.
[[nodiscard]] static bool UpdateInhale(EnRr& likeLike, LikeLikeState& state, Player& player) {
    if ((likeLike.actionFunc == EnRr_Approach) && (likeLike.actionTimer == 0) && CanStartInhale(likeLike, player)) {
        EnRr_SetupReach(&likeLike);
    }
    if (likeLike.actionFunc != EnRr_Reach) {
        state.reachSeen = false;
        state.inhaleTimer = 0;
        return false;
    }
    if (!state.reachSeen) {
        state.reachSeen = true;
        state.inhaleTimer = CanStartInhale(likeLike, player) ? INHALE_FRAMES : 0;
    }
    if ((likeLike.reachState != REACH_STOP) || (state.inhaleTimer == 0) ||
        Player_InBlockingCsMode(gPlayState, &player)) {
        return false;
    }
    likeLike.actionTimer = HOLD_REACH_TIMER;
    likeLike.bodySegs[MOUTH_SEGMENT].scaleTarget.x = likeLike.bodySegs[MOUTH_SEGMENT].scaleTarget.z =
        INHALE_MOUTH_SCALE;
    likeLike.segPhaseVelTarget = INHALE_PULSE_SPEED;
    state.inhaleTimer--;
    Actor_PlaySfx_Flagged(&likeLike.actor, NA_SE_EV_WIND_TRAP - SFX_FLAG);
    Pull(likeLike, player);
    return true;
}

// Its mouth is hard and turns shots aside, except while it inhales.
static void SetMouthOpen(EnRr& likeLike, LikeLikeState& state, bool open) {
    if (state.mouthOpen == open) {
        return;
    }
    state.mouthOpen = open;
    if (open) {
        likeLike.collider2.base.acFlags &= ~AC_HARD;
    } else {
        likeLike.collider2.base.acFlags |= AC_HARD;
    }
}

// A hit in its open mouth is handled as a hit on its body, which vanilla takes damage from.
static void TakeMouthHit(EnRr& likeLike) {
    ColliderCylinder& mouth = likeLike.collider2;
    ColliderCylinder& body = likeLike.collider1;
    if (!(mouth.base.acFlags & AC_HIT) || (mouth.base.acFlags & AC_HARD)) {
        return;
    }
    mouth.base.acFlags &= ~AC_HIT;
    if (body.base.acFlags & AC_HIT) {
        // Both took the same shot's damage.
        if (body.info.acHitInfo == mouth.info.acHitInfo) {
            likeLike.actor.colChkInfo.damage = static_cast<u8>((likeLike.actor.colChkInfo.damage + 1) / 2);
        }
        return;
    }
    body.base.acFlags |= AC_HIT;
    body.info.bumperFlags |= BUMP_HIT;
    body.info.acHit = mouth.info.acHit;
    body.info.acHitInfo = mouth.info.acHitInfo;
    body.info.bumper.hitPos = mouth.info.bumper.hitPos;
}

[[nodiscard]] static bool IsPowerBeamShot(const ColliderInfo& info) {
    const Collider* attacker = info.acHit;
    return (attacker != nullptr) && (attacker->actor != nullptr) && (attacker->actor->id == SamusBeam_GetActorId()) &&
           (attacker->actor->params == SAMUS_SHOT_POWER_BEAM);
}

static void SwallowShot(EnRr& likeLike, LikeLikeState& state) {
    ColliderCylinder& body = likeLike.collider1;
    if (!(body.base.acFlags & AC_HIT) || !IsPowerBeamShot(body.info)) {
        return;
    }
    body.base.acFlags &= ~AC_HIT;
    body.info.bumperFlags &= ~BUMP_HIT;
    likeLike.actor.colChkInfo.damage = 0;
    likeLike.actor.colChkInfo.damageEffect = 0;
    state.bloat = std::min(state.bloat + BLOAT_PER_SHOT, MAX_BLOAT);
    Audio_PlayActorSound2(&likeLike.actor, NA_SE_EN_LIKE_EAT);
}

// Runs after this frame's collision check, before its update reads the hits.
static void BeforeLikeLikeUpdate(void* actorPtr, bool* result) {
    EnRr& likeLike = *static_cast<EnRr*>(actorPtr);
    if (!*result || likeLike.isDead) {
        return;
    }
    LikeLikeState& state = sStates[&likeLike.actor];
    if (state.mouthOpen) {
        TakeMouthHit(likeLike);
    } else {
        SwallowShot(likeLike, state);
    }
}

static void ApplyBloat(EnRr& likeLike, LikeLikeState& state) {
    if (state.bloat <= 0.0f) {
        return;
    }
    for (size_t i = 0; i < SEGMENT_COUNT; i++) {
        EnRrBodySegment& segment = likeLike.bodySegs[i];
        segment.scaleMod.x += state.bloat * BLOAT_PROFILE[i];
        segment.scaleMod.z = segment.scaleMod.x;
    }
    state.bloat = std::max(state.bloat - BLOAT_DECAY, 0.0f);
}

static void StealMissiles(EnRr& likeLike, LikeLikeState& state, const Player& player) {
    if (!IsSamus(player)) {
        return;
    }
    const s32 step = std::min(static_cast<s32>(Rand_ZeroOne() * STEAL_STEPS), STEAL_STEPS - 1);
    const u8 taken = std::min<u8>(STEAL_MIN + STEAL_STEP * step, SamusMissiles_GetCount());
    if ((taken == 0) || !SamusMissiles_Consume(taken)) {
        return;
    }
    state.stolenMissiles += taken;
    Audio_PlayActorSound2(&likeLike.actor, NA_SE_EN_LIKE_EAT);
}

static void DropStolenMissiles(EnRr& likeLike, LikeLikeState& state) {
    const s32 pickups = (state.stolenMissiles + MISSILES_PER_PICKUP - 1) / MISSILES_PER_PICKUP;
    state.stolenMissiles = 0;
    const Actor& actor = likeLike.actor;
    const f32 floorY = (actor.floorHeight > BGCHECK_Y_MIN) ? actor.floorHeight : actor.world.pos.y;
    const s16 firstAngle = static_cast<s16>(Rand_CenteredFloat(65536.0f));
    for (s32 i = 0; i < pickups; i++) {
        const s16 angle = static_cast<s16>(firstAngle + (i * 0x10000 / pickups));
        Actor_Spawn(&gPlayState->actorCtx, gPlayState, SamusPickup_GetActorId(),
                    actor.world.pos.x + Math_SinS(angle) * DROP_RADIUS, floorY + DROP_HEIGHT,
                    actor.world.pos.z + Math_CosS(angle) * DROP_RADIUS, 0, 0, 0, SAMUS_PICKUP_MISSILE);
    }
}

[[nodiscard]] static s32 CountWispyLikeLikes() {
    return static_cast<s32>(
        std::count_if(sStates.begin(), sStates.end(), [](const auto& entry) { return entry.second.hasWisps; }));
}

static void StartWisps(LikeLikeState& state) {
    if (state.hasWisps || (CountWispyLikeLikes() >= MAX_WISPY_LIKE_LIKES)) {
        return;
    }
    for (Wisp& wisp : state.wisps) {
        Effect_Add(gPlayState, &wisp.ribbon, EFFECT_BLURE2, 0, 0, &sWispInit);
        wisp.flying = false;
        wisp.delay = static_cast<s16>(Rand_ZeroOne() * WISP_RESPAWN_FRAMES);
    }
    state.hasWisps = true;
}

static void ReleaseWisps(LikeLikeState& state) {
    if (!state.hasWisps) {
        return;
    }
    for (Wisp& wisp : state.wisps) {
        Effect_Delete(gPlayState, wisp.ribbon);
        wisp.ribbon = TOTAL_EFFECT_COUNT;
    }
    state.hasWisps = false;
}

// Somewhere in a cone from its mouth out past her, wider farther out.
static void SpawnWisp(Wisp& wisp, const EnRr& likeLike, const Player& player) {
    const Vec3f& mouth = likeLike.mouthPos;
    f32 dx = player.actor.world.pos.x - mouth.x;
    f32 dz = player.actor.world.pos.z - mouth.z;
    const f32 distance = sqrtf(SQ(dx) + SQ(dz));
    if (distance > 1.0f) {
        dx /= distance;
        dz /= distance;
    } else {
        dx = Math_SinS(likeLike.actor.shape.rot.y);
        dz = Math_CosS(likeLike.actor.shape.rot.y);
    }
    const f32 reach = std::clamp(distance + WISP_BEYOND, WISP_MIN_START, INHALE_RANGE);
    const f32 along = reach * (WISP_NEAREST + (1.0f - WISP_NEAREST) * Rand_ZeroOne());
    const f32 side = Rand_CenteredFloat(WISP_SPREAD) * along / INHALE_RANGE;
    wisp.pos = { mouth.x + dx * along + dz * side,
                 player.actor.world.pos.y + WISP_MIN_HEIGHT + Rand_ZeroOne() * WISP_HEIGHT_RANGE,
                 mouth.z + dz * along - dx * side };
    wisp.speed = WISP_START_SPEED;
    wisp.flying = true;
}

static void UpdateWisps(const EnRr& likeLike, LikeLikeState& state, const Player& player, bool inhaling) {
    if (inhaling) {
        StartWisps(state);
        state.wispFade = WISP_FADE_FRAMES;
    }
    if (!state.hasWisps) {
        return;
    }
    if (!inhaling && (DECR(state.wispFade) == 0)) {
        ReleaseWisps(state);
        return;
    }
    const Vec3f& mouth = likeLike.mouthPos;
    for (Wisp& wisp : state.wisps) {
        auto* trail = static_cast<EffectBlure*>(Effect_GetByIndex(wisp.ribbon));
        if (trail == nullptr) {
            continue;
        }
        if (!wisp.flying) {
            if (!inhaling || (DECR(wisp.delay) != 0)) {
                continue;
            }
            SpawnWisp(wisp, likeLike, player);
        }
        const Vec3f toMouth = { mouth.x - wisp.pos.x, mouth.y - wisp.pos.y, mouth.z - wisp.pos.z };
        const f32 distance = sqrtf(SQ(toMouth.x) + SQ(toMouth.y) + SQ(toMouth.z));
        if (distance <= wisp.speed + WISP_ARRIVE_DISTANCE) {
            EffectBlure_AddSpace(trail);
            wisp.flying = false;
            wisp.delay = static_cast<s16>(Rand_ZeroOne() * WISP_RESPAWN_FRAMES);
            continue;
        }
        wisp.pos.x += toMouth.x / distance * wisp.speed;
        wisp.pos.y += toMouth.y / distance * wisp.speed;
        wisp.pos.z += toMouth.z / distance * wisp.speed;
        wisp.speed = std::min(wisp.speed + WISP_ACCEL, WISP_MAX_SPEED);
        Vec3f p1 = wisp.pos;
        Vec3f p2 = { wisp.pos.x, wisp.pos.y + WISP_WIDTH, wisp.pos.z };
        EffectBlure_AddVertex(trail, &p1, &p2);
    }
}

static void UpdateLikeLike(void* actorPtr) {
    EnRr& likeLike = *static_cast<EnRr*>(actorPtr);
    LikeLikeState& state = sStates[&likeLike.actor];
    Player& player = *GET_PLAYER(gPlayState);
    if (likeLike.isDead) {
        if (likeLike.actor.update == nullptr) {
            DropStolenMissiles(likeLike, state);
        }
        SetMouthOpen(likeLike, state, false);
        UpdateWisps(likeLike, state, player, false);
        return;
    }
    // Vanilla eats a shield or tunic as it spits Link out; it takes her missiles instead.
    if (state.hadPlayer && !likeLike.hasPlayer) {
        StealMissiles(likeLike, state, player);
    }
    state.hadPlayer = likeLike.hasPlayer;
    const bool inhaling = UpdateInhale(likeLike, state, player);
    SetMouthOpen(likeLike, state, inhaling);
    UpdateWisps(likeLike, state, player, inhaling);
    ApplyBloat(likeLike, state);
}

static void RestoreAll() {
    for (auto& [actor, state] : sStates) {
        ReleaseWisps(state);
        SetMouthOpen(*reinterpret_cast<EnRr*>(const_cast<Actor*>(actor)), state, false);
    }
    sStates.clear();
}

static void RegisterSamusLikeLike() {
    const bool active = IsActive();
    // Like Likes still in the scene get their hard mouths back when this turns off.
    RestoreAll();
    COND_ID_HOOK(ShouldActorUpdate, ACTOR_EN_RR, active, BeforeLikeLikeUpdate);
    COND_ID_HOOK(OnActorUpdate, ACTOR_EN_RR, active, UpdateLikeLike);
    COND_ID_HOOK(OnActorDestroy, ACTOR_EN_RR, active, [](void* actor) {
        auto it = sStates.find(static_cast<const Actor*>(actor));
        if (it != sStates.end()) {
            ReleaseWisps(it->second);
            sStates.erase(it);
        }
    });
    COND_HOOK(OnSceneInit, active, [](int16_t) { sStates.clear(); });
}

static RegisterShipInitFunc initFunc(RegisterSamusLikeLike,
                                     { CVAR_PLAYABLE_SAMUS_NAME, CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_NAME });
