#include <algorithm>
#include <array>
#include <optional>
#include <unordered_map>
#include <vector>

#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusAbilities.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusLightningArc.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusParry.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusShockwave.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ShipInit.hpp"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "objects/object_gnd/object_gnd.h"
#include "overlays/actors/ovl_Boss_Ganondrof/z_boss_ganondrof.h"
#include "overlays/actors/ovl_En_fHG/z_en_fhg.h"
#include "overlays/actors/ovl_En_Fhg_Fire/z_en_fhg_fire.h"
extern PlayState* gPlayState;
void EnfHG_SetupApproach(EnfHG* horse, PlayState* play, s16 paintingIndex);
void EnfHG_Approach(EnfHG* horse, PlayState* play);
void EnfHG_Attack(EnfHG* horse, PlayState* play);
void EnfHG_Retreat(EnfHG* horse, PlayState* play);
void EnfHG_Damage(EnfHG* horse, PlayState* play);
void EnfHG_Draw(Actor* thisx, PlayState* play);
void BossGanondrof_SetupPaintings(BossGanondrof* phantomGanon);
void BossGanondrof_SetupStunned(BossGanondrof* phantomGanon, PlayState* play);
void BossGanondrof_Neutral(BossGanondrof* phantomGanon, PlayState* play);
void BossGanondrof_SetupCharge(BossGanondrof* phantomGanon, PlayState* play);
void BossGanondrof_Charge(BossGanondrof* phantomGanon, PlayState* play);
void BossGanondrof_Stunned(BossGanondrof* phantomGanon, PlayState* play);
}

namespace {

struct BallState {
    bool spread = false;
    s16 lastFireMode = FHGFIRE_LIGHT_GREEN;
    // Phantom Ganon's fly mode and the ball's kill timer just before its update.
    u8 flyModeBefore = GND_FLY_NEUTRAL;
    s16 killTimerBefore = 0;
};

enum class SpearAttack : u8 { None, Call, Fan };

struct PendingStrike {
    Vec3f spot;
    s16 timer;
};

struct FightState {
    bool started = false;
    s8 startingHealth = 0;
    bool returned = false;
    BossGanondrofActionFunc lastAction = nullptr;
    s16 lastChargeState = -1;
    f32 diveSpeed = 0.0f;
    s32 divesLeft = 0;
    s16 finishFrames = 0;
    bool diveDone = false;
    bool repositioning = false;
    Vec3f repositionTarget;
    std::optional<SamusShockwave> wave;
    SpearAttack spearAttack = SpearAttack::None;
    s16 attackFrame = 0;
    s16 callCooldown = 0;
    bool lastPickVanilla = false;
    std::vector<PendingStrike> strikes;
};

} // namespace

