#include <algorithm>
#include <array>
#include <cmath>

#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusBeam.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusBossTwinrovaHazards.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusBossTwinrovaSisters.h"
#include "soh/frame_interpolation.h"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "objects/object_tw/object_tw.h"
#include "overlays/actors/ovl_Boss_Tw/z_boss_tw.h"
extern BossTw* sTwinrovaPtr;
void BossTw_SetupFlyTo(BossTw* tw, PlayState* play);
void BossTw_SetupShootBeam(BossTw* tw, PlayState* play);
void BossTw_SetupWait(BossTw* tw, PlayState* play);
void BossTw_FlyTo(BossTw* tw, PlayState* play);
void BossTw_TurnToPlayer(BossTw* tw, PlayState* play);
void BossTw_Laugh(BossTw* tw, PlayState* play);
void BossTw_Spin(BossTw* tw, PlayState* play);
void BossTw_SetupHitByBeam(BossTw* tw, PlayState* play);
void BossTw_HitByBeam(BossTw* tw, PlayState* play);
void BossTw_ShootBeam(BossTw* tw, PlayState* play);
f32 BossTw_GetFloorY(Vec3f* pos);
}

namespace {
enum class Attack { None, Charge, Scythe };
enum class ChargePhase { WindUp, Dive, Rise };
enum class ScythePhase { Move, Aim, Sweep };
enum class CrossfirePhase { Off, Gather, Scythes, Settle, Beams, Merge };

struct SisterState {
    Attack attack = Attack::None;
    ChargePhase chargePhase = ChargePhase::WindUp;
    ScythePhase scythePhase = ScythePhase::Move;
    s16 frame = 0;
    s16 windUpFrames = 1;
    s32 passesLeft = 0;
    f32 speed = 0.0f;
    f32 recoil = 0.0f;
    s16 yaw = 0;
    s16 pitch = 0;
    Vec3f aim = {};
    Vec3f lastPatch = {};
    f32 cone = 0.0f;
    f32 coneAhead = 0.0f;
    f32 coneBehind = 0.0f;
    f32 coneRadius = 0.0f;
    Vec3f station = {};
    s16 sweepYaw = 0;
    s16 sweepSign = 1;
    bool high = false;
    f32 beam = 0.0f;
    TwinrovaPatches patches;
    Vec3f post = {};
    f32 targetScale = 0.0f;
};

// Both sisters at once, on neighboring pillars. The leader starts, and the other follows partway through.
struct Crossfire {
    CrossfirePhase phase = CrossfirePhase::Off;
    s16 frame = 0;
    s32 side = 0;
    s32 leader = 0;
    bool followed = false;
};

struct ConePoint {
    f32 along;
    f32 outward;
};
} // namespace

static constexpr s16 KOUME_PARAMS = 1;
static constexpr s32 HITS_TO_MERGE = 4;
static constexpr s32 ENRAGED_HITS = 2;
static constexpr f32 CHARGE_CHANCE = 0.65f;
static constexpr f32 SCYTHE_CHANCE = 0.4f;
static constexpr f32 HIGH_SCYTHE_CHANCE = 0.35f;
// Vanilla counts 150 frames down after a sister's beam hits her; they hold back until this many are left.
static constexpr s16 MERCY_TIMER = 60;
static constexpr u32 ATTACK_DAMAGE = 0x20;

static constexpr u32 CONTACT_FLAGS = 0xFFCFFFFF;
static constexpr s16 CHARGE_RADIUS = 35;
static constexpr s16 FIRST_WINDUP_FRAMES = 22;
static constexpr s16 CHAIN_WINDUP_FRAMES = 14;
static constexpr s32 CHARGE_PASSES = 2;
static constexpr s32 ENRAGED_CHARGE_PASSES = 3;
static constexpr f32 WINDUP_BACK_SPEED = 5.0f;
static constexpr s16 WINDUP_TURN_STEP = 0x1800;
// Phantom Ganon dives at 30; the sisters have about twice as far to cross.
static constexpr f32 CHARGE_ACCEL = 10.0f;
static constexpr f32 CHARGE_SPEED = 40.0f;
static constexpr s16 CHARGE_AIM_FRAMES = 3;
static constexpr f32 CHARGE_LEAD_FRAMES = 8.0f;
static constexpr f32 CHARGE_MAX_LEAD = 100.0f;
static constexpr f32 SKIM_Y = TWINROVA_PLATFORM_Y + 45.0f;
static constexpr f32 CHARGE_PASS_DISTANCE = 220.0f;
static constexpr f32 CHARGE_BOUNDS = 430.0f;
static constexpr s16 CHARGE_MAX_FRAMES = 60;
static constexpr s16 RISE_FRAMES = 12;
static constexpr s16 RISE_PITCH = 0x2C00;
static constexpr f32 RISE_END_SPEED = 8.0f;
static constexpr f32 BODY_LIFT = 30.0f;
static constexpr f32 TAIL_DISTANCE = 60.0f;
static constexpr f32 PARRY_RECOIL = 24.0f;

static constexpr f32 PATCH_SPACING = 35.0f;
static constexpr s16 PATCH_FRAMES = 60;

// As the shared cone widens behind its tip.
static constexpr f32 CONE_CURVE = 0.7f;
static constexpr f32 CONE_NOSE = 70.0f;
static constexpr f32 CONE_MARGIN = 14.0f;
static constexpr f32 CONE_MIN_RADIUS = 60.0f;
static constexpr f32 CONE_MAX_RADIUS = 120.0f;
static constexpr f32 CONE_MIN_BEHIND = 120.0f;
static constexpr f32 CONE_MAX_REACH = 280.0f;

