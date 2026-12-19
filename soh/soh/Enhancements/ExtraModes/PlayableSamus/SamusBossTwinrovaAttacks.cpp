#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <vector>

#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusBeam.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusBossTwinrovaAttacks.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusBossTwinrovaHazards.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusBossTwinrovaSisters.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/frame_interpolation.h"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "objects/gameplay_keep/gameplay_keep.h"
#include "objects/object_tw/object_tw.h"
#include "overlays/actors/ovl_Boss_Tw/z_boss_tw.h"
void BossTw_TwinrovaSetupFly(BossTw* tw, PlayState* play);
void BossTw_TwinrovaSetupLaugh(BossTw* tw, PlayState* play);
void BossTw_TwinrovaSetupChargeBlast(BossTw* tw, PlayState* play);
void BossTw_TwinrovaSetupDoneBlastShoot(BossTw* tw, PlayState* play);
void BossTw_TwinrovaFly(BossTw* tw, PlayState* play);
void BossTw_TwinrovaArriveAtTarget(BossTw* tw, PlayState* play);
void BossTw_TwinrovaShootBlast(BossTw* tw, PlayState* play);
void BossTw_TwinrovaDoneBlastShoot(BossTw* tw, PlayState* play);
void BossTw_TwinrovaStun(BossTw* tw, PlayState* play);
void BossTw_TwinrovaDeathCS(BossTw* tw, PlayState* play);
void BossTw_AddDotEffect(PlayState* play, Vec3f* pos, Vec3f* speed, Vec3f* accel, f32 scale, s16 element, s16 count);
f32 BossTw_GetFloorY(Vec3f* pos);
}

namespace {
enum class Attack { None, Lances, Meteors, Dive, Halves };
enum class DivePhase { WindUp, Dive, Rise };
enum class HalvesPhase { Off, Warn, Burn, Fade };

struct AttackState {
    Attack type = Attack::None;
    s16 frame = 0;
    s32 remaining = 0;
    DivePhase divePhase = DivePhase::WindUp;
    s16 windUpFrames = 1;
    TwinrovaAim aim = {};
    f32 speed = 0.0f;
};

struct Lance {
    s32 id;
    f32 slot;
    s16 launchFrame;
    s16 frame;
    bool flying;
    Vec3f pos;
    TwinrovaAim aim;
};

struct Meteor {
    s32 id;
    Vec3f start;
    Vec3f target;
    s16 fallFrames;
    s16 frame;
};

// The platform split down the middle; `fireYaw` points into the burning half.
struct Halves {
    HalvesPhase phase = HalvesPhase::Off;
    s16 frame = 0;
    s16 warnFrames = 0;
    s16 fireYaw = 0;
    s32 burnsLeft = 0;
    f32 strength = 0.0f;
};
} // namespace

static constexpr s32 SECOND_HALF_HEALTH = 12;
static constexpr s16 ICE_BLAST_PARAMS = 0x66;
static constexpr s16 FIRE_BLAST_PARAMS = 0x64;
static constexpr s16 BLAST_RETURNING_STATE = 10;
static constexpr s16 BLAST_THROW_FRAME = 12;
static constexpr s16 BLAST_VOICE_FRAME = 8;
static constexpr s32 BLAST_SPARKS = 60;
static constexpr f32 ATTACK_CHANCE = 0.5f;
static constexpr f32 SECOND_HALF_ATTACK_CHANCE = 0.7f;
static constexpr s32 MAX_BLASTS_IN_A_ROW = 2;
static constexpr f32 SECOND_THROW_CHANCE = 0.5f;
// Vanilla counts down from 100 or 150 after her magic hits; she holds back until this many are left.
static constexpr s16 MERCY_TIMER = 60;
static constexpr s16 FROZEN_MERCY = 100;
static constexpr u32 TWO_HEARTS = 0x20;
static constexpr u32 THREE_HEARTS = 0x30;
static constexpr f32 HOVER_SPEED = 14.0f;

static constexpr s32 LANCE_COUNT = 6;
static constexpr s16 LANCE_FIRST_LAUNCH = 30;
static constexpr s16 LANCE_INTERVAL = 13;
static constexpr s16 SECOND_HALF_LANCE_INTERVAL = 10;
static constexpr s16 LANCE_GROW_FRAMES = 12;
static constexpr s16 LANCE_LOCK_FRAMES = 4;
static constexpr s16 LANCE_LIFE_FRAMES = 60;
static constexpr f32 LANCE_SPEED = 36.0f;
static constexpr f32 LANCE_MAX_LEAD = 150.0f;
static constexpr f32 LANCE_RING_RADIUS = 95.0f;
static constexpr f32 LANCE_RING_LIFT = 30.0f;
static constexpr f32 LANCE_RING_SPIN = 0x180;
static constexpr f32 LANCE_HIT_RADIUS = 20.0f;
static constexpr f32 LANCE_LENGTH = 92.0f;
static constexpr f32 LANCE_RADIUS = 10.0f;
static constexpr f32 LANCE_TRAIL = 170.0f;

static constexpr s32 METEOR_COUNT = 7;
static constexpr s32 SECOND_HALF_METEOR_COUNT = 9;
static constexpr s16 METEOR_FIRST_FRAME = 18;
static constexpr s16 METEOR_INTERVAL = 14;
static constexpr s16 SECOND_HALF_METEOR_INTERVAL = 11;
static constexpr s16 METEOR_FALL_FRAMES = 26;
static constexpr s16 SECOND_HALF_METEOR_FALL_FRAMES = 22;
static constexpr f32 METEOR_HEIGHT = 560.0f;
static constexpr f32 METEOR_SLANT = 180.0f;
static constexpr f32 METEOR_LEAD = 0.6f;
static constexpr f32 METEOR_MAX_LEAD = 140.0f;
static constexpr f32 METEOR_BLAST_RADIUS = 58.0f;
static constexpr f32 METEOR_BLAST_HEIGHT = 60.0f;
static constexpr f32 METEOR_RADIUS = 22.0f;
static constexpr f32 METEOR_MARGIN = 35.0f;
// The shadow model's own radius.
static constexpr f32 SHADOW_RADIUS = 55.0f;
static constexpr s16 METEOR_PATCH_FRAMES = 80;
static constexpr f32 METEOR_PATCH_SIZE = 1.6f;

static constexpr s32 DIVE_PASSES = 2;
static constexpr s32 SECOND_HALF_DIVE_PASSES = 3;
static constexpr s16 DIVE_WINDUP_FRAMES = 26;
static constexpr s16 DIVE_CHAIN_FRAMES = 16;
static constexpr s16 DIVE_SPIN = 0x3000;
static constexpr f32 DIVE_ACCEL = 8.0f;
static constexpr f32 DIVE_SPEED = 35.0f;
static constexpr f32 DIVE_Y = TWINROVA_PLATFORM_Y + 68.0f;
static constexpr f32 DIVE_LEAD_FRAMES = 8.0f;
static constexpr f32 DIVE_MAX_LEAD = 100.0f;
static constexpr s16 DIVE_AIM_FRAMES = 3;
static constexpr f32 DIVE_PASS_DISTANCE = 240.0f;
static constexpr f32 DIVE_BOUNDS = 440.0f;
static constexpr s16 DIVE_MAX_FRAMES = 60;
static constexpr s16 DIVE_RISE_FRAMES = 14;
static constexpr f32 DIVE_REACH = 52.0f;
static constexpr f32 DIVE_HALF_HEIGHT = 65.0f;
static constexpr f32 DIVE_BACK_SPEED = 4.0f;
static constexpr f32 PARRY_RECOIL = 24.0f;

