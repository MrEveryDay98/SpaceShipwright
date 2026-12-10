#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ShipInit.hpp"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "variables.h"
extern PlayState* gPlayState;
}

// Samus's shields are her parry and Prism Lens and her tunics are her suits, so fire doesn't burn them and Like Likes
// don't eat them. She absorbs the Kokiri Sword and Deku Shield instead of equipping the shield, so Mido checks that
// she owns them.
[[nodiscard]] static bool IsSamus() {
    return (gPlayState != nullptr) && PlayableSamus_UsesSamusSkeleton(GET_PLAYER(gPlayState)->skelAnime);
}

static void RegisterSamusKeepsEquipment() {
    COND_VB_SHOULD(VB_BURN_SHIELD, CVAR_PLAYABLE_SAMUS_VALUE, {
        if (IsSamus()) {
            *should = false;
        }
    });
    COND_VB_SHOULD(VB_LIKE_LIKE_EAT_SHIELD, CVAR_PLAYABLE_SAMUS_VALUE, {
        if (IsSamus()) {
            *should = false;
        }
    });
    COND_VB_SHOULD(VB_LIKE_LIKE_EAT_TUNIC, CVAR_PLAYABLE_SAMUS_VALUE, {
        if (IsSamus()) {
            *should = false;
        }
    });
    COND_VB_SHOULD(VB_MIDO_CONSIDER_SWORD_AND_SHIELD_EQUIPPED, CVAR_PLAYABLE_SAMUS_VALUE, {
        if (IsSamus() && CHECK_OWNED_EQUIP(EQUIP_TYPE_SWORD, EQUIP_INV_SWORD_KOKIRI) &&
            CHECK_OWNED_EQUIP(EQUIP_TYPE_SHIELD, EQUIP_INV_SHIELD_DEKU)) {
            *should = true;
        }
    });
}

static RegisterShipInitFunc initFunc(RegisterSamusKeepsEquipment, { CVAR_PLAYABLE_SAMUS_NAME });
