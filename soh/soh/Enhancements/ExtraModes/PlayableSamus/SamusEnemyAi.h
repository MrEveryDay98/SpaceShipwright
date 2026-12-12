#pragma once

#include <initializer_list>

extern "C" {
#include "z64.h"
}

// Samus is locked onto it, or faces it closely enough to be aiming at it.
[[nodiscard]] bool SamusEnemyAi_IsAimedAt(const Actor& enemy, const Player& player);

// Samus is charging a shot, at least partly, aimed at this enemy within maxDistance.
[[nodiscard]] bool SamusEnemyAi_SeesChargeAimed(const Actor& enemy, const Player& player, f32 maxDistance);

// Samus is busy with another enemy (locked onto it, or facing it) and isn't aiming at this one.
[[nodiscard]] bool SamusEnemyAi_IsDistracted(const Actor& enemy);

// A bomb explosion or a Power Bomb blast reaches this point, as when Samus bombs herself in the morph ball.
[[nodiscard]] bool SamusEnemyAi_BlastReaches(const Vec3f& point);

// Advances frame by frameStep and poses the given limbs from that frame of a looping animation, after the enemy's own
// animation has posed the rest. Lets legs walk while the body holds another pose.
void SamusEnemyAi_PoseLimbsFromAnimation(SkelAnime& skelAnime, const char* animation, f32& frame, f32 frameStep,
                                         std::initializer_list<s32> limbs);

// The enemy Samus is dealing with: her lock-on, or else the nearest live enemy she faces within 600 units.
[[nodiscard]] const Actor* SamusEnemyAi_GetEngagedEnemy();

// Pair tactics: while Samus deals with one enemy, a partner (another of its actor id) circles to get behind her, stops
// and turns in, then attacks from there.
enum class SamusFlankPhase : u8 { None, Circle, TurnIn };

struct SamusFlank {
    SamusFlankPhase phase = SamusFlankPhase::None;
    s16 frames = 0;
    s16 cooldown = 0;
    // While set, it flanks even though she's dealing with it, as when it backs off after its guard is broken.
    s16 retreatFrames = 0;
    // The way round her: 1 or -1, flipped once if that way is blocked.
    s8 direction = 0;
    bool reversed = false;
    f32 moveSpeed = 0.0f;
    s16 moveYaw = 0;
};

struct SamusFlankRules {
    f32 radius;
    f32 speed;
    s16 turnInFrames;
};

enum class SamusFlankOrder : u8 { None, StartCircle, Circle, StartTurnIn, TurnIn, Attack, Abort };

// Runs a frame of an enemy's flank and says what it should do. `holding` is whether it's still in the state the
// current phase put it in, `canStart` whether its state may give way to a flank, and `otherFlanking` whether a
// partner already is. Partners are other enemies with its actor id that `isFighting` accepts, within 600 units of her.
[[nodiscard]] SamusFlankOrder SamusEnemyAi_UpdateFlank(const Actor& enemy, SamusFlank& flank,
                                                       const SamusFlankRules& rules, bool holding, bool canStart,
                                                       bool otherFlanking, bool (*isFighting)(const Actor&));

// Sets speedXZ and world.rot.y for this frame's circling step, signed so that a sidestep animation driven by speedXZ
// plays the right way, given the way positive speed steps in its circling state.
void SamusEnemyAi_SteerFlank(Actor& enemy, const SamusFlank& flank, s16 positiveYaw);

// Makes it flank soon even while she's dealing with it, unless it flanked or gave up lately.
void SamusEnemyAi_RetreatToFlank(SamusFlank& flank);

void SamusEnemyAi_AbortFlank(SamusFlank& flank);