static constexpr s16 HALVES_WARN_FRAMES = 46;
static constexpr s16 HALVES_SWAP_FRAMES = 36;
static constexpr s16 HALVES_BURN_FRAMES = 80;
static constexpr s16 HALVES_FADE_FRAMES = 14;
static constexpr s16 HALVES_GROW_FRAMES = 5;
static constexpr s16 HALVES_LANCE_FRAME = 8;
static constexpr s16 HALVES_LANCE_INTERVAL = 26;
static constexpr s32 HALVES_LANCES = 2;
static constexpr s16 HALVES_LANCE_LAUNCH = 24;
// A neutral strip along the middle.
static constexpr f32 HALVES_MARGIN = 12.0f;
static constexpr f32 HALVES_FIRE_REACH = 14.0f;
static constexpr u32 HALVES_FIRE_DAMAGE = 0x10;
static constexpr f32 HALVES_KNOCKBACK = 4.0f;
static constexpr s32 FLAME_ROWS = 3;
static constexpr s32 FLAME_COLUMNS = 7;
static constexpr f32 FLAME_SPACING = 98.0f;
static constexpr f32 FLAME_SIZE = 1.5f;
static constexpr s32 FLOOR_ROWS = 4;
static constexpr s32 FLOOR_COLUMNS = 8;
static constexpr f32 FLOOR_CELL = 86.0f;
static constexpr f32 FLOOR_LIFT = 2.0f;
static constexpr f32 FLOOR_TEXELS_PER_UNIT = 0.32f;
static constexpr u8 FLOOR_EDGE_ALPHA = 90;

static constexpr s16 SPLIT_FRAMES = 36;
static constexpr s16 SPLIT_SHRINK_FRAMES = 10;
static constexpr f32 SPLIT_Y = 400.0f;
static constexpr f32 HIDDEN_Y = -2000.0f;
static constexpr s16 RETURN_FRAMES = 24;
static constexpr s16 RETURN_GROW_FRAMES = 12;

static constexpr u8 WEAKNESS_DAMAGE = 1;
// Her flinch, after which she gets up early at half health.
static constexpr s16 HALF_HEALTH_STUN_FRAMES = 20;
static constexpr f32 STUN_FOG_NEAR = 800.0f;
static constexpr f32 STUN_FOG_PULSE = 60.0f;
static constexpr f32 STUN_FOG_FAR = 1200.0f;

static AttackState sAttack;
static std::vector<Lance> sLances;
static std::vector<Meteor> sMeteors;
static TwinrovaPatches sPatches;
static Halves sHalves;
static s32 sNextId = 0;
static Attack sLastAttack = Attack::None;
static s32 sBlastsSinceAttack = 0;
static bool sLastBlastWasFire = false;
static bool sThrewSecond = false;
static bool sCrossfireDone = false;
static s16 sTransitionFrame = 0;
static f32 sFullScale = 0.0f;
static f32 sRecoil = 0.0f;
static s16 sRecoilYaw = 0;
static bool sSlippery = false;
static u8 sHiddenShotTimer = 0;
// The element of the last blast the lens sent back.
static std::optional<TwinrovaElement> sReturnedElement;
static bool sStopsAtHalf = false;

static void TwinrovaLances(BossTw* tw, PlayState* play);
static void TwinrovaMeteors(BossTw* tw, PlayState* play);
static void TwinrovaDive(BossTw* tw, PlayState* play);
static void TwinrovaHalves(BossTw* tw, PlayState* play);

bool SamusBossTwinrovaAttacks_IsSecondHalf(const BossTw& twinrova) {
    return static_cast<s8>(twinrova.actor.colChkInfo.health) <= SECOND_HALF_HEALTH;
}

[[nodiscard]] static bool IsAttackAction(BossTwActionFunc action) {
    return (action == TwinrovaLances) || (action == TwinrovaMeteors) || (action == TwinrovaDive) ||
           (action == TwinrovaHalves);
}

[[nodiscard]] static AnimationHeader* Anim(const char* name) {
    return reinterpret_cast<AnimationHeader*>(const_cast<char*>(name));
}

[[nodiscard]] static Vec3f Moved(const Vec3f& from, const Vec3f& direction, f32 distance) {
    return { from.x + direction.x * distance, from.y + direction.y * distance, from.z + direction.z * distance };
}

[[nodiscard]] static Vec3f Chest(const Player& player) {
    const Vec3f& samus = player.actor.world.pos;
    return { samus.x, samus.y + SamusTwinrova_HeadHeight() * 0.6f, samus.z };
}

// The third catch flies back at her for a while, and she shouldn't be attacking meanwhile.
[[nodiscard]] static const BossTw* FindReturningBlast(PlayState* play) {
    for (Actor* actor = play->actorCtx.actorLists[ACTORCAT_BOSS].head; actor != nullptr; actor = actor->next) {
        if ((actor->id == ACTOR_BOSS_TW) &&
            ((actor->params == FIRE_BLAST_PARAMS) || (actor->params == ICE_BLAST_PARAMS))) {
            const BossTw* blast = reinterpret_cast<const BossTw*>(actor);
            if (blast->csState1 == BLAST_RETURNING_STATE) {
                return blast;
            }
        }
    }
    return nullptr;
}

[[nodiscard]] static bool IsBlastReturning(PlayState* play) {
    return FindReturningBlast(play) != nullptr;
}

static void SetSlippery(bool slippery) {
    if (slippery != sSlippery) {
        sSlippery = slippery;
        GameInteractor::State::SlipperyFloorActive = slippery ? 1 : 0;
    }
}

static void HoverAtPillar(BossTw& tw) {
    Vec3f& pos = tw.actor.world.pos;
    SkelAnime_Update(&tw.skelAnime);
    Math_ApproachF(&pos.x, tw.targetPos.x, 0.1f, HOVER_SPEED);
    Math_ApproachF(&pos.y, tw.targetPos.y, 0.1f, HOVER_SPEED);
    Math_ApproachF(&pos.z, tw.targetPos.z, 0.1f, HOVER_SPEED);
    Math_ApproachF(&tw.targetPos.y, 380.0f, 1.0f, 2.0f);
    Math_ApproachS(&tw.actor.shape.rot.y, tw.actor.yawTowardsPlayer, 5, 0x1000);
}

static void Shatter(PlayState* play, const Vec3f& center) {
    Vec3f pos = center;
    SoundSource_PlaySfxAtFixedWorldPos(play, &pos, 20, NA_SE_EV_ICE_BROKEN);
    SamusTwinrova_SpawnFlames(play, TwinrovaElement::Ice, center, 5, 30.0f, 10.0f);
}

static void ShatterLances(PlayState* play) {
    for (const Lance& lance : sLances) {
        Shatter(play, lance.pos);
    }
    sLances.clear();
}

static void PutOutHalves() {
    if ((sHalves.phase != HalvesPhase::Off) && (sHalves.phase != HalvesPhase::Fade)) {
        sHalves.phase = HalvesPhase::Fade;
        sHalves.frame = 0;
        // Its flames go out with it.
        for (TwinrovaPatch& patch : sPatches) {
            if (!patch.harmful) {
                patch.frames = std::min<s16>(patch.frames, patch.age + HALVES_FADE_FRAMES);
            }
        }
    }
}

static void AddLance(f32 slot, s16 launchFrame) {
    sLances.push_back({ sNextId++, slot, launchFrame, 0, false, {}, {} });
}

