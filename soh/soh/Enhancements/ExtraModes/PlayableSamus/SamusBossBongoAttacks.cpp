#include <algorithm>
#include <array>
#include <cmath>

#include "soh/Enhancements/ExtraModes/PlayableSamus/MorphBall.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusAudio.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusBeam.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusBossBongo.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusBossBongoAttacks.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusDamage.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusGfxScan.h"
#include "soh/ResourceManagerHelpers.h"
#include "soh/frame_interpolation.h"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "objects/gameplay_keep/gameplay_keep.h"
#include "overlays/actors/ovl_Boss_Sst/z_boss_sst.h"
#include "objects/object_warp1/object_warp1.h"
#include "objects/object_sst/object_sst.h"
void BossSst_HeadNeutral(BossSst* head, PlayState* play);
void BossSst_HeadWait(BossSst* head, PlayState* play);
void BossSst_HeadDamagedHand(BossSst* head, PlayState* play);
void BossSst_HandWait(BossSst* hand, PlayState* play);
void BossSst_HandDownbeat(BossSst* hand, PlayState* play);
void BossSst_HandOffbeat(BossSst* hand, PlayState* play);
void BossSst_HandDownbeatEnd(BossSst* hand, PlayState* play);
void BossSst_HandOffbeatEnd(BossSst* hand, PlayState* play);
void BossSst_HandReel(BossSst* hand, PlayState* play);
void BossSst_HandReadyShake(BossSst* hand, PlayState* play);
void BossSst_HandShake(BossSst* hand, PlayState* play);
void BossSst_HandFrozen(BossSst* hand, PlayState* play);
void BossSst_HandSetupOffbeat(BossSst* hand);
}

namespace {

struct ShadowShot {
    bool active = false;
    s32 hand = 0;
    Vec3f pos = { 0.0f, 0.0f, 0.0f };
    Vec3f velocity = { 0.0f, 0.0f, 0.0f };
    s16 life = 0;
    ColliderCylinder collider = {};
};

// The eye's beam: a ray trailing a bright head. Once the head hits, the tail catches up to it.
struct EyeBeam {
    bool active = false;
    bool landed = false;
    Vec3f head = { 0.0f, 0.0f, 0.0f };
    Vec3f dir = { 0.0f, 0.0f, 0.0f };
    f32 length = 0.0f;
    s16 life = 0;
    ColliderQuad collider = {};
};

enum class CursePhase { Off, Rising, Burning, Fading };

struct DrumSkin {
    bool measured = false;
    Vec3f center = { 0.0f, 0.0f, 0.0f };
    f32 radius = 0.0f;
};

} // namespace

// In the lulls, when neither hand is attacking, one flicks a fan of dark fireballs at her every so often, so she can't
// wait it out standing still. A few sparks at the fingertip give it away first.
static constexpr s32 MAX_SHOTS = 9;
static constexpr s32 SHOTS_PER_VOLLEY = 3;
static constexpr s16 VOLLEY_SPREAD = 0x0C00;
static constexpr s16 FIRST_SHOT_FRAMES = 30;
static constexpr s16 SHOT_INTERVAL = 40;
static constexpr s16 ENRAGED_SHOT_INTERVAL = 28;
static constexpr s16 ENRAGED_HEALTH = 12;
static constexpr s16 TELEGRAPH_FRAMES = 8;
static constexpr f32 SHOT_SPEED = 12.0f;
static constexpr s16 SHOT_LIFE = 70;
static constexpr s16 SHOT_RADIUS = 16;
static constexpr s16 SHOT_HEIGHT = 32;
static constexpr u8 SHOT_DAMAGE = 8;
static constexpr f32 CHEST_HEIGHT = 40.0f;
// Shots leave from above the fingertip, which rests on the drum while the hands drum.
static constexpr f32 SHOT_RISE = 25.0f;
static constexpr f32 PLAYER_MIN_Y = -50.0f;
static constexpr std::array<s32, 5> FINGERTIPS = { 2, 4, 6, 8, 10 };
// Each shot is a low-poly sphere wrapped in scrolling purple noise, spinning as it flies.
static constexpr s32 SPHERE_RINGS = 6;
static constexpr s32 SPHERE_SEGMENTS = 8;
static constexpr s16 SPHERE_VTX_RADIUS = 100;
static constexpr f32 SPHERE_RADIUS = 20.0f;
static constexpr s32 SPHERE_TEX_WRAPS = 2;
static constexpr s16 SPHERE_SPIN_RATE = 0x500;
static constexpr u8 SPHERE_ALPHA = 235;
static constexpr u32 EMBER_INTERVAL = 2;
static constexpr s32 PUFF_SPARKS = 6;
// A sphere bursts into purple smoke and sparks thrown outward.
static constexpr s32 BURST_PUFFS = 6;
static constexpr s32 BURST_SPARKS = 10;
static constexpr f32 BURST_PUFF_SPEED = 4.0f;
static constexpr f32 BURST_SPARK_SPEED = 7.0f;
static constexpr s16 BURST_PUFF_SCALE = 160;
static constexpr s16 BURST_SPARK_SCALE = 2200;

// Every drumming spell but the first curses the drum: purple fire rises around its rim and the skin glows, then burns
// anything standing on it for 20 seconds while the hands pound it too fast to be hurt. Staying in the air, or off the
// drum, is the way through.
static constexpr s16 CURSE_RISE_FRAMES = 30;
static constexpr s16 CURSE_BURN_FRAMES = 400;
static constexpr s16 CURSE_FADE_FRAMES = 20;
static constexpr s32 CURSE_FROM_SPELL = 2;
static constexpr s16 BURN_INTERVAL = 6;
static constexpr s16 BURN_DAMAGE = 4;
static constexpr s16 BURN_SOUND_INTERVAL = 18;
static constexpr f32 BURN_HEIGHT = 20.0f;
// While cursed, each hand strikes every 8 frames, half a beat after the other. The spell's countdown is held up a
// whole number of 28-frame bars at a time so vanilla's own rhythm keeps its place.
static constexpr u32 STRIKE_PERIOD = 8;
static constexpr s16 SPELL_HOLD_FLOOR = 56;
// Every 5 seconds of the curse the eye glows green and fires a beam along where she was when it fired: the Light Beam's
// ray behind the Fire Beam's bright head and embers. Its hitbox spans the whole stretch it covered that frame.
// The beam comes every 5 seconds at full health, every 2 as the eye nears death.
static constexpr s16 EYE_BEAM_INTERVAL = 100;
static constexpr s16 EYE_BEAM_FASTEST_INTERVAL = 40;
static constexpr s16 EYE_CHARGE_FRAMES = 24;
static constexpr f32 BEAM_SPEED = 50.0f;
static constexpr f32 BEAM_MAX_LENGTH = 350.0f;
static constexpr s16 BEAM_LIFE = 30;
static constexpr u8 BEAM_DAMAGE = 16;
static constexpr f32 BEAM_HIT_HALF_WIDTH = 20.0f;
static constexpr f32 BEAM_CORE_HALF_WIDTH = 5.0f;
static constexpr f32 BEAM_GLOW_HALF_WIDTH = 14.0f;
// gEffSparklesDL in world units, a little bigger than a charged shot's head.
static constexpr f32 BEAM_HEAD_SCALE = 2.4f;
static constexpr s32 BEAM_TRAIL_EMBERS = 3;
static constexpr s32 BEAM_IMPACT_PUFFS = 8;
// gEffFlash1DL's glow is about a thousand units across at scale 1; the eye's hurtbox is 170 across. The glow is drawn
// this far from the eye's center toward the camera, clear of the eye and the petals around it, and shrunk to match so
// it looks the same size on screen.
static constexpr f32 EYE_GLOW_SCALE = 0.2f;
static constexpr f32 EYE_GLOW_FORWARD = 300.0f;
static constexpr f32 EYE_GLOW_MAX_FORWARD_SHARE = 0.6f;
// The eye overlay is a camera-facing disc of two scrolling noise layers, fading out toward its rim.
static constexpr s32 OVERLAY_SEGMENTS = 16;
static constexpr s16 OVERLAY_VTX_RADIUS = 100;
static constexpr f32 OVERLAY_RADIUS = 75.0f;
static constexpr s16 OVERLAY_TEX_SPAN = 48;
static constexpr u8 CHARGE_OVERLAY_ALPHA = 230;
static constexpr u8 EXPOSED_OVERLAY_ALPHA = 170;
static constexpr f32 EXPOSED_PULSE_RATE = 0.4f;
// The skin glows with two layers of scrolling noise, purple where both are bright and red elsewhere.
static constexpr s32 SKIN_SEGMENTS = 24;
// A beat bulges the skin up to about 8 units.
static constexpr f32 SKIN_LIFT = 10.0f;
// One noise tile is this many units across the drum.
static constexpr f32 SKIN_TILE = 160.0f;
static constexpr u8 SKIN_GLOW_ALPHA = 150;
static constexpr s32 NOISE_TEX_SIZE = 32;
// The rim is ringed by the blue warp's crown of light, recolored purple and scaled so its base ring is the drum's
// width. The base ring's radius is read from the model's own vertices, the ones drawn under its base matrix.
static constexpr f32 CROWN_FALLBACK_RADIUS = 55.0f;
static constexpr u8 CROWN_BASE_SEGMENT = 0x0A;
static constexpr f32 CROWN_HEIGHT = 140.0f;
static constexpr f32 CROWN_FLARE = 1.15f;
static constexpr f32 GLOW_HEIGHT = 30.0f;
static constexpr f32 GLOW_FLARE = 1.3f;
static constexpr u32 SKIN_SPARK_INTERVAL = 2;
static constexpr u32 HAND_SHIELD_SPARK_INTERVAL = 2;