// Painting phase: the real one rides out of its painting after this hold (vanilla 40) and across 1.3x faster, so he's
// open to her for about 48 frames instead of 69. Its lightning still strikes before he reaches the far painting.
static constexpr s16 EMERGE_FRAMES = 26;
static constexpr f32 RIDE_SPEED_SCALE = 1.3f;
// Back in his painting, the next charge comes sooner (vanilla 140).
static constexpr s16 RETREAT_FRAMES = 110;
// Extra fakes riding out of other paintings with each charge, and one more once he's down to his last painting hit.
static constexpr s32 EXTRA_FAKES = 1;
static constexpr s8 LAST_PAINTING_HIT_HEALTH = 26;
static constexpr s16 PAINTING_COUNT = 6;
// His ride's lightning sends its floor shocks curving, a different way each charge, so the gaps between them move.
static constexpr s16 SHOCK_SWEEP_PER_FRAME = 0x200;
// Samus has at least 6 hearts here, and the boss hits hard enough to send her looking for fairies and energy.
static constexpr u8 LIGHTNING_DAMAGE = 32;
static constexpr u8 BALL_DAMAGE = 48;
static constexpr f32 BALL_KNOCKBACK_SPEED = 8.0f;
static constexpr f32 BALL_KNOCKBACK_Y_VELOCITY = 6.0f;
static constexpr u32 ELECTRIC_KNOCKBACK = 3;
// Tennis: each volley's first ball flies 1 faster than the last one's (vanilla 8), up to 4 faster, and every return
// adds 1 more than vanilla (her +2, his +3). The speed-up stops at 18, under vanilla's 20, so her parry and beam keep
// up.
static constexpr f32 VOLLEY_START_STEP = 1.0f;
static constexpr s32 MAX_VOLLEY_STEPS = 4;
static constexpr f32 RETURN_SPEED_BONUS = 1.0f;
static constexpr f32 TENNIS_MAX_SPEED = 18.0f;
static constexpr s16 SPREAD_YAW = 0x1400;
static constexpr s16 THROW_NORMAL = 0;
// His health once he first leaves the paintings (vanilla 24 left), by beam power: about 4 stuns with the Master Sword's
// beam, which she's expected to have here.
static constexpr s8 HEALTH_AT_HALF_POWER = 72;
static constexpr s8 HEALTH_AT_FULL_POWER = 36;
static constexpr s8 HEALTH_AT_DOUBLE_POWER = 18;
static constexpr s8 PAINTING_HIT_DAMAGE = 2;
static constexpr Cylinder16 PAINTING_BODY_DIM = { 30, 90, -50, { 0, 0, 0 } };
// Each time he picks a move in neutral: a dive, a shock fan, below half health a lightning call, or else vanilla's
// throw or volley, but never vanilla's twice in a row.
static constexpr f32 DIVE_WEIGHT = 0.4f;
static constexpr f32 FAN_WEIGHT = 0.25f;
static constexpr f32 ENRAGED_DIVE_WEIGHT = 0.35f;
static constexpr f32 ENRAGED_FAN_WEIGHT = 0.2f;
static constexpr f32 ENRAGED_CALL_WEIGHT = 0.2f;
// Spear dive: vanilla's charge, led onto her and much faster, in a chain of 1 to 3 (2 to 3 below half health). He
// passes through her and slams the floor with a shockwave; between dives he darts to another spot in the air.
static constexpr s16 DIVE_APPROACH_FRAMES = 40;
static constexpr s32 MIN_DIVES = 1;
static constexpr s32 ENRAGED_MIN_DIVES = 2;
static constexpr s32 MAX_DIVES = 3;
static constexpr f32 DIVE_LEAD_FRAMES = 8.0f;
static constexpr f32 DIVE_MAX_LEAD = 120.0f;
static constexpr f32 DIVE_ACCEL = 4.0f;
static constexpr f32 DIVE_SPEED = 30.0f;
static constexpr s16 DIVE_TURN_STEP = 0x1000;
static constexpr f32 GROUND_HEIGHT = 30.0f;
static constexpr s16 FINISH_PASS_FRAMES = 6;
static constexpr f32 SLAM_HEIGHT = 150.0f;
static constexpr s16 DIVE_AIM_FRAMES = 4;
static constexpr f32 DIVE_LEAVE_RADIUS = 280.0f;
static constexpr s16 DIVE_RECOVERY_FRAMES = 20;
static constexpr s16 CHAIN_PAUSE_FRAMES = 6;
static constexpr s16 CHAIN_WINDUP_FRAMES = 16;
static constexpr f32 REPOSITION_DISTANCE = 260.0f;
static constexpr f32 REPOSITION_HEIGHT = 180.0f;
static constexpr f32 ARENA_RADIUS = 240.0f;
static constexpr f32 REPOSITION_STEP = 35.0f;
static constexpr u8 SPEAR_DAMAGE = 48;
static constexpr u8 DIVE_BODY_DAMAGE = 32;
static constexpr f32 PARRY_REACH = 35.0f;
static constexpr s16 PARRY_HALF_ANGLE = 0x3000;
static constexpr f32 CHEST_HEIGHT = 40.0f;
static constexpr s16 CHARGE_WINDUP_STATE = 0;
static constexpr s16 CHARGE_FINISH_STATE = 3;
static constexpr SamusShockwaveStyle DIVE_WAVE_STYLE = {
    .speed = 14.0f,
    .maxRadius = 350.0f,
    .halfWidth = 25.0f,
    .hitHeight = 30.0f,
    .damage = 24,
    .knockbackSpeed = 8.0f,
    .knockbackYVelocity = 8.0f,
    .color = { 170, 255, 170 },
};
// Shock fan: he raises his spear, its tip crackling, then drives it down and vanilla's floor shocks run at her in a
// fan, slower than his ride's, with a second, narrower fan below half health.
static constexpr s16 FAN_WINDUP_FRAMES = 20;
static constexpr s16 FAN_SECOND_WAVE_DELAY = 12;
static constexpr s16 FAN_FRAMES = 44;
static constexpr f32 FAN_SHOCK_SPEED = 16.0f;
static constexpr s16 FAN_WIDE_YAWS[] = { -0x1200, 0, 0x1200 };
static constexpr s16 FAN_NARROW_YAWS[] = { -0x900, 0x900 };
// Lightning call, below half health: he raises his spear and three strikes fall on where she'll be, each spot
// crackling first.
static constexpr s16 CALL_RAISE_FRAMES = 14;
static constexpr s32 CALL_STRIKES = 3;
static constexpr s16 CALL_STRIKE_GAP = 14;
static constexpr s16 CALL_FRAMES = 72;
static constexpr s16 CALL_COOLDOWN = 150;
static constexpr s16 STRIKE_WARN_FRAMES = 16;
static constexpr f32 STRIKE_LEAD_FRAMES = 8.0f;
static constexpr f32 STRIKE_MAX_LEAD = 100.0f;
// Vanilla's strike drops 200 before it bursts and sends out its shocks.
static constexpr f32 STRIKE_DROP = 200.0f;
static constexpr s32 WARN_SPARKS = 2;
static constexpr s16 WARN_SPARK_SCALE = 14;

static std::unordered_map<const Actor*, EnfHGActionFunc> sHorseActions;
static std::unordered_map<const Actor*, BallState> sBalls;
static std::unordered_map<const Actor*, s16> sShockSweeps;
static std::vector<Actor*> sNewBalls;
static FightState sFight;
static s32 sVolleys = 0;
static s16 sSweepSign = 1;
static bool sSpawningSpread = false;

[[nodiscard]] static bool IsActive() {
    return CVAR_PLAYABLE_SAMUS_VALUE && CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_VALUE;
}

[[nodiscard]] static BossGanondrof* RealBoss(Actor* actor) {
    if ((actor == nullptr) || (actor->id != ACTOR_BOSS_GANONDROF) || (actor->params != GND_REAL_BOSS)) {
        return nullptr;
    }
    return reinterpret_cast<BossGanondrof*>(actor);
}

[[nodiscard]] static EnfHG* Horse(BossGanondrof& boss) {
    Actor* child = boss.actor.child;
    return ((child != nullptr) && (child->id == ACTOR_EN_FHG)) ? reinterpret_cast<EnfHG*>(child) : nullptr;
}

[[nodiscard]] static bool IsEnergyBall(const Actor& actor) {
    return actor.params == FHGFIRE_ENERGY_BALL;
}

[[nodiscard]] static s8 Health(const BossGanondrof& boss) {
    return static_cast<s8>(boss.actor.colChkInfo.health);
}

[[nodiscard]] static bool IsEnraged(const BossGanondrof& boss) {
    return sFight.started && (Health(boss) <= sFight.startingHealth / 2);
}

[[nodiscard]] static s8 StartingHealth() {
    switch (SamusAbilities_GetSwordPower()) {
        case SamusSwordPower::MasterSword:
            return HEALTH_AT_FULL_POWER;
        case SamusSwordPower::BigSword:
            return HEALTH_AT_DOUBLE_POWER;
        default:
            return HEALTH_AT_HALF_POWER;
    }
}

