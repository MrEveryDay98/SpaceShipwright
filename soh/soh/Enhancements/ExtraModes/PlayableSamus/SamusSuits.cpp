#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusAbsorb.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusSuits.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ShipInit.hpp"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "variables.h"
extern PlayState* gPlayState;
}

// The Goron Tunic is the Varia Suit and the Zora Tunic the Gravity Suit. The best suit owned is always worn, the
// Gravity Suit over the Varia Suit over the Power Suit. The Gravity Suit also resists heat, and D-Up switches on moving
// through water as if it weren't there.
static bool sWaterWalking = false;

[[nodiscard]] static bool IsSamus(const Player* player) {
    return (player != nullptr) && PlayableSamus_UsesSamusSkeleton(player->skelAnime);
}

[[nodiscard]] static bool WearsGravitySuit(const Player& player) {
    return IsSamus(&player) && (player.currentTunic == PLAYER_TUNIC_ZORA);
}

// A suit being absorbed goes on with the burst of light.
[[nodiscard]] static s32 BestOwnedSuit() {
    if (CHECK_OWNED_EQUIP(EQUIP_TYPE_TUNIC, EQUIP_INV_TUNIC_ZORA) && !SamusAbsorb_IsHoldingBack(ITEM_TUNIC_ZORA)) {
        return EQUIP_VALUE_TUNIC_ZORA;
    }
    if (CHECK_OWNED_EQUIP(EQUIP_TYPE_TUNIC, EQUIP_INV_TUNIC_GORON) && !SamusAbsorb_IsHoldingBack(ITEM_TUNIC_GORON)) {
        return EQUIP_VALUE_TUNIC_GORON;
    }
    return EQUIP_VALUE_TUNIC_KOKIRI;
}

// The Hover Boots become the Space Jump, so Samus never wears them either. The Iron Boots aren't in her game: outside
// the randomizer a save that has them loses them, and randomizer seeds made with the mod on leave them out.
static void WearSuitAndBoots() {
    if (gPlayState == nullptr) {
        return;
    }
    Player* player = GET_PLAYER(gPlayState);
    if (!IsSamus(player)) {
        return;
    }

    bool changed = false;
    const s32 suit = BestOwnedSuit();
    if (CUR_EQUIP_VALUE(EQUIP_TYPE_TUNIC) != suit) {
        Inventory_ChangeEquipment(EQUIP_TYPE_TUNIC, static_cast<u16>(suit));
        changed = true;
    }
    if (!IS_RANDO && CHECK_OWNED_EQUIP(EQUIP_TYPE_BOOTS, EQUIP_INV_BOOTS_IRON)) {
        gSaveContext.inventory.equipment &= ~OWNED_EQUIP_FLAG(EQUIP_TYPE_BOOTS, EQUIP_INV_BOOTS_IRON);
    }
    const s32 boots = CUR_EQUIP_VALUE(EQUIP_TYPE_BOOTS);
    if ((boots == EQUIP_VALUE_BOOTS_HOVER) ||
        ((boots == EQUIP_VALUE_BOOTS_IRON) && !CHECK_OWNED_EQUIP(EQUIP_TYPE_BOOTS, EQUIP_INV_BOOTS_IRON))) {
        Inventory_ChangeEquipment(EQUIP_TYPE_BOOTS, EQUIP_VALUE_BOOTS_KOKIRI);
        changed = true;
    }
    if (changed) {
        Player_SetEquipmentData(gPlayState, player);
    }
}

bool SamusSuits_IsWaterWalking() {
    return sWaterWalking;
}

bool SamusSuits_GravitySuitReplacesIronBoots() {
    return CVAR_PLAYABLE_SAMUS_VALUE != 0;
}

void SamusSuits_StartWaterWalking() {
    if (sWaterWalking || (gPlayState == nullptr) || !WearsGravitySuit(*GET_PLAYER(gPlayState))) {
        return;
    }
    sWaterWalking = true;
    Sfx_PlaySfxCentered(NA_SE_SY_CAMERA_ZOOM_UP);
}

static void ToggleWaterWalking() {
    const Player* player = GET_PLAYER(gPlayState);
    if (!WearsGravitySuit(*player)) {
        sWaterWalking = false;
        return;
    }
    if (!CHECK_BTN_ALL(gPlayState->state.input[0].press.button, BTN_DUP) ||
        (gPlayState->msgCtx.msgMode != MSGMODE_NONE) || (player->csAction != 0)) {
        return;
    }
    sWaterWalking = !sWaterWalking;
    Sfx_PlaySfxCentered(sWaterWalking ? NA_SE_SY_CAMERA_ZOOM_UP : NA_SE_SY_CAMERA_ZOOM_DOWN);
}

// The player sees no water at all, so Samus walks, runs and jumps through it at full speed. Falls that end underwater
// don't hurt.
static void HideWater(va_list args) {
    Player& player = *static_cast<Player*>(va_arg(args, void*));
    if (!sWaterWalking || !WearsGravitySuit(player) || !(player.actor.bgCheckFlags & BGCHECKFLAG_WATER)) {
        return;
    }
    if (player.actor.yDistToWater > 0.0f) {
        player.fallStartHeight = static_cast<s16>(player.actor.world.pos.y);
    }
    player.actor.yDistToWater = BGCHECK_Y_MIN;
    player.actor.bgCheckFlags &= ~(BGCHECKFLAG_WATER | BGCHECKFLAG_WATER_TOUCH);
}

static void ResistHeatInGravitySuit(va_list args, bool* should) {
    const Player* player = static_cast<Player*>(va_arg(args, void*));
    if ((player != nullptr) && WearsGravitySuit(*player)) {
        *should = true;
    }
}

static void RegisterSamusSuits() {
    sWaterWalking = false;
    COND_HOOK(OnPlayerUpdate, CVAR_PLAYABLE_SAMUS_VALUE, WearSuitAndBoots);
    COND_HOOK(OnKaleidoUpdate, CVAR_PLAYABLE_SAMUS_VALUE, WearSuitAndBoots);
    COND_HOOK(OnPlayerUpdate, CVAR_PLAYABLE_SAMUS_VALUE, ToggleWaterWalking);
    COND_HOOK(OnLoadGame, CVAR_PLAYABLE_SAMUS_VALUE, [](int32_t) { sWaterWalking = false; });
    COND_VB_SHOULD(VB_PLAYER_MODIFY_WATER_DEPTH, CVAR_PLAYABLE_SAMUS_VALUE, { HideWater(args); });
    COND_VB_SHOULD(VB_PLAYER_RESIST_HEAT, CVAR_PLAYABLE_SAMUS_VALUE, { ResistHeatInGravitySuit(args, should); });
}

static RegisterShipInitFunc initFunc(RegisterSamusSuits, { CVAR_PLAYABLE_SAMUS_NAME });