// When the drum is measured, its rim is where the floor drops this far below the skin.
static constexpr f32 DRUM_PROBE_DROP = 30.0f;
static constexpr f32 DRUM_PROBE_STEP = 10.0f;
static constexpr f32 DRUM_PROBE_PRECISION = 0.25f;
static constexpr f32 DRUM_PROBE_MAX = 1200.0f;
static constexpr s32 DRUM_PROBE_DIRECTIONS = 16;
static constexpr f32 DRUM_FALLBACK_RADIUS = 400.0f;
static constexpr f32 DRUM_MIN_RADIUS = 150.0f;
static constexpr f32 ROOM_CENTER_X = -50.0f;
static constexpr f32 ROOM_CENTER_Z = 0.0f;

static constexpr Color_RGBA8 SPARK_PRIM = { 200, 130, 255, 255 };
static constexpr Color_RGBA8 SPARK_ENV = { 60, 0, 100, 255 };
static constexpr Color_RGBA8 BEAM_SPARK_PRIM = { 210, 255, 170, 255 };
static constexpr Color_RGBA8 BEAM_SPARK_ENV = { 0, 120, 20, 255 };
static constexpr Color_RGB8 SHOT_PRIM = { 190, 90, 255 };
static constexpr Color_RGB8 SHOT_ENV = { 25, 0, 45 };
static constexpr Color_RGB8 CROWN_PRIM = { 255, 190, 255 };
static constexpr Color_RGB8 CROWN_ENV = { 150, 0, 230 };
static constexpr Color_RGB8 SKIN_PURPLE = { 150, 40, 200 };
static constexpr Color_RGB8 SKIN_RED = { 120, 0, 20 };
static constexpr Color_RGB8 BEAM_CORE = { 230, 255, 210 };
static constexpr Color_RGB8 BEAM_GLOW = { 40, 230, 30 };
static constexpr Color_RGB8 EYE_GLOW_PRIM = { 220, 255, 200 };
static constexpr Color_RGB8 EYE_GLOW_ENV = { 40, 220, 0 };
static constexpr Color_RGB8 CHARGE_OVERLAY_PRIM = { 200, 255, 150 };
static constexpr Color_RGB8 CHARGE_OVERLAY_ENV = { 20, 170, 0 };
static constexpr Color_RGB8 EXPOSED_OVERLAY_PRIM = { 255, 255, 210 };
static constexpr Color_RGB8 EXPOSED_OVERLAY_ENV = { 210, 200, 40 };

static std::array<ShadowShot, MAX_SHOTS> sShots;
static bool sInLull = false;
static s16 sShotTimer = 0;
static s16 sTelegraph = 0;
static s32 sShootingHand = 0;
static s32 sNextHand = 0;
static DrumSkin sDrum;
static f32 sCrownRadius = 0.0f;
static CursePhase sCurse = CursePhase::Off;
static s16 sCurseTimer = 0;
static s32 sSpells = 0;
static bool sWasNeutral = false;
static s16 sBurnTimer = 0;
static u32 sStrikeFrame = 0;
static s16 sBeamTimer = 0;
static EyeBeam sBeam;
static Vec3f sEye = { 0.0f, 0.0f, 0.0f };

[[nodiscard]] static Vec3f ToVec3f(const Vec3s& v) {
    return { static_cast<f32>(v.x), static_cast<f32>(v.y), static_cast<f32>(v.z) };
}

[[nodiscard]] static bool IsResting(const BossSst& hand) {
    const BossSstActionFunc action = hand.actionFunc;
    return (action == BossSst_HandWait) || (action == BossSst_HandDownbeat) || (action == BossSst_HandOffbeat) ||
           (action == BossSst_HandDownbeatEnd) || (action == BossSst_HandOffbeatEnd);
}

[[nodiscard]] static bool IsReeling(const BossSst& hand) {
    const BossSstActionFunc action = hand.actionFunc;
    return (action == BossSst_HandReel) || (action == BossSst_HandReadyShake) || (action == BossSst_HandShake) ||
           (action == BossSst_HandFrozen);
}

[[nodiscard]] static bool IsCalm(const BossSst& head) {
    const BossSstActionFunc action = head.actionFunc;
    return (action == BossSst_HeadNeutral) || (action == BossSst_HeadWait) || (action == BossSst_HeadDamagedHand);
}

[[nodiscard]] static bool CanShootFrom(const BossSst& hand, const BossSst& other) {
    return IsResting(hand) && (IsResting(other) || IsReeling(other));
}

[[nodiscard]] static bool IsFairGame(const Player& player) {
    return (player.actor.world.pos.y > PLAYER_MIN_Y) && (player.actor.parent == nullptr) &&
           !(player.stateFlags1 &
             (PLAYER_STATE1_DEAD | PLAYER_STATE1_HANGING_OFF_LEDGE | PLAYER_STATE1_CLIMBING_LEDGE));
}

[[nodiscard]] static AnimationHeader* Anim(const char* name) {
    return reinterpret_cast<AnimationHeader*>(const_cast<char*>(name));
}

[[nodiscard]] static Vec3f Fingertip(const BossSst& hand, s32 tip) {
    return ToVec3f(hand.colliderJntSph.elements[tip].dim.worldSphere.center);
}

static void Sparkle(PlayState* play, const Vec3f& at, f32 spread, s16 scale, s16 life, bool green = false) {
    Vec3f pos = { at.x + Rand_CenteredFloat(spread), at.y + Rand_CenteredFloat(spread),
                  at.z + Rand_CenteredFloat(spread) };
    Vec3f velocity = { Rand_CenteredFloat(2.0f), Rand_ZeroFloat(1.5f), Rand_CenteredFloat(2.0f) };
    Vec3f accel = { 0.0f, 0.05f, 0.0f };
    Color_RGBA8 prim = green ? BEAM_SPARK_PRIM : SPARK_PRIM;
    Color_RGBA8 env = green ? BEAM_SPARK_ENV : SPARK_ENV;
    EffectSsKiraKira_SpawnDispersed(play, &pos, &velocity, &accel, &prim, &env, scale, life);
}

static void LaunchShot(PlayState* play, BossSst& hand, s32 handIndex, const Vec3f& from, const Vec3f& direction) {
    auto slot = std::find_if(sShots.begin(), sShots.end(), [](const ShadowShot& shot) { return !shot.active; });
    if (slot == sShots.end()) {
        return;
    }
    ShadowShot& shot = *slot;
    shot.active = true;
    shot.hand = handIndex;
    shot.pos = from;
    shot.velocity = { direction.x * SHOT_SPEED, direction.y * SHOT_SPEED, direction.z * SHOT_SPEED };
    shot.life = SHOT_LIFE;
    static ColliderCylinderInit sShotInit = {
        { COLTYPE_NONE, AT_ON | AT_TYPE_ENEMY, AC_NONE, OC1_NONE, OC2_NONE, COLSHAPE_CYLINDER },
        { ELEMTYPE_UNK0,
          { 0xFFCFFFFF, 0x00, SHOT_DAMAGE },
          { 0, 0, 0 },
          TOUCH_ON | TOUCH_SFX_NORMAL,
          BUMP_NONE,
          OCELEM_NONE },
        { SHOT_RADIUS, SHOT_HEIGHT, 0, { 0, 0, 0 } },
    };
    Collider_InitCylinder(play, &shot.collider);
    Collider_SetCylinder(play, &shot.collider, &hand.actor, &sShotInit);
}

