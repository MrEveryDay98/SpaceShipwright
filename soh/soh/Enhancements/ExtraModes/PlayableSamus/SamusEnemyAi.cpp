#include <algorithm>
#include <array>
#include <cmath>
#include <unordered_map>

#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/ArmCannon.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusEnemyAi.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusPowerBomb.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ShipInit.hpp"

extern "C" {
#include "macros.h"
#include "functions.h"
#include "overlays/actors/ovl_En_Bom/z_en_bom.h"
extern PlayState* gPlayState;
void SkelAnime_GetFrameData(AnimationHeader* animation, s32 frame, s32 limbCount, Vec3s* frameTable);
}

static constexpr s16 AIM_HALF_ARC = 0x1800;
static constexpr f32 CHARGE_SEEN_PROGRESS = 0.3f;
// The enemy Samus is dealing with is her lock-on, or the nearest one she faces within this range.
static constexpr f32 ENGAGED_RANGE = 600.0f;
// While she's busy with another enemy, the others' steps toward her stretch by this much.
static constexpr f32 DISTRACTED_STEP_BONUS = 0.6f;
static constexpr f32 MIN_STEP = 0.5f;
static constexpr f32 STEP_WALL_TEST_HEIGHT = 20.0f;
static constexpr f32 STEP_MAX_DROP = 40.0f;
// How close to a bomb's explosion counts as caught in it.
static constexpr f32 BLAST_REACH_XZ = 70.0f;
static constexpr f32 BLAST_REACH_BELOW = -30.0f;
static constexpr f32 BLAST_REACH_ABOVE = 80.0f;
// Flanking partners fight within this range of Samus.
static constexpr f32 PARTNER_RANGE = 600.0f;
// A flank starts within this much farther than its circling radius, and is given up beyond the second.
static constexpr f32 FLANK_START_SLACK = 200.0f;
static constexpr f32 FLANK_GIVE_UP_SLACK = 300.0f;
static constexpr f32 FLANK_MAX_HEIGHT = 100.0f;
static constexpr f32 FLANK_START_CHANCE = 0.05f;
// Within this angle of straight behind her, it stops circling.
static constexpr s16 FLANK_ARRIVE_ANGLE = 0x1C00;
static constexpr s16 FLANK_MAX_FRAMES = 100;
static constexpr s16 FLANK_ATTACK_COOLDOWN = 100;
static constexpr s16 FLANK_ABORT_COOLDOWN = 60;
static constexpr s16 FLANK_RETREAT_FRAMES = 60;
static constexpr f32 FLANK_RADIAL_GAIN = 0.1f;
static constexpr f32 FLANK_MAX_RADIAL_SPEED = 3.0f;
static constexpr f32 FLANK_LOOKAHEAD = 50.0f;

// The frame each flanking enemy last circled, so the distraction step leaves its course alone.
static std::unordered_map<const Actor*, u32> sFlankingFrames;

[[nodiscard]] static bool IsActive() {
    return CVAR_PLAYABLE_SAMUS_VALUE && CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_VALUE;
}

[[nodiscard]] static bool IsFoe(const Actor& actor) {
    return (actor.category == ACTORCAT_ENEMY) || (actor.category == ACTORCAT_BOSS);
}

bool SamusEnemyAi_IsAimedAt(const Actor& enemy, const Player& player) {
    if (player.focusActor == &enemy) {
        return true;
    }
    Actor& playerActor = const_cast<Actor&>(player.actor);
    const s16 yaw = Actor_WorldYawTowardActor(&playerActor, const_cast<Actor*>(&enemy));
    return ABS(static_cast<s16>(yaw - playerActor.shape.rot.y)) < AIM_HALF_ARC;
}