[[nodiscard]] static AnimationHeader* Anim(const char* name) {
    return reinterpret_cast<AnimationHeader*>(const_cast<char*>(name));
}

[[nodiscard]] static Vec3f Lead(const Player& player, f32 frames, f32 maxLead) {
    Vec3f lead = { (player.actor.world.pos.x - player.actor.prevPos.x) * frames, 0.0f,
                   (player.actor.world.pos.z - player.actor.prevPos.z) * frames };
    const f32 length = sqrtf(SQ(lead.x) + SQ(lead.z));
    if (length > maxLead) {
        lead.x *= maxLead / length;
        lead.z *= maxLead / length;
    }
    return lead;
}

[[nodiscard]] static std::optional<f32> FloorBelow(PlayState* play, Vec3f pos) {
    CollisionPoly* poly = nullptr;
    const f32 floorY = BgCheck_EntityRaycastFloor1(&play->colCtx, &poly, &pos);
    if (floorY <= BGCHECK_Y_MIN) {
        return std::nullopt;
    }
    return floorY;
}

// Fakes ride out of free paintings, not the real one's nor another fake's.
static void AddFakes(EnfHG& horse, const BossGanondrof& boss) {
    std::array<bool, PAINTING_COUNT> used = {};
    used[horse.curPainting] = true;
    for (Actor* actor = gPlayState->actorCtx.actorLists[ACTORCAT_BOSS].head; actor != nullptr; actor = actor->next) {
        if ((actor->id == ACTOR_BOSS_GANONDROF) && (actor->params >= GND_FAKE_BOSS) &&
            (actor->params < GND_FAKE_BOSS + PAINTING_COUNT) &&
            !reinterpret_cast<const BossGanondrof*>(actor)->killActor) {
            used[actor->params - GND_FAKE_BOSS] = true;
        }
    }
    const s32 fakes = EXTRA_FAKES + (((Health(boss) <= LAST_PAINTING_HIT_HEALTH) || sFight.returned) ? 1 : 0);
    for (s32 i = 0; i < fakes; i++) {
        std::vector<s16> freePaintings;
        for (s16 painting = 0; painting < PAINTING_COUNT; painting++) {
            if (!used[painting]) {
                freePaintings.push_back(painting);
            }
        }
        if (freePaintings.empty()) {
            return;
        }
        const s16 painting = freePaintings[std::min(static_cast<size_t>(Rand_ZeroOne() * freePaintings.size()),
                                                    freePaintings.size() - 1)];
        used[painting] = true;
        Actor_SpawnAsChild(&gPlayState->actorCtx, &horse.actor, gPlayState, ACTOR_BOSS_GANONDROF,
                           horse.actor.world.pos.x, horse.actor.world.pos.y, horse.actor.world.pos.z, 0, 0, 0,
                           static_cast<s16>(painting + GND_FAKE_BOSS));
    }
}

// The real horse, after its update: each change of action is where vanilla set its timers and speeds. Back in the
// paintings, one hit sends him out whatever his health, where vanilla's own check is a fixed 24.
static void UpdateHorse(void* actorPtr) {
    EnfHG& horse = *static_cast<EnfHG*>(actorPtr);
    BossGanondrof* boss = RealBoss(horse.actor.parent);
    if ((horse.actor.params != GND_REAL_BOSS) || (boss == nullptr)) {
        return;
    }
    EnfHGActionFunc& last = sHorseActions[&horse.actor];
    if (horse.actionFunc == last) {
        return;
    }
    if (horse.actionFunc == EnfHG_Approach) {
        AddFakes(horse, *boss);
    } else if (horse.actionFunc == EnfHG_Attack) {
        horse.timers[0] = std::min(horse.timers[0], EMERGE_FRAMES);
        horse.inPaintingVelX *= RIDE_SPEED_SCALE;
        horse.inPaintingVelZ *= RIDE_SPEED_SCALE;
    } else if (horse.actionFunc == EnfHG_Retreat) {
        horse.timers[0] = std::min(horse.timers[0], RETREAT_FRAMES);
        if ((last == EnfHG_Damage) && sFight.returned) {
            boss->flyMode = GND_FLY_NEUTRAL;
        }
    }
    last = horse.actionFunc;
}

static void SpawnSpread(BossGanondrof& boss, const EnFhgFire& ball) {
    Actor* horse = boss.actor.child;
    sSpawningSpread = true;
    for (const s16 side : { static_cast<s16>(-SPREAD_YAW), SPREAD_YAW }) {
        Actor* extra = Actor_SpawnAsChild(&gPlayState->actorCtx, &boss.actor, gPlayState, ACTOR_EN_FHG_FIRE,
                                          ball.actor.world.pos.x, ball.actor.world.pos.y, ball.actor.world.pos.z, 0, 0,
                                          0, FHGFIRE_ENERGY_BALL);
        if (extra == nullptr) {
            continue;
        }
        extra->world.rot.x = ball.actor.world.rot.x;
        extra->world.rot.y = static_cast<s16>(ball.actor.world.rot.y + side);
        extra->speedXZ = ball.actor.speedXZ;
        sBalls[extra].spread = true;
    }
    sSpawningSpread = false;
    boss.actor.child = horse;
}

// A ball he threw this frame: a tennis volley's starts faster, and his ordinary throws fan out below half health.
static void SetUpNewBall(BossGanondrof& boss, EnFhgFire& ball) {
    if (boss.flyMode == GND_FLY_RETURN) {
        ball.actor.speedXZ += std::min(sVolleys, MAX_VOLLEY_STEPS) * VOLLEY_START_STEP;
        sVolleys++;
    } else if ((boss.flyMode == GND_FLY_NEUTRAL) && (boss.actionFunc != BossGanondrof_Stunned) &&
               (boss.deathState == NOT_DEAD) && (boss.work[GND_ACTION_STATE] == THROW_NORMAL) && (Health(boss) > 0) &&
               IsEnraged(boss)) {
        SpawnSpread(boss, ball);
    }
}