// Puts an ice hit on Samus for the next collision check, so vanilla's own freeze and damage follow.
static void FreezeSamus(BossTw& tw, PlayState* play) {
    static ColliderCylinderInit sInit = {
        { COLTYPE_NONE, AT_ON | AT_TYPE_ENEMY, AC_NONE, OC1_NONE, OC2_NONE, COLSHAPE_CYLINDER },
        { ELEMTYPE_UNK0,
          { DMG_UNBLOCKABLE, HIT_SPECIAL_EFFECT_ICE, TWO_HEARTS },
          { 0x00000000, 0x00, 0x00 },
          TOUCH_ON | TOUCH_SFX_NORMAL,
          BUMP_NONE,
          OCELEM_NONE },
        { 30, 80, 0, { 0, 0, 0 } },
    };
    static ColliderCylinder sCollider = {};
    const Vec3f& samus = GET_PLAYER(play)->actor.world.pos;
    Collider_InitCylinder(play, &sCollider);
    Collider_SetCylinder(play, &sCollider, &tw.actor, &sInit);
    sCollider.dim.pos = { static_cast<s16>(samus.x), static_cast<s16>(samus.y), static_cast<s16>(samus.z) };
    CollisionCheck_SetAT(play, &play->colChkCtx, &sCollider.base);
}

static void EndAttack() {
    sAttack.type = Attack::None;
    sBlastsSinceAttack = 0;
}

static void BeginAttack(BossTw& tw, Attack type, BossTwActionFunc action) {
    sAttack = {};
    sAttack.type = type;
    sLastAttack = type;
    tw.actionFunc = action;
    tw.actor.speedXZ = 0.0f;
    Audio_PlayActorSound2(&tw.actor, NA_SE_EN_TWINROBA_POWERUP);
}

static void RaiseArms(BossTw& tw) {
    Animation_MorphToPlayOnce(&tw.skelAnime, Anim(gTwinrovaWindUpAnim), -5.0f);
}

static void TwinrovaLances(BossTw* tw, PlayState* play) {
    HoverAtPillar(*tw);
    Actor_PlaySfx_Flagged(&tw->actor, NA_SE_EN_TWINROBA_MS_FREEZE - SFX_FLAG);
    sAttack.frame++;
    if (sLances.empty()) {
        EndAttack();
        BossTw_TwinrovaSetupChargeBlast(tw, play);
    }
}

static void SpawnMeteor(const BossTw& tw, const Player& player, s16 fallFrames) {
    constexpr f32 limit = TWINROVA_PLATFORM_HALF_WIDTH - METEOR_MARGIN;
    Vec3f target = SamusTwinrova_LeadSamus(player, fallFrames * METEOR_LEAD, METEOR_MAX_LEAD);
    target = { std::clamp(target.x, -limit, limit), TWINROVA_PLATFORM_Y, std::clamp(target.z, -limit, limit) };
    // Slanted, as if thrown from her side.
    const s16 yaw = SamusTwinrova_AimAt(target, tw.actor.world.pos).yaw;
    const Vec3f start = { target.x + Math_SinS(yaw) * METEOR_SLANT, target.y + METEOR_HEIGHT,
                          target.z + Math_CosS(yaw) * METEOR_SLANT };
    sMeteors.push_back({ sNextId++, start, target, fallFrames, 0 });
}

static void TwinrovaMeteors(BossTw* tw, PlayState* play) {
    const bool secondHalf = SamusBossTwinrovaAttacks_IsSecondHalf(*tw);
    const s16 interval = secondHalf ? SECOND_HALF_METEOR_INTERVAL : METEOR_INTERVAL;
    HoverAtPillar(*tw);
    Actor_PlaySfx_Flagged(&tw->actor, NA_SE_EN_TWINROBA_MS_FIRE - SFX_FLAG);
    sAttack.frame++;
    if ((sAttack.remaining > 0) && (sAttack.frame >= METEOR_FIRST_FRAME) &&
        ((sAttack.frame - METEOR_FIRST_FRAME) % interval == 0)) {
        sAttack.remaining--;
        SpawnMeteor(*tw, *GET_PLAYER(play), secondHalf ? SECOND_HALF_METEOR_FALL_FRAMES : METEOR_FALL_FRAMES);
        Audio_PlayActorSound2(&tw->actor, NA_SE_EN_TWINROBA_THROW_MASIC);
    }
    if ((sAttack.remaining <= 0) && sMeteors.empty()) {
        EndAttack();
        BossTw_TwinrovaSetupChargeBlast(tw, play);
    }
}

static void StartDiveWindUp(s16 frames) {
    sAttack.divePhase = DivePhase::WindUp;
    sAttack.windUpFrames = frames;
    sAttack.frame = 0;
    sAttack.speed = 0.0f;
}

static void AimDive(const BossTw& tw, const Player& player) {
    Vec3f target = SamusTwinrova_LeadSamus(player, DIVE_LEAD_FRAMES, DIVE_MAX_LEAD);
    target.y = DIVE_Y;
    sAttack.aim = SamusTwinrova_AimAt(tw.actor.world.pos, target);
}

static void HitWithDive(BossTw& tw, PlayState* play) {
    const Player& player = *GET_PLAYER(play);
    const Vec3f& samus = player.actor.world.pos;
    const Vec3f& pos = tw.actor.world.pos;
    const Vec3f& step = tw.actor.velocity;
    const f32 stepSq = SQ(step.x) + SQ(step.z);
    const f32 toward = (samus.x - pos.x) * step.x + (samus.z - pos.z) * step.z;
    const f32 t = (stepSq > 0.0f) ? std::clamp(toward / stepSq, 0.0f, 1.0f) : 0.0f;
    const f32 across = sqrtf(SQ(pos.x + step.x * t - samus.x) + SQ(pos.z + step.z * t - samus.z));
    if (!SamusTwinrova_CanBeHit(player) || Player_InCsMode(play) || (across > DIVE_REACH) ||
        (samus.y > pos.y + DIVE_HALF_HEIGHT) || (samus.y + SamusTwinrova_HeadHeight() < pos.y - DIVE_HALF_HEIGHT)) {
        return;
    }
    Actor_SetPlayerKnockbackLarge(play, &tw.actor, 8.0f, sAttack.aim.yaw, 7.0f, THREE_HEARTS);
}

static void StepDive(BossTw& tw, PlayState* play) {
    const Vec3f& pos = tw.actor.world.pos;
    if (sAttack.frame <= DIVE_AIM_FRAMES) {
        AimDive(tw, *GET_PLAYER(play));
    }
    if (pos.y <= DIVE_Y) {
        sAttack.aim.pitch = 0;
    }
    sAttack.speed = std::min(sAttack.speed + DIVE_ACCEL, DIVE_SPEED);
    tw.actor.velocity = Moved({}, SamusTwinrova_Direction(sAttack.aim.yaw, sAttack.aim.pitch), sAttack.speed);
    if (pos.y > DIVE_Y) {
        tw.actor.velocity.y = std::max(tw.actor.velocity.y, DIVE_Y - pos.y);
    }
    HitWithDive(tw, play);
    const f32 passed = (pos.x - sAttack.aim.point.x) * Math_SinS(sAttack.aim.yaw) +
                       (pos.z - sAttack.aim.point.z) * Math_CosS(sAttack.aim.yaw);
    const bool outside = (std::abs(pos.x) > DIVE_BOUNDS) || (std::abs(pos.z) > DIVE_BOUNDS);
    if ((passed > DIVE_PASS_DISTANCE) || ((passed > 0.0f) && outside) || (sAttack.frame >= DIVE_MAX_FRAMES)) {
        sAttack.divePhase = DivePhase::Rise;
        sAttack.frame = 0;
    }
}

