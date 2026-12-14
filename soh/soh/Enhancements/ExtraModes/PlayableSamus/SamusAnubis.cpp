#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusBeam.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ShipInit.hpp"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "overlays/actors/ovl_En_Anubice/z_en_anubice.h"
#include "overlays/actors/ovl_En_Anubice_Tag/z_en_anubice_tag.h"
extern PlayState* gPlayState;
void EnAnubice_Idle(EnAnubice* anubis, PlayState* play);
void EnAnubice_SetupShootFireball(EnAnubice* anubis, PlayState* play);
}

// Vanilla shoots back when Link swings his sword; Samus never swings, so it shoots back when she fires. Its fireballs
// fly faster and lead her through SamusProjectileLead.cpp.
static constexpr f32 OWN_SHOT_RANGE = 150.0f;
static constexpr u32 SHOT_REACTION_FRAMES = 2;
// Vanilla's tag pulls it 30% of the way to her mirror image a frame, at most 10; this pulls it half the rest, at most
// 15 more.
static constexpr f32 MIRROR_PULL = 0.5f;
static constexpr f32 MIRROR_MAX_STEP = 15.0f;
// Vanilla's tag mirrors her within 200 plus its trigger range.
static constexpr f32 MIRROR_BASE_RANGE = 200.0f;

static u32 sShotFrame = 0;
static bool sShotFired = false;

[[nodiscard]] static bool IsActive() {
    return CVAR_PLAYABLE_SAMUS_VALUE && CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_VALUE;
}

static void NoteShot(void* actorPtr) {
    Actor& actor = *static_cast<Actor*>(actorPtr);
    if ((gPlayState == nullptr) || (actor.id != SamusBeam_GetActorId()) ||
        (actor.params == SAMUS_SHOT_REFLECTED_ICE_BEAM) ||
        (Actor_WorldDistXYZToActor(&actor, &GET_PLAYER(gPlayState)->actor) > OWN_SHOT_RANGE)) {
        return;
    }
    sShotFrame = gPlayState->gameplayFrames;
    sShotFired = true;
}

static void UpdateAnubis(void* actorPtr) {
    EnAnubice& anubis = *static_cast<EnAnubice*>(actorPtr);
    if (!sShotFired || ((gPlayState->gameplayFrames - sShotFrame) > SHOT_REACTION_FRAMES)) {
        return;
    }
    if ((anubis.actionFunc == EnAnubice_Idle) && (anubis.actor.shape.yOffset == 0.0f) && !anubis.isLinkOutOfRange) {
        anubis.actionFunc = EnAnubice_SetupShootFireball;
    }
}

// After vanilla's pull, the same conditions pull it closer to her mirror image across the tag.
static void UpdateTag(void* actorPtr) {
    EnAnubiceTag& tag = *static_cast<EnAnubiceTag*>(actorPtr);
    EnAnubice* anubis = tag.anubis;
    if ((anubis == nullptr) || (anubis->actor.update == nullptr) || (anubis->deathTimer != 0) ||
        anubis->isLinkOutOfRange || anubis->isKnockedback ||
        (tag.actor.xzDistToPlayer >= (MIRROR_BASE_RANGE + tag.triggerRange))) {
        return;
    }
    const f32 mirrorX = tag.actor.world.pos.x - Math_SinS(tag.actor.yawTowardsPlayer) * tag.actor.xzDistToPlayer;
    const f32 mirrorZ = tag.actor.world.pos.z - Math_CosS(tag.actor.yawTowardsPlayer) * tag.actor.xzDistToPlayer;
    Math_ApproachF(&anubis->actor.world.pos.x, mirrorX, MIRROR_PULL, MIRROR_MAX_STEP);
    Math_ApproachF(&anubis->actor.world.pos.z, mirrorZ, MIRROR_PULL, MIRROR_MAX_STEP);
}

static void RegisterSamusAnubis() {
    const bool active = IsActive();
    sShotFired = false;
    COND_HOOK(OnActorInit, active, NoteShot);
    COND_ID_HOOK(OnActorUpdate, ACTOR_EN_ANUBICE, active, UpdateAnubis);
    COND_ID_HOOK(OnActorUpdate, ACTOR_EN_ANUBICE_TAG, active, UpdateTag);
    COND_HOOK(OnSceneInit, active, [](int16_t) { sShotFired = false; });
}

static RegisterShipInitFunc initFunc(RegisterSamusAnubis,
                                     { CVAR_PLAYABLE_SAMUS_NAME, CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_NAME });