static constexpr f32 SCYTHE_STATION = 430.0f;
static constexpr f32 SCYTHE_LOW = 22.0f;
static constexpr f32 SCYTHE_HIGH = 90.0f;
// Where vanilla's draw puts her beam's origin.
static constexpr f32 BEAM_AHEAD = 50.0f;
static constexpr f32 BEAM_LIFT = 5.0f;
static constexpr f32 SCYTHE_MOVE_SPEED = 22.0f;
static constexpr s16 SCYTHE_MOVE_FRAMES = 40;
static constexpr s16 SCYTHE_AIM_FRAMES = 24;
static constexpr s16 SCYTHE_TURN_FRAMES = 18;
static constexpr s16 SCYTHE_SWEEP_FRAMES = 38;
static constexpr s16 ENRAGED_SWEEP_FRAMES = 32;
static constexpr s32 SCYTHE_HALF_ANGLE = 0x3900;
static constexpr f32 SCYTHE_LENGTH = 950.0f;
// The ray fades to nothing at its far end, so it's drawn on past the walls, which hide the rest.
static constexpr f32 SCYTHE_DRAWN_LENGTH = 2600.0f;
static constexpr f32 SCYTHE_HALF_WIDTH = 12.0f;
static constexpr f32 SCYTHE_CORE_WIDTH = 7.0f;
static constexpr f32 SCYTHE_GLOW_WIDTH = 24.0f;
static constexpr f32 AIM_CORE_WIDTH = 1.0f;
static constexpr f32 AIM_GLOW_WIDTH = 5.0f;
static constexpr f32 SAMUS_FEET = 6.0f;
static constexpr f32 KNOCKBACK_SPEED = 6.0f;
static constexpr f32 KNOCKBACK_LIFT = 5.0f;
static constexpr f32 PILLAR_DISTANCE = 600.0f;
static constexpr f32 PILLAR_FLY_Y = 400.0f;
static constexpr s16 PILLAR_FLY_FRAMES = 60;

static constexpr std::array<Vec3f, 4> PILLARS = { { { PILLAR_DISTANCE, PILLAR_FLY_Y, 0.0f },
                                                    { 0.0f, PILLAR_FLY_Y, PILLAR_DISTANCE },
                                                    { -PILLAR_DISTANCE, PILLAR_FLY_Y, 0.0f },
                                                    { 0.0f, PILLAR_FLY_Y, -PILLAR_DISTANCE } } };
static constexpr s32 CROSSFIRE_HITS = 2;
static constexpr f32 SISTER_SCALE = 0.025f;
// Vanilla leaves them this small when they merge.
static constexpr f32 MERGED_SCALE = 0.005f;
static constexpr f32 HOVER_SPEED = 26.0f;
static constexpr f32 POST_REACH = 30.0f;
static constexpr s16 GATHER_FRAMES = 80;
static constexpr s16 SETTLE_FRAMES = 20;
// The first beam lasts 70 frames, so the lens can catch it and sweep it across before the second reaches Samus.
static constexpr s16 SECOND_BEAM_FRAMES = 42;
static constexpr s16 MERGE_FRAMES = 60;
static constexpr s16 MERGE_SHRINK_FRAMES = 12;
static constexpr f32 MERGE_RADIUS = 160.0f;
static constexpr s16 MERGE_SPIN = 0x0C00;

static std::array<SisterState, 2> sSisters;
static Crossfire sCrossfire;
static bool sScytheLast = false;

[[nodiscard]] static bool IsFire(const BossTw& sister) {
    return sister.actor.params == KOUME_PARAMS;
}

[[nodiscard]] static SisterState& StateOf(const BossTw& sister) {
    return sSisters[IsFire(sister) ? 1 : 0];
}

[[nodiscard]] static TwinrovaElement ElementOf(const BossTw& sister) {
    return IsFire(sister) ? TwinrovaElement::Fire : TwinrovaElement::Ice;
}

[[nodiscard]] static const BossTw* OtherSister(const BossTw& sister) {
    return reinterpret_cast<const BossTw*>(sister.actor.parent);
}

// Returned beams count up in the sisters' health until they merge.
[[nodiscard]] static s32 HitsTaken(const BossTw& sister) {
    const BossTw* other = OtherSister(sister);
    return sister.actor.colChkInfo.health + ((other != nullptr) ? other->actor.colChkInfo.health : 0);
}

[[nodiscard]] static bool IsEnraged(const BossTw& sister) {
    return HitsTaken(sister) >= ENRAGED_HITS;
}

[[nodiscard]] static bool IsCrossfire() {
    return sCrossfire.phase != CrossfirePhase::Off;
}

[[nodiscard]] static AnimationHeader* Anim(const char* name) {
    return reinterpret_cast<AnimationHeader*>(const_cast<char*>(name));
}

static void PlayGatherSound(BossTw& sister) {
    Actor_PlaySfx_Flagged(&sister.actor,
                          (IsFire(sister) ? NA_SE_EN_TWINROBA_MS_FIRE : NA_SE_EN_TWINROBA_MS_FREEZE) - SFX_FLAG);
}

static void PlayReleaseSound(BossTw& sister) {
    Audio_PlayActorSound2(&sister.actor, NA_SE_EN_TWINROBA_THROW_MASIC);
    Audio_PlayActorSound2(&sister.actor, NA_SE_EN_TWINROBA_SHOOT_VOICE);
}

static void EndAttack(BossTw& sister, SisterState& state) {
    state.attack = Attack::None;
    sister.actor.shape.rot.x = 0;
    sister.actor.world.rot.x = 0;
    sister.actor.world.rot.y = sister.actor.shape.rot.y;
    sister.actor.speedXZ = 0.0f;
}

static void StartWindUp(SisterState& state, s16 frames) {
    state.chargePhase = ChargePhase::WindUp;
    state.windUpFrames = frames;
    state.frame = 0;
    state.speed = 0.0f;
}