bool SamusEnemyAi_SeesChargeAimed(const Actor& enemy, const Player& player, f32 maxDistance) {
    return ArmCannon_IsCharging() && (ArmCannon_GetChargeProgress() >= CHARGE_SEEN_PROGRESS) &&
           (Actor_WorldDistXZToActor(const_cast<Actor*>(&enemy), const_cast<Actor*>(&player.actor)) <= maxDistance) &&
           SamusEnemyAi_IsAimedAt(enemy, player);
}

// Worked out once a frame.
const Actor* SamusEnemyAi_GetEngagedEnemy() {
    static u32 sFrame = UINT32_MAX;
    static const Actor* sEngaged = nullptr;
    if (sFrame == gPlayState->gameplayFrames) {
        return sEngaged;
    }
    sFrame = gPlayState->gameplayFrames;
    Player& player = *GET_PLAYER(gPlayState);
    if ((player.focusActor != nullptr) && IsFoe(*player.focusActor)) {
        sEngaged = player.focusActor;
        return sEngaged;
    }
    sEngaged = nullptr;
    f32 nearest = ENGAGED_RANGE;
    for (Actor* actor = gPlayState->actorCtx.actorLists[ACTORCAT_ENEMY].head; actor != nullptr; actor = actor->next) {
        if ((actor->update == nullptr) || (actor->colChkInfo.health == 0) || !SamusEnemyAi_IsAimedAt(*actor, player)) {
            continue;
        }
        const f32 distance = Actor_WorldDistXZToActor(actor, &player.actor);
        if (distance < nearest) {
            nearest = distance;
            sEngaged = actor;
        }
    }
    return sEngaged;
}

bool SamusEnemyAi_IsDistracted(const Actor& enemy) {
    const Actor* engaged = SamusEnemyAi_GetEngagedEnemy();
    return (engaged != nullptr) && (engaged != &enemy) && !SamusEnemyAi_IsAimedAt(enemy, *GET_PLAYER(gPlayState));
}

bool SamusEnemyAi_BlastReaches(const Vec3f& point) {
    if (SamusPowerBomb_BlastReaches(gPlayState, point)) {
        return true;
    }
    for (Actor* actor = gPlayState->actorCtx.actorLists[ACTORCAT_EXPLOSIVE].head; actor != nullptr;
         actor = actor->next) {
        if ((actor->id != ACTOR_EN_BOM) || (actor->params != BOMB_EXPLOSION)) {
            continue;
        }
        const f32 dx = point.x - actor->world.pos.x;
        const f32 dz = point.z - actor->world.pos.z;
        const f32 dy = point.y - actor->world.pos.y;
        if ((sqrtf(dx * dx + dz * dz) < BLAST_REACH_XZ) && (dy > BLAST_REACH_BELOW) && (dy < BLAST_REACH_ABOVE)) {
            return true;
        }
    }
    return false;
}

void SamusEnemyAi_PoseLimbsFromAnimation(SkelAnime& skelAnime, const char* animation, f32& frame, f32 frameStep,
                                         std::initializer_list<s32> limbs) {
    static constexpr s32 MAX_LIMBS = 100;
    auto* anim = reinterpret_cast<AnimationHeader*>(const_cast<char*>(animation));
    const s32 length = Animation_GetLength(anim);
    if (length <= 0) {
        return;
    }
    frame = fmodf(frame + frameStep, static_cast<f32>(length));
    if (frame < 0.0f) {
        frame += length;
    }
    const s32 whole = static_cast<s32>(frame);
    const s32 limbCount = std::min<s32>(skelAnime.limbCount, MAX_LIMBS);
    std::array<Vec3s, MAX_LIMBS> pose;
    std::array<Vec3s, MAX_LIMBS> next;
    SkelAnime_GetFrameData(anim, whole, limbCount, pose.data());
    SkelAnime_GetFrameData(anim, (whole + 1) % length, limbCount, next.data());
    SkelAnime_InterpFrameTable(limbCount, pose.data(), pose.data(), next.data(), frame - whole);
    for (const s32 limb : limbs) {
        if ((limb >= 0) && (limb < limbCount)) {
            skelAnime.jointTable[limb] = pose[limb];
        }
    }
}

