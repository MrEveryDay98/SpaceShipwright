#include <cmath>

#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ShipInit.hpp"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "overlays/actors/ovl_En_Bubble/z_en_bubble.h"
extern PlayState* gPlayState;
void EnBubble_Wait(EnBubble* shabom, PlayState* play);
}

// Within this range it drifts toward her, at 1.5x vanilla's bounce speed of 3; farther off it bounces about as vanilla.
static constexpr f32 HOMING_RANGE = 500.0f;
static constexpr f32 HOMING_SPEED = 4.5f;
// How much of the way from its heading to her it turns each frame, so a wall bounce still carries it off for a moment.
static constexpr f32 HOMING_TURN = 0.08f;

[[nodiscard]] static bool IsActive() {
    return CVAR_PLAYABLE_SAMUS_VALUE && CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_VALUE;
}

static void Normalize(Vec3f& vec) {
    const f32 length = std::sqrt(SQ(vec.x) + SQ(vec.y) + SQ(vec.z));
    if (length > 0.0f) {
        vec.x /= length;
        vec.y /= length;
        vec.z /= length;
    }
}

// Steers its bounce velocity toward her chest; its own sink and bumps still add to it, so it bobs as vanilla's does.
static void DriftTowardSamus(void* actorPtr) {
    EnBubble& shabom = *static_cast<EnBubble*>(actorPtr);
    Actor& actor = shabom.actor;
    const Player& player = *GET_PLAYER(gPlayState);
    if ((shabom.actionFunc != EnBubble_Wait) || (actor.xzDistToPlayer > HOMING_RANGE) || Player_InCsMode(gPlayState)) {
        return;
    }
    const Cylinder16& dim = player.cylinder.dim;
    Vec3f toward = { dim.pos.x - actor.world.pos.x,
                     dim.pos.y + dim.yShift + dim.height * 0.5f - (actor.world.pos.y + actor.shape.yOffset),
                     dim.pos.z - actor.world.pos.z };
    Normalize(toward);
    Vec3f heading = shabom.velocityFromBounce;
    Normalize(heading);
    heading.x += (toward.x - heading.x) * HOMING_TURN;
    heading.y += (toward.y - heading.y) * HOMING_TURN;
    heading.z += (toward.z - heading.z) * HOMING_TURN;
    Normalize(heading);
    shabom.velocityFromBounce = { heading.x * HOMING_SPEED, heading.y * HOMING_SPEED, heading.z * HOMING_SPEED };
    actor.velocity.x = shabom.velocityFromBounce.x + shabom.velocityFromBump.x;
    actor.velocity.y = shabom.velocityFromBounce.y + shabom.velocityFromBump.y + shabom.sinkSpeed;
    actor.velocity.z = shabom.velocityFromBounce.z + shabom.velocityFromBump.z;
}

static void RegisterSamusShabom() {
    COND_ID_HOOK(OnActorUpdate, ACTOR_EN_BUBBLE, IsActive(), DriftTowardSamus);
}

static RegisterShipInitFunc initFunc(RegisterSamusShabom,
                                     { CVAR_PLAYABLE_SAMUS_NAME, CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_NAME });