static void AimCharge(SisterState& state, const BossTw& sister, const Player& player) {
    Vec3f target = SamusTwinrova_LeadSamus(player, CHARGE_LEAD_FRAMES, CHARGE_MAX_LEAD);
    target.y = SKIM_Y;
    const TwinrovaAim aim = SamusTwinrova_AimAt(sister.actor.world.pos, target);
    state.aim = aim.point;
    state.yaw = aim.yaw;
    state.pitch = aim.pitch;
}

static void AddPatches(const BossTw& sister, SisterState& state) {
    Vec3f head = sister.actor.world.pos;
    const s32 count = static_cast<s32>(Math_Vec3f_DistXZ(&state.lastPatch, &head) / PATCH_SPACING);
    const s16 pathYaw = Math_Vec3f_Yaw(&state.lastPatch, &head);
    for (s32 i = 0; i < count; i++) {
        state.lastPatch.x += Math_SinS(pathYaw) * PATCH_SPACING;
        state.lastPatch.z += Math_CosS(pathYaw) * PATCH_SPACING;
        // Just under both the platform's and the pillars' tops, where vanilla's check returns their height.
        Vec3f probe = { state.lastPatch.x, TWINROVA_PLATFORM_Y - 15.0f, state.lastPatch.z };
        const f32 floorY = BossTw_GetFloorY(&probe);
        if (floorY > probe.y) {
            SamusTwinrova_AddPatch(state.patches, ElementOf(sister), { probe.x, floorY, probe.z }, PATCH_FRAMES, 1.0f,
                                   true);
        }
    }
}

static void SetVelocity(BossTw& sister, const SisterState& state) {
    const Vec3f direction = SamusTwinrova_Direction(state.yaw, state.pitch);
    sister.actor.velocity = { direction.x * state.speed, direction.y * state.speed, direction.z * state.speed };
}

static void StepWindUp(BossTw& sister, SisterState& state, PlayState* play) {
    AimCharge(state, sister, *GET_PLAYER(play));
    Math_ApproachS(&sister.actor.shape.rot.y, state.yaw, 2, WINDUP_TURN_STEP);
    Math_ApproachS(&sister.actor.shape.rot.x, static_cast<s16>(-state.pitch), 3, 0x800);
    const f32 back = WINDUP_BACK_SPEED * (1.0f - static_cast<f32>(state.frame) / state.windUpFrames);
    sister.actor.velocity = { -Math_SinS(state.yaw) * back, 0.0f, -Math_CosS(state.yaw) * back };
    PlayGatherSound(sister);
    if (state.frame >= state.windUpFrames) {
        state.chargePhase = ChargePhase::Dive;
        state.frame = 0;
        state.lastPatch = sister.actor.world.pos;
        PlayReleaseSound(sister);
    }
}

static void StepDive(BossTw& sister, SisterState& state, PlayState* play) {
    const Vec3f& pos = sister.actor.world.pos;
    if (state.frame <= CHARGE_AIM_FRAMES) {
        AimCharge(state, sister, *GET_PLAYER(play));
    }
    if (pos.y <= SKIM_Y) {
        state.pitch = 0;
    }
    state.speed = std::min(state.speed + CHARGE_ACCEL, CHARGE_SPEED);
    SetVelocity(sister, state);
    if (pos.y > SKIM_Y) {
        sister.actor.velocity.y = std::max(sister.actor.velocity.y, SKIM_Y - pos.y);
    }
    sister.actor.shape.rot.y = state.yaw;
    Math_ApproachS(&sister.actor.shape.rot.x, static_cast<s16>(-state.pitch), 2, 0x2000);

    const f32 passed = (pos.x - state.aim.x) * Math_SinS(state.yaw) + (pos.z - state.aim.z) * Math_CosS(state.yaw);
    const bool outside = (std::abs(pos.x) > CHARGE_BOUNDS) || (std::abs(pos.z) > CHARGE_BOUNDS);
    if ((passed > CHARGE_PASS_DISTANCE) || ((passed > 0.0f) && outside) || (state.frame >= CHARGE_MAX_FRAMES)) {
        state.chargePhase = ChargePhase::Rise;
        state.frame = 0;
    }
}

static void StepRise(BossTw& sister, SisterState& state, PlayState* play) {
    Math_ApproachF(&state.speed, RISE_END_SPEED, 0.2f, 6.0f);
    Math_ApproachS(&state.pitch, RISE_PITCH, 3, 0x1000);
    SetVelocity(sister, state);
    Math_ApproachS(&sister.actor.shape.rot.x, static_cast<s16>(-state.pitch / 2), 3, 0x1000);
    if (state.frame < RISE_FRAMES) {
        return;
    }
    state.passesLeft--;
    if ((state.passesLeft > 0) && SamusTwinrova_IsOnPlatform(GET_PLAYER(play)->actor.world.pos) &&
        !Player_InCsMode(play)) {
        StartWindUp(state, CHAIN_WINDUP_FRAMES);
        return;
    }
    EndAttack(sister, state);
    BossTw_SetupFlyTo(&sister, play);
}

static void SisterCharge(BossTw* sister, PlayState* play) {
    SisterState& state = StateOf(*sister);
    SkelAnime_Update(&sister->skelAnime);
    Math_ApproachF(&sister->scepterAlpha, 255.0f, 1.0f, 20.0f);
    Actor_PlaySfx_Flagged(&sister->actor, NA_SE_EN_TWINROBA_FLY - SFX_FLAG);
    state.frame++;
    const bool wasDiving = state.chargePhase == ChargePhase::Dive;
    switch (state.chargePhase) {
        case ChargePhase::WindUp:
            StepWindUp(*sister, state, play);
            break;
        case ChargePhase::Dive:
            StepDive(*sister, state, play);
            break;
        case ChargePhase::Rise:
            StepRise(*sister, state, play);
            break;
    }
    Vec3f& pos = sister->actor.world.pos;
    pos.x += sister->actor.velocity.x;
    pos.y += sister->actor.velocity.y;
    pos.z += sister->actor.velocity.z;
    if (!wasDiving) {
        return;
    }
    if (pos.y <= SKIM_Y + 5.0f) {
        AddPatches(*sister, state);
    } else {
        state.lastPatch = pos;
    }
    const Vec3f tail = { pos.x - Math_SinS(state.yaw) * TAIL_DISTANCE, pos.y + BODY_LIFT,
                         pos.z - Math_CosS(state.yaw) * TAIL_DISTANCE };
    SamusTwinrova_SpawnFlames(play, ElementOf(*sister), tail, 3, 70.0f, 6.0f);
}