// Back into the paintings once: he warps out where he floats, and the horse gallops in from a random painting.
static void ReturnToPaintings(BossGanondrof& boss, EnfHG& horse, PlayState* play) {
    Actor_SpawnAsChild(&play->actorCtx, &horse.actor, play, ACTOR_EN_FHG_FIRE, boss.actor.world.pos.x,
                       boss.actor.world.pos.y + 50.0f, boss.actor.world.pos.z, 0, boss.actor.shape.rot.y, 0,
                       FHGFIRE_WARP_RETREAT);
    Audio_PlayActorSound2(&boss.actor, NA_SE_EN_FANTOM_LAUGH);
    horse.hitTimer = 0;
    horse.bossGndSignal = FHG_NO_SIGNAL;
    horse.bossGndInPainting = true;
    horse.actor.draw = EnfHG_Draw;
    EnfHG_SetupApproach(&horse, play, static_cast<s16>(Rand_ZeroOne() * (PAINTING_COUNT - 0.01f)));
    boss.flyMode = GND_FLY_PAINTING;
    BossGanondrof_SetupPaintings(&boss);
    boss.colliderBody.dim = PAINTING_BODY_DIM;
    boss.actor.flags &= ~ACTOR_FLAG_ATTENTION_ENABLED;
    boss.actor.speedXZ = 0.0f;
    boss.actor.velocity = { 0.0f, 0.0f, 0.0f };
    boss.actor.gravity = 0.0f;
    boss.actor.world.rot.x = 0;
    boss.shockTimer = 0;
    for (s16& timer : boss.timers) {
        timer = 0;
    }
    sFight.returned = true;
}

static void StartSpearAttack(BossGanondrof& boss, SpearAttack attack) {
    sFight.spearAttack = attack;
    sFight.attackFrame = 0;
    Animation_MorphToPlayOnce(&boss.skelAnime, Anim(gPhantomGanonRideSpearRaiseAnim), -3.0f);
    Audio_PlayActorSound2(&boss.actor, (attack == SpearAttack::Call) ? NA_SE_EN_FANTOM_LAUGH : NA_SE_EN_FANTOM_STICK);
    boss.timers[0] = (attack == SpearAttack::Call) ? CALL_FRAMES : FAN_FRAMES;
}

static void EndSpearAttack(BossGanondrof& boss) {
    if (sFight.spearAttack == SpearAttack::Call) {
        sFight.callCooldown = CALL_COOLDOWN;
    }
    sFight.spearAttack = SpearAttack::None;
    sFight.strikes.clear();
    if (boss.actionFunc == BossGanondrof_Neutral) {
        Animation_MorphToLoop(&boss.skelAnime, Anim(gPhantomGanonNeutralAnim), -5.0f);
    }
}

static void StartDive(BossGanondrof& boss) {
    const s32 minDives = IsEnraged(boss) ? ENRAGED_MIN_DIVES : MIN_DIVES;
    sFight.divesLeft =
        minDives + std::min(static_cast<s32>(Rand_ZeroOne() * (MAX_DIVES - minDives + 1)), MAX_DIVES - minDives);
    boss.flyMode = GND_FLY_CHARGE;
    boss.timers[0] = DIVE_APPROACH_FRAMES;
    boss.fwork[GND_FLOAT_SPEED] = 0.0f;
    Audio_PlayActorSound2(&boss.actor, NA_SE_EN_FANTOM_LAUGH);
}

// Where vanilla picks his next move.
static void ChooseAttack(BossGanondrof& boss) {
    if ((boss.actionFunc != BossGanondrof_Neutral) || (boss.flyMode != GND_FLY_NEUTRAL) || (boss.timers[0] != 0) ||
        !sFight.started || (boss.deathState != NOT_DEAD) || (sFight.spearAttack != SpearAttack::None)) {
        return;
    }
    const bool enraged = IsEnraged(boss);
    const f32 diveWeight = enraged ? ENRAGED_DIVE_WEIGHT : DIVE_WEIGHT;
    const f32 fanWeight = enraged ? ENRAGED_FAN_WEIGHT : FAN_WEIGHT;
    const f32 callWeight = (enraged && (sFight.callCooldown == 0)) ? ENRAGED_CALL_WEIGHT : 0.0f;
    const f32 total = diveWeight + fanWeight + callWeight;
    f32 roll = Rand_ZeroOne();
    if (sFight.lastPickVanilla) {
        roll *= total;
    }
    sFight.lastPickVanilla = roll >= total;
    if (roll < diveWeight) {
        StartDive(boss);
    } else if (roll < diveWeight + fanWeight) {
        StartSpearAttack(boss, SpearAttack::Fan);
    } else if (roll < total) {
        StartSpearAttack(boss, SpearAttack::Call);
    }
}

[[nodiscard]] static bool IsDiving(const BossGanondrof& boss) {
    return (boss.actionFunc == BossGanondrof_Charge) && (boss.work[GND_ACTION_STATE] != CHARGE_WINDUP_STATE) &&
           (boss.actor.speedXZ > 2.0f);
}

// How close a point comes to her chest along the step it's about to take, so a fast dive can't skip past her reach.
[[nodiscard]] static f32 ClosestApproach(const Vec3f& chest, const Vec3f& from, const Vec3f& step) {
    const f32 stepSq = SQ(step.x) + SQ(step.y) + SQ(step.z);
    f32 t = 0.0f;
    if (stepSq > 0.0f) {
        t = std::clamp(((chest.x - from.x) * step.x + (chest.y - from.y) * step.y + (chest.z - from.z) * step.z) /
                           stepSq,
                       0.0f, 1.0f);
    }
    Vec3f nearest = { from.x + step.x * t, from.y + step.y * t, from.z + step.z * t };
    Vec3f target = chest;
    return Math_Vec3f_DistXYZ(&target, &nearest);
}