static void TwinrovaDive(BossTw* tw, PlayState* play) {
    Vec3f& pos = tw->actor.world.pos;
    SkelAnime_Update(&tw->skelAnime);
    tw->collider.base.colType = COLTYPE_METAL;
    tw->actor.shape.rot.y -= DIVE_SPIN;
    sAttack.frame++;
    if ((sAttack.frame % 4) == 0) {
        Audio_PlayActorSound2(&tw->actor, NA_SE_EN_TWINROBA_ROLL);
    }
    switch (sAttack.divePhase) {
        case DivePhase::WindUp: {
            AimDive(*tw, *GET_PLAYER(play));
            const f32 back = -DIVE_BACK_SPEED * (1.0f - static_cast<f32>(sAttack.frame) / sAttack.windUpFrames);
            tw->actor.velocity = Moved({}, SamusTwinrova_Direction(sAttack.aim.yaw, 0), back);
            if (sAttack.frame >= sAttack.windUpFrames) {
                sAttack.divePhase = DivePhase::Dive;
                sAttack.frame = 0;
                Audio_PlayActorSound2(&tw->actor, NA_SE_EN_TWINROBA_YOUNG_SHOOTVC);
            }
            break;
        }
        case DivePhase::Dive:
            StepDive(*tw, play);
            break;
        case DivePhase::Rise: {
            Math_ApproachF(&sAttack.speed, 6.0f, 0.2f, 6.0f);
            const Vec3f forward = SamusTwinrova_Direction(sAttack.aim.yaw, 0);
            tw->actor.velocity = { forward.x * sAttack.speed, 7.0f, forward.z * sAttack.speed };
            if (sAttack.frame >= DIVE_RISE_FRAMES) {
                sAttack.remaining--;
                if ((sAttack.remaining > 0) && !Player_InCsMode(play) &&
                    SamusTwinrova_IsOnPlatform(GET_PLAYER(play)->actor.world.pos)) {
                    StartDiveWindUp(DIVE_CHAIN_FRAMES);
                } else {
                    EndAttack();
                    BossTw_TwinrovaSetupFly(tw, play);
                }
            }
            break;
        }
    }
    pos = Moved(pos, tw->actor.velocity, 1.0f);
    SamusTwinrova_SpawnFlames(play, TwinrovaElement::Fire, pos, 2, 90.0f, 8.0f);
    SamusTwinrova_SpawnFlames(play, TwinrovaElement::Ice, pos, 2, 90.0f, 8.0f);
}

static void TwinrovaHalves(BossTw* tw, PlayState* play) {
    HoverAtPillar(*tw);
    sAttack.frame++;
    if (sHalves.phase == HalvesPhase::Off) {
        EndAttack();
        BossTw_TwinrovaSetupChargeBlast(tw, play);
    }
}

static void StartHalves(const Player& player) {
    const Vec3f& samus = player.actor.world.pos;
    sHalves = {};
    sHalves.phase = HalvesPhase::Warn;
    sHalves.warnFrames = HALVES_WARN_FRAMES;
    sHalves.burnsLeft = 2;
    // Her own half burns first.
    const bool alongX = Rand_ZeroOne() < 0.5f;
    const s16 axis = alongX ? 0x4000 : 0;
    const f32 side = alongX ? samus.x : samus.z;
    sHalves.fireYaw = static_cast<s16>((side >= 0.0f) ? axis : axis + 0x8000);
}

static void StartAttack(BossTw& tw, PlayState* play) {
    const bool secondHalf = SamusBossTwinrovaAttacks_IsSecondHalf(tw);
    std::vector<Attack> choices = { Attack::Lances, Attack::Meteors, Attack::Dive };
    if (secondHalf) {
        choices.push_back(Attack::Halves);
    }
    std::erase(choices, sLastAttack);
    const Attack attack = choices[static_cast<size_t>(Rand_ZeroFloat(choices.size() - 0.01f))];
    switch (attack) {
        case Attack::Lances: {
            BeginAttack(tw, attack, TwinrovaLances);
            RaiseArms(tw);
            const s16 interval = secondHalf ? SECOND_HALF_LANCE_INTERVAL : LANCE_INTERVAL;
            for (s32 i = 0; i < LANCE_COUNT; i++) {
                AddLance(static_cast<f32>(i) / LANCE_COUNT, static_cast<s16>(LANCE_FIRST_LAUNCH + i * interval));
            }
            break;
        }
        case Attack::Meteors:
            BeginAttack(tw, attack, TwinrovaMeteors);
            RaiseArms(tw);
            sAttack.remaining = secondHalf ? SECOND_HALF_METEOR_COUNT : METEOR_COUNT;
            break;
        case Attack::Dive:
            BeginAttack(tw, attack, TwinrovaDive);
            Animation_MorphToLoop(&tw.skelAnime, Anim(gTwinrovaHoverAnim), -5.0f);
            sAttack.remaining = secondHalf ? SECOND_HALF_DIVE_PASSES : DIVE_PASSES;
            StartDiveWindUp(DIVE_WINDUP_FRAMES);
            break;
        case Attack::Halves:
            BeginAttack(tw, attack, TwinrovaHalves);
            RaiseArms(tw);
            StartHalves(*GET_PLAYER(play));
            break;
        case Attack::None:
            break;
    }
}

static void TryStartAttack(BossTw& tw, PlayState* play) {
    const f32 chance = SamusBossTwinrovaAttacks_IsSecondHalf(tw) ? SECOND_HALF_ATTACK_CHANCE : ATTACK_CHANCE;
    if ((sBlastsSinceAttack < 1) || (tw.timers[2] > MERCY_TIMER) || Player_InCsMode(play) || IsBlastReturning(play) ||
        !SamusTwinrova_IsOnPlatform(GET_PLAYER(play)->actor.world.pos)) {
        return;
    }
    if ((sBlastsSinceAttack >= MAX_BLASTS_IN_A_ROW) || (Rand_ZeroOne() < chance)) {
        StartAttack(tw, play);
    }
}

// Throws the other element right behind the blast she just threw, so Samus can catch one and dodge the other.
static void TwinrovaSecondThrow(BossTw* tw, PlayState* play) {
    const bool fire = !sLastBlastWasFire;
    SkelAnime_Update(&tw->skelAnime);
    Math_ApproachS(&tw->actor.shape.rot.y, tw->actor.yawTowardsPlayer, 5, 0x1000);
    sTransitionFrame++;
    if (sTransitionFrame == BLAST_VOICE_FRAME) {
        Audio_PlayActorSound2(&tw->actor, NA_SE_EN_TWINROBA_THROW_MASIC);
        Audio_PlayActorSound2(&tw->actor, NA_SE_EN_TWINROBA_YOUNG_SHOOTVC);
    }
    if (sTransitionFrame < BLAST_THROW_FRAME) {
        return;
    }
    if (!IsBlastReturning(play)) {
        Vec3f hand = fire ? tw->rightScepterPos : tw->leftScepterPos;
        Vec3f accel = {};
        BossTw* blast = reinterpret_cast<BossTw*>(Actor_SpawnAsChild(&play->actorCtx, &tw->actor, play, ACTOR_BOSS_TW,
                                                                     hand.x, hand.y, hand.z, 0, 0, 0,
                                                                     fire ? FIRE_BLAST_PARAMS : ICE_BLAST_PARAMS));
        if (blast != nullptr) {
            blast->blastType = fire ? 1 : 0;
        }
        for (s32 i = 0; i < BLAST_SPARKS; i++) {
            Vec3f velocity = { Rand_CenteredFloat(30.0f), Rand_CenteredFloat(30.0f), Rand_CenteredFloat(30.0f) };
            BossTw_AddDotEffect(play, &hand, &velocity, &accel, 11.0f, fire ? 1 : 0, 75);
        }
    }
    BossTw_TwinrovaSetupDoneBlastShoot(tw, play);
}