// Holds her post in a crossfire.
static void SisterHover(BossTw* sister, PlayState* play) {
    SisterState& state = StateOf(*sister);
    Vec3f& pos = sister->actor.world.pos;
    SkelAnime_Update(&sister->skelAnime);
    Actor_PlaySfx_Flagged(&sister->actor, NA_SE_EN_TWINROBA_FLY - SFX_FLAG);
    Math_ApproachF(&sister->scepterAlpha, 0.0f, 1.0f, 10.0f);
    Math_ApproachF(&pos.x, state.post.x, 0.2f, HOVER_SPEED);
    Math_ApproachF(&pos.y, state.post.y, 0.2f, HOVER_SPEED);
    Math_ApproachF(&pos.z, state.post.z, 0.2f, HOVER_SPEED);
    Math_ApproachS(&sister->actor.shape.rot.y, sister->actor.yawTowardsPlayer, 4, 0x1800);
    Math_ApproachS(&sister->actor.shape.rot.x, 0, 4, 0x1000);
    f32 scale = sister->actor.scale.x;
    Math_ApproachF(&scale, state.targetScale, 1.0f, (SISTER_SCALE - MERGED_SCALE) / MERGE_SHRINK_FRAMES);
    Actor_SetScale(&sister->actor, scale);
}

static void StartHover(BossTw& sister) {
    sister.actionFunc = SisterHover;
    sister.actor.speedXZ = 0.0f;
    sister.unk_5F8 = 1;
    Animation_MorphToLoop(&sister.skelAnime, Anim(gTwinrovaKotakeKoumeFlyAnim), -10.0f);
}

[[nodiscard]] static s16 InwardYaw(const SisterState& state) {
    Vec3f from = state.station;
    Vec3f center = { 0.0f, 0.0f, 0.0f };
    return Math_Vec3f_Yaw(&from, &center);
}

[[nodiscard]] static f32 ScytheY(const SisterState& state) {
    return TWINROVA_PLATFORM_Y + (state.high ? SCYTHE_HIGH : SCYTHE_LOW);
}

[[nodiscard]] static Vec3f ScytheOrigin(const BossTw& sister, const SisterState& state) {
    const Vec3f& pos = sister.actor.world.pos;
    return { pos.x + Math_SinS(state.sweepYaw) * BEAM_AHEAD, pos.y + BEAM_LIFT,
             pos.z + Math_CosS(state.sweepYaw) * BEAM_AHEAD };
}

static void StartAim(BossTw& sister, SisterState& state) {
    state.scythePhase = ScythePhase::Aim;
    state.frame = 0;
    Animation_MorphToPlayOnce(&sister.skelAnime, Anim(gTwinrovaKotakeKoumeChargeUpAttackStartAnim), -5.0f);
    Audio_PlayActorSound2(&sister.actor, NA_SE_EN_TWINROBA_MASIC_SET);
}

static void StepScytheMove(BossTw& sister, SisterState& state, PlayState* play) {
    Vec3f& pos = sister.actor.world.pos;
    const Vec3f target = { state.station.x, ScytheY(state) - BEAM_LIFT, state.station.z };
    Math_ApproachF(&pos.x, target.x, 0.3f, SCYTHE_MOVE_SPEED);
    Math_ApproachF(&pos.y, target.y, 0.3f, SCYTHE_MOVE_SPEED);
    Math_ApproachF(&pos.z, target.z, 0.3f, SCYTHE_MOVE_SPEED);
    Math_ApproachS(&sister.actor.shape.rot.y, InwardYaw(state), 3, 0x1000);
    Math_ApproachS(&sister.actor.shape.rot.x, 0, 3, 0x1000);
    if ((SQ(target.x - pos.x) + SQ(target.y - pos.y) + SQ(target.z - pos.z) > SQ(8.0f)) &&
        (state.frame < SCYTHE_MOVE_FRAMES)) {
        return;
    }
    // Starts on the side away from her, so she sees it coming.
    Vec3f from = pos;
    Vec3f samus = GET_PLAYER(play)->actor.world.pos;
    const s16 towardHer = static_cast<s16>(Math_Vec3f_Yaw(&from, &samus) - InwardYaw(state));
    state.sweepSign = (towardHer >= 0) ? 1 : -1;
    state.sweepYaw = static_cast<s16>(InwardYaw(state) - state.sweepSign * SCYTHE_HALF_ANGLE);
    StartAim(sister, state);
}

static void StepScytheAim(BossTw& sister, SisterState& state) {
    Math_ApproachF(&sister.actor.world.pos.y, ScytheY(state) - BEAM_LIFT, 0.4f, 12.0f);
    Math_ApproachS(&sister.actor.shape.rot.y, state.sweepYaw, 2, 0x1800);
    PlayGatherSound(sister);
    if (state.frame < state.windUpFrames) {
        return;
    }
    sister.actor.world.pos.y = ScytheY(state) - BEAM_LIFT;
    state.scythePhase = ScythePhase::Sweep;
    state.frame = 0;
    Animation_MorphToLoop(&sister.skelAnime, Anim(gTwinrovaKotakeKoumeAttackLoopAnim), -3.0f);
    PlayReleaseSound(sister);
}