[[nodiscard]] static Vec3f AimAt(const Player& player, const Vec3f& from) {
    Vec3f target = player.actor.world.pos;
    target.y += CHEST_HEIGHT;
    if (MorphBall_IsActive()) {
        target = MorphBall_GetView().center;
    }
    return { target.x - from.x, target.y - from.y, target.z - from.z };
}

static void Fire(PlayState* play, BossSst& hand, s32 handIndex) {
    Vec3f tip = Fingertip(hand, FINGERTIPS[static_cast<s32>(Rand_ZeroFloat(FINGERTIPS.size() - 0.01f))]);
    tip.y += SHOT_RISE;
    const Vec3f aim = AimAt(*GET_PLAYER(play), tip);
    const f32 length = std::max(sqrtf(SQ(aim.x) + SQ(aim.y) + SQ(aim.z)), 1.0f);
    for (s32 i = 0; i < SHOTS_PER_VOLLEY; i++) {
        const s16 turn = static_cast<s16>((i - SHOTS_PER_VOLLEY / 2) * VOLLEY_SPREAD);
        const f32 sin = Math_SinS(turn);
        const f32 cos = Math_CosS(turn);
        const Vec3f direction = { (aim.x * cos + aim.z * sin) / length, aim.y / length,
                                  (aim.z * cos - aim.x * sin) / length };
        LaunchShot(play, hand, handIndex, tip, direction);
    }
    Audio_PlayActorSound2(&hand.actor, NA_SE_EN_ANUBIS_FIRE);
}

static void EndShot(PlayState* play, ShadowShot& shot) {
    static Color_RGBA8 puffPrim = { 200, 120, 255, 255 };
    static Color_RGBA8 puffEnv = { 60, 0, 110, 255 };
    static Color_RGBA8 sparkPrim = { 240, 200, 255, 255 };
    static Color_RGBA8 sparkEnv = { 150, 40, 255, 255 };
    Vec3f accel = { 0.0f, 0.1f, 0.0f };
    for (s32 i = 0; i < BURST_PUFFS; i++) {
        Vec3f velocity = { Rand_CenteredFloat(BURST_PUFF_SPEED), Rand_CenteredFloat(BURST_PUFF_SPEED),
                           Rand_CenteredFloat(BURST_PUFF_SPEED) };
        func_8002836C(play, &shot.pos, &velocity, &accel, &puffPrim, &puffEnv, BURST_PUFF_SCALE, 10, 12);
    }
    for (s32 i = 0; i < BURST_SPARKS; i++) {
        Vec3f velocity = { Rand_CenteredFloat(BURST_SPARK_SPEED), Rand_CenteredFloat(BURST_SPARK_SPEED),
                           Rand_CenteredFloat(BURST_SPARK_SPEED) };
        Vec3f pos = shot.pos;
        EffectSsKiraKira_SpawnDispersed(play, &pos, &velocity, &accel, &sparkPrim, &sparkEnv, BURST_SPARK_SCALE, 14);
    }
    for (s32 i = 0; i < PUFF_SPARKS; i++) {
        Sparkle(play, shot.pos, 20.0f, 1500, 12);
    }
    Sfx_PlaySfxAtPos(&shot.pos, NA_SE_EN_ANUBIS_FIREBOMB);
    shot.active = false;
}

static void UpdateShots(PlayState* play) {
    const bool held = GET_PLAYER(play)->actor.parent != nullptr;
    for (ShadowShot& shot : sShots) {
        if (!shot.active) {
            continue;
        }
        if (shot.collider.base.atFlags & (AT_HIT | AT_BOUNCED)) {
            EndShot(play, shot);
            continue;
        }
        Vec3f from = shot.pos;
        Vec3f to = { from.x + shot.velocity.x, from.y + shot.velocity.y, from.z + shot.velocity.z };
        Vec3f hit;
        CollisionPoly* poly = nullptr;
        s32 bgId = 0;
        if (BgCheck_EntityLineTest1(&play->colCtx, &from, &to, &hit, &poly, true, true, true, true, &bgId)) {
            shot.pos = hit;
            EndShot(play, shot);
            continue;
        }
        shot.pos = to;
        if (--shot.life <= 0) {
            EndShot(play, shot);
            continue;
        }
        if ((play->gameplayFrames % EMBER_INTERVAL) == 0) {
            Sparkle(play, shot.pos, 10.0f, 1000, 10);
        }
        shot.collider.base.atFlags &= ~(AT_HIT | AT_BOUNCED);
        shot.collider.dim.pos = { static_cast<s16>(shot.pos.x), static_cast<s16>(shot.pos.y - SHOT_HEIGHT / 2),
                                  static_cast<s16>(shot.pos.z) };
        if (!held) {
            CollisionCheck_SetAT(play, &play->colChkCtx, &shot.collider.base);
        }
    }
}

static void UpdateShooting(PlayState* play, const BossSst& head, BossSst* hands[2]) {
    const bool canShoot[2] = { CanShootFrom(*hands[0], *hands[1]), CanShootFrom(*hands[1], *hands[0]) };
    const bool lull =
        (sCurse == CursePhase::Off) && IsCalm(head) && (canShoot[0] || canShoot[1]) && IsFairGame(*GET_PLAYER(play));
    if (!lull) {
        sInLull = false;
        sTelegraph = 0;
        return;
    }
    if (!sInLull) {
        sInLull = true;
        sShotTimer = FIRST_SHOT_FRAMES;
    }
    if (sTelegraph > 0) {
        if (!canShoot[sShootingHand]) {
            sTelegraph = 0;
            return;
        }
        Sparkle(play, Fingertip(*hands[sShootingHand], FINGERTIPS[2]), 25.0f, 1200, 8);
        if (--sTelegraph == 0) {
            Fire(play, *hands[sShootingHand], sShootingHand);
        }
        return;
    }
    if (--sShotTimer > 0) {
        return;
    }
    sShotTimer = (head.actor.colChkInfo.health <= ENRAGED_HEALTH) ? ENRAGED_SHOT_INTERVAL : SHOT_INTERVAL;
    sShootingHand = canShoot[sNextHand] ? sNextHand : (1 - sNextHand);
    sNextHand = 1 - sShootingHand;
    sTelegraph = TELEGRAPH_FRAMES;
    Audio_PlayActorSound2(&hands[sShootingHand]->actor, NA_SE_EN_SHADEST_HAND_WAVE);
}

[[nodiscard]] static f32 FloorBelow(PlayState* play, f32 x, f32 y, f32 z) {
    CollisionPoly* poly = nullptr;
    Vec3f pos = { x, y, z };
    return BgCheck_EntityRaycastFloor1(&play->colCtx, &poly, &pos);
}

[[nodiscard]] static bool IsOnSkin(PlayState* play, s16 yaw, f32 reach) {
    const f32 floor = FloorBelow(play, sDrum.center.x + Math_SinS(yaw) * reach, sDrum.center.y + 50.0f,
                                 sDrum.center.z + Math_CosS(yaw) * reach);
    return floor >= sDrum.center.y - DRUM_PROBE_DROP;
}

// How far the skin reaches toward this yaw: stepped out to the drop, then narrowed down between the two steps.
[[nodiscard]] static f32 SkinReach(PlayState* play, s16 yaw) {
    f32 inside = 0.0f;
    f32 outside = DRUM_PROBE_STEP;
    while (IsOnSkin(play, yaw, outside)) {
        inside = outside;
        outside += DRUM_PROBE_STEP;
        if (outside >= DRUM_PROBE_MAX) {
            return DRUM_PROBE_MAX;
        }
    }
    while ((outside - inside) > DRUM_PROBE_PRECISION) {
        const f32 middle = (inside + outside) / 2.0f;
        (IsOnSkin(play, yaw, middle) ? inside : outside) = middle;
    }
    return inside;
}