// A parry as his spear reaches her stuns him, as a returned ball would. At his speed that's a few frames.
static void ParryDive(BossGanondrof& boss, PlayState* play) {
    Player* player = GET_PLAYER(play);
    if (!IsDiving(boss) || !SamusParry_IsWindowOpen() || !PlayableSamus_UsesSamusSkeleton(player->skelAnime)) {
        return;
    }
    Vec3f chest = { player->actor.world.pos.x, player->actor.world.pos.y + CHEST_HEIGHT, player->actor.world.pos.z };
    Vec3f body = boss.actor.world.pos;
    const Vec3f& step = boss.actor.velocity;
    if ((ClosestApproach(chest, boss.spearTip, step) > PARRY_REACH) &&
        (ClosestApproach(chest, body, step) > PARRY_REACH)) {
        return;
    }
    if (std::abs(static_cast<s16>(Math_Vec3f_Yaw(&chest, &body) - player->actor.shape.rot.y)) >= PARRY_HALF_ANGLE) {
        return;
    }
    BossGanondrof_SetupStunned(&boss, play);
    boss.actor.speedXZ = 0.0f;
    boss.actor.velocity = { 0.0f, 0.0f, 0.0f };
    boss.actor.world.rot.x = 0;
    boss.work[GND_INVINC_TIMER] = 10;
    sFight.divesLeft = 0;
    Audio_PlayActorSound2(&boss.actor, NA_SE_EN_FANTOM_DAMAGE);
}

static void BeforePhantomGanonUpdate(void* actorPtr, bool* result) {
    BossGanondrof* boss = RealBoss(static_cast<Actor*>(actorPtr));
    if (!*result || (boss == nullptr)) {
        return;
    }
    if ((sFight.spearAttack != SpearAttack::None) && (boss->actionFunc == BossGanondrof_Neutral)) {
        boss->timers[0] = std::max<s16>(boss->timers[0], 2);
    }
    ChooseAttack(*boss);
    ParryDive(*boss, gPlayState);
}

static void AimDive(BossGanondrof& boss, const Player& player) {
    const Vec3f lead = Lead(player, DIVE_LEAD_FRAMES, DIVE_MAX_LEAD);
    Vec3f target = { player.actor.world.pos.x + lead.x, player.actor.world.pos.y + CHEST_HEIGHT,
                     player.actor.world.pos.z + lead.z };
    Vec3f from = boss.actor.world.pos;
    Math_ApproachS(&boss.actor.shape.rot.y, Math_Vec3f_Yaw(&from, &target), 5, DIVE_TURN_STEP);
    boss.actor.world.rot.y = boss.actor.shape.rot.y;
    const f32 dx = target.x - from.x;
    const f32 dz = target.z - from.z;
    boss.actor.world.rot.x =
        static_cast<s16>(Math_FAtan2F(target.y - from.y, sqrtf(SQ(dx) + SQ(dz))) * (0x8000 / M_PI));
}

static void Slam(BossGanondrof& boss, PlayState* play, f32 floorY) {
    sFight.wave = SamusShockwave{ { boss.actor.world.pos.x, floorY, boss.actor.world.pos.z } };
    Actor_RequestQuakeAndRumble(&boss.actor, play, 4, 10);
    Audio_PlayActorSound2(&boss.actor, NA_SE_EN_FANTOM_HIT_THUNDER);
    for (s32 i = 0; i < 8; i++) {
        const s16 yaw = static_cast<s16>(i * 0x2000);
        const Vec3f pos = { boss.actor.world.pos.x + Math_SinS(yaw) * 40.0f, floorY + 10.0f,
                            boss.actor.world.pos.z + Math_CosS(yaw) * 40.0f };
        SamusLightningArc_Spark(play, pos, SamusLightningArc_RandomYaw(), 18, 6, 1);
    }
}

// The dive ends where it meets the floor (or a few frames past her): it stops there, slamming if it's low enough.
static void EndDive(BossGanondrof& boss, PlayState* play, std::optional<f32> floorY) {
    if (floorY.has_value() && (boss.actor.world.pos.y - *floorY <= SLAM_HEIGHT)) {
        Slam(boss, play, *floorY);
    }
    boss.actor.speedXZ = 0.0f;
    boss.actor.velocity = { 0.0f, 0.0f, 0.0f };
    boss.work[GND_ACTION_STATE] = CHARGE_FINISH_STATE;
    boss.timers[0] = std::max<s16>(boss.timers[0], DIVE_RECOVERY_FRAMES);
    sFight.diveDone = true;
    sFight.finishFrames = 0;
}

// Somewhere else around her in the air, kept over the arena.
static void PickReposition(const Player& player) {
    const s16 yaw = static_cast<s16>(Rand_ZeroOne() * 0x10000);
    Vec3f target = { player.actor.world.pos.x + Math_SinS(yaw) * REPOSITION_DISTANCE,
                     player.actor.world.pos.y + REPOSITION_HEIGHT,
                     player.actor.world.pos.z + Math_CosS(yaw) * REPOSITION_DISTANCE };
    const f32 dx = target.x - GND_BOSSROOM_CENTER_X;
    const f32 dz = target.z - GND_BOSSROOM_CENTER_Z;
    const f32 fromCenter = sqrtf(SQ(dx) + SQ(dz));
    if (fromCenter > ARENA_RADIUS) {
        target.x = GND_BOSSROOM_CENTER_X + dx * ARENA_RADIUS / fromCenter;
        target.z = GND_BOSSROOM_CENTER_Z + dz * ARENA_RADIUS / fromCenter;
    }
    sFight.repositionTarget = target;
    sFight.repositioning = true;
}

static void ChainDive(BossGanondrof& boss, PlayState* play) {
    sFight.divesLeft--;
    sFight.diveDone = false;
    BossGanondrof_SetupCharge(&boss, play);
    boss.timers[0] = CHAIN_WINDUP_FRAMES;
    boss.actor.gravity = 0.0f;
    PickReposition(*GET_PLAYER(play));
    Audio_PlayActorSound2(&boss.actor, NA_SE_EN_FANTOM_ATTACK);
}