[[nodiscard]] static bool IsFlanking(const Actor& actor) {
    const auto it = sFlankingFrames.find(&actor);
    return (it != sFlankingFrames.end()) && (gPlayState->gameplayFrames - it->second <= 1);
}

[[nodiscard]] static bool HasPartner(const Actor& enemy, bool (*isFighting)(const Actor&)) {
    Player& player = *GET_PLAYER(gPlayState);
    for (Actor* actor = gPlayState->actorCtx.actorLists[ACTORCAT_ENEMY].head; actor != nullptr; actor = actor->next) {
        if ((actor != &enemy) && (actor->id == enemy.id) && (actor->update != nullptr) && isFighting(*actor) &&
            (Actor_WorldDistXZToActor(actor, &player.actor) <= PARTNER_RANGE)) {
            return true;
        }
    }
    return false;
}

// Her yaw toward the enemy.
[[nodiscard]] static s16 YawAround(const Actor& enemy, Player& player) {
    Vec3f at = enemy.world.pos;
    return Math_Vec3f_Yaw(&player.actor.world.pos, &at);
}

[[nodiscard]] static s32 AngleFromBehind(const Actor& enemy, Player& player) {
    return ABS(static_cast<s16>(player.actor.shape.rot.y + 0x8000 - YawAround(enemy, player)));
}

// No wall in the way and no drop along the next stretch.
[[nodiscard]] static bool FlankPathClear(const Actor& enemy, s16 yaw) {
    Vec3f from = enemy.world.pos;
    from.y += STEP_WALL_TEST_HEIGHT;
    Vec3f to = { from.x + Math_SinS(yaw) * FLANK_LOOKAHEAD, from.y, from.z + Math_CosS(yaw) * FLANK_LOOKAHEAD };
    Vec3f hitPos;
    CollisionPoly* poly;
    s32 bgId;
    if (BgCheck_EntityLineTest1(&gPlayState->colCtx, &from, &to, &hitPos, &poly, true, false, false, true, &bgId)) {
        return false;
    }
    for (const f32 part : { 0.5f, 1.0f }) {
        Vec3f point = { from.x + (to.x - from.x) * part, from.y, from.z + (to.z - from.z) * part };
        if (BgCheck_EntityRaycastFloor5(gPlayState, &gPlayState->colCtx, &poly, &bgId, const_cast<Actor*>(&enemy),
                                        &point) < enemy.world.pos.y - STEP_MAX_DROP) {
            return false;
        }
    }
    return true;
}

// Circles her the shorter way toward behind her while closing on the radius, or the long way once if that's blocked.
[[nodiscard]] static bool PlanFlankStep(const Actor& enemy, SamusFlank& flank, const SamusFlankRules& rules) {
    Player& player = *GET_PLAYER(gPlayState);
    const s16 around = YawAround(enemy, player);
    if (flank.direction == 0) {
        flank.direction = (static_cast<s16>(player.actor.shape.rot.y + 0x8000 - around) >= 0) ? 1 : -1;
    }
    const f32 distance = Actor_WorldDistXZToActor(const_cast<Actor*>(&enemy), &player.actor);
    const f32 radial =
        std::clamp((rules.radius - distance) * FLANK_RADIAL_GAIN, -FLANK_MAX_RADIAL_SPEED, FLANK_MAX_RADIAL_SPEED);
    while (true) {
        const s16 tangent = around + flank.direction * 0x4000;
        const f32 x = Math_SinS(tangent) * rules.speed + Math_SinS(around) * radial;
        const f32 z = Math_CosS(tangent) * rules.speed + Math_CosS(around) * radial;
        const s16 yaw = RADF_TO_BINANG(Math_FAtan2F(x, z));
        if (FlankPathClear(enemy, yaw)) {
            flank.moveYaw = yaw;
            flank.moveSpeed = std::min(sqrtf(SQ(x) + SQ(z)), rules.speed);
            return true;
        }
        if (flank.reversed) {
            return false;
        }
        flank.reversed = true;
        flank.direction = -flank.direction;
    }
}