static void HitWithScythe(BossTw& sister, const SisterState& state, s16 lastYaw, PlayState* play) {
    const Player& player = *GET_PLAYER(play);
    Vec3f from = sister.actor.world.pos;
    Vec3f samus = player.actor.world.pos;
    const f32 beamY = ScytheY(state);
    const f32 head = SamusTwinrova_HeadHeight();
    const f32 distance = std::max(Math_Vec3f_DistXZ(&from, &samus), SCYTHE_HALF_WIDTH);
    if (!SamusTwinrova_CanBeHit(player) || (samus.y + SAMUS_FEET >= beamY) || (samus.y + head <= beamY) ||
        (distance > SCYTHE_LENGTH)) {
        return;
    }
    // Everything between last frame's beam and this one's counts, since the far end moves faster than its width.
    const s16 yawToHer = Math_Vec3f_Yaw(&from, &samus);
    const s32 before = static_cast<s16>(yawToHer - lastYaw) * state.sweepSign;
    const s32 after = static_cast<s16>(yawToHer - state.sweepYaw) * state.sweepSign;
    const s32 margin = static_cast<s32>(Math_FAtan2F(SCYTHE_HALF_WIDTH, distance) * (0x8000 / M_PI));
    if ((before < -margin) || (after > margin)) {
        return;
    }
    Actor_SetPlayerKnockbackLarge(play, &sister.actor, KNOCKBACK_SPEED, yawToHer, KNOCKBACK_LIFT, ATTACK_DAMAGE);
    SamusTwinrova_SpawnFlames(play, ElementOf(sister), { samus.x, samus.y + TWINROVA_CHEST_HEIGHT, samus.z }, 12, 40.0f,
                              14.0f);
}

static void StepScytheSweep(BossTw& sister, SisterState& state, PlayState* play) {
    const s16 frames = IsEnraged(sister) ? ENRAGED_SWEEP_FRAMES : SCYTHE_SWEEP_FRAMES;
    const s16 lastYaw = state.sweepYaw;
    state.sweepYaw = static_cast<s16>(state.sweepYaw + state.sweepSign * (SCYTHE_HALF_ANGLE * 2 / frames));
    sister.actor.shape.rot.y = state.sweepYaw;
    Actor_PlaySfx_Flagged(&sister.actor,
                          (IsFire(sister) ? NA_SE_EN_TWINROBA_SHOOT_FIRE : NA_SE_EN_TWINROBA_SHOOT_FREEZE) - SFX_FLAG);
    HitWithScythe(sister, state, lastYaw, play);

    const Vec3f origin = ScytheOrigin(sister, state);
    const f32 along = Rand_ZeroFloat(TWINROVA_PLATFORM_HALF_WIDTH * 2.0f);
    const Vec3f flame = { origin.x + Math_SinS(state.sweepYaw) * along, origin.y,
                          origin.z + Math_CosS(state.sweepYaw) * along };
    SamusTwinrova_SpawnFlames(play, ElementOf(sister), flame, 1, 10.0f, 4.0f);

    if (state.frame < frames) {
        return;
    }
    state.passesLeft--;
    if ((state.passesLeft > 0) && !Player_InCsMode(play)) {
        state.sweepSign = static_cast<s16>(-state.sweepSign);
        state.high = !state.high;
        state.windUpFrames = SCYTHE_TURN_FRAMES;
        StartAim(sister, state);
        return;
    }
    EndAttack(sister, state);
    if (IsCrossfire()) {
        StartHover(sister);
        return;
    }
    // On to the nearest pillar for a beam the lens can catch.
    BossTw_SetupFlyTo(&sister, play);
    sister.targetPos = { state.station.x * PILLAR_DISTANCE / SCYTHE_STATION, PILLAR_FLY_Y,
                         state.station.z * PILLAR_DISTANCE / SCYTHE_STATION };
    sister.timers[0] = PILLAR_FLY_FRAMES;
    sister.work[CAN_SHOOT] = true;
}

static void SisterScythe(BossTw* sister, PlayState* play) {
    SisterState& state = StateOf(*sister);
    SkelAnime_Update(&sister->skelAnime);
    Math_ApproachF(&sister->scepterAlpha, 255.0f, 1.0f, 20.0f);
    state.frame++;
    switch (state.scythePhase) {
        case ScythePhase::Move:
            Actor_PlaySfx_Flagged(&sister->actor, NA_SE_EN_TWINROBA_FLY - SFX_FLAG);
            StepScytheMove(*sister, state, play);
            break;
        case ScythePhase::Aim:
            StepScytheAim(*sister, state);
            break;
        case ScythePhase::Sweep:
            StepScytheSweep(*sister, state, play);
            break;
    }
}

static void StartCharge(BossTw& sister, SisterState& state) {
    state.attack = Attack::Charge;
    state.passesLeft = IsEnraged(sister) ? ENRAGED_CHARGE_PASSES : CHARGE_PASSES;
    state.yaw = sister.actor.shape.rot.y;
    state.pitch = 0;
    StartWindUp(state, FIRST_WINDUP_FRAMES);
    sister.actionFunc = SisterCharge;
    sister.actor.speedXZ = 0.0f;
    Animation_MorphToLoop(&sister.skelAnime, Anim(gTwinrovaKotakeKoumeFlyAnim), -5.0f);
    Audio_PlayActorSound2(&sister.actor, NA_SE_EN_TWINROBA_POWERUP);
}

static void StartScythe(BossTw& sister, SisterState& state, bool high, s32 passes) {
    const Vec3f& pos = sister.actor.world.pos;
    state.attack = Attack::Scythe;
    state.scythePhase = ScythePhase::Move;
    state.frame = 0;
    state.windUpFrames = SCYTHE_AIM_FRAMES;
    state.passesLeft = passes;
    state.high = high;
    const bool alongX = std::abs(pos.x) > std::abs(pos.z);
    state.station = { alongX ? std::copysign(SCYTHE_STATION, pos.x) : 0.0f, 0.0f,
                      alongX ? 0.0f : std::copysign(SCYTHE_STATION, pos.z) };
    sister.actionFunc = SisterScythe;
    sister.actor.speedXZ = 0.0f;
}