// The drum's skin is the floor under the room's center; its rim is where the floor drops away around it, averaged
// over a ring of directions.
static void MeasureDrum(PlayState* play) {
    sDrum.measured = true;
    sDrum.center = { ROOM_CENTER_X, FloorBelow(play, ROOM_CENTER_X, 300.0f, ROOM_CENTER_Z), ROOM_CENTER_Z };
    f32 total = 0.0f;
    for (s32 i = 0; i < DRUM_PROBE_DIRECTIONS; i++) {
        const f32 reach = SkinReach(play, static_cast<s16>(i * (0x10000 / DRUM_PROBE_DIRECTIONS)));
        if (reach >= DRUM_PROBE_MAX) {
            sDrum.radius = DRUM_FALLBACK_RADIUS;
            return;
        }
        total += reach;
    }
    const f32 radius = total / DRUM_PROBE_DIRECTIONS;
    sDrum.radius = (radius < DRUM_MIN_RADIUS) ? DRUM_FALLBACK_RADIUS : radius;
}

[[nodiscard]] static f32 CurseStrength() {
    switch (sCurse) {
        case CursePhase::Rising:
            return static_cast<f32>(sCurseTimer) / CURSE_RISE_FRAMES;
        case CursePhase::Burning:
            return 1.0f;
        case CursePhase::Fading:
            return 1.0f - static_cast<f32>(sCurseTimer) / CURSE_FADE_FRAMES;
        default:
            return 0.0f;
    }
}

[[nodiscard]] static bool StandsOnDrum(const Player& player) {
    const Vec3f& pos = player.actor.world.pos;
    return (player.actor.bgCheckFlags & BGCHECKFLAG_GROUND) && (std::abs(pos.y - sDrum.center.y) < BURN_HEIGHT) &&
           ((SQ(pos.x - sDrum.center.x) + SQ(pos.z - sDrum.center.z)) < SQ(sDrum.radius));
}

static void StartCurse(BossSst& head) {
    sCurse = CursePhase::Rising;
    sCurseTimer = 0;
    sStrikeFrame = 0;
    Audio_PlayActorSound2(&head.actor, NA_SE_EN_SHADEST_PRAY);
}

[[nodiscard]] static bool CanStrike(const BossSst& hand) {
    const BossSstActionFunc action = hand.actionFunc;
    return (action == BossSst_HandWait) || (action == BossSst_HandOffbeatEnd) || (action == BossSst_HandDownbeatEnd);
}

// The hands drum fast and the spell is kept going until the curse fades.
static void Pound(BossSst& head, BossSst* hands[2]) {
    if (head.actionFunc != BossSst_HeadNeutral) {
        return;
    }
    if (head.timer < SPELL_HOLD_FLOOR) {
        head.timer += SPELL_HOLD_FLOOR;
    }
    for (u32 i = 0; i < 2; i++) {
        if ((((sStrikeFrame + i * STRIKE_PERIOD / 2) % STRIKE_PERIOD) == 0) && CanStrike(*hands[i])) {
            BossSst_HandSetupOffbeat(hands[i]);
        }
    }
    sStrikeFrame++;
}

[[nodiscard]] static bool IsFiring() {
    return sBeam.active && !sBeam.landed;
}

[[nodiscard]] static bool IsEyeCharging() {
    return (sCurse == CursePhase::Burning) && ((sBeamTimer <= EYE_CHARGE_FRAMES) || IsFiring());
}

[[nodiscard]] static f32 EyeGlow() {
    if (!IsEyeCharging()) {
        return 0.0f;
    }
    return IsFiring() ? 1.0f : 1.0f - static_cast<f32>(sBeamTimer) / EYE_CHARGE_FRAMES;
}

static void SetEyeOpen(BossSst& head, bool open) {
    Animation_MorphToLoop(&head.skelAnime, Anim(open ? gBongoHeadEyeOpenIdleAnim : gBongoHeadEyeCloseIdleAnim), -5.0f);
}

[[nodiscard]] static Vec3f Along(const Vec3f& from, const Vec3f& dir, f32 distance) {
    return { from.x + dir.x * distance, from.y + dir.y * distance, from.z + dir.z * distance };
}

[[nodiscard]] static Vec3f BeamTail() {
    return Along(sBeam.head, sBeam.dir, -sBeam.length);
}

static void FireBeam(PlayState* play, BossSst& head, const Vec3f& dir) {
    static ColliderQuadInit sBeamInit = {
        { COLTYPE_NONE, AT_ON | AT_TYPE_ENEMY, AC_NONE, OC1_NONE, OC2_NONE, COLSHAPE_QUAD },
        { ELEMTYPE_UNK0,
          { 0xFFCFFFFF, 0x00, BEAM_DAMAGE },
          { 0, 0, 0 },
          TOUCH_ON | TOUCH_SFX_NORMAL,
          BUMP_NONE,
          OCELEM_NONE },
        { { { 0.0f, 0.0f, 0.0f }, { 0.0f, 0.0f, 0.0f }, { 0.0f, 0.0f, 0.0f }, { 0.0f, 0.0f, 0.0f } } },
    };
    sBeam.active = true;
    sBeam.landed = false;
    sBeam.head = sEye;
    sBeam.dir = dir;
    sBeam.length = 0.0f;
    sBeam.life = BEAM_LIFE;
    Collider_InitQuad(play, &sBeam.collider);
    Collider_SetQuad(play, &sBeam.collider, &head.actor, &sBeamInit);
}

// The laser hums while it's refreshed each frame, as the Beamos's does.
static void StopBeamSound(BossSst& head) {
    Audio_StopSfxByPosAndId(&head.actor.projectedPos, NA_SE_EN_BIMOS_LAZER - SFX_FLAG);
    Audio_StopSfxByPosAndId(&head.actor.projectedPos, NA_SE_EN_BIMOS_LAZER);
}

static void LandBeam(PlayState* play, BossSst& head) {
    static Color_RGBA8 puffPrim = { 210, 255, 170, 255 };
    static Color_RGBA8 puffEnv = { 0, 150, 20, 255 };
    sBeam.landed = true;
    for (s32 i = 0; i < BEAM_IMPACT_PUFFS; i++) {
        Vec3f velocity = { Rand_CenteredFloat(5.0f), Rand_ZeroFloat(3.0f) + 1.0f, Rand_CenteredFloat(5.0f) };
        Vec3f accel = { 0.0f, 0.2f, 0.0f };
        func_8002836C(play, &sBeam.head, &velocity, &accel, &puffPrim, &puffEnv, 140, 10, 10);
        Sparkle(play, sBeam.head, 20.0f, 1500, 12, true);
    }
    Sfx_PlaySfxAtPos(&sBeam.head, NA_SE_EN_BIMOS_LAZER_GND);
    StopBeamSound(head);
    SetEyeOpen(head, false);
}

// The hitbox is flat across the stretch the head covered this frame, wide side to side.
static void SetBeamHitbox(PlayState* play, const Vec3f& from) {
    const f32 flat = sqrtf(SQ(sBeam.dir.x) + SQ(sBeam.dir.z));
    const Vec3f side = (flat > 0.01f) ? Vec3f{ -sBeam.dir.z / flat * BEAM_HIT_HALF_WIDTH, 0.0f,
                                               sBeam.dir.x / flat * BEAM_HIT_HALF_WIDTH }
                                      : Vec3f{ BEAM_HIT_HALF_WIDTH, 0.0f, 0.0f };
    Vec3f corners[4] = { { sBeam.head.x - side.x, sBeam.head.y, sBeam.head.z - side.z },
                         { sBeam.head.x + side.x, sBeam.head.y, sBeam.head.z + side.z },
                         { from.x - side.x, from.y, from.z - side.z },
                         { from.x + side.x, from.y, from.z + side.z } };
    Collider_SetQuadVertices(&sBeam.collider, &corners[0], &corners[1], &corners[2], &corners[3]);
    if (GET_PLAYER(play)->actor.parent == nullptr) {
        CollisionCheck_SetAT(play, &play->colChkCtx, &sBeam.collider.base);
    }
}