void SamusEnemyAi_AbortFlank(SamusFlank& flank) {
    flank.phase = SamusFlankPhase::None;
    flank.cooldown = std::max(flank.cooldown, FLANK_ABORT_COOLDOWN);
    flank.retreatFrames = 0;
}

void SamusEnemyAi_RetreatToFlank(SamusFlank& flank) {
    if ((flank.phase == SamusFlankPhase::None) && (flank.cooldown == 0)) {
        flank.retreatFrames = FLANK_RETREAT_FRAMES;
    }
}

SamusFlankOrder SamusEnemyAi_UpdateFlank(const Actor& enemy, SamusFlank& flank, const SamusFlankRules& rules,
                                         bool holding, bool canStart, bool otherFlanking,
                                         bool (*isFighting)(const Actor&)) {
    DECR(flank.cooldown);
    DECR(flank.retreatFrames);
    Player& player = *GET_PLAYER(gPlayState);
    const Actor* engaged = SamusEnemyAi_GetEngagedEnemy();
    const f32 distance = Actor_WorldDistXZToActor(const_cast<Actor*>(&enemy), &player.actor);
    const bool faced = (engaged == &enemy) && (flank.retreatFrames == 0);
    const bool partnered = HasPartner(enemy, isFighting);
    switch (flank.phase) {
        case SamusFlankPhase::None:
            if (!canStart || otherFlanking || !partnered || (distance > rules.radius + FLANK_START_SLACK) ||
                (fabsf(enemy.yDistToPlayer) > FLANK_MAX_HEIGHT)) {
                return SamusFlankOrder::None;
            }
            if ((flank.retreatFrames == 0) &&
                ((flank.cooldown != 0) || (engaged == nullptr) || (engaged == &enemy) || (engaged->id != enemy.id) ||
                 !isFighting(*engaged) || (Rand_ZeroOne() >= FLANK_START_CHANCE))) {
                return SamusFlankOrder::None;
            }
            flank.frames = 0;
            flank.direction = 0;
            flank.reversed = false;
            if (AngleFromBehind(enemy, player) < FLANK_ARRIVE_ANGLE) {
                flank.phase = SamusFlankPhase::TurnIn;
                return SamusFlankOrder::StartTurnIn;
            }
            if (!PlanFlankStep(enemy, flank, rules)) {
                SamusEnemyAi_AbortFlank(flank);
                return SamusFlankOrder::None;
            }
            flank.phase = SamusFlankPhase::Circle;
            sFlankingFrames[&enemy] = gPlayState->gameplayFrames;
            return SamusFlankOrder::StartCircle;
        case SamusFlankPhase::Circle:
            if (!holding || faced || !partnered || (++flank.frames > FLANK_MAX_FRAMES) ||
                (distance > rules.radius + FLANK_GIVE_UP_SLACK)) {
                SamusEnemyAi_AbortFlank(flank);
                return SamusFlankOrder::Abort;
            }
            if (AngleFromBehind(enemy, player) < FLANK_ARRIVE_ANGLE) {
                flank.phase = SamusFlankPhase::TurnIn;
                flank.frames = 0;
                return SamusFlankOrder::StartTurnIn;
            }
            if (!PlanFlankStep(enemy, flank, rules)) {
                SamusEnemyAi_AbortFlank(flank);
                return SamusFlankOrder::Abort;
            }
            sFlankingFrames[&enemy] = gPlayState->gameplayFrames;
            return SamusFlankOrder::Circle;
        case SamusFlankPhase::TurnIn:
            if (!holding || faced || !partnered) {
                SamusEnemyAi_AbortFlank(flank);
                return SamusFlankOrder::Abort;
            }
            if (++flank.frames < rules.turnInFrames) {
                return SamusFlankOrder::TurnIn;
            }
            flank.phase = SamusFlankPhase::None;
            flank.cooldown = FLANK_ATTACK_COOLDOWN;
            flank.retreatFrames = 0;
            return SamusFlankOrder::Attack;
    }
    return SamusFlankOrder::None;
}