static void TryThrowSecond(BossTw& tw, PlayState* play) {
    if (sThrewSecond || !SamusBossTwinrovaAttacks_IsSecondHalf(tw) || (Rand_ZeroOne() >= SECOND_THROW_CHANCE) ||
        IsBlastReturning(play)) {
        return;
    }
    sThrewSecond = true;
    sTransitionFrame = 0;
    tw.actionFunc = TwinrovaSecondThrow;
    Animation_MorphToPlayOnce(&tw.skelAnime, Anim(sLastBlastWasFire ? gTwinrovaIceAttackAnim : gTwinrovaFireAttackAnim),
                              -3.0f);
}

// Back from the crossfire, at the platform's center.
static void TwinrovaReturn(BossTw* tw, PlayState* play) {
    SkelAnime_Update(&tw->skelAnime);
    Math_ApproachS(&tw->actor.shape.rot.y, tw->actor.yawTowardsPlayer, 3, 0x2000);
    sTransitionFrame++;
    Actor_SetScale(&tw->actor, sFullScale * std::min(1.0f, static_cast<f32>(sTransitionFrame) / RETURN_GROW_FRAMES));
    if (sTransitionFrame >= RETURN_FRAMES) {
        BossTw_TwinrovaSetupLaugh(tw, play);
    }
}

static void BurstBothElements(PlayState* play, const Vec3f& center) {
    SamusTwinrova_SpawnFlames(play, TwinrovaElement::Fire, center, 25, 60.0f, 20.0f);
    SamusTwinrova_SpawnFlames(play, TwinrovaElement::Ice, center, 25, 60.0f, 20.0f);
}

// Hidden while the sisters fight, as vanilla hides her before they first merge.
static void TwinrovaAway(BossTw* tw, PlayState* play) {
    if (!SamusBossTwinrovaSisters_StepCrossfire(play)) {
        return;
    }
    tw->actor.world.pos = { 0.0f, SPLIT_Y, 0.0f };
    tw->actor.flags |= ACTOR_FLAG_ATTENTION_ENABLED;
    tw->visible = true;
    tw->actionFunc = TwinrovaReturn;
    sTransitionFrame = 0;
    sBlastsSinceAttack = 0;
    Actor_SetScale(&tw->actor, 0.0f);
    Animation_MorphToLoop(&tw->skelAnime, Anim(gTwinrovaHoverAnim), 0.0f);
    Audio_PlayActorSound2(&tw->actor, NA_SE_EN_TWINROBA_TRANSFORM);
    BurstBothElements(play, tw->actor.world.pos);
}

static void TwinrovaSplit(BossTw* tw, PlayState* play) {
    Vec3f& pos = tw->actor.world.pos;
    SkelAnime_Update(&tw->skelAnime);
    Math_ApproachF(&pos.y, SPLIT_Y, 0.1f, 8.0f);
    tw->actor.shape.rot.y -= DIVE_SPIN;
    sTransitionFrame++;
    if ((sTransitionFrame % 4) == 0) {
        Audio_PlayActorSound2(&tw->actor, NA_SE_EN_TWINROBA_ROLL);
    }
    SamusTwinrova_SpawnFlames(play, TwinrovaElement::Fire, pos, 2, 80.0f, 8.0f);
    SamusTwinrova_SpawnFlames(play, TwinrovaElement::Ice, pos, 2, 80.0f, 8.0f);
    const f32 left = static_cast<f32>(SPLIT_FRAMES - sTransitionFrame) / SPLIT_SHRINK_FRAMES;
    Actor_SetScale(&tw->actor, sFullScale * std::clamp(left, 0.0f, 1.0f));
    if (sTransitionFrame < SPLIT_FRAMES) {
        return;
    }
    const Vec3f from = pos;
    Audio_PlayActorSound2(&tw->actor, NA_SE_EN_TWINROBA_TRANSFORM);
    BurstBothElements(play, from);
    tw->visible = false;
    tw->actor.flags &= ~ACTOR_FLAG_ATTENTION_ENABLED;
    pos.y = HIDDEN_Y;
    tw->actionFunc = TwinrovaAway;
    SamusBossTwinrovaSisters_StartCrossfire(from, play);
}

static void TrySplit(BossTw& tw, PlayState* play) {
    if (sCrossfireDone || !SamusBossTwinrovaAttacks_IsSecondHalf(tw) || (tw.actor.colChkInfo.health == 0) ||
        IsBlastReturning(play)) {
        return;
    }
    sCrossfireDone = true;
    sTransitionFrame = 0;
    sFullScale = tw.actor.scale.x;
    tw.actor.speedXZ = 0.0f;
    tw.actionFunc = TwinrovaSplit;
    Animation_MorphToLoop(&tw.skelAnime, Anim(gTwinrovaHoverAnim), -5.0f);
    Audio_PlayActorSound2(&tw.actor, NA_SE_EN_TWINROBA_POWERUP);
}

void SamusBossTwinrovaAttacks_OnNewAction(BossTw& twinrova, PlayState* play) {
    const BossTwActionFunc action = twinrova.actionFunc;
    if (action == BossTw_TwinrovaShootBlast) {
        sBlastsSinceAttack++;
        sThrewSecond = false;
    } else if (action == BossTw_TwinrovaDoneBlastShoot) {
        TryThrowSecond(twinrova, play);
    } else if (action == BossTw_TwinrovaFly) {
        TrySplit(twinrova, play);
    } else if (action == BossTw_TwinrovaArriveAtTarget) {
        TryStartAttack(twinrova, play);
    } else if (action == BossTw_TwinrovaStun) {
        sStopsAtHalf = !SamusBossTwinrovaAttacks_IsSecondHalf(twinrova);
    }
}

bool SamusBossTwinrovaAttacks_IsStunnedByIce(bool vanilla) {
    return sReturnedElement.has_value() ? (*sReturnedElement == TwinrovaElement::Ice) : vanilla;
}

void SamusBossTwinrovaAttacks_AdjustDamage(BossTw& twinrova, u32 dmgFlags, u8& damage, PlayState* play) {
    const bool fire = (dmgFlags & DMG_FIRE) != 0;
    const bool ice = (dmgFlags & (DMG_ARROW_ICE | DMG_MAGIC_ICE)) != 0;
    if ((damage > 0) && (fire != ice) && sReturnedElement.has_value()) {
        const TwinrovaElement element = fire ? TwinrovaElement::Fire : TwinrovaElement::Ice;
        const bool opposite = element != *sReturnedElement;
        if (opposite) {
            damage += WEAKNESS_DAMAGE;
            Audio_PlayActorSound2(&twinrova.actor, fire ? NA_SE_IT_EXPLOSION_FRAME : NA_SE_IT_EXPLOSION_ICE);
        } else {
            damage = std::max<u8>(damage - WEAKNESS_DAMAGE, 1);
        }
        SamusTwinrova_SpawnFlames(play, element, twinrova.actor.world.pos, opposite ? 20 : 3, 40.0f,
                                  opposite ? 18.0f : 4.0f);
    }
    const s32 health = static_cast<s8>(twinrova.actor.colChkInfo.health);
    if (sStopsAtHalf && (health - damage <= SECOND_HALF_HEALTH)) {
        damage = static_cast<u8>(std::max(health - SECOND_HALF_HEALTH, 0));
        twinrova.timers[0] = std::min(twinrova.timers[0], HALF_HEALTH_STUN_FRAMES);
    }
}