static void Reposition(BossGanondrof& boss) {
    Vec3f& pos = boss.actor.world.pos;
    const Vec3f& target = sFight.repositionTarget;
    Math_ApproachF(&pos.x, target.x, 0.3f, REPOSITION_STEP);
    Math_ApproachF(&pos.y, target.y, 0.3f, REPOSITION_STEP);
    Math_ApproachF(&pos.z, target.z, 0.3f, REPOSITION_STEP);
}

// Vanilla's charge, run much faster and led onto her, chained into more dives.
static void UpdateDive(BossGanondrof& boss, PlayState* play) {
    if (boss.actionFunc != BossGanondrof_Charge) {
        sFight.lastChargeState = -1;
        sFight.divesLeft = 0;
        sFight.diveDone = false;
        sFight.repositioning = false;
        return;
    }
    const s16 chargeState = boss.work[GND_ACTION_STATE];
    if (chargeState == CHARGE_WINDUP_STATE) {
        sFight.diveSpeed = 0.0f;
        if (sFight.repositioning) {
            Reposition(boss);
        }
    } else if (sFight.diveDone) {
        sFight.finishFrames++;
        if ((sFight.finishFrames >= CHAIN_PAUSE_FRAMES) && (sFight.divesLeft > 1)) {
            ChainDive(boss, play);
        }
    } else {
        sFight.repositioning = false;
        if (sFight.lastChargeState == CHARGE_WINDUP_STATE) {
            boss.timers[0] = std::min(boss.timers[0], DIVE_AIM_FRAMES);
        }
        if ((chargeState != CHARGE_FINISH_STATE) && (boss.timers[0] != 0)) {
            AimDive(boss, *GET_PLAYER(play));
        }
        sFight.diveSpeed = std::min(sFight.diveSpeed + DIVE_ACCEL, DIVE_SPEED);
        boss.actor.speedXZ = sFight.diveSpeed;
        sFight.finishFrames = (chargeState == CHARGE_FINISH_STATE) ? static_cast<s16>(sFight.finishFrames + 1) : 0;
        const std::optional<f32> floorY =
            FloorBelow(play, { boss.actor.world.pos.x, boss.actor.world.pos.y + 50.0f, boss.actor.world.pos.z });
        const bool grounded = floorY.has_value() && (boss.actor.world.pos.y - *floorY <= GROUND_HEIGHT);
        const bool leaving = sqrtf(SQ(boss.actor.world.pos.x - GND_BOSSROOM_CENTER_X) +
                                   SQ(boss.actor.world.pos.z - GND_BOSSROOM_CENTER_Z)) > DIVE_LEAVE_RADIUS;
        if (grounded || leaving || (sFight.finishFrames >= FINISH_PASS_FRAMES)) {
            EndDive(boss, play, floorY);
        }
    }
    sFight.lastChargeState = chargeState;
}

static void SparkSpot(PlayState* play, const Vec3f& spot) {
    for (s32 i = 0; i < WARN_SPARKS; i++) {
        const Vec3f pos = { spot.x + Rand_CenteredFloat(40.0f), spot.y + Rand_ZeroOne() * 40.0f,
                            spot.z + Rand_CenteredFloat(40.0f) };
        SamusLightningArc_Spark(play, pos, SamusLightningArc_RandomYaw(), WARN_SPARK_SCALE, 5, 1);
    }
}

static void LockStrike(BossGanondrof& boss, PlayState* play) {
    const Player& player = *GET_PLAYER(play);
    const Vec3f lead = Lead(player, STRIKE_LEAD_FRAMES, STRIKE_MAX_LEAD);
    Vec3f spot = { player.actor.world.pos.x + lead.x, player.actor.world.pos.y + 100.0f,
                   player.actor.world.pos.z + lead.z };
    const std::optional<f32> floorY = FloorBelow(play, spot);
    spot.y = floorY.value_or(player.actor.world.pos.y);
    sFight.strikes.push_back({ spot, STRIKE_WARN_FRAMES });
    Audio_PlayActorSound2(&boss.actor, NA_SE_EN_FANTOM_SPARK);
}

static void UpdateCall(BossGanondrof& boss, PlayState* play) {
    if (sFight.attackFrame == CALL_RAISE_FRAMES) {
        Animation_MorphToPlayOnce(&boss.skelAnime, Anim(gPhantomGanonRideSpearStrikeAnim), -2.0f);
        Audio_PlayActorSound2(&boss.actor, NA_SE_EN_FANTOM_MASIC2);
    }
    const s16 sinceRaise = static_cast<s16>(sFight.attackFrame - CALL_RAISE_FRAMES);
    if ((sinceRaise >= 0) && (sinceRaise % CALL_STRIKE_GAP == 0) && (sinceRaise / CALL_STRIKE_GAP < CALL_STRIKES)) {
        LockStrike(boss, play);
    }
    for (PendingStrike& strike : sFight.strikes) {
        if (strike.timer <= 0) {
            continue;
        }
        SparkSpot(play, strike.spot);
        if (--strike.timer == 0) {
            Actor_Spawn(&play->actorCtx, play, ACTOR_EN_FHG_FIRE, strike.spot.x, strike.spot.y + STRIKE_DROP,
                        strike.spot.z, 0, 0, 0, FHGFIRE_LIGHTNING_STRIKE);
        }
    }
}

