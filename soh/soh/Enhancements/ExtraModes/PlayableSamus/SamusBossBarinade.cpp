#include <algorithm>
#include <array>
#include <cmath>
#include <unordered_map>

#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusLightningArc.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ShipInit.hpp"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "overlays/actors/ovl_Boss_Va/z_boss_va.h"
extern PlayState* gPlayState;
void BossVa_BodyPhase1(BossVa* barinade, PlayState* play);
void BossVa_BodyPhase2(BossVa* barinade, PlayState* play);
void BossVa_BodyPhase3(BossVa* barinade, PlayState* play);
void BossVa_BodyPhase4(BossVa* barinade, PlayState* play);
void BossVa_SupportAttached(BossVa* support, PlayState* play);
void BossVa_ZapperAttack(BossVa* zapper, PlayState* play);
void BossVa_ZapperEnraged(BossVa* zapper, PlayState* play);
void BossVa_BariPhase2Attack(BossVa* biri, PlayState* play);
void BossVa_BariPhase3Attack(BossVa* biri, PlayState* play);
void BossVa_Spark(PlayState* play, BossVa* barinade, s32 count, s16 scale, f32 xzSpread, f32 ySpread, u8 mode,
                  f32 range, u8 fixed);
void BossVa_SetSparkEnv(PlayState* play);
}

static constexpr s32 MAX_CHAIN_STRIKES = 3;

namespace {

struct ArcState {
    const Actor* body = nullptr;
    s16 cooldown = 0;
    s16 windUp = 0;
    bool locked = false;
    std::array<Vec3f, MAX_CHAIN_STRIKES> aims{};
    f32 markY = 0.0f;
    s32 strikes = 0;
    s32 struck = 0;
    s16 nextStrike = 0;
};

struct Dive {
    bool active = false;
    s16 frame = 0;
    Vec3f target{};
    Vec3f offset{};
    bool tetherOff = false;
};

struct ChaseState {
    bool inPhase4 = false;
    s32 round = 0;
    f32 previousSpeed = 0.0f;
};

} // namespace

// Its Biri circle it this much faster: while it spins with them spread out, and when they ring it, after its fall.
static constexpr f32 SPREAD_ORBIT_SCALE = 1.5f;
static constexpr f32 RING_ORBIT_SCALE = 1.3f;
// Its Biri ringing it rest while their timer's low bits are below this.
static constexpr s16 RING_REST_FRAMES = 128;
// Between its Biri's attacks (and while it chases her once they're gone), it arcs to her from range.
static constexpr f32 ARC_MIN_RANGE = 150.0f;
static constexpr f32 ARC_MAX_RANGE = 800.0f;
static constexpr f32 ARC_ORIGIN_RISE = 20.0f;
static constexpr s16 WIND_UP_FRAMES = 24;
// For the last frames of the wind-up the arc's aim is fixed where she'll be when it strikes, crackling there.
static constexpr s16 LOCK_FRAMES = 6;
static constexpr f32 ARC_MAX_LEAD = 100.0f;
static constexpr s16 ARC_COOLDOWN_FRAMES = 90;
static constexpr s16 ARC_COOLDOWN_RANDOM = 40;
// Half its arcs are a chain: two more strikes, 8 frames apart, stepping on along the way she's going.
static constexpr f32 CHAIN_CHANCE = 0.5f;
static constexpr s16 CHAIN_GAP_FRAMES = 8;
static constexpr f32 CHAIN_STEP = 80.0f;
static constexpr f32 MIN_MOVE_PER_FRAME = 1.0f;
// It waits this long once a lull begins, and this long to retry when she was out of reach.
static constexpr s16 LULL_DELAY_FRAMES = 20;
static constexpr s16 RETRY_FRAMES = 15;
// Surfaced enough, during its last phase, to arc and to chase.
static constexpr f32 SURFACED_Y_OFFSET = -100.0f;
// A heart, through the player's electrified hit (vanilla's body shock is half that).
static constexpr u8 ARC_DAMAGE = 16;
static constexpr s16 ARC_RADIUS = 30;
static constexpr s16 ARC_HALF_HEIGHT = 45;
static constexpr SamusLightningArcStyle ARC_STYLE = {
    .segmentLength = 40.0f,
    .jitter = 14.0f,
    .maxSegments = 16,
    .life = 8,
    .endSparks = 4,
    .endSparkScale = 15,
};
static constexpr s32 AIM_SPARKS = 2;
static constexpr s16 AIM_SPARK_SCALE = 14;
// BossVa's spark mode for sparks on its body.
static constexpr u8 SPARK_BODY = 5;