// Tints her with the element that knocked her down, pulsing. Vanilla fades the tint once she's up.
static void TintStunned(BossTw& tw) {
    if ((tw.actionFunc != BossTw_TwinrovaStun) || !sReturnedElement.has_value()) {
        return;
    }
    const Color_RGB8& color = SamusTwinrova_GlowColor(*sReturnedElement);
    tw.fogR = color.r;
    tw.fogG = color.g;
    tw.fogB = color.b;
    tw.fogNear = STUN_FOG_NEAR + STUN_FOG_PULSE * Math_SinS(static_cast<s16>(tw.work[CS_TIMER_1] * 0x0C00));
    tw.fogFar = STUN_FOG_FAR;
}

void SamusBossTwinrovaAttacks_OnBlastThrown(bool fire) {
    sLastBlastWasFire = fire;
}

// Vanilla spins her out of whatever she's doing when Samus shoots at her; her own attacks carry on. A parry knocks her
// out of a dive.
void SamusBossTwinrovaAttacks_BeforeUpdate(BossTw& twinrova, PlayState* play) {
    Player& player = *GET_PLAYER(play);
    const BossTwActionFunc action = twinrova.actionFunc;
    if ((action == TwinrovaSplit) || (action == TwinrovaAway) || (action == TwinrovaReturn)) {
        // A late returned blast would stun her while she's hidden and strand the sisters.
        twinrova.twinrovaStun = 0;
    }
    sHiddenShotTimer = 0;
    if (IsAttackAction(action) || (action == TwinrovaSecondThrow) || (action == TwinrovaSplit) ||
        (action == TwinrovaReturn)) {
        sHiddenShotTimer = player.unk_A73;
        player.unk_A73 = 0;
    }
    if ((action != TwinrovaDive) || (sAttack.divePhase != DivePhase::Dive) ||
        !SamusTwinrova_IsParried(player, twinrova.actor.world.pos, twinrova.actor.velocity)) {
        return;
    }
    sRecoil = PARRY_RECOIL;
    sRecoilYaw = sAttack.aim.yaw;
    EndAttack();
    BossTw_TwinrovaSetupFly(&twinrova, play);
    Audio_PlayActorSound2(&twinrova.actor, NA_SE_EN_TWINROBA_YOUNG_DAMAGE);
    Audio_PlayActorSound2(&twinrova.actor, NA_SE_IT_SHIELD_REFLECT_SW);
    BurstBothElements(play, twinrova.actor.world.pos);
}

static void PlaceFormingLance(Lance& lance, const BossTw& tw, const Player& player) {
    const Vec3f& pos = tw.actor.world.pos;
    const s16 yaw = tw.actor.yawTowardsPlayer;
    const s16 angle = static_cast<s16>(lance.slot * 0x10000 + lance.frame * LANCE_RING_SPIN);
    const f32 side = Math_CosS(angle) * LANCE_RING_RADIUS;
    lance.pos = { pos.x + Math_CosS(yaw) * side, pos.y + LANCE_RING_LIFT + Math_SinS(angle) * LANCE_RING_RADIUS,
                  pos.z - Math_SinS(yaw) * side };
    if (lance.frame <= lance.launchFrame - LANCE_LOCK_FRAMES) {
        Vec3f from = lance.pos;
        Vec3f chest = Chest(player);
        const f32 flight = Math_Vec3f_DistXYZ(&from, &chest) / LANCE_SPEED;
        Vec3f target = SamusTwinrova_LeadSamus(player, flight + LANCE_LOCK_FRAMES, LANCE_MAX_LEAD);
        target.y = chest.y;
        lance.aim = SamusTwinrova_AimAt(lance.pos, target);
    }
}

[[nodiscard]] static bool LanceHits(const Lance& lance, const Vec3f& step, const Player& player) {
    const Vec3f chest = Chest(player);
    const Vec3f offset = { chest.x - lance.pos.x, chest.y - lance.pos.y, chest.z - lance.pos.z };
    const f32 toward = offset.x * step.x + offset.y * step.y + offset.z * step.z;
    const f32 t = std::clamp(toward / SQ(LANCE_SPEED), 0.0f, 1.0f);
    const f32 across = sqrtf(SQ(offset.x - step.x * t) + SQ(offset.z - step.z * t));
    return (across <= LANCE_HIT_RADIUS) && (std::abs(offset.y - step.y * t) <= SamusTwinrova_HeadHeight() * 0.6f);
}

static void UpdateLances(BossTw& tw, PlayState* play) {
    const Player& player = *GET_PLAYER(play);
    for (Lance& lance : sLances) {
        lance.frame++;
        if (!lance.flying) {
            PlaceFormingLance(lance, tw, player);
            if (lance.frame >= lance.launchFrame) {
                lance.flying = true;
                lance.frame = 0;
                Audio_PlayActorSound2(&tw.actor, NA_SE_EN_TWINROBA_THROW_MASIC);
            }
            continue;
        }
        const Vec3f step = Moved({}, SamusTwinrova_Direction(lance.aim.yaw, lance.aim.pitch), LANCE_SPEED);
        if (SamusTwinrova_CanBeHit(player) && !Player_InCsMode(play) && LanceHits(lance, step, player)) {
            // One freeze breaks the rest, so she's never frozen twice.
            FreezeSamus(tw, play);
            ShatterLances(play);
            PutOutHalves();
            tw.timers[2] = FROZEN_MERCY;
            if (IsAttackAction(tw.actionFunc)) {
                EndAttack();
                BossTw_TwinrovaSetupLaugh(&tw, play);
            }
            return;
        }
        lance.pos = Moved(lance.pos, step, 1.0f);
        if ((BossTw_GetFloorY(&lance.pos) >= 0.0f) || (lance.frame >= LANCE_LIFE_FRAMES)) {
            Shatter(play, lance.pos);
            lance.frame = LANCE_LIFE_FRAMES;
        }
    }
    std::erase_if(sLances, [](const Lance& lance) { return lance.flying && (lance.frame >= LANCE_LIFE_FRAMES); });
}

[[nodiscard]] static Vec3f MeteorPos(const Meteor& meteor) {
    const f32 t = std::min(1.0f, static_cast<f32>(meteor.frame) / meteor.fallFrames);
    const f32 fallen = SQ(t);
    return { meteor.start.x + (meteor.target.x - meteor.start.x) * fallen,
             meteor.start.y + (meteor.target.y - meteor.start.y) * fallen,
             meteor.start.z + (meteor.target.z - meteor.start.z) * fallen };
}

static void BurstMeteor(const Meteor& meteor, PlayState* play) {
    const Player& player = *GET_PLAYER(play);
    Vec3f center = meteor.target;
    Vec3f samus = player.actor.world.pos;
    Vec3f still = {};
    SoundSource_PlaySfxAtFixedWorldPos(play, &center, 30, NA_SE_IT_BOMB_EXPLOSION);
    EffectSsBomb2_SpawnLayered(play, &center, &still, &still, 50, 10);
    SamusTwinrova_SpawnFlames(play, TwinrovaElement::Fire, { center.x, center.y + 20.0f, center.z }, 8, 40.0f, 16.0f);
    SamusTwinrova_AddPatch(sPatches, TwinrovaElement::Fire, center, METEOR_PATCH_FRAMES, METEOR_PATCH_SIZE, true);
    if (SamusTwinrova_CanBeHit(player) && !Player_InCsMode(play) &&
        (std::abs(samus.y - center.y) <= METEOR_BLAST_HEIGHT) &&
        (Math_Vec3f_DistXZ(&center, &samus) <= METEOR_BLAST_RADIUS)) {
        Actor_SetPlayerKnockbackLarge(play, nullptr, 6.0f, Math_Vec3f_Yaw(&center, &samus), 6.0f, TWO_HEARTS);
    }
}