static void UpdateBeam(PlayState* play, BossSst& head) {
    if (!sBeam.active) {
        return;
    }
    if (sBeam.landed) {
        sBeam.length -= BEAM_SPEED;
        sBeam.active = sBeam.length > 0.0f;
        return;
    }
    if ((sBeam.collider.base.atFlags & (AT_HIT | AT_BOUNCED)) || (--sBeam.life <= 0)) {
        LandBeam(play, head);
        return;
    }
    Audio_PlayActorSound2(&head.actor, NA_SE_EN_BIMOS_LAZER - SFX_FLAG);
    Vec3f from = sBeam.head;
    Vec3f to = Along(from, sBeam.dir, BEAM_SPEED);
    Vec3f hit;
    CollisionPoly* poly = nullptr;
    s32 bgId = 0;
    const bool wall = BgCheck_EntityLineTest1(&play->colCtx, &from, &to, &hit, &poly, true, true, true, true, &bgId);
    if (wall) {
        to = hit;
    }
    sBeam.length = std::min(sBeam.length + Math_Vec3f_DistXYZ(&from, &to), BEAM_MAX_LENGTH);
    sBeam.head = to;
    for (s32 i = 0; i < BEAM_TRAIL_EMBERS; i++) {
        Sparkle(play, Along(to, sBeam.dir, -Rand_ZeroFloat(BEAM_SPEED)), 12.0f, 1100, 10, true);
    }
    sBeam.collider.base.atFlags &= ~(AT_HIT | AT_BOUNCED);
    SetBeamHitbox(play, from);
    if (wall) {
        LandBeam(play, head);
    }
}

[[nodiscard]] static s16 EyeBeamInterval(const BossSst& head) {
    const f32 left = std::clamp(static_cast<f32>(head.actor.colChkInfo.health) / SAMUS_BONGO_EYE_HEALTH, 0.0f, 1.0f);
    return static_cast<s16>(EYE_BEAM_FASTEST_INTERVAL + (EYE_BEAM_INTERVAL - EYE_BEAM_FASTEST_INTERVAL) * left);
}

static void UpdateEyeBeam(PlayState* play, BossSst& head) {
    sEye = ToVec3f(head.colliderCyl.dim.pos);
    if (IsFiring()) {
        return;
    }
    if (sBeamTimer > 0) {
        sBeamTimer--;
    }
    if (sBeamTimer == EYE_CHARGE_FRAMES) {
        SetEyeOpen(head, true);
        Audio_PlayActorSound2(&head.actor, NA_SE_EN_FANTOM_EYE);
    }
    if (sBeamTimer <= EYE_CHARGE_FRAMES) {
        Sparkle(play, sEye, 120.0f, 1500, 10, true);
    }
    const Player& player = *GET_PLAYER(play);
    if ((sBeamTimer > 0) || !IsFairGame(player)) {
        return;
    }
    const Vec3f aim = AimAt(player, sEye);
    const f32 length = std::max(sqrtf(SQ(aim.x) + SQ(aim.y) + SQ(aim.z)), 1.0f);
    sBeamTimer = EyeBeamInterval(head);
    FireBeam(play, head, { aim.x / length, aim.y / length, aim.z / length });
}

static void Burn(PlayState* play) {
    Player& player = *GET_PLAYER(play);
    if ((play->gameplayFrames % SKIN_SPARK_INTERVAL) == 0) {
        const s16 yaw = static_cast<s16>(Rand_ZeroFloat(0x10000));
        const f32 reach = Rand_ZeroFloat(sDrum.radius);
        Sparkle(
            play,
            { sDrum.center.x + Math_SinS(yaw) * reach, sDrum.center.y + 5.0f, sDrum.center.z + Math_CosS(yaw) * reach },
            0.0f, 1500, 16);
    }
    if (!StandsOnDrum(player) || (player.actor.parent != nullptr) || (gSaveContext.health <= 0)) {
        sBurnTimer = 0;
        return;
    }
    Sparkle(
        play,
        { player.actor.world.pos.x, player.actor.world.pos.y + Rand_ZeroFloat(CHEST_HEIGHT), player.actor.world.pos.z },
        30.0f, 1200, 10);
    if ((sBurnTimer % BURN_INTERVAL) == 0) {
        SamusDamage_ChangeHealthExactly(play, -BURN_DAMAGE);
    }
    if (((sBurnTimer % BURN_SOUND_INTERVAL) == 0) && !SamusAudio_Play(SamusSfx::Damage)) {
        Player_PlaySfx(&player.actor, NA_SE_VO_LI_DAMAGE_S);
    }
    sBurnTimer++;
}

static void UpdateCurse(PlayState* play, BossSst& head, BossSst* hands[2]) {
    const bool neutral = head.actionFunc == BossSst_HeadNeutral;
    if (neutral && !sWasNeutral && (++sSpells >= CURSE_FROM_SPELL) && (sCurse == CursePhase::Off)) {
        StartCurse(head);
    }
    sWasNeutral = neutral;
    sCurseTimer++;
    switch (sCurse) {
        case CursePhase::Rising:
            Pound(head, hands);
            if (sCurseTimer >= CURSE_RISE_FRAMES) {
                sCurse = CursePhase::Burning;
                sCurseTimer = 0;
                sBurnTimer = 0;
                sBeamTimer = EyeBeamInterval(head);
            }
            break;
        case CursePhase::Burning:
            Pound(head, hands);
            Burn(play);
            UpdateEyeBeam(play, head);
            if ((sCurseTimer >= CURSE_BURN_FRAMES) && !IsFiring()) {
                if (sBeamTimer <= EYE_CHARGE_FRAMES) {
                    SetEyeOpen(head, false);
                }
                sCurse = CursePhase::Fading;
                sCurseTimer = 0;
            }
            break;
        case CursePhase::Fading:
            if (sCurseTimer >= CURSE_FADE_FRAMES) {
                sCurse = CursePhase::Off;
            }
            break;
        default:
            break;
    }
}

static void StopAttacks() {
    for (ShadowShot& shot : sShots) {
        shot.active = false;
    }
    sInLull = false;
    sTelegraph = 0;
    sCurse = CursePhase::Off;
    sCurseTimer = 0;
    sBurnTimer = 0;
    sBeam.active = false;
}

void SamusBossBongoAttacks_Update(PlayState* play, BossSst& head, BossSst* hands[2]) {
    if (head.actor.colChkInfo.health <= 0) {
        if (IsFiring()) {
            StopBeamSound(head);
        }
        StopAttacks();
        return;
    }
    if (!sDrum.measured) {
        MeasureDrum(play);
    }
    UpdateShooting(play, head, hands);
    UpdateShots(play);
    UpdateCurse(play, head, hands);
    UpdateBeam(play, head);
    if ((sCurse != CursePhase::Off) && ((play->gameplayFrames % HAND_SHIELD_SPARK_INTERVAL) == 0)) {
        for (s32 i = 0; i < 2; i++) {
            Sparkle(play, hands[i]->actor.focus.pos, 80.0f, 1800, 12);
        }
    }
}

f32 SamusBossBongoAttacks_CurseStrength() {
    return CurseStrength();
}

bool SamusBossBongoAttacks_IsDrumCursed() {
    return sCurse != CursePhase::Off;
}

void SamusBossBongoAttacks_Reset() {
    StopAttacks();
    sDrum = {};
    sSpells = 0;
    sWasNeutral = false;
}

// Rings of vertices from pole to pole, the noise wrapping twice around.
[[nodiscard]] static const Vtx* SphereVertices() {
    static std::array<Vtx, (SPHERE_RINGS + 1) * (SPHERE_SEGMENTS + 1)> sVtx = {};
    static bool sBuilt = false;
    if (!sBuilt) {
        sBuilt = true;
        for (s32 ring = 0; ring <= SPHERE_RINGS; ring++) {
            const s16 pitch = static_cast<s16>(ring * (0x8000 / SPHERE_RINGS));
            const f32 y = Math_CosS(pitch);
            const f32 across = Math_SinS(pitch);
            for (s32 seg = 0; seg <= SPHERE_SEGMENTS; seg++) {
                const s16 yaw = static_cast<s16>(seg * (0x10000 / SPHERE_SEGMENTS));
                sVtx[ring * (SPHERE_SEGMENTS + 1) + seg] = {
                    { { static_cast<s16>(across * Math_SinS(yaw) * SPHERE_VTX_RADIUS),
                        static_cast<s16>(y * SPHERE_VTX_RADIUS),
                        static_cast<s16>(across * Math_CosS(yaw) * SPHERE_VTX_RADIUS) },
                      0,
                      { static_cast<s16>(seg * SPHERE_TEX_WRAPS * NOISE_TEX_SIZE * 32 / SPHERE_SEGMENTS),
                        static_cast<s16>(ring * NOISE_TEX_SIZE * 32 / SPHERE_RINGS) },
                      { 255, 255, 255, 255 } }
                };
            }
        }
    }
    return sVtx.data();
}