// Damage (vanilla: body 8, zapper beams and Biri 4).
static constexpr u8 BODY_DAMAGE = 16;
static constexpr u8 FINAL_ROUND_BODY_DAMAGE = 24;
static constexpr u8 ZAPPER_DAMAGE = 8;
static constexpr u8 BIRI_DAMAGE = 8;

// Its zappers fire 32 frames after locking on, so they aim where she'll be by then. Once a tentacle is cut, the middle
// zapper aims at her instead, so stopping is no escape, and all of them turn to aim twice as fast.
static constexpr f32 ZAPPER_LEAD_FRAMES = 32.0f;
static constexpr f32 ZAPPER_MAX_LEAD = 160.0f;
static constexpr s32 SUPPORT_COUNT = 3;

// Biri dives: now and then one flashes, leaves its orbit for her and swings back, its tether harmless meanwhile. The
// fewer are left, the sooner the next.
static constexpr s16 DIVE_BASE_FRAMES = 60;
static constexpr s16 DIVE_FRAMES_PER_BIRI = 12;
static constexpr s16 DIVE_FLASH_FRAMES = 12;
static constexpr s16 DIVE_OUT_FRAMES = 14;
static constexpr s16 DIVE_BACK_FRAMES = 20;
static constexpr f32 DIVE_LEAD_FRAMES = 7.0f;
static constexpr f32 DIVE_MAX_LEAD = 60.0f;
// Bits of a Biri's timer that count through its ring's rest and attack.
static constexpr s16 RING_TIMER_MASK = 0x1FF;

// The last phase: rolling after her, it steers toward her harder each round and rolls 1.3x as fast. Vanilla turns it
// away while she's recovering from a hit and back toward its home past 400, so it doesn't steer then.
static constexpr s16 STEER_STEP = 0x180;
static constexpr s16 STEER_STEP_PER_ROUND = 0x100;
static constexpr f32 CHASE_SPEED_SCALE = 1.3f;
static constexpr f32 HOME_LEASH = 400.0f;
static constexpr s32 FINAL_ROUND = 2;
// Its speed when a round ends and it backs off.
static constexpr f32 ROUND_END_SPEED = -9.0f;

static ArcState sArc;
static std::unordered_map<const Actor*, Dive> sDives;
static s16 sDiveCooldown = 0;
static ChaseState sChase;
// The arc's hitbox. It lives for the whole run, so no collision check is ever left holding a freed one.
static ColliderCylinder sArcCollider;

[[nodiscard]] static bool IsActive() {
    return CVAR_PLAYABLE_SAMUS_VALUE && CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_VALUE;
}

[[nodiscard]] static bool IsBiri(const Actor& actor) {
    return (actor.params >= BOSSVA_BARI_UPPER_1) && (actor.params <= BOSSVA_BARI_LOWER_5);
}

[[nodiscard]] static s16 ScaledStep(s16 step, f32 scale) {
    return static_cast<s16>(step * (scale - 1.0f));
}

// Called after a Biri's update, which already turned it once along its orbit.
static void HurryBiri(void* actorPtr) {
    BossVa& biri = *static_cast<BossVa*>(actorPtr);
    if (!IsBiri(biri.actor) || (biri.actor.parent == nullptr)) {
        return;
    }
    const BossVa& body = *reinterpret_cast<const BossVa*>(biri.actor.parent);
    if (biri.actionFunc == BossVa_BariPhase2Attack) {
        if (body.actor.colorFilterTimer != 0) {
            return;
        }
        // Its update already counted this frame; the spin direction came from the count before.
        const s16 step = ScaledStep(biri.unk_1AC, SPREAD_ORBIT_SCALE);
        biri.actor.world.rot.y += ((biri.timer2 - 1) & 0x400) ? -step : step;
        biri.actor.world.pos.x = Math_SinS(biri.actor.world.rot.y) * biri.unk_1A0 + body.unk_1D8.x;
        biri.actor.world.pos.z = Math_CosS(biri.actor.world.rot.y) * biri.unk_1A0 + body.unk_1D8.z;
    } else if (biri.actionFunc == BossVa_BariPhase3Attack) {
        biri.actor.world.rot.y += ScaledStep(biri.unk_1AC, RING_ORBIT_SCALE);
    }
}

