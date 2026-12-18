#include <algorithm>
#include <cmath>
#include <iterator>
#include <limits>

#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusMorphaMaze.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/MorphBall.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusBombs.h"
#include "soh/ResourceManagerHelpers.h"
#include "soh/frame_interpolation.h"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "variables.h"
#include "objects/object_mo/object_mo.h"
#include "overlays/actors/ovl_Boss_Mo/z_boss_mo.h"
#include "overlays/actors/ovl_En_Bom/z_en_bom.h"
s32 BossMo_NearLand(Vec3f* pos, f32 margin);
void BossMo_SpawnRipple(void* effect, Vec3f* pos, f32 scale, f32 maxScale, s16 maxAlpha, s16 partLimit, u8 type);
void BossMo_SpawnDroplet(s16 type, void* effect, Vec3f* pos, Vec3f* vel, f32 scale);
extern PlayState* gPlayState;
}

namespace {

static constexpr s32 MAX_POINTS = 8;
static constexpr s32 SAMPLES_PER_SPAN = 12;
static constexpr s32 MAX_SAMPLES = (MAX_POINTS - 1) * SAMPLES_PER_SPAN + 1;
static constexpr s32 MAX_STOPS = MAX_POINTS;
static constexpr s32 MAX_VERTICES = 24;
static constexpr s32 MAX_MEMBERSHIPS = 4;
static constexpr s32 MAX_EGGS = 3;
static constexpr s32 MAX_PINNED_BOMBS = 4;

// A tube rises out of the water at its first point and ends at its last, a mouth on the walkway. Tubes cross where
// they share a point.
struct TubeShape {
    s32 count;
    Vec3f points[MAX_POINTS];
};

struct Stop {
    f32 s;
    s32 vertex;
};

struct Tube {
    BossMo* actor = nullptr;
    s32 sampleCount = 0;
    Vec3f samples[MAX_SAMPLES] = {};
    f32 sampleS[MAX_SAMPLES] = {};
    f32 length = 0.0f;
    // The ball stays out of the water at the root.
    f32 ballMinS = 0.0f;
    s32 stopCount = 0;
    Stop stops[MAX_STOPS] = {};
};

struct Membership {
    s32 tube;
    s32 stop;
};

struct Vertex {
    Vec3f pos = { 0.0f, 0.0f, 0.0f };
    s32 count = 0;
    Membership members[MAX_MEMBERSHIPS] = {};
};

// Somewhere on a tube, moving toward its tip when `dir` is 1.
struct Rider {
    s32 tube = 0;
    f32 s = 0.0f;
    f32 speed = 0.0f;
    s32 dir = 1;
};

enum class Arrival : u8 {
    Diving,
    Hidden,
    Riding,
    Cowering,
    Leaping,
};

struct PinnedBomb {
    Actor* actor = nullptr;
    Vec3f pos = { 0.0f, 0.0f, 0.0f };
    bool seen = false;
};

struct Egg {
    bool active = false;
    Vec3f pos = { 0.0f, 0.0f, 0.0f };
    s16 fuse = 0;
};

} // namespace

static constexpr TubeShape TUBE_SHAPES[] = {
    { 7,
      { { -360.0f, -60.0f, -360.0f },
        { -360.0f, 40.0f, -360.0f },
        { -300.0f, 150.0f, -280.0f },
        { 0.0f, 230.0f, -180.0f },
        { 180.0f, 170.0f, 0.0f },
        { 360.0f, 110.0f, 180.0f },
        { 510.0f, 15.0f, 260.0f } } },
    { 7,
      { { 360.0f, -60.0f, -360.0f },
        { 360.0f, 40.0f, -360.0f },
        { 300.0f, 150.0f, -280.0f },
        { 0.0f, 230.0f, -180.0f },
        { -180.0f, 190.0f, 0.0f },
        { -360.0f, 110.0f, 180.0f },
        { -510.0f, 15.0f, 260.0f } } },
    { 7,
      { { -360.0f, -60.0f, 360.0f },
        { -360.0f, 40.0f, 360.0f },
        { -300.0f, 150.0f, 300.0f },
        { -180.0f, 190.0f, 0.0f },
        { 0.0f, 210.0f, 180.0f },
        { 180.0f, 110.0f, 360.0f },
        { 260.0f, 15.0f, 510.0f } } },
    { 7,
      { { 360.0f, -60.0f, 360.0f },
        { 360.0f, 40.0f, 360.0f },
        { 300.0f, 150.0f, 300.0f },
        { 0.0f, 210.0f, 180.0f },
        { 180.0f, 170.0f, 0.0f },
        { 300.0f, 110.0f, -330.0f },
        { 300.0f, 15.0f, -510.0f } } },
    { 7,
      { { 0.0f, -60.0f, 360.0f },
        { 0.0f, 40.0f, 360.0f },
        { 0.0f, 210.0f, 180.0f },
        { 0.0f, 280.0f, 0.0f },
        { 0.0f, 230.0f, -180.0f },
        { 0.0f, 110.0f, -330.0f },
        { 0.0f, 15.0f, -510.0f } } },
};
static constexpr s32 TUBE_COUNT = static_cast<s32>(std::size(TUBE_SHAPES));

static constexpr s32 NODES = 39;
static constexpr s32 LAST_NODE = NODES - 1;
static constexpr f32 GROW_STEP = 1.0f / 60.0f;
static constexpr f32 TUBE_ALPHA = 150.0f;
static constexpr f32 TUBE_ALPHA_STEP = 5.0f;
static constexpr f32 TUBE_WIDTH = 1.4f;
static constexpr f32 BULGE_WIDTH = 1.0f;
static constexpr f32 BULGE_REACH = 60.0f;
static constexpr f32 SAME_POINT = 1.0f;
// While the ball is outside, the mouths breathe and draw sparkles in, harder near a rolling ball, to show they take it.
static constexpr f32 MOUTH_FLARE = 1.2f;
static constexpr f32 MOUTH_FLARE_REACH = 90.0f;
static constexpr f32 MOUTH_BREATH_RATE = 0.12f;
static constexpr f32 MOUTH_EAGER_DISTANCE = 300.0f;
static constexpr f32 MOUTH_IDLE_SHARE = 0.4f;
static constexpr u32 LURE_INTERVAL = 4;
static constexpr u32 EAGER_LURE_INTERVAL = 2;
static constexpr f32 LURE_SPREAD = 70.0f;
static constexpr f32 LURE_FRAMES = 10.0f;
static constexpr s16 LURE_SCALE = 1200;
static constexpr s16 LURE_LIFE = 12;