void SamusBossTwinrovaSisters_TryStartAttack(BossTw& sister, PlayState* play) {
    const BossTw* other = OtherSister(sister);
    if (IsCrossfire() || (other == nullptr) || (StateOf(*other).attack != Attack::None) ||
        (other->actionFunc == BossTw_ShootBeam) || (HitsTaken(sister) >= HITS_TO_MERGE) ||
        (sTwinrovaPtr->timers[2] > MERCY_TIMER) || Player_InCsMode(play) ||
        !SamusTwinrova_IsOnPlatform(GET_PLAYER(play)->actor.world.pos)) {
        return;
    }
    if (!sister.work[CAN_SHOOT]) {
        if (Rand_ZeroOne() < CHARGE_CHANCE) {
            StartCharge(sister, StateOf(sister));
        }
        return;
    }
    // Never two scythes without a beam the lens can catch between them.
    sScytheLast = !sScytheLast && (Rand_ZeroOne() < SCYTHE_CHANCE);
    if (sScytheLast) {
        StartScythe(sister, StateOf(sister), Rand_ZeroOne() < HIGH_SCYTHE_CHANCE, IsEnraged(sister) ? 2 : 1);
    }
}

[[nodiscard]] static BossTw* FindSister(PlayState* play, s32 params) {
    for (Actor* actor = play->actorCtx.actorLists[ACTORCAT_BOSS].head; actor != nullptr; actor = actor->next) {
        if ((actor->id == ACTOR_BOSS_TW) && (actor->params == params) && (actor->update != nullptr)) {
            return reinterpret_cast<BossTw*>(actor);
        }
    }
    return nullptr;
}

static void StartCrossfirePhase(CrossfirePhase phase) {
    sCrossfire.phase = phase;
    sCrossfire.frame = 0;
    sCrossfire.followed = false;
}

static void TakePosts() {
    for (s32 i = 0; i < 2; i++) {
        sSisters[i].post = PILLARS[(sCrossfire.side + i) % PILLARS.size()];
    }
}

[[nodiscard]] static bool AtPost(const BossTw& sister) {
    Vec3f pos = sister.actor.world.pos;
    Vec3f post = StateOf(sister).post;
    return (sister.actionFunc == SisterHover) && (Math_Vec3f_DistXYZ(&pos, &post) < POST_REACH);
}

void SamusBossTwinrovaSisters_StartCrossfire(const Vec3f& from, PlayState* play) {
    sCrossfire = {};
    sCrossfire.side = static_cast<s32>(Rand_ZeroFloat(3.99f));
    sCrossfire.leader = static_cast<s32>(Rand_ZeroFloat(1.99f));
    for (s32 i = 0; i < 2; i++) {
        BossTw* sister = FindSister(play, i);
        if (sister == nullptr) {
            continue;
        }
        sSisters[i] = {};
        sSisters[i].targetScale = SISTER_SCALE;
        sister->actor.world.pos = from;
        sister->actor.colChkInfo.health = 0;
        sister->actor.flags |= ACTOR_FLAG_ATTENTION_ENABLED;
        sister->visible = true;
        sister->work[CAN_SHOOT] = false;
        Actor_SetScale(&sister->actor, MERGED_SCALE);
        StartHover(*sister);
        Audio_PlayActorSound2(&sister->actor, IsFire(*sister) ? NA_SE_EN_TWINROBA_LAUGH : NA_SE_EN_TWINROBA_LAUGH2);
    }
    TakePosts();
    StartCrossfirePhase(CrossfirePhase::Gather);
}

// A low sweep, then a high one, or the other way around. The second starts aiming as the first sweeps.
static void StepScythes(std::array<BossTw*, 2>& sisters) {
    BossTw& leader = *sisters[sCrossfire.leader];
    BossTw& follower = *sisters[1 - sCrossfire.leader];
    const SisterState& first = StateOf(leader);
    if (!sCrossfire.followed) {
        if ((first.attack == Attack::None) || (first.scythePhase == ScythePhase::Sweep)) {
            StartScythe(follower, StateOf(follower), !first.high, 1);
            sCrossfire.followed = true;
        }
    } else if ((leader.actionFunc == SisterHover) && (follower.actionFunc == SisterHover)) {
        StartCrossfirePhase(CrossfirePhase::Settle);
    }
}

static void StepBeams(std::array<BossTw*, 2>& sisters, PlayState* play) {
    BossTw& leader = *sisters[sCrossfire.leader];
    BossTw& follower = *sisters[1 - sCrossfire.leader];
    if (!sCrossfire.followed && (sCrossfire.frame >= SECOND_BEAM_FRAMES)) {
        sCrossfire.followed = true;
        if (follower.actionFunc == SisterHover) {
            BossTw_SetupShootBeam(&follower, play);
        }
    }
    if (!sCrossfire.followed || (leader.actionFunc != SisterHover) || (follower.actionFunc != SisterHover)) {
        return;
    }
    if (HitsTaken(leader) >= CROSSFIRE_HITS) {
        StartCrossfirePhase(CrossfirePhase::Merge);
        return;
    }
    sCrossfire.leader = 1 - sCrossfire.leader;
    sCrossfire.side++;
    TakePosts();
    StartCrossfirePhase(CrossfirePhase::Gather);
}

// Hides them, with the hit counts they had when they first merged.
static void EndCrossfire(std::array<BossTw*, 2>& sisters, PlayState* play) {
    for (BossTw* sister : sisters) {
        if (sister != nullptr) {
            BossTw_SetupWait(sister, play);
            sister->actor.colChkInfo.health = HITS_TO_MERGE / 2;
        }
    }
    sCrossfire = {};
}