static void DrawShot(PlayState* play, const ShadowShot& shot, s32 index) {
    constexpr s32 ringSize = SPHERE_SEGMENTS + 1;
    const u32 frames = play->gameplayFrames;
    const s16 spin = static_cast<s16>(frames * SPHERE_SPIN_RATE);
    const f32 scale = SPHERE_RADIUS / SPHERE_VTX_RADIUS;
    const Vtx* vtx = SphereVertices();

    FrameInterpolation_RecordOpenChild(&shot, index);
    OPEN_DISPS(play->state.gfxCtx);
    Gfx_SetupDL_25Xlu(play->state.gfxCtx);
    gSPClearGeometryMode(POLY_XLU_DISP++, G_LIGHTING | G_CULL_BOTH | G_FOG);
    gSPSetGeometryMode(POLY_XLU_DISP++, G_SHADE | G_CULL_BACK);
    gDPSetRenderMode(POLY_XLU_DISP++, G_RM_PASS, G_RM_AA_ZB_XLU_SURF2);
    Matrix_Translate(shot.pos.x, shot.pos.y, shot.pos.z, MTXMODE_NEW);
    Matrix_RotateZYX(static_cast<s16>(spin / 2), spin, 0, MTXMODE_APPLY);
    Matrix_Scale(scale, scale, scale, MTXMODE_APPLY);
    gSPMatrix(POLY_XLU_DISP++, MATRIX_NEWMTX(play->state.gfxCtx), G_MTX_NOPUSH | G_MTX_LOAD | G_MTX_MODELVIEW);
    gDPLoadTextureBlock(POLY_XLU_DISP++, gEffUnknown12Tex, G_IM_FMT_I, G_IM_SIZ_8b, NOISE_TEX_SIZE, NOISE_TEX_SIZE, 0,
                        G_TX_NOMIRROR | G_TX_WRAP, G_TX_NOMIRROR | G_TX_WRAP, 5, 5, G_TX_NOLOD, G_TX_NOLOD);
    gDPLoadMultiBlock(POLY_XLU_DISP++, gEffUnknown12Tex, 0x100, 1, G_IM_FMT_I, G_IM_SIZ_8b, NOISE_TEX_SIZE,
                      NOISE_TEX_SIZE, 0, G_TX_NOMIRROR | G_TX_WRAP, G_TX_NOMIRROR | G_TX_WRAP, 5, 5, 1, 1);
    gSPDisplayList(POLY_XLU_DISP++,
                   Gfx_TwoTexScrollEx(play->state.gfxCtx, 0, (frames * 6) & 511, (frames * -8) & 511, NOISE_TEX_SIZE,
                                      NOISE_TEX_SIZE, 1, (frames * -5) & 511, (frames * 7) & 511, NOISE_TEX_SIZE,
                                      NOISE_TEX_SIZE, 6, -8, -5, 7));
    // Dark violet where the layers' product is low, bright purple where both are bright.
    gDPSetCombineLERP(POLY_XLU_DISP++, TEXEL0, 0, TEXEL1, 0, 0, 0, 0, PRIMITIVE, PRIMITIVE, ENVIRONMENT, COMBINED,
                      ENVIRONMENT, 0, 0, 0, COMBINED);
    gDPSetPrimColor(POLY_XLU_DISP++, 0, 0, SHOT_PRIM.r, SHOT_PRIM.g, SHOT_PRIM.b, SPHERE_ALPHA);
    gDPSetEnvColor(POLY_XLU_DISP++, SHOT_ENV.r, SHOT_ENV.g, SHOT_ENV.b, 255);
    for (s32 ring = 0; ring < SPHERE_RINGS; ring++) {
        gSPVertex(POLY_XLU_DISP++, reinterpret_cast<uintptr_t>(&vtx[ring * ringSize]), ringSize * 2, 0);
        for (s32 seg = 0; seg < SPHERE_SEGMENTS; seg++) {
            gSP2Triangles(POLY_XLU_DISP++, seg, seg + ringSize, seg + 1, 0, seg + 1, seg + ringSize, seg + ringSize + 1,
                          0);
        }
    }
    CLOSE_DISPS(play->state.gfxCtx);
    FrameInterpolation_RecordCloseChild();
}

// A fan of triangles over the drum's skin, its texture coordinates in world units so the noise tiles evenly.
[[nodiscard]] static Vtx* SkinVertices(PlayState* play) {
    Vtx* vtx = static_cast<Vtx*>(Graph_Alloc(play->state.gfxCtx, (SKIN_SEGMENTS + 1) * sizeof(Vtx)));
    const s16 y = static_cast<s16>(sDrum.center.y + SKIN_LIFT);
    vtx[0] = { { { static_cast<s16>(sDrum.center.x), y, static_cast<s16>(sDrum.center.z) },
                 0,
                 { 0, 0 },
                 { 255, 255, 255, 255 } } };
    for (s32 i = 0; i < SKIN_SEGMENTS; i++) {
        const s16 yaw = static_cast<s16>(i * (0x10000 / SKIN_SEGMENTS));
        const f32 dx = Math_SinS(yaw) * sDrum.radius;
        const f32 dz = Math_CosS(yaw) * sDrum.radius;
        const s16 s = static_cast<s16>(dx / SKIN_TILE * NOISE_TEX_SIZE * 32.0f);
        const s16 t = static_cast<s16>(dz / SKIN_TILE * NOISE_TEX_SIZE * 32.0f);
        vtx[i + 1] = { { { static_cast<s16>(sDrum.center.x + dx), y, static_cast<s16>(sDrum.center.z + dz) },
                         0,
                         { s, t },
                         { 255, 255, 255, 255 } } };
    }
    return vtx;
}

static void DrawSkin(PlayState* play, f32 strength) {
    const u32 frames = play->gameplayFrames;
    Vtx* vtx = SkinVertices(play);
    OPEN_DISPS(play->state.gfxCtx);
    Gfx_SetupDL_25Xlu(play->state.gfxCtx);
    gSPClearGeometryMode(POLY_XLU_DISP++, G_LIGHTING | G_CULL_BOTH | G_FOG);
    gDPSetRenderMode(POLY_XLU_DISP++, G_RM_PASS, G_RM_AA_ZB_XLU_SURF2);
    Matrix_Translate(0.0f, 0.0f, 0.0f, MTXMODE_NEW);
    gSPMatrix(POLY_XLU_DISP++, MATRIX_NEWMTX(play->state.gfxCtx), G_MTX_NOPUSH | G_MTX_LOAD | G_MTX_MODELVIEW);
    gDPLoadTextureBlock(POLY_XLU_DISP++, gEffUnknown12Tex, G_IM_FMT_I, G_IM_SIZ_8b, NOISE_TEX_SIZE, NOISE_TEX_SIZE, 0,
                        G_TX_NOMIRROR | G_TX_WRAP, G_TX_NOMIRROR | G_TX_WRAP, 5, 5, G_TX_NOLOD, G_TX_NOLOD);
    gDPLoadMultiBlock(POLY_XLU_DISP++, gEffUnknown12Tex, 0x100, 1, G_IM_FMT_I, G_IM_SIZ_8b, NOISE_TEX_SIZE,
                      NOISE_TEX_SIZE, 0, G_TX_NOMIRROR | G_TX_WRAP, G_TX_NOMIRROR | G_TX_WRAP, 5, 5, 1, 1);
    gSPDisplayList(POLY_XLU_DISP++,
                   Gfx_TwoTexScrollEx(play->state.gfxCtx, 0, (frames * 3) & 511, (frames * -5) & 511, NOISE_TEX_SIZE,
                                      NOISE_TEX_SIZE, 1, (frames * -4) & 511, (frames * 2) & 511, NOISE_TEX_SIZE,
                                      NOISE_TEX_SIZE, 3, -5, -4, 2));
    // The color blends red to purple by the layers' product; the glow's alpha follows the first layer.
    gDPSetCombineLERP(POLY_XLU_DISP++, TEXEL0, 0, TEXEL1, 0, TEXEL0, 0, PRIMITIVE, 0, PRIMITIVE, ENVIRONMENT, COMBINED,
                      ENVIRONMENT, 0, 0, 0, COMBINED);
    gDPSetPrimColor(POLY_XLU_DISP++, 0, 0, SKIN_PURPLE.r, SKIN_PURPLE.g, SKIN_PURPLE.b,
                    static_cast<u8>(SKIN_GLOW_ALPHA * strength));
    gDPSetEnvColor(POLY_XLU_DISP++, SKIN_RED.r, SKIN_RED.g, SKIN_RED.b, 255);
    gSPVertex(POLY_XLU_DISP++, reinterpret_cast<uintptr_t>(vtx), SKIN_SEGMENTS + 1, 0);
    for (s32 i = 1; i <= SKIN_SEGMENTS; i++) {
        gSP1Triangle(POLY_XLU_DISP++, 0, i, (i % SKIN_SEGMENTS) + 1, 0);
    }
    CLOSE_DISPS(play->state.gfxCtx);
}