void SamusEnemyAi_SteerFlank(Actor& enemy, const SamusFlank& flank, s16 positiveYaw) {
    const bool positive = Math_CosS(flank.moveYaw - positiveYaw) >= 0.0f;
    enemy.world.rot.y = positive ? flank.moveYaw : static_cast<s16>(flank.moveYaw + 0x8000);
    enemy.speedXZ = positive ? flank.moveSpeed : -flank.moveSpeed;
}

// Fire rocks and their spawner break when moved off-cycle, and mods' own actors aren't built for it.
[[nodiscard]] static bool CanPress(const Actor& actor) {
    return (actor.category == ACTORCAT_ENEMY) && (actor.id < ACTOR_ID_MAX) && (actor.id != ACTOR_EN_FIRE_ROCK) &&
           (actor.id != ACTOR_EN_ENCOUNT2) && (actor.update != nullptr) && (actor.colChkInfo.health > 0) &&
           (actor.freezeTimer == 0) && (actor.bgCheckFlags & BGCHECKFLAG_GROUND);
}

// A grounded enemy that stepped toward Samus while she's busy elsewhere steps further, unless a wall or a drop is in
// the way.
static void PressWhileDistracted(void* actorPtr) {
    Actor& actor = *static_cast<Actor*>(actorPtr);
    if (!CanPress(actor) || Player_InBlockingCsMode(gPlayState, GET_PLAYER(gPlayState)) ||
        !SamusEnemyAi_IsDistracted(actor) || IsFlanking(actor)) {
        return;
    }
    Player& player = *GET_PLAYER(gPlayState);
    const f32 stepX = actor.world.pos.x - actor.prevPos.x;
    const f32 stepZ = actor.world.pos.z - actor.prevPos.z;
    const f32 towardX = player.actor.world.pos.x - actor.world.pos.x;
    const f32 towardZ = player.actor.world.pos.z - actor.world.pos.z;
    if ((SQ(stepX) + SQ(stepZ) < SQ(MIN_STEP)) || (stepX * towardX + stepZ * towardZ <= 0.0f)) {
        return;
    }
    Vec3f from = actor.world.pos;
    from.y += STEP_WALL_TEST_HEIGHT;
    Vec3f to = { from.x + stepX * DISTRACTED_STEP_BONUS, from.y, from.z + stepZ * DISTRACTED_STEP_BONUS };
    Vec3f hitPos;
    CollisionPoly* poly;
    s32 bgId;
    if (BgCheck_EntityLineTest1(&gPlayState->colCtx, &from, &to, &hitPos, &poly, true, false, false, true, &bgId) ||
        (BgCheck_EntityRaycastFloor5(gPlayState, &gPlayState->colCtx, &poly, &bgId, &actor, &to) <
         actor.world.pos.y - STEP_MAX_DROP)) {
        return;
    }
    actor.world.pos.x = to.x;
    actor.world.pos.z = to.z;
}

static void RegisterSamusEnemyAi() {
    const bool active = IsActive();
    // Enemies don't wait their turn while Samus is locked onto another.
    COND_VB_SHOULD(VB_HOLD_BACK_WHILE_ANOTHER_IS_TARGETED, active, {
        if (va_arg(args, Actor*)->category == ACTORCAT_ENEMY) {
            *should = false;
        }
    });
    COND_HOOK(OnActorUpdate, active, PressWhileDistracted);
    sFlankingFrames.clear();
    COND_HOOK(OnSceneInit, active, [](int16_t) { sFlankingFrames.clear(); });
}

static RegisterShipInitFunc initFunc(RegisterSamusEnemyAi,
                                     { CVAR_PLAYABLE_SAMUS_NAME, CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_NAME });
