#include <vector>

#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/MorphBall.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ShipInit.hpp"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "variables.h"
extern PlayState* gPlayState;
void func_8001E5C8(EnItem00* thisx, PlayState* play);
}

// The save's age stays the era, so the world, NPCs, cutscenes and saves all follow it. Samus is adult only while
// her own code runs: the player actor's init, update and draw, and the pause screen's model.
static constexpr u8 AGE_REQ_NONE = 9;
static constexpr u16 PAUSE_STATE_SETUP = 3;
// How much higher than over child Link an item floats over adult Link's head once it's gotten.
static constexpr f32 ADULT_HELD_PICKUP_RISE = 20.0f;

struct AgeOverride {
    const void* owner;
    u8 previousAge;
};

static std::vector<AgeOverride> sOverrides;
static const char sPauseSetupOwner = 0;
static const char sPauseDrawOwner = 0;

[[nodiscard]] static bool IsActive() {
    return CVAR_PLAYABLE_SAMUS_VALUE && CVAR_PLAYABLE_SAMUS_CHILD_ERA_VALUE && !IS_BOSS_RUSH;
}

[[nodiscard]] static u8 Era() {
    return sOverrides.empty() ? gSaveContext.linkAge : sOverrides.front().previousAge;
}

static void SetAge(const void* owner, u8 age) {
    if (sOverrides.empty() && (gSaveContext.linkAge == age)) {
        return;
    }
    sOverrides.push_back({ owner, static_cast<u8>(gSaveContext.linkAge) });
    gSaveContext.linkAge = age;
}

// Unwinds to the owner's entry, also dropping any whose end hook was skipped.
static void RestoreAge(const void* owner) {
    for (size_t i = sOverrides.size(); i-- > 0;) {
        if (sOverrides[i].owner == owner) {
            gSaveContext.linkAge = sOverrides[i].previousAge;
            sOverrides.resize(i);
            return;
        }
    }
}

static void RestoreEra() {
    if (!sOverrides.empty()) {
        gSaveContext.linkAge = sOverrides.front().previousAge;
        sOverrides.clear();
    }
}

static void EnterActor(void* actor, bool* result) {
    const Actor& thisx = *static_cast<const Actor*>(actor);
    SetAge(actor, (thisx.id == ACTOR_PLAYER) ? LINK_AGE_ADULT : Era());
}

static void LeaveActor(void* actor) {
    RestoreAge(actor);
}

// Opening the pause menu builds its Link model from the age; saving happens on later frames, outside this.
static void EnterPauseSetup() {
    if (gPlayState->pauseCtx.state == PAUSE_STATE_SETUP) {
        SetAge(&sPauseSetupOwner, LINK_AGE_ADULT);
    }
}

[[nodiscard]] static bool MeetsAdultAgeReq(u8 ageReq) {
    return (ageReq == AGE_REQ_NONE) || (ageReq == LINK_AGE_ADULT);
}

[[nodiscard]] static bool TimelessEquipment() {
    return CVarGetInteger(CVAR_CHEAT("TimelessEquipment"), 0);
}

// Samus has no stand-in for Deku Sticks, and the Boomerang is her Plasma Lasso, so she can equip both at any age; the
// rest follow her adult body in the child era.
[[nodiscard]] static bool SamusMeetsItemAgeReq(u8 item, u8 ageReq, bool vanilla) {
    if (((item == ITEM_STICK) || (item == ITEM_BOOMERANG)) && (gPlayState != nullptr) &&
        PlayableSamus_UsesSamusSkeleton(GET_PLAYER(gPlayState)->skelAnime)) {
        return true;
    }
    if (!IsActive() || TimelessEquipment()) {
        return vanilla;
    }
    // In child time she also uses the child items its progression (and randomizer logic) needs: the Boomerang, beans,
    // the child trade items and masks.
    return MeetsAdultAgeReq(ageReq) || (Era() == LINK_AGE_CHILD);
}