static void UpdateMeteors(PlayState* play) {
    for (Meteor& meteor : sMeteors) {
        meteor.frame++;
        if (meteor.frame >= meteor.fallFrames) {
            BurstMeteor(meteor, play);
        }
    }
    std::erase_if(sMeteors, [](const Meteor& meteor) { return meteor.frame >= meteor.fallFrames; });
}

// How far into the burning half a spot is; negative on the ice.
[[nodiscard]] static f32 IntoFire(const Vec3f& pos) {
    return pos.x * Math_SinS(sHalves.fireYaw) + pos.z * Math_CosS(sHalves.fireYaw);
}

static void IgniteHalf() {
    const f32 sinYaw = Math_SinS(sHalves.fireYaw);
    const f32 cosYaw = Math_CosS(sHalves.fireYaw);
    for (s32 row = 0; row < FLAME_ROWS; row++) {
        for (s32 column = 0; column < FLAME_COLUMNS; column++) {
            const f32 into = (row + 0.6f) * FLAME_SPACING + Rand_CenteredFloat(40.0f);
            const f32 along = (column - (FLAME_COLUMNS - 1) / 2.0f) * FLAME_SPACING + Rand_CenteredFloat(40.0f);
            const Vec3f pos = { sinYaw * into + cosYaw * along, TWINROVA_PLATFORM_Y, cosYaw * into - sinYaw * along };
            // The half itself does the burning.
            SamusTwinrova_AddPatch(sPatches, TwinrovaElement::Fire, pos, HALVES_BURN_FRAMES, FLAME_SIZE, false);
        }
    }
}

static void StepBurn(BossTw& tw, PlayState* play) {
    const Player& player = *GET_PLAYER(play);
    const Vec3f& samus = player.actor.world.pos;
    Actor_PlaySfx_Flagged(&tw.actor, NA_SE_EN_TWINROBA_FIRE_EXP - SFX_FLAG);
    if (SamusTwinrova_IsOnPlatform(samus) && (sHalves.frame >= HALVES_GROW_FRAMES) &&
        (IntoFire(samus) > HALVES_MARGIN) && (samus.y <= TWINROVA_PLATFORM_Y + HALVES_FIRE_REACH) &&
        SamusTwinrova_CanBeHit(player) && (player.knockbackType == 0) && !Player_InCsMode(play)) {
        // Thrown toward the ice, out of the fire.
        Actor_SetPlayerKnockbackSmall(play, nullptr, HALVES_KNOCKBACK, static_cast<s16>(sHalves.fireYaw + 0x8000),
                                      HALVES_KNOCKBACK, HALVES_FIRE_DAMAGE);
    }
    const s16 sinceLance = sHalves.frame - HALVES_LANCE_FRAME;
    if ((tw.actionFunc == TwinrovaHalves) && (sinceLance >= 0) && (sinceLance % HALVES_LANCE_INTERVAL == 0) &&
        (sinceLance / HALVES_LANCE_INTERVAL < HALVES_LANCES)) {
        AddLance(Rand_ZeroOne(), HALVES_LANCE_LAUNCH);
    }
}

static void UpdateHalves(BossTw& tw, PlayState* play) {
    const Player& player = *GET_PLAYER(play);
    const Vec3f& samus = player.actor.world.pos;
    sHalves.frame++;
    f32 strength = 0.0f;
    switch (sHalves.phase) {
        case HalvesPhase::Off:
            break;
        case HalvesPhase::Warn:
            strength = 0.45f + 0.15f * Math_SinS(static_cast<s16>(sHalves.frame * 0x1400));
            Actor_PlaySfx_Flagged(&tw.actor, NA_SE_EN_TWINROBA_MS_FIRE - SFX_FLAG);
            if (sHalves.frame >= sHalves.warnFrames) {
                sHalves.phase = HalvesPhase::Burn;
                sHalves.frame = 0;
                IgniteHalf();
                Audio_PlayActorSound2(&tw.actor, NA_SE_EN_TWINROBA_YOUNG_SHOOTVC);
            }
            break;
        case HalvesPhase::Burn:
            strength = 1.0f;
            StepBurn(tw, play);
            if (sHalves.frame >= HALVES_BURN_FRAMES) {
                sHalves.burnsLeft--;
                sHalves.frame = 0;
                if (sHalves.burnsLeft > 0) {
                    // The halves trade places.
                    sHalves.phase = HalvesPhase::Warn;
                    sHalves.warnFrames = HALVES_SWAP_FRAMES;
                    sHalves.fireYaw = static_cast<s16>(sHalves.fireYaw + 0x8000);
                } else {
                    sHalves.phase = HalvesPhase::Fade;
                }
            }
            break;
        case HalvesPhase::Fade:
            if (sHalves.frame >= HALVES_FADE_FRAMES) {
                sHalves = {};
            }
            break;
    }
    Math_ApproachF(&sHalves.strength, strength, 1.0f, 0.1f);
    SetSlippery((sHalves.phase == HalvesPhase::Burn) && SamusTwinrova_IsOnPlatform(samus) &&
                (IntoFire(samus) < -HALVES_MARGIN) && (player.actor.bgCheckFlags & BGCHECKFLAG_GROUND));
}

static void ClearHazards() {
    sAttack = {};
    sLances.clear();
    sMeteors.clear();
    sPatches.clear();
    sHalves = {};
    SetSlippery(false);
}

void SamusBossTwinrovaAttacks_AfterUpdate(BossTw& twinrova, PlayState* play) {
    if (sHiddenShotTimer != 0) {
        GET_PLAYER(play)->unk_A73 = sHiddenShotTimer;
        sHiddenShotTimer = 0;
    }
    if (twinrova.actionFunc == BossTw_TwinrovaDeathCS) {
        ClearHazards();
        return;
    }
    if (const BossTw* blast = FindReturningBlast(play)) {
        sReturnedElement = (blast->blastType == 0) ? TwinrovaElement::Ice : TwinrovaElement::Fire;
    }
    TintStunned(twinrova);
    if ((sAttack.type != Attack::None) && !IsAttackAction(twinrova.actionFunc)) {
        // A returned blast knocked her down.
        EndAttack();
        ShatterLances(play);
        PutOutHalves();
    }
    if (sRecoil > 1.0f) {
        twinrova.actor.world.pos.x -= Math_SinS(sRecoilYaw) * sRecoil;
        twinrova.actor.world.pos.z -= Math_CosS(sRecoilYaw) * sRecoil;
        sRecoil *= 0.8f;
    }
    UpdateLances(twinrova, play);
    UpdateMeteors(play);
    UpdateHalves(twinrova, play);
    SamusTwinrova_UpdatePatches(sPatches, play);
}