// While its ring of Biri rests, none of them still lashing about.
[[nodiscard]] static bool RingRests() {
    bool found = false;
    for (Actor* actor = gPlayState->actorCtx.actorLists[ACTORCAT_BOSS].head; actor != nullptr; actor = actor->next) {
        if ((actor->id != ACTOR_BOSS_VA) || !IsBiri(*actor)) {
            continue;
        }
        const BossVa& biri = *reinterpret_cast<const BossVa*>(actor);
        if (biri.actionFunc != BossVa_BariPhase3Attack) {
            continue;
        }
        if ((biri.timer2 & 0x1FF) >= RING_REST_FRAMES) {
            return false;
        }
        found = true;
    }
    return found;
}

// The lulls it arcs in: its spread Biri resting, its ring resting, or chasing her alone once surfaced. Never while
// it's stunned, so the boomerang windows stay as they are.
[[nodiscard]] static bool InLull(const BossVa& body) {
    if (body.actionFunc == BossVa_BodyPhase2) {
        return (body.actor.speedXZ == 0.0f) && (body.actor.colorFilterTimer == 0);
    }
    if (body.actionFunc == BossVa_BodyPhase3) {
        return (body.timer == 0) && RingRests();
    }
    if (body.actionFunc == BossVa_BodyPhase4) {
        return (body.timer == 0) && (body.actor.shape.yOffset >= SURFACED_Y_OFFSET);
    }
    return false;
}

[[nodiscard]] static Vec3f ArcOrigin(const BossVa& body) {
    return { body.actor.focus.pos.x, body.actor.focus.pos.y + ARC_ORIGIN_RISE, body.actor.focus.pos.z };
}

// The middle of her hurtbox, where an arc strikes.
[[nodiscard]] static Vec3f HurtboxCenter(const Player& player) {
    const Cylinder16& dim = player.cylinder.dim;
    return { static_cast<f32>(dim.pos.x), static_cast<f32>(dim.pos.y + dim.yShift) + dim.height * 0.5f,
             static_cast<f32>(dim.pos.z) };
}

// Whether the line is clear, leaving where it's blocked in `end` otherwise.
[[nodiscard]] static bool TraceLine(const Vec3f& from, Vec3f& end) {
    Vec3f posA = from;
    Vec3f posB = end;
    Vec3f result;
    CollisionPoly* poly = nullptr;
    s32 bgId = 0;
    if (BgCheck_EntityLineTest1(&gPlayState->colCtx, &posA, &posB, &result, &poly, true, true, true, true, &bgId)) {
        end = result;
        return false;
    }
    return true;
}

[[nodiscard]] static bool CanTarget(const BossVa& body) {
    const Player& player = *GET_PLAYER(gPlayState);
    if (Player_InCsMode(gPlayState) || (player.actor.colChkInfo.health == 0) ||
        (body.actor.xzDistToPlayer < ARC_MIN_RANGE) || (body.actor.xzDistToPlayer > ARC_MAX_RANGE)) {
        return false;
    }
    Vec3f target = HurtboxCenter(player);
    return TraceLine(ArcOrigin(body), target);
}

static void SetPartDamage(void* actorPtr) {
    BossVa& part = *static_cast<BossVa*>(actorPtr);
    const s16 params = part.actor.params;
    if (params == BOSSVA_BODY) {
        part.colliderBody.info.toucher.damage = BODY_DAMAGE;
    } else if ((params >= BOSSVA_ZAPPER_1) && (params <= BOSSVA_ZAPPER_3)) {
        part.colliderLightning.info.toucher.damage = ZAPPER_DAMAGE;
    } else if (IsBiri(part.actor)) {
        part.colliderSph.elements[0].info.toucher.damage = BIRI_DAMAGE;
        part.colliderLightning.info.toucher.damage = BIRI_DAMAGE;
    }
}