template <size_t N> static void SpawnFan(BossGanondrof& boss, PlayState* play, const s16 (&yaws)[N]) {
    Vec3f from = { boss.spearTip.x, boss.actor.world.pos.y + 50.0f, boss.spearTip.z };
    const std::optional<f32> floorY = FloorBelow(play, from);
    if (!floorY.has_value()) {
        return;
    }
    from.y = *floorY;
    Vec3f herPos = GET_PLAYER(play)->actor.world.pos;
    const s16 towardHer = Math_Vec3f_Yaw(&from, &herPos);
    for (const s16 yaw : yaws) {
        Actor* shock = Actor_Spawn(&play->actorCtx, play, ACTOR_EN_FHG_FIRE, from.x, from.y, from.z, 0,
                                   static_cast<s16>(towardHer + yaw), 0, FHGFIRE_LIGHTNING_SHOCK);
        if (shock != nullptr) {
            shock->speedXZ = FAN_SHOCK_SPEED;
        }
    }
    Actor_RequestQuakeAndRumble(&boss.actor, play, 2, 8);
}

static void UpdateFan(BossGanondrof& boss, PlayState* play) {
    if (sFight.attackFrame < FAN_WINDUP_FRAMES) {
        for (s32 i = 0; i < WARN_SPARKS; i++) {
            const Vec3f pos = { boss.spearTip.x + Rand_CenteredFloat(30.0f),
                                boss.spearTip.y + Rand_CenteredFloat(30.0f),
                                boss.spearTip.z + Rand_CenteredFloat(30.0f) };
            SamusLightningArc_Spark(play, pos, SamusLightningArc_RandomYaw(), WARN_SPARK_SCALE, 5, 1);
        }
        Actor_PlaySfx_Flagged(&boss.actor, NA_SE_EN_BIRI_SPARK - SFX_FLAG);
    } else if (sFight.attackFrame == FAN_WINDUP_FRAMES) {
        Animation_MorphToPlayOnce(&boss.skelAnime, Anim(gPhantomGanonRideSpearStrikeAnim), -2.0f);
        Audio_PlayActorSound2(&boss.actor, NA_SE_EN_FANTOM_MASIC2);
        SpawnFan(boss, play, FAN_WIDE_YAWS);
    } else if ((sFight.attackFrame == FAN_WINDUP_FRAMES + FAN_SECOND_WAVE_DELAY) && IsEnraged(boss)) {
        SpawnFan(boss, play, FAN_NARROW_YAWS);
    }
}

static void UpdateSpearAttack(BossGanondrof& boss, PlayState* play) {
    if (sFight.callCooldown > 0) {
        sFight.callCooldown--;
    }
    if (sFight.spearAttack == SpearAttack::None) {
        return;
    }
    if ((boss.actionFunc != BossGanondrof_Neutral) || (boss.deathState != NOT_DEAD)) {
        EndSpearAttack(boss);
        return;
    }
    sFight.attackFrame++;
    if (sFight.spearAttack == SpearAttack::Call) {
        UpdateCall(boss, play);
    } else {
        UpdateFan(boss, play);
    }
    if (sFight.attackFrame >= ((sFight.spearAttack == SpearAttack::Call) ? CALL_FRAMES : FAN_FRAMES)) {
        EndSpearAttack(boss);
    }
}

// His health is set by beam power when he first leaves the paintings; at half he goes back into them once.
static void UpdatePhases(BossGanondrof& boss, PlayState* play) {
    if (!sFight.started && (boss.flyMode != GND_FLY_PAINTING) && (boss.deathState == NOT_DEAD)) {
        sFight.started = true;
        sFight.startingHealth = StartingHealth();
        boss.actor.colChkInfo.health = static_cast<u8>(sFight.startingHealth);
    }
    EnfHG* horse = Horse(boss);
    if ((sFight.lastAction == BossGanondrof_Stunned) && (boss.actionFunc == BossGanondrof_Neutral) && sFight.started &&
        !sFight.returned && IsEnraged(boss) && (Health(boss) > PAINTING_HIT_DAMAGE) && (boss.deathState == NOT_DEAD) &&
        (horse != nullptr)) {
        ReturnToPaintings(boss, *horse, play);
    }
    sFight.lastAction = boss.actionFunc;
}

static void UpdatePhantomGanon(void* actorPtr) {
    BossGanondrof* boss = RealBoss(static_cast<Actor*>(actorPtr));
    if (boss == nullptr) {
        return;
    }
    std::vector<Actor*> newBalls;
    newBalls.swap(sNewBalls);
    for (Actor* ball : newBalls) {
        if (ball->parent == &boss->actor) {
            SetUpNewBall(*boss, *reinterpret_cast<EnFhgFire*>(ball));
        }
    }
    UpdatePhases(*boss, gPlayState);
    UpdateDive(*boss, gPlayState);
    UpdateSpearAttack(*boss, gPlayState);
    SamusShockwave_Update(sFight.wave, boss->actor, gPlayState, DIVE_WAVE_STYLE);
}

static void DrawPhantomGanonEffects(void* actorPtr) {
    if (RealBoss(static_cast<Actor*>(actorPtr)) != nullptr) {
        SamusShockwave_Draw(sFight.wave, gPlayState, DIVE_WAVE_STYLE);
    }
}

static void InitPhantomGanon(void* actorPtr) {
    BossGanondrof* boss = RealBoss(static_cast<Actor*>(actorPtr));
    if (boss != nullptr) {
        boss->colliderSpear.info.toucher.damage = SPEAR_DAMAGE;
        boss->colliderBody.info.toucher.damage = DIVE_BODY_DAMAGE;
    }
}

[[nodiscard]] static bool InPaintingPhase() {
    for (Actor* actor = gPlayState->actorCtx.actorLists[ACTORCAT_BOSS].head; actor != nullptr; actor = actor->next) {
        const BossGanondrof* boss = RealBoss(actor);
        if (boss != nullptr) {
            return boss->flyMode == GND_FLY_PAINTING;
        }
    }
    return false;
}