[[nodiscard]] static f32 CrownRadius() {
    if (sCrownRadius <= 0.0f) {
        f32 radius = 0.0f;
        SamusGfxScan_ForEachVertex(ResourceMgr_LoadGfxByName(gWarpPortalDL), [&radius](u8 segment, const Vtx& vtx) {
            if (segment == CROWN_BASE_SEGMENT) {
                radius = std::max(radius, sqrtf(SQ(static_cast<f32>(vtx.v.ob[0])) + SQ(static_cast<f32>(vtx.v.ob[2]))));
            }
        });
        sCrownRadius = (radius > 1.0f) ? radius : CROWN_FALLBACK_RADIUS;
    }
    return sCrownRadius;
}

// One layer of the warp's crown, drawn the way the warp draws it: its base ring follows segment 0x0A's matrix and its
// tips segment 0x09's, raised and flared.
static void DrawCrownLayer(PlayState* play, f32 baseScale, f32 height, f32 flare, u32 scroll, u8 alpha) {
    OPEN_DISPS(play->state.gfxCtx);
    gDPSetPrimColor(POLY_XLU_DISP++, 0x00, 0x80, CROWN_PRIM.r, CROWN_PRIM.g, CROWN_PRIM.b, alpha);
    gDPSetEnvColor(POLY_XLU_DISP++, CROWN_ENV.r, CROWN_ENV.g, CROWN_ENV.b, 255);
    gSPSegment(POLY_XLU_DISP++, 0x08,
               reinterpret_cast<uintptr_t>(Gfx_TwoTexScrollEx(play->state.gfxCtx, 0, scroll & 0xFF, 0, 0x100, 0x100, 1,
                                                              scroll & 0xFF, 0, 0x100, 0x100, 10, -2, 10, -2)));
    Matrix_Translate(sDrum.center.x, sDrum.center.y + 1.0f, sDrum.center.z, MTXMODE_NEW);
    Matrix_Scale(baseScale, 1.0f, baseScale, MTXMODE_APPLY);
    gSPSegment(POLY_XLU_DISP++, 0x0A, reinterpret_cast<uintptr_t>(MATRIX_NEWMTX(play->state.gfxCtx)));
    Matrix_Translate(0.0f, height, 0.0f, MTXMODE_APPLY);
    Matrix_Scale(flare, 1.0f, flare, MTXMODE_APPLY);
    gSPSegment(POLY_XLU_DISP++, 0x09, reinterpret_cast<uintptr_t>(MATRIX_NEWMTX(play->state.gfxCtx)));
    gSPDisplayList(POLY_XLU_DISP++, reinterpret_cast<Gfx*>(const_cast<char*>(gWarpPortalDL)));
    CLOSE_DISPS(play->state.gfxCtx);
}

static void DrawRim(PlayState* play, f32 strength) {
    const f32 baseScale = sDrum.radius / CrownRadius();
    const u32 scroll = play->gameplayFrames * 10;
    const u8 alpha = static_cast<u8>(255 * strength);
    Gfx_SetupDL_25Xlu(play->state.gfxCtx);
    OPEN_DISPS(play->state.gfxCtx);
    gDPSetColorDither(POLY_XLU_DISP++, G_CD_DISABLE);
    gDPSetColorDither(POLY_XLU_DISP++, G_AD_NOTPATTERN | G_CD_MAGICSQ);
    CLOSE_DISPS(play->state.gfxCtx);
    FrameInterpolation_RecordOpenChild(&sDrum, 0);
    DrawCrownLayer(play, baseScale, CROWN_HEIGHT * strength, CROWN_FLARE, scroll, alpha);
    FrameInterpolation_RecordCloseChild();
    FrameInterpolation_RecordOpenChild(&sDrum, 1);
    DrawCrownLayer(play, baseScale, GLOW_HEIGHT * strength, GLOW_FLARE, scroll * 2, alpha);
    FrameInterpolation_RecordCloseChild();
}

// The head is unseen without the Lens, so the eye's green glow is drawn on its own, facing the camera.
// Where to draw something meant to cover the eye: pulled toward the camera, clear of the eye and its petals. Returns
// how much to shrink it so it keeps its size on screen.
[[nodiscard]] static f32 InFrontOfEye(PlayState* play, const Vec3f& eye, Vec3f& pos) {
    const Vec3f& camera = play->view.eye;
    const Vec3f toCamera = { camera.x - eye.x, camera.y - eye.y, camera.z - eye.z };
    const f32 distance = std::max(sqrtf(SQ(toCamera.x) + SQ(toCamera.y) + SQ(toCamera.z)), 1.0f);
    const f32 forward = std::min(EYE_GLOW_FORWARD / distance, EYE_GLOW_MAX_FORWARD_SHARE);
    pos = { eye.x + toCamera.x * forward, eye.y + toCamera.y * forward, eye.z + toCamera.z * forward };
    return 1.0f - forward;
}

static void DrawEyeGlow(PlayState* play, f32 glow) {
    const f32 pulse = 0.85f + 0.15f * sinf(play->gameplayFrames * 1.7f);
    Vec3f pos;
    const f32 scale = EYE_GLOW_SCALE * (0.3f + 0.7f * glow) * pulse * InFrontOfEye(play, sEye, pos);
    FrameInterpolation_RecordOpenChild(&sEye, 0);
    OPEN_DISPS(play->state.gfxCtx);
    Gfx_SetupDL_25Xlu(play->state.gfxCtx);
    gDPSetPrimColor(POLY_XLU_DISP++, 128, 128, EYE_GLOW_PRIM.r, EYE_GLOW_PRIM.g, EYE_GLOW_PRIM.b,
                    static_cast<u8>(255 * glow));
    gDPSetEnvColor(POLY_XLU_DISP++, EYE_GLOW_ENV.r, EYE_GLOW_ENV.g, EYE_GLOW_ENV.b, 255);
    Matrix_Translate(pos.x, pos.y, pos.z, MTXMODE_NEW);
    Matrix_Mult(&play->billboardMtxF, MTXMODE_APPLY);
    Matrix_RotateZ(play->gameplayFrames * 0.3f, MTXMODE_APPLY);
    Matrix_Scale(scale, scale, scale, MTXMODE_APPLY);
    gSPMatrix(POLY_XLU_DISP++, MATRIX_NEWMTX(play->state.gfxCtx), G_MTX_NOPUSH | G_MTX_LOAD | G_MTX_MODELVIEW);
    gSPDisplayList(POLY_XLU_DISP++, ResourceMgr_LoadGfxByName(gEffFlash1DL));
    CLOSE_DISPS(play->state.gfxCtx);
    FrameInterpolation_RecordCloseChild();
}