// They circle the platform's center, closing in and shrinking into each other.
[[nodiscard]] static bool StepMerge(std::array<BossTw*, 2>& sisters, PlayState* play) {
    const s16 frame = sCrossfire.frame;
    const f32 radius = MERGE_RADIUS * std::max(0.0f, 1.0f - static_cast<f32>(frame) / (MERGE_FRAMES - 10));
    for (s32 i = 0; i < 2; i++) {
        const s16 angle = static_cast<s16>(frame * MERGE_SPIN + i * 0x8000);
        sSisters[i].post = { Math_SinS(angle) * radius, PILLAR_FLY_Y, Math_CosS(angle) * radius };
        sSisters[i].targetScale = (frame >= MERGE_FRAMES - MERGE_SHRINK_FRAMES) ? MERGED_SCALE : SISTER_SCALE;
        SamusTwinrova_SpawnFlames(play, ElementOf(*sisters[i]), sisters[i]->actor.world.pos, 1, 40.0f, 4.0f);
    }
    if (frame < MERGE_FRAMES) {
        return false;
    }
    EndCrossfire(sisters, play);
    return true;
}

bool SamusBossTwinrovaSisters_StepCrossfire(PlayState* play) {
    std::array<BossTw*, 2> sisters = { FindSister(play, 0), FindSister(play, 1) };
    if (!IsCrossfire() || (sisters[0] == nullptr) || (sisters[1] == nullptr)) {
        // Called off, as when the setting is turned off mid-fight.
        EndCrossfire(sisters, play);
        return true;
    }
    sCrossfire.frame++;
    const bool ready = AtPost(*sisters[0]) && AtPost(*sisters[1]);
    switch (sCrossfire.phase) {
        case CrossfirePhase::Gather:
            if ((!ready && (sCrossfire.frame < GATHER_FRAMES)) || Player_InCsMode(play)) {
                break;
            }
            if (SamusTwinrova_IsOnPlatform(GET_PLAYER(play)->actor.world.pos)) {
                BossTw& leader = *sisters[sCrossfire.leader];
                StartCrossfirePhase(CrossfirePhase::Scythes);
                StartScythe(leader, StateOf(leader), Rand_ZeroOne() < 0.5f, 1);
            } else {
                StartCrossfirePhase(CrossfirePhase::Settle);
            }
            break;
        case CrossfirePhase::Scythes:
            StepScythes(sisters);
            break;
        case CrossfirePhase::Settle:
            if ((ready && (sCrossfire.frame >= SETTLE_FRAMES)) || (sCrossfire.frame >= GATHER_FRAMES)) {
                StartCrossfirePhase(CrossfirePhase::Beams);
                BossTw_SetupShootBeam(sisters[sCrossfire.leader], play);
            }
            break;
        case CrossfirePhase::Beams:
            StepBeams(sisters, play);
            break;
        case CrossfirePhase::Merge:
            return StepMerge(sisters, play);
        case CrossfirePhase::Off:
            break;
    }
    return false;
}

// Vanilla's moves would send her flying around; in a crossfire she goes back to her post.
static void KeepInCrossfire(BossTw& sister) {
    const BossTwActionFunc action = sister.actionFunc;
    if (IsCrossfire() && ((action == BossTw_FlyTo) || (action == BossTw_TurnToPlayer) || (action == BossTw_Laugh) ||
                          (action == BossTw_Spin))) {
        StartHover(sister);
    }
}

// Vanilla never hits a sister who is casting, so it leaves her beam behind.
static void CutOffBeam(BossTw& sister) {
    if (sister.actionFunc == BossTw_HitByBeam) {
        sister.beamDist = 0.0f;
        sister.beamReflectionDist = 0.0f;
        sister.flameAlpha = 0.0f;
        sister.spawnPortalAlpha = 0.0f;
    }
}

// A parry as she reaches Samus knocks her out of the charge, reeling as from a returned beam.
void SamusBossTwinrovaSisters_BeforeUpdate(BossTw& sister, PlayState* play) {
    SisterState& state = StateOf(sister);
    const Vec3f& pos = sister.actor.world.pos;
    const Vec3f body = { pos.x, pos.y + BODY_LIFT, pos.z };
    if ((state.attack != Attack::Charge) || (state.chargePhase != ChargePhase::Dive) ||
        !SamusTwinrova_IsParried(*GET_PLAYER(play), body, sister.actor.velocity)) {
        return;
    }
    EndAttack(sister, state);
    state.recoil = PARRY_RECOIL;
    BossTw_SetupHitByBeam(&sister, play);
    Audio_PlayActorSound2(&sister.actor, NA_SE_EN_TWINROBA_DAMAGE_VOICE);
    Audio_PlayActorSound2(&sister.actor, NA_SE_IT_SHIELD_REFLECT_SW);
    SamusTwinrova_SpawnFlames(play, ElementOf(sister), body, 20, 50.0f, 18.0f);
}

// The shield and the lens can't block a charge, and a reeling sister can't hurt Samus.
static void UpdateContact(BossTw& sister, const SisterState& state) {
    ColliderInfo& info = sister.collider.info;
    const bool diving = (state.attack == Attack::Charge) && (state.chargePhase == ChargePhase::Dive);
    info.toucher.dmgFlags = diving ? DMG_UNBLOCKABLE : CONTACT_FLAGS;
    info.toucher.effect = diving ? HIT_SPECIAL_EFFECT_KNOCKBACK : HIT_SPECIAL_EFFECT_NONE;
    if (diving) {
        sister.collider.dim.radius = CHARGE_RADIUS;
    } else if (sister.actionFunc == BossTw_HitByBeam) {
        info.toucher.dmgFlags = 0;
    }
}

