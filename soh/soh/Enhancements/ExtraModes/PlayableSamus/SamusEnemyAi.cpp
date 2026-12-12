#include <array>
#include <cmath>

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
[[nodiscard]] static const Actor* EngagedEnemy() {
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
    const Actor* engaged = EngagedEnemy();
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
        !SamusEnemyAi_IsDistracted(actor)) {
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
}

static RegisterShipInitFunc initFunc(RegisterSamusEnemyAi,
                                     { CVAR_PLAYABLE_SAMUS_NAME, CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_NAME });