static constexpr f32 STICK_MAX = 60.0f;
static constexpr f32 RAIL_ACCEL = 0.7f;
static constexpr f32 RAIL_DRAG = 0.94f;
static constexpr f32 RAIL_GRAVITY = 0.3f;
static constexpr f32 RAIL_MAX_SPEED = 9.0f;
// On a tube this steep the stick keeps the ball rolling the way it goes; flatter, it rolls the way the stick points.
static constexpr f32 STEEP_FLAT = 0.35f;
static constexpr f32 SWITCH_MIN_STICK = 0.3f;
static constexpr f32 CONTINUE_BIAS = 0.25f;
static constexpr f32 BALL_WATER_CLEARANCE = 30.0f;
static constexpr f32 MOUTH_REACH = 45.0f;
static constexpr f32 ENTRY_SPEED = 4.0f;
static constexpr s16 ENTRY_COOLDOWN_FRAMES = 45;
static constexpr f32 EXIT_MIN_SPEED = 4.0f;
static constexpr f32 EXIT_RISE = 5.0f;
static constexpr f32 BLOCK_DISTANCE = 35.0f;

static constexpr f32 FLEE_SPEED = 5.5f;
static constexpr f32 WANDER_SPEED = 3.0f;
static constexpr f32 DIVE_SPEED = 5.0f;
static constexpr f32 DIVE_FLOOR_Y = -250.0f;
static constexpr s16 DIVE_FRAMES = 25;
static constexpr s16 HIDDEN_FRAMES = 8;
// Hit with nowhere to go but past the ball, it cowers, leaps out into the deep water and comes up another tube.
static constexpr s16 COWER_FRAMES = 15;
static constexpr f32 COWER_SHAKE = 4.0f;
static constexpr s16 LEAP_FRAMES = 24;
static constexpr f32 LEAP_HEIGHT = 90.0f;
static constexpr s16 FLED_HIDDEN_FRAMES = 30;
static constexpr f32 LANE_STEP = 180.0f;
static constexpr s32 LANE_REACH = 2;
static constexpr u8 MO_FX_SMALL_RIPPLE = 1;
static constexpr s16 MO_FX_SPLASH = 4;
static constexpr s32 SPLASH_DROPS = 10;
static constexpr s16 EFFECT_LIMIT = 290;
static constexpr f32 BOMB_TRIGGER_DISTANCE = 50.0f;
static constexpr f32 BOMB_PIN_REACH = 40.0f;
// It keeps back from the mouths, out of reach from the walkway.
static constexpr f32 NUCLEUS_MOUTH_GAP = 80.0f;

static constexpr s16 EGG_INTERVAL = 100;
static constexpr f32 EGG_INTERVAL_SPREAD = 60.0f;
static constexpr s16 EGG_FUSE = 90;
static constexpr s16 EGG_FLASH_FRAMES = 30;
static constexpr f32 EGG_TOUCH = 30.0f;
static constexpr f32 EGG_BLAST = 90.0f;
static constexpr f32 EGG_SCALE = 0.0035f;
// Vanilla squashes the nucleus out of the water; in the tubes it stays round, inside a red shell the grapple can't
// catch.
static constexpr f32 NUCLEUS_SCALE = 0.008f;
static constexpr f32 BARRIER_SCALE = 0.013f;
static constexpr Color_RGB8 BARRIER_COLOR = { 255, 40, 30 };
static constexpr f32 BARRIER_ALPHA = 110.0f;
static constexpr f32 BARRIER_PULSE = 40.0f;
static constexpr f32 BARRIER_PULSE_RATE = 0.15f;
static constexpr s16 EGG_EXPLOSION_SCALE = 60;
static constexpr s16 EGG_EXPLOSION_STEP = 15;
static constexpr f32 EJECT_SPEED = 10.0f;
static constexpr f32 EJECT_RISE = 10.0f;
static constexpr u32 EGG_DAMAGE = 0x10;
static constexpr f32 LANDING_DISTANCE = 250.0f;
static constexpr s32 LANDING_DIRECTIONS = 16;

static bool sActive = false;
static f32 sGrowth = 0.0f;
static Tube sTubes[TUBE_COUNT];
static s32 sVertexCount = 0;
static Vertex sVertices[MAX_VERTICES];
static bool sBallInside = false;
static Rider sBall;
static s16 sEntryCooldown = 0;
static Arrival sArrival = Arrival::Diving;
static s16 sArrivalFrames = 0;
static Rider sNucleus;
static s32 sFledTube = -1;
static Vec3f sLeapFrom = { 0.0f, 0.0f, 0.0f };
static Vec3f sLeapTo = { 0.0f, 0.0f, 0.0f };
static f32 sWaterY = 0.0f;
static s16 sEggTimer = 0;
static Egg sEggs[MAX_EGGS];
static PinnedBomb sPinnedBombs[MAX_PINNED_BOMBS];
static f32 sBallDistance[MAX_VERTICES];

[[nodiscard]] static Vec3f Lerp(const Vec3f& a, const Vec3f& b, f32 t) {
    return { a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t };
}

[[nodiscard]] static f32 Distance(const Vec3f& a, const Vec3f& b) {
    return std::sqrt((b.x - a.x) * (b.x - a.x) + (b.y - a.y) * (b.y - a.y) + (b.z - a.z) * (b.z - a.z));
}