// How far she moves in a frame along the floor.
[[nodiscard]] static Vec3f FrameMotion(const Player& player) {
    return { player.actor.world.pos.x - player.actor.prevPos.x, 0.0f,
             player.actor.world.pos.z - player.actor.prevPos.z };
}

[[nodiscard]] static Vec3f Lead(const Player& player, f32 frames, f32 maxLead) {
    Vec3f lead = FrameMotion(player);
    lead.x *= frames;
    lead.z *= frames;
    const f32 length = sqrtf(SQ(lead.x) + SQ(lead.z));
    if (length > maxLead) {
        lead.x *= maxLead / length;
        lead.z *= maxLead / length;
    }
    return lead;
}

// Zappers

[[nodiscard]] static bool TentacleCut(const BossVa& zapper) {
    const Actor* body = zapper.actor.parent;
    if ((body == nullptr) || (reinterpret_cast<const BossVa*>(body)->actionFunc != BossVa_BodyPhase1)) {
        return true;
    }
    s32 attached = 0;
    for (Actor* actor = gPlayState->actorCtx.actorLists[ACTORCAT_BOSS].head; actor != nullptr; actor = actor->next) {
        if ((actor->id == ACTOR_BOSS_VA) && (actor->params >= BOSSVA_SUPPORT_1) &&
            (actor->params <= BOSSVA_SUPPORT_3) &&
            (reinterpret_cast<const BossVa*>(actor)->actionFunc == BossVa_SupportAttached)) {
            attached++;
        }
    }
    return attached < SUPPORT_COUNT;
}

// Runs vanilla's zapper action with her moved, for its aim only, to where she'll be when it fires; she's put back
// before anything else reads her position.
static void RunZapper(BossVa& zapper, PlayState* play, BossVaActionFunc vanilla, BossVaActionFunc self,
                      bool fasterAim) {
    if (!IsActive()) {
        vanilla(&zapper, play);
        return;
    }
    Player& player = *GET_PLAYER(play);
    const Vec3f position = player.actor.world.pos;
    const bool cut = TentacleCut(zapper);
    if (!zapper.burst && !(cut && (zapper.actor.params == BOSSVA_ZAPPER_2))) {
        const Vec3f lead = Lead(player, ZAPPER_LEAD_FRAMES, ZAPPER_MAX_LEAD);
        player.actor.world.pos.x += lead.x;
        player.actor.world.pos.z += lead.z;
    }
    const bool aiming = !zapper.burst;
    vanilla(&zapper, play);
    if (fasterAim && cut && aiming && !zapper.burst && (zapper.actionFunc == self)) {
        vanilla(&zapper, play);
    }
    player.actor.world.pos = position;
}

static void LeadingZapperAttack(BossVa* zapper, PlayState* play) {
    RunZapper(*zapper, play, BossVa_ZapperAttack, LeadingZapperAttack, true);
}

static void LeadingZapperEnraged(BossVa* zapper, PlayState* play) {
    RunZapper(*zapper, play, BossVa_ZapperEnraged, LeadingZapperEnraged, false);
}

static void WrapZapper(BossVa& zapper) {
    if (zapper.actionFunc == BossVa_ZapperAttack) {
        zapper.actionFunc = LeadingZapperAttack;
    } else if (zapper.actionFunc == BossVa_ZapperEnraged) {
        zapper.actionFunc = LeadingZapperEnraged;
    }
}

// Arcs