[[nodiscard]] static const Vtx* OverlayVertices() {
    static std::array<Vtx, OVERLAY_SEGMENTS + 1> sVtx = {};
    static bool sBuilt = false;
    if (!sBuilt) {
        sBuilt = true;
        sVtx[0] = { { { 0, 0, 0 }, 0, { 0, 0 }, { 255, 255, 255, 255 } } };
        for (s32 i = 0; i < OVERLAY_SEGMENTS; i++) {
            const s16 angle = static_cast<s16>(i * (0x10000 / OVERLAY_SEGMENTS));
            const f32 x = Math_CosS(angle);
            const f32 y = Math_SinS(angle);
            sVtx[i + 1] = { { { static_cast<s16>(x * OVERLAY_VTX_RADIUS), static_cast<s16>(y * OVERLAY_VTX_RADIUS), 0 },
                              0,
                              { static_cast<s16>(x * OVERLAY_TEX_SPAN * 32),
                                static_cast<s16>(y * OVERLAY_TEX_SPAN * 32) },
                              { 255, 255, 255, 0 } } };
        }
    }
    return sVtx.data();
}

void SamusBossBongoAttacks_DrawEyeOverlay(PlayState* play, const BossSst& head, bool exposed) {
    const f32 charge = EyeGlow();
    if ((charge <= 0.0f) && !exposed) {
        return;
    }
    const bool charging = charge > 0.0f;
    const f32 pulse = 0.5f + 0.5f * sinf(play->gameplayFrames * EXPOSED_PULSE_RATE);
    const u8 alpha =
        static_cast<u8>(charging ? CHARGE_OVERLAY_ALPHA * charge : EXPOSED_OVERLAY_ALPHA * (0.7f + 0.3f * pulse));
    const Color_RGB8& prim = charging ? CHARGE_OVERLAY_PRIM : EXPOSED_OVERLAY_PRIM;
    const Color_RGB8& env = charging ? CHARGE_OVERLAY_ENV : EXPOSED_OVERLAY_ENV;
    const u32 frames = play->gameplayFrames;
    Vec3f pos;
    const f32 scale = OVERLAY_RADIUS / OVERLAY_VTX_RADIUS * InFrontOfEye(play, ToVec3f(head.colliderCyl.dim.pos), pos);

    FrameInterpolation_RecordOpenChild(&head, 0);
    OPEN_DISPS(play->state.gfxCtx);
    Gfx_SetupDL_25Xlu(play->state.gfxCtx);
    gSPClearGeometryMode(POLY_XLU_DISP++, G_LIGHTING | G_CULL_BOTH | G_FOG);
    gSPSetGeometryMode(POLY_XLU_DISP++, G_SHADE | G_SHADING_SMOOTH);
    gDPSetRenderMode(POLY_XLU_DISP++, G_RM_PASS, G_RM_AA_ZB_XLU_SURF2);
    Matrix_Translate(pos.x, pos.y, pos.z, MTXMODE_NEW);
    Matrix_Mult(&play->billboardMtxF, MTXMODE_APPLY);
    Matrix_Scale(scale, scale, scale, MTXMODE_APPLY);
    gSPMatrix(POLY_XLU_DISP++, MATRIX_NEWMTX(play->state.gfxCtx), G_MTX_NOPUSH | G_MTX_LOAD | G_MTX_MODELVIEW);
    gDPLoadTextureBlock(POLY_XLU_DISP++, gEffUnknown12Tex, G_IM_FMT_I, G_IM_SIZ_8b, NOISE_TEX_SIZE, NOISE_TEX_SIZE, 0,
                        G_TX_NOMIRROR | G_TX_WRAP, G_TX_NOMIRROR | G_TX_WRAP, 5, 5, G_TX_NOLOD, G_TX_NOLOD);
    gDPLoadMultiBlock(POLY_XLU_DISP++, gEffUnknown12Tex, 0x100, 1, G_IM_FMT_I, G_IM_SIZ_8b, NOISE_TEX_SIZE,
                      NOISE_TEX_SIZE, 0, G_TX_NOMIRROR | G_TX_WRAP, G_TX_NOMIRROR | G_TX_WRAP, 5, 5, 1, 1);
    gSPDisplayList(POLY_XLU_DISP++,
                   Gfx_TwoTexScrollEx(play->state.gfxCtx, 0, (frames * 7) & 511, (frames * -9) & 511, NOISE_TEX_SIZE,
                                      NOISE_TEX_SIZE, 1, (frames * -6) & 511, (frames * 8) & 511, NOISE_TEX_SIZE,
                                      NOISE_TEX_SIZE, 7, -9, -6, 8));
    // The color blends between the two by the layers' product; the alpha is the first layer, faded toward the rim.
    gDPSetCombineLERP(POLY_XLU_DISP++, TEXEL0, 0, TEXEL1, 0, TEXEL0, 0, SHADE, 0, PRIMITIVE, ENVIRONMENT, COMBINED,
                      ENVIRONMENT, COMBINED, 0, PRIMITIVE, 0);
    gDPSetPrimColor(POLY_XLU_DISP++, 0, 0, prim.r, prim.g, prim.b, alpha);
    gDPSetEnvColor(POLY_XLU_DISP++, env.r, env.g, env.b, 255);
    gSPVertex(POLY_XLU_DISP++, reinterpret_cast<uintptr_t>(OverlayVertices()), OVERLAY_SEGMENTS + 1, 0);
    for (s32 i = 1; i <= OVERLAY_SEGMENTS; i++) {
        gSP1Triangle(POLY_XLU_DISP++, 0, i, (i % OVERLAY_SEGMENTS) + 1, 0);
    }
    CLOSE_DISPS(play->state.gfxCtx);
    FrameInterpolation_RecordCloseChild();
}

static void DrawBeam(PlayState* play) {
    FrameInterpolation_RecordOpenChild(&sBeam, 0);
    SamusBeam_DrawRay(play, BeamTail(), sBeam.head, BEAM_CORE_HALF_WIDTH, BEAM_GLOW_HALF_WIDTH, BEAM_CORE, BEAM_GLOW,
                      255);
    FrameInterpolation_RecordCloseChild();
    if (sBeam.landed) {
        return;
    }
    FrameInterpolation_RecordOpenChild(&sBeam, 1);
    OPEN_DISPS(play->state.gfxCtx);
    Gfx_SetupDL_25Xlu2(play->state.gfxCtx);
    gDPSetPrimColor(POLY_XLU_DISP++, 0, 0, BEAM_CORE.r, BEAM_CORE.g, BEAM_CORE.b, 255);
    gDPSetEnvColor(POLY_XLU_DISP++, BEAM_GLOW.r, BEAM_GLOW.g, BEAM_GLOW.b, 255);
    Matrix_Translate(sBeam.head.x, sBeam.head.y, sBeam.head.z, MTXMODE_NEW);
    Matrix_Mult(&play->billboardMtxF, MTXMODE_APPLY);
    Matrix_RotateZ(((play->gameplayFrames & 0xFF) * 4000) * (M_PI / 0x8000), MTXMODE_APPLY);
    Matrix_Scale(BEAM_HEAD_SCALE, BEAM_HEAD_SCALE, BEAM_HEAD_SCALE, MTXMODE_APPLY);
    gSPMatrix(POLY_XLU_DISP++, MATRIX_NEWMTX(play->state.gfxCtx), G_MTX_NOPUSH | G_MTX_LOAD | G_MTX_MODELVIEW);
    gSPDisplayList(POLY_XLU_DISP++, ResourceMgr_LoadGfxByName(gEffSparklesDL));
    CLOSE_DISPS(play->state.gfxCtx);
    FrameInterpolation_RecordCloseChild();
}

void SamusBossBongoAttacks_Draw(PlayState* play, const BossSst& hand) {
    if (hand.actor.params == BONGO_LEFT_HAND) {
        if ((sCurse != CursePhase::Off) && sDrum.measured) {
            const f32 strength = CurseStrength();
            DrawSkin(play, strength);
            DrawRim(play, strength);
        }
        if (IsEyeCharging()) {
            DrawEyeGlow(play, EyeGlow());
        }
        if (sBeam.active) {
            DrawBeam(play);
        }
    }
    for (s32 i = 0; i < MAX_SHOTS; i++) {
        if (sShots[i].active && (sShots[i].hand == hand.actor.params)) {
            DrawShot(play, sShots[i], i);
        }
    }
}
