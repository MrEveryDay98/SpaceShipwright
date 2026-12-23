#include <array>
#include <cstring>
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

static const std::array<IconTexture, 25> sIcons = { {
    { "__OTR__textures/samus/gSamusMissileIconTex", gItemIconArrowFireTex },
    { "__OTR__textures/samus/gSamusGrappleIconTex", gItemIconHookshotTex },
    { "__OTR__textures/samus/gSamusSuperMissileIconTex", gItemIconHammerTex },
    { "__OTR__textures/samus/gSamusBombIconTex", gItemIconBombTex },
    { "__OTR__textures/samus/gSamusBeamRingIconTex", nullptr },
    { "__OTR__textures/samus/gSamusBeamCoreIconTex", nullptr },
    { "__OTR__textures/samus/gSamusMorphBallIconTex", gItemIconDekuNutTex },
    { "__OTR__textures/samus/gSamusGravityIconTex", gItemIconTunicZoraTex },
    { "__OTR__textures/samus/gSamusChargeBeamIconTex", gItemIconArrowLightTex },
    { "__OTR__textures/samus/gSamusScrewAttackIconTex", gItemIconFaroresWindTex },
    { "__OTR__textures/samus/gSamusSpaceJumpIconTex", gItemIconBootsHoverTex },
    { "__OTR__textures/samus/gSamusParryIconTex", gItemIconShieldHylianTex },
    { "__OTR__textures/samus/gSamusPrismLensIconTex", gItemIconShieldMirrorTex },
    { "__OTR__textures/samus/gSamusSpeedBoosterIconTex", gItemIconNayrusLoveTex },
    { "__OTR__textures/samus/gSamusPowerBombIconTex", gItemIconGoldenGauntletsTex },
    { "__OTR__textures/samus/gSamusPowerSuitIconTex", gItemIconTunicKokiriTex },
    { "__OTR__textures/samus/gSamusVariaSuitIconTex", gItemIconTunicGoronTex },
    { "__OTR__textures/samus/gSamusEnergyTankIcon24Tex", nullptr },
    { "__OTR__textures/samus/gSamusEnergyTankQuestTex", nullptr },
    { "__OTR__textures/samus/gSamusEnergyTankQuestFill1Tex", nullptr },
    { "__OTR__textures/samus/gSamusEnergyTankQuestFill2Tex", nullptr },
    { "__OTR__textures/samus/gSamusEnergyTankQuestFill3Tex", nullptr },
    { "__OTR__textures/samus/gSamusCrouchIconTex", gItemIconBootsIronTex },
    { "__OTR__textures/samus/gSamusLassoIconTex", gItemIconBoomerangTex },
    { "__OTR__textures/samus/gSamusShadowVisorIconTex", gItemIconLensOfTruthTex },
} };

bool SamusItems_IsCustom(s32 item) {
    return SamusItems_IsMissile(item) || SamusItems_Beam(item).has_value();
}

bool SamusItems_IsMissile(s32 item) {
    return (item == SAMUS_ITEM_MISSILE) || (item == SAMUS_ITEM_SUPER_MISSILE);
}

std::optional<SamusBeamKind> SamusItems_Beam(s32 item) {
    if ((item < SAMUS_ITEM_POWER_BEAM) || (item > SAMUS_ITEM_LIGHT_BEAM)) {
        return std::nullopt;
    }
    return static_cast<SamusBeamKind>(item - SAMUS_ITEM_POWER_BEAM);
}

u8 SamusItems_BeamItem(SamusBeamKind beam) {
    return static_cast<u8>(SAMUS_ITEM_POWER_BEAM + static_cast<u8>(beam));
}

u8 SamusItems_BeamSlot(SamusBeamKind beam) {
    switch (beam) {
        case SamusBeamKind::Ice:
            return SLOT_ARROW_ICE;
        case SamusBeamKind::Fire:
            return SLOT_ARROW_FIRE;
        case SamusBeamKind::Light:
            return SLOT_ARROW_LIGHT;
        default:
            return SLOT_SLINGSHOT;
    }
}

bool SamusItems_IsGrapple(s32 item) {
    return (item == ITEM_HOOKSHOT) || (item == ITEM_LONGSHOT);
}

bool SamusItems_IsLasso(s32 item) {
    return item == ITEM_BOOMERANG;
}

bool SamusItems_IsShadowVisor(s32 item) {
    return item == ITEM_LENS;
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
    if (SamusItems_IsLasso(item)) {
        return SamusItems_Icon(SamusIcon::Lasso);
    }
    if (SamusItems_IsShadowVisor(item)) {
        return SamusItems_Icon(SamusIcon::ShadowVisor);
    }
    if (SamusItems_Beam(item).has_value()) {
        return SamusItems_Icon(SamusIcon::BeamRing);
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
// Text box icons Samus shows in place of vanilla ones: the Energy Tank for hearts, her suits for the tunics.
[[nodiscard]] static std::optional<SamusIcon> TextboxIcon(u8 item) {
    switch (item) {
        case ITEM_HEART_CONTAINER:
        case ITEM_HEART_PIECE:
        case ITEM_HEART_PIECE_2:
            return SamusIcon::EnergyTank24;
        case ITEM_TUNIC_KOKIRI:
            return SamusIcon::PowerSuit;
        case ITEM_TUNIC_GORON:
            return SamusIcon::VariaSuit;
        case ITEM_TUNIC_ZORA:
            return SamusIcon::Gravity;
        default:
            return std::nullopt;
    }
}

// Placed as Message_LoadItemIcon places 32x32 and 24x24 icons, by language, and steps past the item the same way.
static void LoadSamusTextboxIcon(va_list args, bool* should) {
    static constexpr std::array<s16, 4> ICON32_X_OFFSETS = { 74, 74, 74, 54 };
    static constexpr std::array<s16, 4> ICON24_X_OFFSETS = { 72, 72, 72, 50 };
    const bool displayAsEnglish = va_arg(args, int);
    if ((gPlayState == nullptr) || (gSaveContext.language == LANGUAGE_JPN) ||
        !PlayableSamus_UsesSamusSkeleton(GET_PLAYER(gPlayState)->skelAnime)) {
        return;
    }
    MessageContext& msgCtx = gPlayState->msgCtx;
    const std::optional<SamusIcon> icon = TextboxIcon(static_cast<u8>(msgCtx.font.msgBuf[msgCtx.msgBufPos + 1]));
    if (!icon.has_value() || !SamusItems_IsIconInstalled(*icon)) {
        return;
    }
    const u8 language = displayAsEnglish ? LANGUAGE_ENG : gSaveContext.language;
    const bool small = *icon == SamusIcon::EnergyTank24;
    R_TEXTBOX_ICON_XPOS = R_TEXT_INIT_XPOS - (small ? ICON24_X_OFFSETS : ICON32_X_OFFSETS)[language];
    R_TEXTBOX_ICON_YPOS = R_TEXTBOX_Y + (small ? 20 : 16);
    R_TEXTBOX_ICON_SIZE = small ? 24 : 32;
    const char* texture = SamusItems_Icon(*icon);
    memcpy(reinterpret_cast<char*>(msgCtx.textboxSegment) + MESSAGE_STATIC_TEX_SIZE, texture, strlen(texture) + 1);
    msgCtx.msgBufPos++;
    msgCtx.choiceNum = 1;
    *should = false;
}

static void RegisterSamusItems() {
    COND_VB_SHOULD(VB_LOAD_ITEM_ICON, true, { LoadSamusTextboxIcon(args, should); });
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