// Strikes the spot with vanilla's body shock: a hitbox there that carries the electric effect, so the player's own hit
// handling shocks her if she's still in it and Enemy Tuning scales the damage.
static void Strike(BossVa& body, const Vec3f& aim) {
    const Vec3f origin = ArcOrigin(body);
    Vec3f end = aim;
    const bool clear = TraceLine(origin, end);
    SamusLightningArc_Draw(gPlayState, origin, end, ARC_STYLE);
    Audio_PlayActorSound2(&body.actor, NA_SE_EN_BALINADE_THUNDER);
    BossVa_SetSparkEnv(gPlayState);
    if (!clear) {
        return;
    }
    static ColliderCylinderInit sArcInit = {
        { COLTYPE_NONE, AT_ON | AT_TYPE_ENEMY, AC_NONE, OC1_NONE, OC2_NONE, COLSHAPE_CYLINDER },
        { ELEMTYPE_UNK0,
          { 0xFFCFFFFF, HIT_SPECIAL_EFFECT_ELECTRIC, ARC_DAMAGE },
          { 0, 0, 0 },
          TOUCH_ON | TOUCH_SFX_NONE,
          BUMP_NONE,
          OCELEM_NONE },
        { 0, 0, 0, { 0, 0, 0 } },
    };
    Collider_InitCylinder(gPlayState, &sArcCollider);
    Collider_SetCylinder(gPlayState, &sArcCollider, &body.actor, &sArcInit);
    sArcCollider.dim.radius = ARC_RADIUS;
    sArcCollider.dim.height = ARC_HALF_HEIGHT * 2;
    sArcCollider.dim.yShift = 0;
    sArcCollider.dim.pos = { static_cast<s16>(end.x), static_cast<s16>(end.y - ARC_HALF_HEIGHT),
                             static_cast<s16>(end.z) };
    CollisionCheck_SetAT(gPlayState, &gPlayState->colChkCtx, &sArcCollider.base);
}

static void Crackle(BossVa& body, s16 framesLeft) {
    const Vec3f origin = ArcOrigin(body);
    const s16 charge = WIND_UP_FRAMES - framesLeft;
    Vec3f pos = { origin.x + Rand_CenteredFloat(60.0f), origin.y + Rand_CenteredFloat(30.0f),
                  origin.z + Rand_CenteredFloat(60.0f) };
    SamusLightningArc_Spark(gPlayState, pos, SamusLightningArc_RandomYaw(), static_cast<s16>(12 + charge), 6, 1);
    if ((framesLeft % 3) == 0) {
        BossVa_Spark(gPlayState, &body, 1, 100, 50.0f, 10.0f, SPARK_BODY, 10.0f, false);
    }
    Actor_PlaySfx_Flagged(&body.actor, NA_SE_EN_BIRI_SPARK - SFX_FLAG);
}

// Sparks crackling on each spot it will strike, low to the floor.
static void SparkAims() {
    for (s32 i = sArc.struck; i < sArc.strikes; i++) {
        const Vec3f& aim = sArc.aims[i];
        for (s32 j = 0; j < AIM_SPARKS; j++) {
            Vec3f pos = { aim.x + Rand_CenteredFloat(40.0f), sArc.markY + Rand_ZeroOne() * 40.0f,
                          aim.z + Rand_CenteredFloat(40.0f) };
            SamusLightningArc_Spark(gPlayState, pos, SamusLightningArc_RandomYaw(), AIM_SPARK_SCALE, 5, 1);
        }
    }
}

// Her lead over the strike's delay sets the first spot; a chain steps on along the way she's going (toward her from
// it, if she's standing still).
static void LockAims(const BossVa& body) {
    const Player& player = *GET_PLAYER(gPlayState);
    const Vec3f lead = Lead(player, LOCK_FRAMES, ARC_MAX_LEAD);
    Vec3f first = HurtboxCenter(player);
    first.x += lead.x;
    first.z += lead.z;
    Vec3f motion = FrameMotion(player);
    f32 speed = sqrtf(SQ(motion.x) + SQ(motion.z));
    if (speed < MIN_MOVE_PER_FRAME) {
        motion = { first.x - body.actor.world.pos.x, 0.0f, first.z - body.actor.world.pos.z };
        speed = sqrtf(SQ(motion.x) + SQ(motion.z));
    }
    const f32 dirX = (speed > 0.0f) ? motion.x / speed : 0.0f;
    const f32 dirZ = (speed > 0.0f) ? motion.z / speed : 0.0f;
    sArc.strikes = (Rand_ZeroOne() < CHAIN_CHANCE) ? MAX_CHAIN_STRIKES : 1;
    for (s32 i = 0; i < sArc.strikes; i++) {
        sArc.aims[i] = { first.x + dirX * CHAIN_STEP * i, first.y, first.z + dirZ * CHAIN_STEP * i };
    }
    sArc.markY = player.actor.floorHeight;
    sArc.struck = 0;
    sArc.locked = true;
}