void SamusBossTwinrovaSisters_AfterUpdate(BossTw& sister, PlayState* play) {
    SisterState& state = StateOf(sister);
    if ((state.attack != Attack::None) && (sister.actionFunc != SisterCharge) && (sister.actionFunc != SisterScythe)) {
        EndAttack(sister, state);
    }
    if (state.recoil > 1.0f) {
        sister.actor.world.pos.x -= Math_SinS(state.yaw) * state.recoil;
        sister.actor.world.pos.z -= Math_CosS(state.yaw) * state.recoil;
        state.recoil *= 0.8f;
    }
    KeepInCrossfire(sister);
    CutOffBeam(sister);
    UpdateContact(sister, state);
    SamusTwinrova_UpdatePatches(state.patches, play);
    const bool coned = (state.attack == Attack::Charge) && (state.chargePhase != ChargePhase::Rise);
    Math_ApproachF(&state.cone, coned ? 1.0f : 0.0f, 1.0f, coned ? 0.08f : 0.12f);
    const bool sweeping = (state.attack == Attack::Scythe) && (state.scythePhase == ScythePhase::Sweep);
    Math_ApproachF(&state.beam, sweeping ? 1.0f : 0.0f, 1.0f, 0.34f);
}

// Fits the cone around her head, hat and broom as posed, along her direction of flight.
static void FitCone(const BossTw& sister, SisterState& state) {
    const Vec3f axis = SamusTwinrova_Direction(state.yaw, state.pitch);
    const Vec3f& pos = sister.actor.world.pos;
    const std::array<Vec3f, 4> points = { sister.actor.focus.pos, sister.crownPos, sister.scepterFlamePos[0],
                                          sister.scepterFlamePos[4] };
    std::array<ConePoint, 4> fitted = {};
    f32 front = 0.0f;
    f32 back = -CONE_MIN_BEHIND;
    for (size_t i = 0; i < points.size(); i++) {
        const Vec3f offset = { points[i].x - pos.x, points[i].y - pos.y - BODY_LIFT, points[i].z - pos.z };
        const f32 along = offset.x * axis.x + offset.y * axis.y + offset.z * axis.z;
        const f32 outwardSq = SQ(offset.x) + SQ(offset.y) + SQ(offset.z) - SQ(along);
        fitted[i] = { along, sqrtf(std::max(0.0f, outwardSq)) };
        front = std::max(front, along);
        back = std::min(back, along);
    }
    const f32 ahead = std::min(front, CONE_MAX_REACH) + CONE_NOSE;
    const f32 behind = std::min(-back, CONE_MAX_REACH);
    f32 radius = CONE_MIN_RADIUS;
    for (const ConePoint& point : fitted) {
        const f32 along = std::clamp((ahead - point.along) / (ahead + behind), 0.2f, 1.0f);
        radius = std::max(radius, (point.outward + CONE_MARGIN) / std::pow(along, CONE_CURVE));
    }
    radius = std::min(radius, CONE_MAX_RADIUS);
    if (state.coneRadius <= 0.0f) {
        state.coneAhead = ahead;
        state.coneBehind = behind;
        state.coneRadius = radius;
    }
    Math_ApproachF(&state.coneAhead, ahead, 0.3f, 20.0f);
    Math_ApproachF(&state.coneBehind, behind, 0.3f, 20.0f);
    Math_ApproachF(&state.coneRadius, radius, 0.3f, 10.0f);
}

static void DrawScythe(PlayState* play, const BossTw& sister, const SisterState& state) {
    const bool aiming = (state.attack == Attack::Scythe) && (state.scythePhase == ScythePhase::Aim);
    if (!aiming && (state.beam <= 0.0f)) {
        return;
    }
    const Vec3f origin = ScytheOrigin(sister, state);
    const Vec3f end = { origin.x + Math_SinS(state.sweepYaw) * SCYTHE_DRAWN_LENGTH, origin.y,
                        origin.z + Math_CosS(state.sweepYaw) * SCYTHE_DRAWN_LENGTH };
    if (aiming) {
        // A thin line shows where the sweep starts and how high it runs.
        const f32 ready = std::min(1.0f, static_cast<f32>(state.frame) / state.windUpFrames);
        SamusBeam_DrawRay(play, end, origin, AIM_CORE_WIDTH, AIM_GLOW_WIDTH, SamusTwinrova_CoreColor(ElementOf(sister)),
                          SamusTwinrova_GlowColor(ElementOf(sister)), static_cast<u8>(60 + 140 * ready));
    } else {
        SamusBeam_DrawRay(play, end, origin, SCYTHE_CORE_WIDTH, SCYTHE_GLOW_WIDTH,
                          SamusTwinrova_CoreColor(ElementOf(sister)), SamusTwinrova_GlowColor(ElementOf(sister)),
                          static_cast<u8>(255 * state.beam));
    }
}

void SamusBossTwinrovaSisters_Draw(BossTw& sister, PlayState* play) {
    SisterState& state = StateOf(sister);
    SamusTwinrova_DrawPatches(play, state.patches);
    DrawScythe(play, sister, state);
    if (state.cone > 0.01f) {
        FitCone(sister, state);
        const Vec3f& pos = sister.actor.world.pos;
        FrameInterpolation_RecordOpenChild(&state.cone, 0);
        SamusTwinrova_DrawCone(play, ElementOf(sister),
                               { { pos.x, pos.y + BODY_LIFT, pos.z },
                                 state.yaw,
                                 state.pitch,
                                 state.coneAhead,
                                 state.coneBehind,
                                 state.coneRadius,
                                 state.cone });
        FrameInterpolation_RecordCloseChild();
    } else {
        state.coneRadius = 0.0f;
    }
}

void SamusBossTwinrovaSisters_Reset() {
    sSisters = {};
    sCrossfire = {};
    sScytheLast = false;
}