// A gotten item floats over the player's head at the era's height, and Samus is adult-sized in either.
static void RaiseHeldPickup(void* actor) {
    EnItem00& item = *static_cast<EnItem00*>(actor);
    if ((item.actionFunc == func_8001E5C8) && (Era() == LINK_AGE_CHILD) &&
        PlayableSamus_UsesSamusSkeleton(GET_PLAYER(gPlayState)->skelAnime)) {
        item.actor.world.pos.y += ADULT_HELD_PICKUP_RISE;
    }
}

static void RegisterSamusChildEra() {
    RestoreEra();
    const bool active = IsActive();

    COND_HOOK(ShouldActorInit, active, EnterActor);
    COND_HOOK(OnActorInit, active, LeaveActor);
    COND_HOOK(ShouldActorUpdate, active, EnterActor);
    COND_HOOK(OnActorUpdate, active, LeaveActor);
    COND_HOOK(ShouldActorDraw, active, EnterActor);
    COND_HOOK(OnActorDraw, active, LeaveActor);
    COND_HOOK(OnKaleidoUpdate, active, EnterPauseSetup);
    // Interface_Update runs right after the pause update, before anything else reads the age.
    COND_HOOK(OnInterfaceUpdate, active, []() { RestoreAge(&sPauseSetupOwner); });
    COND_HOOK(OnKaleidoDrawBegin, active, []() { SetAge(&sPauseDrawOwner, LINK_AGE_ADULT); });
    COND_HOOK(OnKaleidoDrawEnd, active, []() { RestoreAge(&sPauseDrawOwner); });
    COND_HOOK(OnGameFrameUpdate, active, RestoreEra);
    COND_ID_HOOK(OnActorUpdate, ACTOR_EN_ITEM00, active, RaiseHeldPickup);

    // The camera follows the morph ball at child Link's height, and Samus at her own height otherwise.
    COND_VB_SHOULD(VB_USE_ADULT_PLAYER_HEIGHT, CVAR_PLAYABLE_SAMUS_VALUE, {
        const Player& player = *va_arg(args, Player*);
        if (MorphBall_IsActive() && PlayableSamus_UsesSamusSkeleton(player.skelAnime)) {
            *should = false;
        } else if (IsActive()) {
            *should = true;
        }
    });
    // In child time the pedestal is for pulling the sword, as child Link does.
    COND_VB_SHOULD(VB_SHOW_MASTER_SWORD_TO_PLACE_IN_PEDESTAL, active, {
        if (Era() != LINK_AGE_ADULT) {
            *should = false;
        }
    });
    COND_VB_SHOULD(VB_PLAYER_MEETS_AGE_REQ, active, {
        if (!TimelessEquipment()) {
            *should = MeetsAdultAgeReq(static_cast<u8>(va_arg(args, int)));
        }
    });
    COND_VB_SHOULD(VB_ITEM_MEETS_AGE_REQ, CVAR_PLAYABLE_SAMUS_VALUE, {
        const u8 item = static_cast<u8>(va_arg(args, int));
        *should = SamusMeetsItemAgeReq(item, gItemAgeReqs[item], *should);
    });
    COND_VB_SHOULD(VB_SLOT_MEETS_AGE_REQ, CVAR_PLAYABLE_SAMUS_VALUE, {
        const u8 slot = static_cast<u8>(va_arg(args, int));
        const u8 item = (slot == SLOT_STICK) ? ITEM_STICK : ((slot == SLOT_BOOMERANG) ? ITEM_BOOMERANG : ITEM_NONE);
        *should = SamusMeetsItemAgeReq(item, gSlotAgeReqs[slot], *should);
    });
}

static RegisterShipInitFunc initFunc(RegisterSamusChildEra,
                                     { CVAR_PLAYABLE_SAMUS_NAME, CVAR_PLAYABLE_SAMUS_CHILD_ERA_NAME, "IS_RANDO",
                                       "IS_BOSS_RUSH" });