static void CancelArc(s16 cooldown) {
    sArc.windUp = 0;
    sArc.locked = false;
    sArc.strikes = 0;
    sArc.struck = 0;
    sArc.cooldown = std::max(sArc.cooldown, cooldown);
}

static void FinishArc() {
    sArc.locked = false;
    sArc.strikes = 0;
    sArc.struck = 0;
    sArc.cooldown = static_cast<s16>(ARC_COOLDOWN_FRAMES + Rand_ZeroOne() * ARC_COOLDOWN_RANDOM);
}

// A chain once begun strikes on to its end, lull or not.
static void ContinueChain(BossVa& body) {
    SparkAims();
    if (--sArc.nextStrike > 0) {
        return;
    }
    Strike(body, sArc.aims[sArc.struck]);
    sArc.struck++;
    sArc.nextStrike = CHAIN_GAP_FRAMES;
    if (sArc.struck >= sArc.strikes) {
        FinishArc();
    }
}

static void UpdateArcs(BossVa& body) {
    if (sArc.body != &body.actor) {
        sArc = {};
        sArc.body = &body.actor;
        sArc.cooldown = LULL_DELAY_FRAMES;
    }
    if (sArc.struck > 0) {
        ContinueChain(body);
        return;
    }
    if (!InLull(body)) {
        CancelArc(LULL_DELAY_FRAMES);
        return;
    }
    if (sArc.windUp == 0) {
        if (sArc.cooldown > 0) {
            sArc.cooldown--;
        } else if (CanTarget(body)) {
            sArc.windUp = WIND_UP_FRAMES;
            Audio_PlayActorSound2(&body.actor, NA_SE_EN_BALINADE_HIT_RINK);
        } else {
            sArc.cooldown = RETRY_FRAMES;
        }
        return;
    }

    sArc.windUp--;
    Crackle(body, sArc.windUp);
    if (sArc.windUp == LOCK_FRAMES) {
        if (!CanTarget(body)) {
            CancelArc(RETRY_FRAMES);
            return;
        }
        LockAims(body);
        Audio_PlayActorSound2(&body.actor, NA_SE_EN_BALINADE_BL_SPARK);
    }
    if (sArc.locked) {
        SparkAims();
    }
    if (sArc.windUp == 0) {
        Strike(body, sArc.aims[0]);
        sArc.struck = 1;
        sArc.nextStrike = CHAIN_GAP_FRAMES;
        if (sArc.struck >= sArc.strikes) {
            FinishArc();
        }
    }
}

// Biri dives

[[nodiscard]] static bool CanDive(const BossVa& biri) {
    if ((biri.actor.update == nullptr) || (biri.actor.parent == nullptr) ||
        (biri.actor.parent->colorFilterTimer != 0)) {
        return false;
    }
    if (biri.actionFunc == BossVa_BariPhase3Attack) {
        return (biri.timer2 & RING_TIMER_MASK) >= RING_REST_FRAMES;
    }
    // Spread out around it, as opposed to clustered close where the boomerang reaches them.
    return (biri.actionFunc == BossVa_BariPhase2Attack) && !(biri.actor.flags & ACTOR_FLAG_ATTENTION_ENABLED);
}

static void SetTetherHarmless(BossVa& biri, Dive& dive, bool harmless) {
    if (harmless == dive.tetherOff) {
        return;
    }
    dive.tetherOff = harmless;
    if (harmless) {
        biri.colliderLightning.info.toucherFlags &= ~TOUCH_ON;
    } else {
        biri.colliderLightning.info.toucherFlags |= TOUCH_ON;
    }
}

static void EndDive(BossVa& biri, Dive& dive) {
    SetTetherHarmless(biri, dive, false);
    dive.active = false;
}