[[nodiscard]] static f32 Dot(const Vec3f& a, const Vec3f& b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

[[nodiscard]] static Vec3f CatmullRom(const Vec3f& p0, const Vec3f& p1, const Vec3f& p2, const Vec3f& p3, f32 t) {
    const f32 t2 = t * t;
    const f32 t3 = t2 * t;
    const auto blend = [&](f32 a, f32 b, f32 c, f32 d) {
        return 0.5f * ((2.0f * b) + (-a + c) * t + (2.0f * a - 5.0f * b + 4.0f * c - d) * t2 +
                       (-a + 3.0f * b - 3.0f * c + d) * t3);
    };
    return { blend(p0.x, p1.x, p2.x, p3.x), blend(p0.y, p1.y, p2.y, p3.y), blend(p0.z, p1.z, p2.z, p3.z) };
}

[[nodiscard]] static Vec3f PointAt(const Tube& tube, f32 s) {
    s = std::clamp(s, 0.0f, tube.length);
    for (s32 i = 1; i < tube.sampleCount; i++) {
        if (s <= tube.sampleS[i]) {
            const f32 span = tube.sampleS[i] - tube.sampleS[i - 1];
            const f32 t = (span > 0.0f) ? (s - tube.sampleS[i - 1]) / span : 0.0f;
            return Lerp(tube.samples[i - 1], tube.samples[i], t);
        }
    }
    return tube.samples[tube.sampleCount - 1];
}

[[nodiscard]] static Vec3f TangentAt(const Tube& tube, f32 s) {
    const f32 step = 4.0f;
    const Vec3f ahead = PointAt(tube, std::min(s + step, tube.length));
    const Vec3f behind = PointAt(tube, std::max(s - step, 0.0f));
    const f32 length = std::max(0.01f, Distance(ahead, behind));
    return { (ahead.x - behind.x) / length, (ahead.y - behind.y) / length, (ahead.z - behind.z) / length };
}

static s32 FindOrAddVertex(const Vec3f& pos) {
    for (s32 i = 0; i < sVertexCount; i++) {
        if (Distance(sVertices[i].pos, pos) < SAME_POINT) {
            return i;
        }
    }
    if (sVertexCount >= MAX_VERTICES) {
        return MAX_VERTICES - 1;
    }
    sVertices[sVertexCount] = { .pos = pos };
    return sVertexCount++;
}

static void BuildTube(s32 index) {
    const TubeShape& shape = TUBE_SHAPES[index];
    Tube& tube = sTubes[index];
    tube.sampleCount = 0;
    tube.stopCount = 0;
    f32 s = 0.0f;
    for (s32 span = 0; span < shape.count - 1; span++) {
        const Vec3f& p0 = shape.points[std::max(span - 1, 0)];
        const Vec3f& p1 = shape.points[span];
        const Vec3f& p2 = shape.points[span + 1];
        const Vec3f& p3 = shape.points[std::min(span + 2, shape.count - 1)];
        for (s32 i = (span == 0) ? 0 : 1; i <= SAMPLES_PER_SPAN; i++) {
            const Vec3f point = CatmullRom(p0, p1, p2, p3, static_cast<f32>(i) / SAMPLES_PER_SPAN);
            if (tube.sampleCount > 0) {
                s += Distance(tube.samples[tube.sampleCount - 1], point);
            }
            tube.samples[tube.sampleCount] = point;
            tube.sampleS[tube.sampleCount] = s;
            tube.sampleCount++;
        }
    }
    tube.length = s;
    tube.ballMinS = tube.length;
    const f32 waterLevel = gPlayState->colCtx.colHeader->waterBoxes[0].ySurface;
    for (s32 i = 0; i < tube.sampleCount; i++) {
        if (tube.samples[i].y >= waterLevel + BALL_WATER_CLEARANCE) {
            tube.ballMinS = tube.sampleS[i];
            break;
        }
    }
    for (s32 point = 0; point < shape.count; point++) {
        // The second point only lifts the tube out of the water.
        if (point == 1) {
            continue;
        }
        const s32 vertex = FindOrAddVertex(shape.points[point]);
        const s32 stop = tube.stopCount++;
        tube.stops[stop] = { tube.sampleS[point * SAMPLES_PER_SPAN], vertex };
        Vertex& v = sVertices[vertex];
        if (v.count < MAX_MEMBERSHIPS) {
            v.members[v.count++] = { index, stop };
        }
    }
}

static void BuildMaze() {
    sVertexCount = 0;
    for (s32 i = 0; i < TUBE_COUNT; i++) {
        BuildTube(i);
    }
}

[[nodiscard]] static bool IsJunction(s32 vertex) {
    return sVertices[vertex].count > 1;
}

// Shortest distances through the tubes from the ball to every stop.
static void MeasureFromBall() {
    std::fill(std::begin(sBallDistance), std::end(sBallDistance), std::numeric_limits<f32>::max());
    if (!sBallInside) {
        return;
    }
    const Tube& tube = sTubes[sBall.tube];
    for (s32 k = 0; k < tube.stopCount; k++) {
        const f32 gap = std::abs(tube.stops[k].s - sBall.s);
        const bool adjacent =
            ((k + 1 < tube.stopCount) && (tube.stops[k].s <= sBall.s) && (sBall.s <= tube.stops[k + 1].s)) ||
            ((k > 0) && (tube.stops[k - 1].s <= sBall.s) && (sBall.s <= tube.stops[k].s));
        if (adjacent) {
            sBallDistance[tube.stops[k].vertex] = std::min(sBallDistance[tube.stops[k].vertex], gap);
        }
    }
    for (s32 pass = 0; pass < sVertexCount; pass++) {
        for (const Tube& other : sTubes) {
            for (s32 k = 0; k + 1 < other.stopCount; k++) {
                const s32 a = other.stops[k].vertex;
                const s32 b = other.stops[k + 1].vertex;
                const f32 length = other.stops[k + 1].s - other.stops[k].s;
                sBallDistance[b] = std::min(sBallDistance[b], sBallDistance[a] + length);
                sBallDistance[a] = std::min(sBallDistance[a], sBallDistance[b] + length);
            }
        }
    }
}

// Where the nucleus turns at a stop: above the water at a root, and back from the walkway at a mouth.
[[nodiscard]] static f32 NucleusStopS(const Tube& tube, s32 stop) {
    if (stop == 0) {
        return std::max(tube.stops[0].s, tube.ballMinS);
    }
    if (stop == tube.stopCount - 1) {
        return tube.length - NUCLEUS_MOUTH_GAP;
    }
    return tube.stops[stop].s;
}

[[nodiscard]] static bool BallBetween(s32 tube, f32 from, f32 to) {
    return sBallInside && (sBall.tube == tube) && (std::min(from, to) <= sBall.s) && (sBall.s <= std::max(from, to));
}

// At a stop, the nucleus takes the way that leads farthest from the ball, or any way while the ball is outside.
static void ChooseWay(const Membership& arrivedAt) {
    const Vertex& vertex = sVertices[sTubes[arrivedAt.tube].stops[arrivedAt.stop].vertex];
    f32 bestScore = -std::numeric_limits<f32>::max();
    Rider best = sNucleus;
    best.dir = -sNucleus.dir;
    for (s32 m = 0; m < vertex.count; m++) {
        const Membership& member = vertex.members[m];
        const Tube& tube = sTubes[member.tube];
        for (s32 dir = -1; dir <= 1; dir += 2) {
            const s32 next = member.stop + dir;
            if ((next < 0) || (next >= tube.stopCount)) {
                continue;
            }
            const bool reverse = (member.tube == sNucleus.tube) && (dir == -sNucleus.dir);
            const f32 from = NucleusStopS(tube, member.stop);
            const f32 to = NucleusStopS(tube, next);
            f32 score = sBallInside ? sBallDistance[tube.stops[next].vertex] : Rand_ZeroFloat(100.0f);
            if (BallBetween(member.tube, from, to)) {
                score = -1.0e6f;
            }
            if (reverse) {
                score -= 1.0e5f;
            }
            if (score > bestScore) {
                bestScore = score;
                best = { .tube = member.tube,
                         .s = (member.tube == sNucleus.tube) ? sNucleus.s : from,
                         .speed = 0.0f,
                         .dir = dir };
            }
        }
    }
    sNucleus = best;
}

[[nodiscard]] static s32 NextStop(const Tube& tube, f32 s, s32 dir) {
    if (dir > 0) {
        for (s32 k = 0; k < tube.stopCount; k++) {
            if (NucleusStopS(tube, k) > s + 0.01f) {
                return k;
            }
        }
        return tube.stopCount - 1;
    }
    for (s32 k = tube.stopCount - 1; k >= 0; k--) {
        if (NucleusStopS(tube, k) < s - 0.01f) {
            return k;
        }
    }
    return 0;
}

static void MoveNucleus() {
    const Tube& tube = sTubes[sNucleus.tube];
    const s32 next = NextStop(tube, sNucleus.s, sNucleus.dir);
    const f32 stopS = NucleusStopS(tube, next);
    if (BallBetween(sNucleus.tube, sNucleus.s, stopS)) {
        sNucleus.dir = -sNucleus.dir;
        return;
    }
    const f32 speed = sBallInside ? FLEE_SPEED : WANDER_SPEED;
    const f32 target = std::min(stopS, sGrowth * tube.length);
    const f32 step = std::min(speed, std::abs(target - sNucleus.s));
    sNucleus.s += step * ((target >= sNucleus.s) ? 1.0f : -1.0f);
    if ((std::abs(sNucleus.s - stopS) < 0.01f) && (sGrowth >= 1.0f)) {
        ChooseWay({ sNucleus.tube, next });
    }
}

// Toward a walkway or a column top.
[[nodiscard]] static s16 LandingYaw(const Vec3f& from) {
    const s16 outward = Math_Atan2S(from.z, from.x);
    for (s32 i = 0; i < LANDING_DIRECTIONS; i++) {
        const s32 turn = ((i + 1) / 2) * ((i % 2 == 0) ? 1 : -1);
        const s16 yaw = static_cast<s16>(outward + turn * (0x10000 / LANDING_DIRECTIONS));
        Vec3f landing = { from.x + Math_SinS(yaw) * LANDING_DISTANCE, 0.0f,
                          from.z + Math_CosS(yaw) * LANDING_DISTANCE };
        if (BossMo_NearLand(&landing, 0.0f)) {
            return yaw;
        }
    }
    return outward;
}

[[nodiscard]] static Vec3f StickDirection(PlayState* play, f32* strength) {
    f32 magnitude;
    s16 angle;
    func_80077D10(&magnitude, &angle, &play->state.input[0]);
    *strength = std::min(magnitude / STICK_MAX, 1.0f);
    const s16 yaw = static_cast<s16>(Camera_GetInputDirYaw(GET_ACTIVE_CAM(play)) + angle);
    return { Math_SinS(yaw) * *strength, 0.0f, Math_CosS(yaw) * *strength };
}

[[nodiscard]] static f32 Drive(const Vec3f& tangent, const Vec3f& stick, f32 strength, f32 speed) {
    const f32 flat = std::hypot(tangent.x, tangent.z);
    if (flat < STEEP_FLAT) {
        return (speed < 0.0f) ? -strength : strength;
    }
    return (stick.x * tangent.x + stick.z * tangent.z) / flat;
}

static void LeaveThroughMouth(Player& player, const Tube& tube) {
    const Vec3f tangent = TangentAt(tube, tube.length);
    sBallInside = false;
    sEntryCooldown = ENTRY_COOLDOWN_FRAMES;
    player.yaw = Math_Atan2S(tangent.z, tangent.x);
    player.linearVelocity = std::max(std::abs(sBall.speed), EXIT_MIN_SPEED);
    player.actor.velocity.y = EXIT_RISE;
}

// Crossing a junction, the ball takes the tube the stick points along most.
static bool TakeJunction(s32 stop, f32 leftover, const Vec3f& stick, f32 strength) {
    const Tube& tube = sTubes[sBall.tube];
    const Vertex& vertex = sVertices[tube.stops[stop].vertex];
    if (strength < SWITCH_MIN_STICK) {
        return false;
    }
    const s32 heading = (sBall.speed >= 0.0f) ? 1 : -1;
    const Vec3f ahead = TangentAt(tube, tube.stops[stop].s);
    f32 bestScore = CONTINUE_BIAS + Dot(stick, ahead) * static_cast<f32>(heading);
    const Membership* bestMember = nullptr;
    s32 bestDir = heading;
    for (s32 m = 0; m < vertex.count; m++) {
        const Membership& member = vertex.members[m];
        if (member.tube == sBall.tube) {
            continue;
        }
        const Tube& other = sTubes[member.tube];
        const Vec3f along = TangentAt(other, other.stops[member.stop].s);
        for (s32 dir = -1; dir <= 1; dir += 2) {
            const s32 next = member.stop + dir;
            if ((next < 0) || (next >= other.stopCount)) {
                continue;
            }
            const f32 score = Dot(stick, along) * static_cast<f32>(dir);
            if (score > bestScore) {
                bestScore = score;
                bestMember = &member;
                bestDir = dir;
            }
        }
    }
    if (bestMember == nullptr) {
        return false;
    }
    const Tube& other = sTubes[bestMember->tube];
    sBall.tube = bestMember->tube;
    sBall.s = std::clamp(other.stops[bestMember->stop].s + leftover * static_cast<f32>(bestDir), other.ballMinS,
                         other.length);
    sBall.speed = std::abs(sBall.speed) * static_cast<f32>(bestDir);
    return true;
}

static void RollBall(PlayState* play, Player& player) {
    f32 strength;
    const Vec3f stick = StickDirection(play, &strength);
    const Tube& tube = sTubes[sBall.tube];
    const Vec3f tangent = TangentAt(tube, sBall.s);
    if (strength > 0.0f) {
        sBall.speed += Drive(tangent, stick, strength, sBall.speed) * RAIL_ACCEL;
    } else {
        sBall.speed *= RAIL_DRAG;
    }
    sBall.speed -= tangent.y * RAIL_GRAVITY;
    sBall.speed = std::clamp(sBall.speed, -RAIL_MAX_SPEED, RAIL_MAX_SPEED);

    const f32 from = sBall.s;
    const f32 to = from + sBall.speed;
    for (s32 k = 1; k < tube.stopCount - 1; k++) {
        const f32 at = tube.stops[k].s;
        const bool crossed = (from < at) ? (to >= at) : ((from > at) && (to <= at));
        if (crossed && IsJunction(tube.stops[k].vertex) && TakeJunction(k, std::abs(to - at), stick, strength)) {
            return;
        }
    }
    if (to >= tube.length) {
        LeaveThroughMouth(player, tube);
        return;
    }
    sBall.s = to;
    if (sBall.s < tube.ballMinS) {
        sBall.s = tube.ballMinS;
        sBall.speed = 0.0f;
    }
    if ((sNucleus.tube == sBall.tube) && (std::abs(sBall.s - sNucleus.s) < BLOCK_DISTANCE) &&
        (sArrival == Arrival::Riding)) {
        sBall.s = std::clamp(sNucleus.s + ((from < sNucleus.s) ? -BLOCK_DISTANCE : BLOCK_DISTANCE), tube.ballMinS,
                             tube.length);
        sBall.speed = 0.0f;
    }
}

static void TryEnter(const Player& player) {
    if (sEntryCooldown > 0) {
        sEntryCooldown--;
        return;
    }
    if ((sGrowth < 1.0f) || !MorphBall_IsActive() || (MorphBall_GetView().phase != MorphBallPhase::Rolling) ||
        (player.actor.parent != nullptr)) {
        return;
    }
    const Vec3f center = MorphBall_GetView().center;
    for (s32 i = 0; i < TUBE_COUNT; i++) {
        const Tube& tube = sTubes[i];
        if (Distance(center, tube.samples[tube.sampleCount - 1]) < MOUTH_REACH) {
            sBallInside = true;
            sBall = { .tube = i, .s = tube.length - 1.0f, .speed = -ENTRY_SPEED };
            if (tube.actor != nullptr) {
                Sfx_PlaySfxAtPos(&tube.actor->tentTipPos, NA_SE_EN_MOFER_CATCH);
            }
            return;
        }
    }
}

static void Eject(PlayState* play, BossMo& core) {
    const Vec3f center = PointAt(sTubes[sBall.tube], sBall.s);
    sBallInside = false;
    sEntryCooldown = ENTRY_COOLDOWN_FRAMES;
    Actor_SetPlayerKnockbackLarge(play, &core.actor, EJECT_SPEED, LandingYaw(center), EJECT_RISE, EGG_DAMAGE);
}

static void LayEgg() {
    for (Egg& egg : sEggs) {
        if (!egg.active) {
            egg = { .active = true, .pos = PointAt(sTubes[sNucleus.tube], sNucleus.s), .fuse = EGG_FUSE };
            Sfx_PlaySfxAtPos(&egg.pos, NA_SE_EN_MOFER_CORE_SMJUMP);
            return;
        }
    }
}

static void UpdateEggs(PlayState* play, BossMo& core) {
    if (sBallInside && (sArrival == Arrival::Riding) && (--sEggTimer <= 0)) {
        sEggTimer = static_cast<s16>(EGG_INTERVAL + Rand_ZeroFloat(EGG_INTERVAL_SPREAD));
        LayEgg();
    }
    for (Egg& egg : sEggs) {
        if (!egg.active) {
            continue;
        }
        const Vec3f ball = sBallInside ? PointAt(sTubes[sBall.tube], sBall.s) : Vec3f{ 0.0f, 0.0f, 0.0f };
        if (sBallInside && (Distance(ball, egg.pos) < EGG_TOUCH)) {
            egg.fuse = 0;
        }
        if (egg.fuse-- > 0) {
            continue;
        }
        egg.active = false;
        Vec3f zero = { 0.0f, 0.0f, 0.0f };
        EffectSsBomb2_SpawnLayered(play, &egg.pos, &zero, &zero, EGG_EXPLOSION_SCALE, EGG_EXPLOSION_STEP);
        Sfx_PlaySfxAtPos(&egg.pos, NA_SE_IT_BOMB_EXPLOSION);
        if (sBallInside && (Distance(ball, egg.pos) < EGG_BLAST)) {
            Eject(play, core);
        }
    }
}

[[nodiscard]] static PinnedBomb* FindPin(const Actor* actor) {
    for (PinnedBomb& pin : sPinnedBombs) {
        if ((pin.actor != nullptr) && (pin.actor == actor)) {
            return &pin;
        }
    }
    return nullptr;
}

// A bomb laid in a tube stays where it was laid instead of falling through.
static void PinBomb(Actor& actor, const Vec3f& ball) {
    PinnedBomb* pin = FindPin(&actor);
    if (pin == nullptr) {
        if (!sBallInside || (Distance(actor.world.pos, ball) > BOMB_PIN_REACH)) {
            return;
        }
        pin = FindPin(nullptr);
        if (pin == nullptr) {
            return;
        }
        *pin = { .actor = &actor, .pos = actor.world.pos };
    }
    pin->seen = true;
    actor.world.pos = pin->pos;
    actor.velocity = { 0.0f, 0.0f, 0.0f };
    actor.speedXZ = 0.0f;
    actor.gravity = 0.0f;
}

// Bombs laid in the tubes wait for the nucleus and go off as it reaches them.
static void UpdateBombs(PlayState* play, const Vec3f& nucleus) {
    for (PinnedBomb& pin : sPinnedBombs) {
        pin.seen = false;
    }
    const Vec3f ball = sBallInside ? PointAt(sTubes[sBall.tube], sBall.s) : Vec3f{ 0.0f, 0.0f, 0.0f };
    for (Actor* actor = play->actorCtx.actorLists[ACTORCAT_EXPLOSIVE].head; actor != nullptr; actor = actor->next) {
        if (!SamusBombs_IsSamusBomb(*actor) || (actor->params != BOMB_BODY)) {
            continue;
        }
        PinBomb(*actor, ball);
        EnBom& bomb = *reinterpret_cast<EnBom*>(actor);
        if ((sArrival == Arrival::Riding) && (bomb.timer > 1) &&
            (Distance(actor->world.pos, nucleus) < BOMB_TRIGGER_DISTANCE)) {
            bomb.timer = 1;
        }
    }
    for (PinnedBomb& pin : sPinnedBombs) {
        if (!pin.seen) {
            pin = {};
        }
    }
}

[[nodiscard]] static s16 ToBinaryAngle(f32 radians) {
    return static_cast<s16>(static_cast<s32>(radians * (0x8000 / static_cast<f32>(M_PI))));
}

[[nodiscard]] static Vec3f Offset(const Vec3f& from, const Vec3f& by, f32 scale) {
    return { from.x + by.x * scale, from.y + by.y * scale, from.z + by.z * scale };
}

[[nodiscard]] static Vec3f Times(const Vec3f& v, f32 scale) {
    return { v.x * scale, v.y * scale, v.z * scale };
}

// Vanilla draws a tentacle as a chain of turns about X then Z, each followed by a stretch along Y; each turn is the one
// that points the next stretch at the next point.
static void PoseTentacle(BossMo& tentacle, const Vec3f (&node)[NODES]) {
    tentacle.actor.world.pos = node[0];
    tentacle.actor.shape.rot = { 0, 0, 0 };
    Vec3f right = { 1.0f, 0.0f, 0.0f };
    Vec3f up = { 0.0f, 1.0f, 0.0f };
    Vec3f forward = { 0.0f, 0.0f, 1.0f };
    tentacle.tentStretch[1].y = Distance(node[0], node[1]);
    Vec3f drawn = Offset(node[0], up, tentacle.tentStretch[1].y);
    for (s32 i = 1; i < LAST_NODE; i++) {
        const Vec3f along = { node[i + 1].x - drawn.x, node[i + 1].y - drawn.y, node[i + 1].z - drawn.z };
        drawn = node[i + 1];
        const f32 distance = std::max(0.01f, std::sqrt(Dot(along, along)));
        const f32 pitch = std::atan2(Dot(along, forward), Dot(along, up));
        const f32 roll = -std::asin(std::clamp(Dot(along, right) / distance, -1.0f, 1.0f));
        tentacle.tentRot[i].x = ToBinaryAngle(pitch);
        tentacle.tentRot[i].z = ToBinaryAngle(roll);
        tentacle.tentStretch[i + 1].y = distance;
        const Vec3f pitchedUp = Offset(Times(up, std::cos(pitch)), forward, std::sin(pitch));
        forward = Offset(Times(forward, std::cos(pitch)), up, -std::sin(pitch));
        up = Offset(Times(pitchedUp, std::cos(roll)), right, -std::sin(roll));
        right = Offset(Times(right, std::cos(roll)), pitchedUp, std::sin(roll));
    }
    tentacle.tentRot[LAST_NODE] = { 0, 0, 0 };
}

[[nodiscard]] static bool LuresBall() {
    return !sBallInside && (sGrowth >= 1.0f);
}

[[nodiscard]] static bool IsEager(const Tube& tube) {
    if (!MorphBall_IsActive() || (MorphBall_GetView().phase != MorphBallPhase::Rolling)) {
        return false;
    }
    return Distance(MorphBall_GetView().center, tube.samples[tube.sampleCount - 1]) < MOUTH_EAGER_DISTANCE;
}

[[nodiscard]] static f32 MouthBreath(const Tube& tube) {
    if (!LuresBall()) {
        return 0.0f;
    }
    const f32 breath = 0.5f + 0.5f * std::sin(gPlayState->gameplayFrames * MOUTH_BREATH_RATE);
    return breath * (IsEager(tube) ? 1.0f : MOUTH_IDLE_SHARE);
}

static void SpawnLures(PlayState* play) {
    if (!LuresBall()) {
        return;
    }
    for (const Tube& tube : sTubes) {
        const u32 interval = IsEager(tube) ? EAGER_LURE_INTERVAL : LURE_INTERVAL;
        if ((play->gameplayFrames % interval) != 0) {
            continue;
        }
        const Vec3f& mouth = tube.samples[tube.sampleCount - 1];
        const Vec3f along = TangentAt(tube, tube.length);
        Vec3f pos = { mouth.x + along.x * LURE_SPREAD * 0.5f + Rand_CenteredFloat(LURE_SPREAD),
                      mouth.y + Rand_ZeroFloat(LURE_SPREAD * 0.5f),
                      mouth.z + along.z * LURE_SPREAD * 0.5f + Rand_CenteredFloat(LURE_SPREAD) };
        Vec3f velocity = { (mouth.x - pos.x) / LURE_FRAMES, (mouth.y - pos.y) / LURE_FRAMES,
                           (mouth.z - pos.z) / LURE_FRAMES };
        Vec3f accel = { 0.0f, 0.0f, 0.0f };
        Color_RGBA8 primColor = { 255, 255, 255, 255 };
        Color_RGBA8 envColor = { 190, 90, 255, 255 };
        EffectSsKiraKira_SpawnDispersed(play, &pos, &velocity, &accel, &primColor, &envColor, LURE_SCALE, LURE_LIFE);
    }
}

[[nodiscard]] static f32 Bulge(s32 tubeIndex, f32 s) {
    f32 bulge = 0.0f;
    if (sBallInside && (sBall.tube == tubeIndex)) {
        bulge = std::max(bulge, 1.0f - std::abs(s - sBall.s) / BULGE_REACH);
    }
    if ((sArrival == Arrival::Riding) && (sNucleus.tube == tubeIndex)) {
        bulge = std::max(bulge, 1.0f - std::abs(s - sNucleus.s) / BULGE_REACH);
    }
    return bulge;
}

static void PoseTubes() {
    for (s32 t = 0; t < TUBE_COUNT; t++) {
        const Tube& tube = sTubes[t];
        BossMo* tentacle = tube.actor;
        if (tentacle == nullptr) {
            continue;
        }
        const f32 shown = std::max(sGrowth * tube.length, static_cast<f32>(LAST_NODE));
        const f32 breath = MouthBreath(tube);
        Vec3f node[NODES];
        for (s32 k = 0; k < NODES; k++) {
            const f32 s = shown * k / LAST_NODE;
            node[k] = PointAt(tube, s);
            const f32 nearMouth = std::max(0.0f, 1.0f - (tube.length - s) / MOUTH_FLARE_REACH);
            const f32 width = TUBE_WIDTH + BULGE_WIDTH * std::max(0.0f, Bulge(t, s)) + MOUTH_FLARE * nearMouth * breath;
            tentacle->tentScale[k] = { width, width, width };
        }
        PoseTentacle(*tentacle, node);
        tentacle->drawActor = true;
        tentacle->actor.flags &= ~ACTOR_FLAG_ATTENTION_ENABLED;
        tentacle->work[MO_TENT_ACTION_STATE] = 0;
        tentacle->fwork[MO_TENT_MAX_STRETCH] = 0.0f;
        tentacle->cutIndex = 0;
        tentacle->meltIndex = 0;
        tentacle->cutScale = 1.0f;
        tentacle->work[MO_TENT_VAR_TIMER]++;
        tentacle->work[MO_TENT_BASE_TEX1_X]++;
        tentacle->work[MO_TENT_BASE_TEX1_Y]++;
        Math_ApproachF(&tentacle->baseAlpha, TUBE_ALPHA, 1.0f, TUBE_ALPHA_STEP);
    }
}

[[nodiscard]] static bool IsDeadEnd(const Tube& tube, s32 stop) {
    return ((stop == 0) || (stop == tube.stopCount - 1)) && !IsJunction(tube.stops[stop].vertex);
}

// Whether the nucleus can reach a junction that way without passing the ball.
[[nodiscard]] static bool EscapesToward(s32 dir) {
    const Tube& tube = sTubes[sNucleus.tube];
    for (s32 stop = NextStop(tube, sNucleus.s, dir); (stop >= 0) && (stop < tube.stopCount); stop += dir) {
        if (BallBetween(sNucleus.tube, sNucleus.s, NucleusStopS(tube, stop))) {
            return false;
        }
        if (IsJunction(tube.stops[stop].vertex)) {
            return true;
        }
        if (IsDeadEnd(tube, stop)) {
            return false;
        }
    }
    return false;
}

[[nodiscard]] static bool IsCornered() {
    if (!sBallInside || (sArrival != Arrival::Riding)) {
        return false;
    }
    const Tube& tube = sTubes[sNucleus.tube];
    for (s32 k = 0; k < tube.stopCount; k++) {
        if ((std::abs(NucleusStopS(tube, k) - sNucleus.s) < 0.01f) && IsJunction(tube.stops[k].vertex)) {
            return false;
        }
    }
    return !EscapesToward(1) && !EscapesToward(-1);
}

// The open water between the columns nearest the nucleus.
[[nodiscard]] static Vec3f NearestDeepWater(const Vec3f& from) {
    Vec3f best = { 0.0f, sWaterY, 0.0f };
    f32 bestDistance = std::numeric_limits<f32>::max();
    for (s32 i = -LANE_REACH; i <= LANE_REACH; i++) {
        for (s32 j = -LANE_REACH; j <= LANE_REACH; j++) {
            if ((std::abs(i) == 1) && (std::abs(j) == 1)) {
                continue;
            }
            Vec3f spot = { i * LANE_STEP, sWaterY, j * LANE_STEP };
            const f32 distance = Distance(spot, from);
            if ((distance < bestDistance) && !BossMo_NearLand(&spot, 0.0f)) {
                best = spot;
                bestDistance = distance;
            }
        }
    }
    return best;
}

static void Splash(PlayState* play, const Vec3f& at) {
    for (s32 i = 0; i < SPLASH_DROPS; i++) {
        const s16 yaw = static_cast<s16>(i * (0x10000 / SPLASH_DROPS) + static_cast<s32>(Rand_ZeroFloat(0x2000)));
        const f32 speed = Rand_ZeroFloat(0.6f) + 1.6f;
        Vec3f velocity = { Math_SinS(yaw) * speed, Rand_ZeroFloat(0.3f) + 3.0f, Math_CosS(yaw) * speed };
        Vec3f pos = { at.x + velocity.x * 3.0f, sWaterY, at.z + velocity.z * 3.0f };
        BossMo_SpawnDroplet(MO_FX_SPLASH, play->specialEffects, &pos, &velocity, Rand_ZeroFloat(0.075f) + 0.15f);
    }
    Vec3f pos = { at.x, sWaterY, at.z };
    BossMo_SpawnRipple(play->specialEffects, &pos, 100.0f, 800.0f, 100, EFFECT_LIMIT, MO_FX_SMALL_RIPPLE);
    BossMo_SpawnRipple(play->specialEffects, &pos, 50.0f, 600.0f, 70, EFFECT_LIMIT, MO_FX_SMALL_RIPPLE);
}

// It comes up the tube whose root is farthest through the tubes from the ball, never the one it fled.
[[nodiscard]] static s32 TubeAwayFromBall() {
    s32 best = -1;
    f32 bestScore = -1.0f;
    for (s32 t = 0; t < TUBE_COUNT; t++) {
        if (t == sFledTube) {
            continue;
        }
        const f32 distance = sBallDistance[sTubes[t].stops[0].vertex];
        const f32 score = (distance == std::numeric_limits<f32>::max()) ? Rand_ZeroFloat(100.0f) : distance;
        if (score > bestScore) {
            best = t;
            bestScore = score;
        }
    }
    return best;
}

// The nucleus sinks out of sight and comes up the nearest tube.
static void Arrive(PlayState* play, BossMo& core, Vec3f& nucleus) {
    switch (sArrival) {
        case Arrival::Cowering: {
            const Vec3f at = PointAt(sTubes[sNucleus.tube], sNucleus.s);
            nucleus = { at.x + Rand_CenteredFloat(COWER_SHAKE), at.y + Rand_CenteredFloat(COWER_SHAKE),
                        at.z + Rand_CenteredFloat(COWER_SHAKE) };
            if (++sArrivalFrames >= COWER_FRAMES) {
                sArrival = Arrival::Leaping;
                sArrivalFrames = 0;
                sLeapFrom = at;
                sLeapTo = NearestDeepWater(at);
                Audio_PlayActorSound2(&core.actor, NA_SE_EN_MOFER_CORE_JUMP);
            }
            return;
        }
        case Arrival::Leaping: {
            const f32 t = static_cast<f32>(++sArrivalFrames) / LEAP_FRAMES;
            nucleus = Lerp(sLeapFrom, sLeapTo, t);
            nucleus.y += LEAP_HEIGHT * 4.0f * t * (1.0f - t);
            if (sArrivalFrames >= LEAP_FRAMES) {
                Splash(play, nucleus);
                Audio_PlayActorSound2(&core.actor, NA_SE_EN_MOFER_CORE_LAND);
                sArrival = Arrival::Diving;
                sArrivalFrames = 0;
            }
            return;
        }
        case Arrival::Diving:
            nucleus.y = std::max(DIVE_FLOOR_Y, nucleus.y - DIVE_SPEED);
            if ((++sArrivalFrames >= DIVE_FRAMES) || BossMo_NearLand(&nucleus, 0.0f)) {
                sArrival = Arrival::Hidden;
                sArrivalFrames = 0;
                core.drawActor = false;
            }
            return;
        case Arrival::Hidden: {
            if (++sArrivalFrames < ((sFledTube >= 0) ? FLED_HIDDEN_FRAMES : HIDDEN_FRAMES)) {
                return;
            }
            s32 nearest = 0;
            for (s32 t = 1; t < TUBE_COUNT; t++) {
                if (Distance(sTubes[t].samples[0], nucleus) < Distance(sTubes[nearest].samples[0], nucleus)) {
                    nearest = t;
                }
            }
            const s32 tube = (sFledTube >= 0) ? TubeAwayFromBall() : nearest;
            sFledTube = -1;
            sNucleus = { .tube = tube, .s = 0.0f, .speed = 0.0f, .dir = 1 };
            sArrival = Arrival::Riding;
            core.drawActor = true;
            break;
        }
        case Arrival::Riding:
            break;
    }
    MoveNucleus();
    nucleus = PointAt(sTubes[sNucleus.tube], sNucleus.s);
}

void MorphaMaze_Reset() {
    sActive = false;
    sGrowth = 0.0f;
    sBallInside = false;
    sEntryCooldown = 0;
    for (Tube& tube : sTubes) {
        tube.actor = nullptr;
    }
    for (Egg& egg : sEggs) {
        egg = {};
    }
    for (PinnedBomb& pin : sPinnedBombs) {
        pin = {};
    }
}

void MorphaMaze_Start(PlayState* play, BossMo& core) {
    MorphaMaze_Reset();
    BuildMaze();
    sActive = true;
    sArrival = Arrival::Diving;
    sArrivalFrames = 0;
    sFledTube = -1;
    sEggTimer = EGG_INTERVAL;
    const s16 waterLevel = play->colCtx.colHeader->waterBoxes[0].ySurface;
    sWaterY = waterLevel;
    for (s32 t = 0; t < TUBE_COUNT; t++) {
        const Vec3f& root = sTubes[t].samples[0];
        Actor* actor =
            Actor_Spawn(&play->actorCtx, play, ACTOR_BOSS_MO, root.x, root.y, root.z, 0, 0, 0, BOSSMO_TENTACLE);
        sTubes[t].actor = reinterpret_cast<BossMo*>(actor);
        if (sTubes[t].actor != nullptr) {
            sTubes[t].actor->baseAlpha = 0.0f;
        }
    }
    // A new tentacle resets the water level for the room; the nucleus sets it again on its next update.
    play->colCtx.colHeader->waterBoxes[0].ySurface = waterLevel;
    Audio_PlayActorSound2(&core.actor, NA_SE_EN_MOFER_APPEAR);
}

void MorphaMaze_End() {
    for (Tube& tube : sTubes) {
        if (tube.actor != nullptr) {
            Actor_Kill(&tube.actor->actor);
            tube.actor = nullptr;
        }
    }
    MorphaMaze_Reset();
}

void MorphaMaze_Update(PlayState* play, BossMo& core, Vec3f& nucleus) {
    if (!sActive) {
        return;
    }
    Player& player = *GET_PLAYER(play);
    sGrowth = std::min(1.0f, sGrowth + GROW_STEP);
    if (sBallInside && !MorphBall_IsActive()) {
        sBallInside = false;
        sEntryCooldown = ENTRY_COOLDOWN_FRAMES;
    }
    if (sBallInside) {
        RollBall(play, player);
    } else {
        TryEnter(player);
    }
    if (sBallInside) {
        // Locked on from inside the tubes, the camera would stay fixed until she rolled out.
        Player_ReleaseLockOn(&player);
        player.stateFlags1 &= ~(PLAYER_STATE1_Z_TARGETING | PLAYER_STATE1_FRIENDLY_ACTOR_FOCUS |
                                PLAYER_STATE1_PARALLEL | PLAYER_STATE1_LOCK_ON_FORCED_TO_RELEASE);
    }
    SpawnLures(play);
    MeasureFromBall();
    Arrive(play, core, nucleus);
    UpdateBombs(play, nucleus);
    UpdateEggs(play, core);
    if (sBallInside) {
        MorphBall_HoldAt(PointAt(sTubes[sBall.tube], sBall.s));
    }
    Actor_SetScale(&core.actor, NUCLEUS_SCALE);
    PoseTubes();
}

bool MorphaMaze_IsTube(const Actor* actor) {
    return sActive && std::any_of(std::begin(sTubes), std::end(sTubes), [actor](const Tube& tube) {
               return (tube.actor != nullptr) && (&tube.actor->actor == actor);
           });
}

void MorphaMaze_Forget(const Actor* actor) {
    for (Tube& tube : sTubes) {
        if ((tube.actor != nullptr) && (&tube.actor->actor == actor)) {
            tube.actor = nullptr;
        }
    }
}

bool MorphaMaze_IsGrowing() {
    return sActive && (sGrowth < 1.0f);
}

bool MorphaMaze_HoldsBall() {
    return sActive && sBallInside;
}

bool MorphaMaze_NucleusInTubes() {
    return sActive && (sArrival == Arrival::Riding);
}

void MorphaMaze_OnNucleusHit() {
    if (IsCornered()) {
        sFledTube = sNucleus.tube;
        sArrival = Arrival::Cowering;
        sArrivalFrames = 0;
    }
}

static void SetMorphaScrolls(PlayState* play, s32 frames) {
    OPEN_DISPS(play->state.gfxCtx);
    Gfx_SetupDL_25Xlu(play->state.gfxCtx);
    Gfx* membraneScroll = Gfx_TwoTexScrollEx(play->state.gfxCtx, 0, frames * 3, frames * 3, 32, 32, 1, frames * -3,
                                             frames * -3, 32, 32, 3, 3, -3, -3);
    Gfx* nucleusScroll =
        Gfx_TwoTexScrollEx(play->state.gfxCtx, 0, frames * 5, 0, 32, 32, 1, 0, frames * -10, 32, 32, 5, 0, 0, -10);
    gSPSegment(POLY_XLU_DISP++, 0x08, reinterpret_cast<uintptr_t>(membraneScroll));
    gSPSegment(POLY_XLU_DISP++, 0x09, reinterpret_cast<uintptr_t>(nucleusScroll));
    CLOSE_DISPS(play->state.gfxCtx);
}

static void DrawShell(PlayState* play, const BossMo& core, const Color_RGB8& color, u8 alpha) {
    const s32 frames = static_cast<s32>(play->gameplayFrames & 0xFFFF);
    const f32 spin = static_cast<f32>(frames);
    FrameInterpolation_RecordOpenChild(&core, MAX_EGGS);
    SetMorphaScrolls(play, frames);
    OPEN_DISPS(play->state.gfxCtx);
    Matrix_Translate(core.actor.world.pos.x, core.actor.world.pos.y, core.actor.world.pos.z, MTXMODE_NEW);
    Matrix_Scale(BARRIER_SCALE, BARRIER_SCALE, BARRIER_SCALE, MTXMODE_APPLY);
    Matrix_RotateX(spin * -0.3f, MTXMODE_APPLY);
    Matrix_RotateZ(spin * 0.4f, MTXMODE_APPLY);
    gSPMatrix(POLY_XLU_DISP++, MATRIX_NEWMTX(play->state.gfxCtx), G_MTX_NOPUSH | G_MTX_LOAD | G_MTX_MODELVIEW);
    gDPSetPrimColor(POLY_XLU_DISP++, 0x80, 0x80, color.r, color.g, color.b, alpha);
    gDPSetEnvColor(POLY_XLU_DISP++, color.r, color.g, color.b, 128);
    gSPDisplayList(POLY_XLU_DISP++, ResourceMgr_LoadGfxByName(gMorphaCoreMembraneDL));
    CLOSE_DISPS(play->state.gfxCtx);
    FrameInterpolation_RecordCloseChild();
}

void MorphaMaze_DrawShell(PlayState* play, const BossMo& core, const Color_RGB8& color, u8 alpha) {
    DrawShell(play, core, color, alpha);
}

static void DrawEgg(PlayState* play, const Egg& egg, s32 index) {
    const s32 frames = static_cast<s32>(play->gameplayFrames & 0xFFFF);
    const f32 spin = static_cast<f32>(frames);
    const bool flash = (egg.fuse < EGG_FLASH_FRAMES) && ((frames & 2) != 0);
    FrameInterpolation_RecordOpenChild(&egg, index);
    SetMorphaScrolls(play, frames);
    OPEN_DISPS(play->state.gfxCtx);
    Matrix_Translate(egg.pos.x, egg.pos.y, egg.pos.z, MTXMODE_NEW);
    Matrix_Scale(EGG_SCALE, EGG_SCALE, EGG_SCALE, MTXMODE_APPLY);
    Matrix_RotateX(spin * 0.5f, MTXMODE_APPLY);
    Matrix_RotateZ(spin * 0.8f, MTXMODE_APPLY);
    gSPMatrix(POLY_XLU_DISP++, MATRIX_NEWMTX(play->state.gfxCtx), G_MTX_NOPUSH | G_MTX_LOAD | G_MTX_MODELVIEW);
    gDPSetPrimColor(POLY_XLU_DISP++, 0x80, 0x80, 255, 255, 150, 200);
    gSPDisplayList(POLY_XLU_DISP++, ResourceMgr_LoadGfxByName(gMorphaCoreMembraneDL));
    gDPPipeSync(POLY_XLU_DISP++);
    gDPSetEnvColor(POLY_XLU_DISP++, 255, 200, 0, 128);
    if (flash) {
        gDPSetPrimColor(POLY_XLU_DISP++, 0x80, 0x80, 255, 255, 255, 255);
    } else {
        gDPSetPrimColor(POLY_XLU_DISP++, 0x80, 0x80, 255, 230, 0, 255);
    }
    gSPDisplayList(POLY_XLU_DISP++, ResourceMgr_LoadGfxByName(gMorphaCoreNucleusDL));
    CLOSE_DISPS(play->state.gfxCtx);
    FrameInterpolation_RecordCloseChild();
}

void MorphaMaze_Draw(PlayState* play, const BossMo& core) {
    if (!sActive) {
        return;
    }
    if (((sArrival == Arrival::Riding) || (sArrival == Arrival::Cowering)) && core.drawActor) {
        const f32 pulse = std::sin(static_cast<f32>(play->gameplayFrames & 0xFFFF) * BARRIER_PULSE_RATE);
        DrawShell(play, core, BARRIER_COLOR, static_cast<u8>(BARRIER_ALPHA + pulse * BARRIER_PULSE));
    }
    for (s32 i = 0; i < MAX_EGGS; i++) {
        if (sEggs[i].active) {
            DrawEgg(play, sEggs[i], i);
        }
    }
}
