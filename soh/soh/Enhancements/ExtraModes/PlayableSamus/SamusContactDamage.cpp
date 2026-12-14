#include <unordered_map>

#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusAura.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusContactDamage.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ShipInit.hpp"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "variables.h"
extern PlayState* gPlayState;
}

// Half a heart, in health units.
static constexpr u32 CONTACT_DAMAGE = 8;
static constexpr f32 CONTACT_KNOCKBACK_SPEED = 4.0f;
static constexpr f32 CONTACT_KNOCKBACK_Y_VELOCITY = 4.0f;
static constexpr u32 IMMUNE_STATE1 = PLAYER_STATE1_DEAD | PLAYER_STATE1_IN_CUTSCENE | PLAYER_STATE1_GETTING_ITEM;

static Actor* sTouchedEnemy = nullptr;

[[nodiscard]] static std::unordered_map<s16, SamusContactHarmlessCheck>& HarmlessChecks() {
    static std::unordered_map<s16, SamusContactHarmlessCheck> checks;
    return checks;
}

void SamusContactDamage_SetHarmlessCheck(s16 actorId, SamusContactHarmlessCheck check) {
    if (check == nullptr) {
        HarmlessChecks().erase(actorId);
    } else {
        HarmlessChecks()[actorId] = check;
    }
}

[[nodiscard]] static bool IsHarmless(const Actor& actor) {
    const auto found = HarmlessChecks().find(actor.id);
    return (found != HarmlessChecks().end()) && found->second(actor);
}

// Enemies still hiding, like a White Wolfos waiting to appear, can't be targeted and don't hurt.
[[nodiscard]] static bool IsLivingEnemy(const Actor& actor) {
    return ((actor.category == ACTORCAT_ENEMY) || (actor.category == ACTORCAT_BOSS)) && (actor.update != nullptr) &&
           (actor.colChkInfo.health > 0) && (actor.flags & ACTOR_FLAG_ATTENTION_ENABLED);
}

// Read during the player's update, before its collider is reset for this frame's body contact check.
static void RecordTouchedEnemy(va_list args, bool* should) {
    const Player& player = *va_arg(args, Player*);
    const Collider& body = player.cylinder.base;

    sTouchedEnemy = nullptr;
    // A frozen player's body collider isn't checked, so its last contact is stale.
    if (player.stateFlags2 & PLAYER_STATE2_FROZEN) {
        return;
    }
    // The screw attack and speed booster hurt the enemy instead.
    if (PlayableSamus_UsesSamusSkeleton(player.skelAnime) && (SamusAura_GetMode() == SamusAuraMode::None) &&
        (body.ocFlags1 & OC1_HIT) && (body.oc != nullptr) && IsLivingEnemy(*body.oc) && !IsHarmless(*body.oc)) {
        sTouchedEnemy = body.oc;
    }
}

// Applied after the player's update, which clears pending knockback, so the hit lands next frame.
static void ApplyContactDamage() {
    Actor* enemy = sTouchedEnemy;
    sTouchedEnemy = nullptr;
    if (enemy == nullptr) {
        return;
    }

    const Player& player = *GET_PLAYER(gPlayState);
    if ((player.invincibilityTimer != 0) || (player.stateFlags1 & IMMUNE_STATE1) || Player_InCsMode(gPlayState) ||
        (gSaveContext.health <= 0)) {
        return;
    }
    Actor_SetPlayerKnockbackSmall(gPlayState, enemy, CONTACT_KNOCKBACK_SPEED, enemy->yawTowardsPlayer,
                                  CONTACT_KNOCKBACK_Y_VELOCITY, CONTACT_DAMAGE);
}

static void RegisterSamusContactDamage() {
    sTouchedEnemy = nullptr;
    COND_VB_SHOULD(VB_EXECUTE_PLAYER_ACTION_FUNC, CVAR_PLAYABLE_SAMUS_VALUE, { RecordTouchedEnemy(args, should); });
    COND_HOOK(OnPlayerUpdate, CVAR_PLAYABLE_SAMUS_VALUE, ApplyContactDamage);
}

static RegisterShipInitFunc initFunc(RegisterSamusContactDamage, { CVAR_PLAYABLE_SAMUS_NAME });
