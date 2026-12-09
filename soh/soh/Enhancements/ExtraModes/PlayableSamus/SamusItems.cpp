#include <array>
#include <optional>

#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusItems.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ResourceManagerHelpers.h"
#include "soh/ShipInit.hpp"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "variables.h"
#include "textures/icon_item_static/icon_item_static.h"
extern PlayState* gPlayState;
}

struct IconTexture {
    const char* path;
    const char* fallback;
};

static const std::array<IconTexture, 14> sIcons = { {
    { "__OTR__textures/samus/gSamusMissileIconTex", gItemIconArrowFireTex },
    { "__OTR__textures/samus/gSamusGrappleIconTex", gItemIconHookshotTex },
    { "__OTR__textures/samus/gSamusSuperMissileIconTex", gItemIconHammerTex },
    { "__OTR__textures/samus/gSamusBombIconTex", gItemIconBombTex },
    { "__OTR__textures/samus/gSamusBeamRingIconTex", nullptr },
    { "__OTR__textures/samus/gSamusBeamCoreIconTex", nullptr },
    { "__OTR__textures/samus/gSamusMorphBallIconTex", gItemIconDekuNutTex },
    { "__OTR__textures/samus/gSamusSwimIconTex", gItemIconTunicZoraTex },
    { "__OTR__textures/samus/gSamusSinkIconTex", gItemIconTunicZoraTex },
    { "__OTR__textures/samus/gSamusEnergyTankIcon24Tex", nullptr },
    { "__OTR__textures/samus/gSamusEnergyTankQuestTex", nullptr },
    { "__OTR__textures/samus/gSamusEnergyTankQuestFill1Tex", nullptr },
    { "__OTR__textures/samus/gSamusEnergyTankQuestFill2Tex", nullptr },
    { "__OTR__textures/samus/gSamusEnergyTankQuestFill3Tex", nullptr },
} };

bool SamusItems_IsCustom(s32 item) {
    return (item == SAMUS_ITEM_MISSILE) || (item == SAMUS_ITEM_SUPER_MISSILE);
}

bool SamusItems_IsGrapple(s32 item) {
    return (item == ITEM_HOOKSHOT) || (item == ITEM_LONGSHOT);
}

// Bombs drop from the morph ball, the Bow and Hammer become missiles, the slingshot and magic arrows become beams,
// the spells are absorbed into her suit, and she has no use for Deku Nuts.
bool SamusItems_IsUnequippable(s32 item) {
    switch (item) {
        case ITEM_BOMB:
        case ITEM_BOW:
        case ITEM_HAMMER:
        case ITEM_NUT:
        case ITEM_SLINGSHOT:
        case ITEM_ARROW_FIRE:
        case ITEM_ARROW_ICE:
        case ITEM_ARROW_LIGHT:
        case ITEM_BOW_ARROW_FIRE:
        case ITEM_BOW_ARROW_ICE:
        case ITEM_BOW_ARROW_LIGHT:
        case ITEM_NAYRUS_LOVE:
        case ITEM_DINS_FIRE:
        case ITEM_FARORES_WIND:
            return true;
        default:
            return false;
    }
}

bool SamusItems_IsIconInstalled(SamusIcon icon) {
    static std::array<std::optional<bool>, sIcons.size()> sInstalled;
    const size_t index = static_cast<size_t>(icon);

    if (!sInstalled[index].has_value()) {
        sInstalled[index] = ResourceMgr_FileExists(sIcons[index].path) != 0;
    }
    return *sInstalled[index];
}

const char* SamusItems_Icon(SamusIcon icon) {
    const IconTexture& texture = sIcons[static_cast<size_t>(icon)];
    return SamusItems_IsIconInstalled(icon) ? texture.path : texture.fallback;
}

const char* SamusItems_ButtonIcon(s32 item) {
    if (item == SAMUS_ITEM_MISSILE) {
        return SamusItems_Icon(SamusIcon::Missile);
    }
    if (item == SAMUS_ITEM_SUPER_MISSILE) {
        return SamusItems_Icon(SamusIcon::SuperMissile);
    }
    if (SamusItems_IsGrapple(item)) {
        return SamusItems_Icon(SamusIcon::Grapple);
    }
    return nullptr;
}

// Link can't use Samus's items, and vanilla code indexes item tables with them.
static void RemoveSamusItemsFromLinkButtons() {
    if (PlayableSamus_UsesSamusSkeleton(GET_PLAYER(gPlayState)->skelAnime)) {
        return;
    }

    for (size_t button = 1; button < ARRAY_COUNT(gSaveContext.equips.buttonItems); button++) {
        if (SamusItems_IsCustom(gSaveContext.equips.buttonItems[button])) {
            gSaveContext.equips.buttonItems[button] = ITEM_NONE;
            gSaveContext.equips.cButtonSlots[button - 1] = SLOT_NONE;
        }
    }
}

// Always registered: a save can carry these items on its buttons while the mode is off.
static void RegisterSamusItems() {
    COND_VB_SHOULD(VB_ITEM_ACTION_BE_NONE, true, {
        if (SamusItems_IsCustom(va_arg(args, int32_t))) {
            *should = true;
        }
    });
    COND_VB_SHOULD(VB_DRAW_C_BUTTON_ITEM, true, {
        va_arg(args, PlayState*);
        const s32 button = va_arg(args, s32);
        if (SamusItems_IsCustom(gSaveContext.equips.buttonItems[button])) {
            *should = false;
        }
    });
    COND_HOOK(OnPlayerUpdate, true, RemoveSamusItemsFromLinkButtons);
}

static RegisterShipInitFunc initFunc(RegisterSamusItems);