// Its update sets its place on the orbit from where the dive left it; the dive's offset comes off first.
static void UndoDiveOffset(BossVa& biri) {
    const auto found = sDives.find(&biri.actor);
    if (found == sDives.end()) {
        return;
    }
    Dive& dive = found->second;
    biri.actor.world.pos.x -= dive.offset.x;
    biri.actor.world.pos.y -= dive.offset.y;
    biri.actor.world.pos.z -= dive.offset.z;
    dive.offset = {};
}

static void UpdateDive(BossVa& biri) {
    const auto found = sDives.find(&biri.actor);
    if ((found == sDives.end()) || !found->second.active) {
        return;
    }
    Dive& dive = found->second;
    if (!CanDive(biri)) {
        EndDive(biri, dive);
        return;
    }
    dive.frame++;
    if (dive.frame <= DIVE_FLASH_FRAMES) {
        Vec3f pos = { biri.actor.world.pos.x + Rand_CenteredFloat(30.0f), biri.actor.world.pos.y + 15.0f,
                      biri.actor.world.pos.z + Rand_CenteredFloat(30.0f) };
        SamusLightningArc_Spark(gPlayState, pos, SamusLightningArc_RandomYaw(), 14, 5, 1);
        if (dive.frame == DIVE_FLASH_FRAMES) {
            const Player& player = *GET_PLAYER(gPlayState);
            const Vec3f lead = Lead(player, DIVE_LEAD_FRAMES, DIVE_MAX_LEAD);
            dive.target = HurtboxCenter(player);
            dive.target.x += lead.x;
            dive.target.z += lead.z;
            Audio_PlayActorSound2(&biri.actor, NA_SE_EN_BALINADE_BL_SPARK);
        }
        return;
    }
    const s16 step = static_cast<s16>(dive.frame - DIVE_FLASH_FRAMES);
    f32 reach;
    if (step <= DIVE_OUT_FRAMES) {
        reach = sinf(static_cast<f32>(step) / DIVE_OUT_FRAMES * static_cast<f32>(M_PI) * 0.5f);
    } else if (step <= DIVE_OUT_FRAMES + DIVE_BACK_FRAMES) {
        reach = cosf(static_cast<f32>(step - DIVE_OUT_FRAMES) / DIVE_BACK_FRAMES * static_cast<f32>(M_PI) * 0.5f);
    } else {
        EndDive(biri, dive);
        return;
    }
    SetTetherHarmless(biri, dive, true);
    dive.offset = { (dive.target.x - biri.actor.world.pos.x) * reach, (dive.target.y - biri.actor.world.pos.y) * reach,
                    (dive.target.z - biri.actor.world.pos.z) * reach };
    biri.actor.world.pos.x += dive.offset.x;
    biri.actor.world.pos.y += dive.offset.y;
    biri.actor.world.pos.z += dive.offset.z;
}

static void StartDive(BossVa& biri) {
    Dive& dive = sDives[&biri.actor];
    dive.active = true;
    dive.frame = 0;
    Actor_SetColorFilter(&biri.actor, 0x4000, 255, 0, DIVE_FLASH_FRAMES);
    Audio_PlayActorSound2(&biri.actor, NA_SE_EN_BIRI_SPARK);
}

static void ScheduleDives() {
    std::array<BossVa*, BOSSVA_BARI_LOWER_5 - BOSSVA_BARI_UPPER_1 + 1> ready{};
    s32 readyCount = 0;
    s32 alive = 0;
    for (Actor* actor = gPlayState->actorCtx.actorLists[ACTORCAT_BOSS].head; actor != nullptr; actor = actor->next) {
        if ((actor->id != ACTOR_BOSS_VA) || !IsBiri(*actor) || (actor->update == nullptr)) {
            continue;
        }
        BossVa& biri = *reinterpret_cast<BossVa*>(actor);
        if ((biri.actionFunc != BossVa_BariPhase2Attack) && (biri.actionFunc != BossVa_BariPhase3Attack)) {
            continue;
        }
        alive++;
        const auto found = sDives.find(actor);
        if ((found != sDives.end()) && found->second.active) {
            return;
        }
        if (CanDive(biri) && (readyCount < static_cast<s32>(ready.size()))) {
            ready[readyCount++] = &biri;
        }
    }
    if (alive == 0) {
        sDiveCooldown = DIVE_BASE_FRAMES;
        return;
    }
    if (sDiveCooldown > 0) {
        sDiveCooldown--;
        return;
    }
    if (readyCount == 0) {
        return;
    }
    StartDive(*ready[static_cast<s32>(Rand_ZeroOne() * readyCount) % readyCount]);
    sDiveCooldown = static_cast<s16>(DIVE_BASE_FRAMES + DIVE_FRAMES_PER_BIRI * alive);
}