static void DrawLances(PlayState* play) {
    for (const Lance& lance : sLances) {
        const f32 grown = lance.flying ? 1.0f : std::min(1.0f, static_cast<f32>(lance.frame) / LANCE_GROW_FRAMES);
        // A flash as its aim locks.
        const bool locked = !lance.flying && (lance.frame > lance.launchFrame - LANCE_LOCK_FRAMES);
        const f32 swell = locked ? 1.5f : 1.0f;
        const Color_RGB8 color = locked ? Color_RGB8{ 255, 255, 255 } : SamusTwinrova_CoreColor(TwinrovaElement::Ice);
        FrameInterpolation_RecordOpenChild(&sLances, lance.id);
        if (lance.flying) {
            const Vec3f tail = Moved(lance.pos, SamusTwinrova_Direction(lance.aim.yaw, lance.aim.pitch), -LANCE_TRAIL);
            SamusBeam_DrawRay(play, tail, lance.pos, 3.0f, 14.0f, SamusTwinrova_CoreColor(TwinrovaElement::Ice),
                              SamusTwinrova_GlowColor(TwinrovaElement::Ice), 170);
        }
        SamusTwinrova_BeginNoise(play, TwinrovaElement::Ice, 4, true);
        SamusTwinrova_DrawMesh(play, TwinrovaMesh::Lance,
                               { lance.pos, lance.aim.yaw, lance.aim.pitch, LANCE_RADIUS * grown * swell,
                                 LANCE_LENGTH * grown, color, 240 });
        FrameInterpolation_RecordCloseChild();
    }
}

static void DrawMeteorShadow(PlayState* play, const Meteor& meteor) {
    const f32 near = std::min(1.0f, static_cast<f32>(meteor.frame + 4) / meteor.fallFrames);
    const f32 scale = METEOR_BLAST_RADIUS / SHADOW_RADIUS * near;
    OPEN_DISPS(play->state.gfxCtx);
    Gfx_SetupDL_44Xlu(play->state.gfxCtx);
    gDPSetPrimColor(POLY_XLU_DISP++, 0, 0, 30, 0, 0, static_cast<u8>(220 * near));
    Matrix_Translate(meteor.target.x, meteor.target.y + 1.0f, meteor.target.z, MTXMODE_NEW);
    Matrix_Scale(scale, 1.0f, scale, MTXMODE_APPLY);
    gSPMatrix(POLY_XLU_DISP++, MATRIX_NEWMTX(play->state.gfxCtx), G_MTX_NOPUSH | G_MTX_LOAD | G_MTX_MODELVIEW);
    gSPDisplayList(POLY_XLU_DISP++, reinterpret_cast<Gfx*>(const_cast<char*>(gCircleShadowDL)));
    CLOSE_DISPS(play->state.gfxCtx);
}

static void DrawMeteors(PlayState* play) {
    for (const Meteor& meteor : sMeteors) {
        const Vec3f pos = MeteorPos(meteor);
        const TwinrovaAim fall = SamusTwinrova_AimAt(meteor.start, meteor.target);
        const s16 spin = static_cast<s16>(meteor.frame * 0x0A00);
        const f32 strength = std::min(1.0f, static_cast<f32>(meteor.frame + 1) / 6.0f);
        FrameInterpolation_RecordOpenChild(&sMeteors, meteor.id);
        DrawMeteorShadow(play, meteor);
        SamusTwinrova_BeginNoise(play, TwinrovaElement::Fire, 8, true);
        SamusTwinrova_DrawMesh(
            play, TwinrovaMesh::Sphere,
            { pos, spin, spin, METEOR_RADIUS, METEOR_RADIUS, SamusTwinrova_CoreColor(TwinrovaElement::Fire), 255 });
        SamusTwinrova_DrawCone(play, TwinrovaElement::Fire,
                               { pos, fall.yaw, fall.pitch, 32.0f, 130.0f, 44.0f, strength });
        FrameInterpolation_RecordCloseChild();
    }
}

// One half of the platform, reaching from its middle toward +X.
[[nodiscard]] static const Vtx* HalfVertices() {
    static std::array<Vtx, (FLOOR_ROWS + 1) * (FLOOR_COLUMNS + 1)> sVtx = {};
    static bool sBuilt = false;
    if (!sBuilt) {
        sBuilt = true;
        for (s32 row = 0; row <= FLOOR_ROWS; row++) {
            for (s32 column = 0; column <= FLOOR_COLUMNS; column++) {
                const f32 x = row * FLOOR_CELL;
                const f32 z = (column - FLOOR_COLUMNS / 2) * FLOOR_CELL;
                const bool edge = (row == FLOOR_ROWS) || (column == 0) || (column == FLOOR_COLUMNS);
                sVtx[row * (FLOOR_COLUMNS + 1) + column] = { { { static_cast<s16>(x), 0, static_cast<s16>(z) },
                                                               0,
                                                               { static_cast<s16>(x * FLOOR_TEXELS_PER_UNIT * 32.0f),
                                                                 static_cast<s16>(z * FLOOR_TEXELS_PER_UNIT * 32.0f) },
                                                               { 255, 255, 255,
                                                                 edge ? FLOOR_EDGE_ALPHA : static_cast<u8>(255) } } };
            }
        }
    }
    return sVtx.data();
}

static void DrawHalf(PlayState* play, TwinrovaElement element, s16 yaw) {
    constexpr s32 rowSize = FLOOR_COLUMNS + 1;
    const bool fire = element == TwinrovaElement::Fire;
    const Color_RGB8& color = SamusTwinrova_CoreColor(element);
    const Vtx* vtx = HalfVertices();
    FrameInterpolation_RecordOpenChild(&sHalves, static_cast<s32>(element));
    // The fire's light rolls across the floor; the ice lies still.
    SamusTwinrova_BeginNoise(play, element, fire ? 5 : 0, true);
    OPEN_DISPS(play->state.gfxCtx);
    gDPSetPrimColor(POLY_XLU_DISP++, 0, 0, color.r, color.g, color.b, static_cast<u8>(210 * sHalves.strength));
    Matrix_Translate(0.0f, TWINROVA_PLATFORM_Y + FLOOR_LIFT, 0.0f, MTXMODE_NEW);
    Matrix_RotateY(BINANG_TO_RAD(static_cast<s16>(yaw - 0x4000)), MTXMODE_APPLY);
    gSPMatrix(POLY_XLU_DISP++, MATRIX_NEWMTX(play->state.gfxCtx), G_MTX_NOPUSH | G_MTX_LOAD | G_MTX_MODELVIEW);
    for (s32 row = 0; row < FLOOR_ROWS; row++) {
        gSPVertex(POLY_XLU_DISP++, reinterpret_cast<uintptr_t>(&vtx[row * rowSize]), rowSize * 2, 0);
        for (s32 column = 0; column < FLOOR_COLUMNS; column++) {
            gSP2Triangles(POLY_XLU_DISP++, column, column + 1, column + rowSize, 0, column + 1, column + rowSize + 1,
                          column + rowSize, 0);
        }
    }
    CLOSE_DISPS(play->state.gfxCtx);
    FrameInterpolation_RecordCloseChild();
}

void SamusBossTwinrovaAttacks_Draw(BossTw& twinrova, PlayState* play) {
    if (sHalves.strength > 0.01f) {
        DrawHalf(play, TwinrovaElement::Fire, sHalves.fireYaw);
        DrawHalf(play, TwinrovaElement::Ice, static_cast<s16>(sHalves.fireYaw + 0x8000));
    }
    SamusTwinrova_DrawPatches(play, sPatches);
    DrawMeteors(play);
    DrawLances(play);
}

void SamusBossTwinrovaAttacks_Reset() {
    ClearHazards();
    sLastAttack = Attack::None;
    sBlastsSinceAttack = 0;
    sThrewSecond = false;
    sCrossfireDone = false;
    sReturnedElement.reset();
    sStopsAtHalf = false;
    sRecoil = 0.0f;
    sHiddenShotTimer = 0;
}