static void InitFire(void* actorPtr) {
    EnFhgFire& fire = *static_cast<EnFhgFire*>(actorPtr);
    switch (fire.actor.params) {
        case FHGFIRE_ENERGY_BALL:
            if (!sSpawningSpread) {
                sNewBalls.push_back(&fire.actor);
            }
            break;
        case FHGFIRE_LIGHTNING_STRIKE:
            sSweepSign = static_cast<s16>(-sSweepSign);
            break;
        case FHGFIRE_LIGHTNING_SHOCK:
            fire.collider.info.toucher.damage = LIGHTNING_DAMAGE;
            if (InPaintingPhase()) {
                sShockSweeps[&fire.actor] = static_cast<s16>(sSweepSign * SHOCK_SWEEP_PER_FRAME);
            }
            break;
        case FHGFIRE_LIGHTNING_BURST:
            fire.collider.info.toucher.damage = LIGHTNING_DAMAGE;
            break;
        default:
            break;
    }
}

static void BeforeBallUpdate(void* actorPtr, bool* result) {
    EnFhgFire& ball = *static_cast<EnFhgFire*>(actorPtr);
    const BossGanondrof* boss = RealBoss(ball.actor.parent);
    if (!*result || !IsEnergyBall(ball.actor) || (boss == nullptr)) {
        return;
    }
    BallState& state = sBalls[&ball.actor];
    state.flyModeBefore = boss->flyMode;
    state.killTimerBefore = ball.work[FHGFIRE_KILL_TIMER];
}

[[nodiscard]] static f32 Boosted(f32 speed) {
    return std::max(speed, std::min(speed + RETURN_SPEED_BONUS, TENNIS_MAX_SPEED));
}

static void UpdateBall(EnFhgFire& ball) {
    BossGanondrof* boss = RealBoss(ball.actor.parent);
    if (boss == nullptr) {
        return;
    }
    BallState& state = sBalls[&ball.actor];
    const s16 mode = ball.work[FHGFIRE_FIRE_MODE];
    const bool herReturn = (state.lastFireMode == FHGFIRE_LIGHT_GREEN) && (mode == FHGFIRE_LIGHT_BLUE) &&
                           (state.flyModeBefore != GND_FLY_NEUTRAL);
    const bool hisReturn = (state.lastFireMode == FHGFIRE_LIGHT_REFLECT) && (mode == FHGFIRE_LIGHT_GREEN);
    if (herReturn || hisReturn) {
        ball.actor.speedXZ = Boosted(ball.actor.speedXZ);
    }
    // A ball that reaches her bursts on her: vanilla's small knockback (1 heart) becomes a big electric one.
    Actor* burst = ball.actor.child;
    if ((state.killTimerBefore == 0) && (ball.work[FHGFIRE_KILL_TIMER] != 0) && (burst != nullptr) &&
        (burst->id == ACTOR_EN_FHG_FIRE) && (burst->params == FHGFIRE_LIGHTNING_BURST)) {
        Actor_SetPlayerKnockback(gPlayState, &ball.actor, BALL_KNOCKBACK_SPEED, ball.actor.world.rot.y,
                                 BALL_KNOCKBACK_Y_VELOCITY, ELECTRIC_KNOCKBACK, BALL_DAMAGE);
    }
    // A fanned ball ending doesn't end a volley he has started meanwhile, as vanilla's single ball would.
    if (state.spread && (state.killTimerBefore == 0) && (ball.work[FHGFIRE_KILL_TIMER] != 0) &&
        (boss->actionFunc != BossGanondrof_Stunned)) {
        boss->flyMode = state.flyModeBefore;
    }
    state.lastFireMode = mode;
}

static void UpdateFire(void* actorPtr) {
    EnFhgFire& fire = *static_cast<EnFhgFire*>(actorPtr);
    if (IsEnergyBall(fire.actor)) {
        UpdateBall(fire);
        return;
    }
    const auto sweep = sShockSweeps.find(&fire.actor);
    if (sweep != sShockSweeps.end()) {
        fire.actor.world.rot.y += sweep->second;
    }
}

static void ForgetFire(void* actorPtr) {
    Actor* actor = static_cast<Actor*>(actorPtr);
    sBalls.erase(actor);
    sShockSweeps.erase(actor);
    std::erase(sNewBalls, actor);
}

static void ResetFight() {
    sHorseActions.clear();
    sBalls.clear();
    sShockSweeps.clear();
    sNewBalls.clear();
    sFight = FightState();
    sVolleys = 0;
}

static void RegisterSamusBossPhantomGanon() {
    const bool active = IsActive();
    ResetFight();
    COND_ID_HOOK(OnActorUpdate, ACTOR_EN_FHG, active, UpdateHorse);
    COND_ID_HOOK(OnActorDestroy, ACTOR_EN_FHG, active,
                 [](void* actor) { sHorseActions.erase(static_cast<const Actor*>(actor)); });
    COND_ID_HOOK(OnActorInit, ACTOR_BOSS_GANONDROF, active, InitPhantomGanon);
    COND_ID_HOOK(ShouldActorUpdate, ACTOR_BOSS_GANONDROF, active, BeforePhantomGanonUpdate);
    COND_ID_HOOK(OnActorUpdate, ACTOR_BOSS_GANONDROF, active, UpdatePhantomGanon);
    COND_ID_HOOK(OnActorDraw, ACTOR_BOSS_GANONDROF, active, DrawPhantomGanonEffects);
    COND_ID_HOOK(OnActorInit, ACTOR_EN_FHG_FIRE, active, InitFire);
    COND_ID_HOOK(ShouldActorUpdate, ACTOR_EN_FHG_FIRE, active, BeforeBallUpdate);
    COND_ID_HOOK(OnActorUpdate, ACTOR_EN_FHG_FIRE, active, UpdateFire);
    COND_ID_HOOK(OnActorDestroy, ACTOR_EN_FHG_FIRE, active, ForgetFire);
    COND_HOOK(OnSceneInit, active, [](int16_t) { ResetFight(); });
}

static RegisterShipInitFunc initFunc(RegisterSamusBossPhantomGanon,
                                     { CVAR_PLAYABLE_SAMUS_NAME, CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_NAME });