// The last phase's chase

static void UpdateChase(BossVa& body) {
    if (body.actionFunc != BossVa_BodyPhase4) {
        sChase.inPhase4 = false;
        return;
    }
    if (!sChase.inPhase4) {
        sChase = {};
        sChase.inPhase4 = true;
    }
    Actor& actor = body.actor;
    if ((sChase.previousSpeed >= 0.0f) && (actor.speedXZ < ROUND_END_SPEED)) {
        sChase.round = std::min(sChase.round + 1, FINAL_ROUND);
    }
    sChase.previousSpeed = actor.speedXZ;
    body.colliderBody.info.toucher.damage = (sChase.round >= FINAL_ROUND) ? FINAL_ROUND_BODY_DAMAGE : BODY_DAMAGE;

    if ((body.timer != 0) || (actor.speedXZ <= 0.0f) || (actor.shape.yOffset < SURFACED_Y_OFFSET)) {
        return;
    }
    const Player& player = *GET_PLAYER(gPlayState);
    if ((player.invincibilityTimer == 0) && (Math_Vec3f_DistXZ(&actor.world.pos, &actor.home.pos) < HOME_LEASH)) {
        Math_SmoothStepToS(&actor.world.rot.y, actor.yawTowardsPlayer, 1,
                           static_cast<s16>(STEER_STEP + sChase.round * STEER_STEP_PER_ROUND), 0);
    }
    if (!(actor.bgCheckFlags & BGCHECKFLAG_WALL)) {
        const f32 extra = actor.speedXZ * (CHASE_SPEED_SCALE - 1.0f);
        actor.world.pos.x += Math_SinS(actor.world.rot.y) * extra;
        actor.world.pos.z += Math_CosS(actor.world.rot.y) * extra;
    }
}

// Hooks

static void BeforeBarinadePartUpdate(void* actorPtr, bool* result) {
    BossVa& part = *static_cast<BossVa*>(actorPtr);
    if (*result && IsBiri(part.actor)) {
        UndoDiveOffset(part);
    }
}

static void UpdateBarinadePart(void* actorPtr) {
    BossVa& part = *static_cast<BossVa*>(actorPtr);
    const s16 params = part.actor.params;
    if (params == BOSSVA_BODY) {
        UpdateArcs(part);
        ScheduleDives();
        UpdateChase(part);
    } else if ((params >= BOSSVA_ZAPPER_1) && (params <= BOSSVA_ZAPPER_3)) {
        WrapZapper(part);
    } else if (IsBiri(part.actor)) {
        HurryBiri(actorPtr);
        UpdateDive(part);
    }
}

static void ResetFight() {
    sArc = {};
    sDives.clear();
    sDiveCooldown = DIVE_BASE_FRAMES;
    sChase = {};
}

static void RegisterSamusBossBarinade() {
    const bool active = IsActive();
    ResetFight();
    COND_ID_HOOK(OnActorInit, ACTOR_BOSS_VA, active, SetPartDamage);
    COND_ID_HOOK(ShouldActorUpdate, ACTOR_BOSS_VA, active, BeforeBarinadePartUpdate);
    COND_ID_HOOK(OnActorUpdate, ACTOR_BOSS_VA, active, UpdateBarinadePart);
    COND_ID_HOOK(OnActorDestroy, ACTOR_BOSS_VA, active,
                 [](void* actor) { sDives.erase(static_cast<const Actor*>(actor)); });
    COND_HOOK(OnSceneInit, active, [](int16_t) { ResetFight(); });
}

static RegisterShipInitFunc initFunc(RegisterSamusBossBarinade,
                                     { CVAR_PLAYABLE_SAMUS_NAME, CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_NAME });
