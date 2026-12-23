#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <string>

#include <libultraship/bridge/consolevariablebridge.h>
#include <libultraship/libultraship.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusAbilities.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusItems.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusMissiles.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusPauseUi.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ShipInit.hpp"
#include "soh/frame_interpolation.h"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "variables.h"
#include "textures/icon_item_static/icon_item_static.h"
void KaleidoScope_DrawPlayerWork(PlayState* play);
void KaleidoScope_DrawEquipmentImage(PlayState* play, void* source, u32 width, u32 height);
}

// The Equipment page as Samus's suit status: her ability switches, her preview, beam power, suit, parry, upgrades and
// the items her suit absorbed. Page units (y up, before offsetY); everything stays above the name plate.
static constexpr std::array<f32, 2> ABILITY_LEFT = { -112.0f, -88.0f };
static constexpr f32 ABILITY_TOP = 50.0f;
static constexpr f32 ABILITY_PITCH = 24.0f;
static constexpr f32 ABILITY_SIZE = 22.0f;
static constexpr s16 ABILITY_LABEL_TOP = 60;
static constexpr f32 ENTRY_LEFT = 14.0f;
static constexpr f32 ENTRY_SIZE = 16.0f;
static constexpr f32 BEAM_POWER_TOP = 60.0f;
static constexpr f32 SUIT_TOP = 41.0f;
static constexpr f32 PARRY_TOP = 22.0f;
static constexpr f32 ENTRY_LABEL_GAP = 5.0f;
static constexpr s16 ENTRY_LABEL_DROP = 4;
static constexpr f32 UPGRADE_TOP = 2.0f;
static constexpr f32 UPGRADE_PITCH = 20.0f;
static constexpr f32 ABSORBED_LEFT = 12.0f;
static constexpr f32 ABSORBED_TOP = -28.0f;
static constexpr f32 ABSORBED_PITCH = 14.0f;
static constexpr f32 ABSORBED_CELL_SIZE = 13.0f;
static constexpr s32 ABSORBED_COLUMNS = 7;
static constexpr s16 ABSORBED_LABEL_TOP = -18;
static constexpr f32 ICON_INSET = 2.0f;
static constexpr f32 SMALL_ICON_INSET = 1.0f;
// The vanilla preview size, one image pixel per page unit.
static constexpr s32 MODEL_VTX = 80;
static constexpr s32 MODEL_LEFT = -64;
static constexpr s32 MODEL_TOP = 58;
static constexpr s32 MODEL_WIDTH = PAUSE_EQUIP_PLAYER_WIDTH;
static constexpr s32 MODEL_HEIGHT = PAUSE_EQUIP_PLAYER_HEIGHT;
// KaleidoScope_DrawEquipmentImage stretches the preview's bottom edge down by this much.
static constexpr s32 MODEL_IMAGE_STRETCH = 80;
// The Chozo rings behind Samus, in preview image pixels.
static constexpr f32 RINGS_CENTER_X = 32.0f;
static constexpr f32 RINGS_CENTER_Y = 56.0f;
static constexpr std::array<f32, 2> RING_RADII = { 31.0f, 25.0f };

static constexpr Color_RGB8 HEADING_COLOR = { 239, 159, 39 };
static constexpr Color_RGB8 ENTRY_LABEL_COLOR = { 250, 199, 117 };
static constexpr Color_RGB8 SELECTED_MODE_COLOR = { 200, 245, 255 };

enum class SlotKind : u8 {
    BeamPower,
    Suit,
    Parry,
    Stance,
    Ability,
    Upgrade,
    Absorbed,
};

struct Slot {
    SlotKind kind;
    s32 index;
    f32 left;
    f32 top;
    f32 size;
};

struct SlotInfo {
    bool owned = false;
    const char* icon = nullptr;
    std::string name;
    bool greyed = false;
    // Shown on the plate instead of the name, which is already written beside the slot.
    std::string detail;
};

struct AbilitySwitch {
    SamusAbility ability;
    const char* icon;
    const char* name;
    std::optional<SamusIcon> customIcon = std::nullopt;
};

static const std::array<AbilitySwitch, 7> ABILITIES = { {
    { SamusAbility::ChargeBeam, nullptr, "Charge Beam", SamusIcon::ChargeBeam },
    { SamusAbility::MorphBall, nullptr, "Morph Ball", SamusIcon::MorphBall },
    { SamusAbility::Bombs, nullptr, "Bombs", SamusIcon::Bomb },
    { SamusAbility::PowerBomb, nullptr, "Power Bomb", SamusIcon::PowerBomb },
    { SamusAbility::SpaceJump, nullptr, "Space Jump", SamusIcon::SpaceJump },
    { SamusAbility::ScrewAttack, nullptr, "Screw Attack", SamusIcon::ScrewAttack },
    { SamusAbility::SpeedBooster, nullptr, "Speed Booster", SamusIcon::SpeedBooster },
} };

[[nodiscard]] static constexpr Slot EntrySlot(SlotKind kind, f32 top) {
    return { kind, 0, ENTRY_LEFT, top, ENTRY_SIZE };
}

[[nodiscard]] static constexpr Slot AbilitySlot(s32 index) {
    return { SlotKind::Ability, index, ABILITY_LEFT[index % 2], ABILITY_TOP - (index / 2) * ABILITY_PITCH,
             ABILITY_SIZE };
}

[[nodiscard]] static constexpr Slot UpgradeSlot(s32 index) {
    return { SlotKind::Upgrade, index, ENTRY_LEFT + index * UPGRADE_PITCH, UPGRADE_TOP, ENTRY_SIZE };
}

[[nodiscard]] static constexpr Slot AbsorbedSlot(s32 index) {
    return { SlotKind::Absorbed, index, ABSORBED_LEFT + (index % ABSORBED_COLUMNS) * ABSORBED_PITCH,
             ABSORBED_TOP - (index / ABSORBED_COLUMNS) * ABSORBED_PITCH, ABSORBED_CELL_SIZE };
}

// R's stance (the crouch, or the Prism Lens) sits beside the parry, as the other half of a one-or-the-other choice for
// R.
static constexpr Slot STANCE_SLOT = { SlotKind::Stance, 0, ENTRY_LEFT + UPGRADE_PITCH, PARRY_TOP, ENTRY_SIZE };

// Beam power comes first: it is always owned, so the cursor can always rest there.
static constexpr std::array<Slot, 27> SLOTS = { {
    EntrySlot(SlotKind::BeamPower, BEAM_POWER_TOP),
    EntrySlot(SlotKind::Suit, SUIT_TOP),
    EntrySlot(SlotKind::Parry, PARRY_TOP),
    STANCE_SLOT,
    AbilitySlot(0),
    AbilitySlot(1),
    AbilitySlot(2),
    AbilitySlot(3),
    AbilitySlot(4),
    AbilitySlot(5),
    AbilitySlot(6),
    UpgradeSlot(0),
    UpgradeSlot(1),
    UpgradeSlot(2),
    AbsorbedSlot(0),
    AbsorbedSlot(1),
    AbsorbedSlot(2),
    AbsorbedSlot(3),
    AbsorbedSlot(4),
    AbsorbedSlot(5),
    AbsorbedSlot(6),
    AbsorbedSlot(7),
    AbsorbedSlot(8),
    AbsorbedSlot(9),
    AbsorbedSlot(10),
    AbsorbedSlot(11),
    AbsorbedSlot(12),
} };

static size_t sCursor = 0;

[[nodiscard]] static const char* ItemIcon(s32 item) {
    return static_cast<const char*>(gItemIcons[item]);
}

[[nodiscard]] static SlotInfo BeamPowerInfo() {
    switch (SamusAbilities_GetSwordPower()) {
        case SamusSwordPower::MasterSword:
            return { true, nullptr, "Beam Power: 100%", false, "Absorbed the Master Sword" };
        case SamusSwordPower::BigSword:
            return { true, nullptr, "Beam Power: 200%", false,
                     gSaveContext.bgsFlag ? "Absorbed the Biggoron's Sword" : "Absorbed the Giant's Knife" };
        default:
            if (!SamusAbilities_HasArmCannon()) {
                return { true, nullptr, "Arm Cannon: offline", false, "Find a sword to power it" };
            }
            return { true, nullptr, "Beam Power: 50%", false, "Absorbed the Kokiri Sword" };
    }
}

// SamusSuits always puts on the best suit owned, so only the one she wears is shown.
[[nodiscard]] static SlotInfo SuitInfo() {
    static constexpr const char* SUIT_NAMES[] = { "Power Suit", "Varia Suit", "Gravity Suit" };
    static constexpr SamusIcon SUIT_ICONS[] = { SamusIcon::PowerSuit, SamusIcon::VariaSuit, SamusIcon::Gravity };
    const s32 suit = std::clamp(CUR_EQUIP_VALUE(EQUIP_TYPE_TUNIC) - 1, 0, 2);
    return { true, SamusItems_Icon(SUIT_ICONS[suit]), SUIT_NAMES[suit] };
}

[[nodiscard]] static bool OwnsPrismLens() {
    return CHECK_OWNED_EQUIP(EQUIP_TYPE_SHIELD, EQUIP_INV_SHIELD_MIRROR);
}

[[nodiscard]] static bool OwnsAnyShield() {
    return CHECK_OWNED_EQUIP(EQUIP_TYPE_SHIELD, EQUIP_INV_SHIELD_DEKU) ||
           CHECK_OWNED_EQUIP(EQUIP_TYPE_SHIELD, EQUIP_INV_SHIELD_HYLIAN) || OwnsPrismLens();
}

// R's stance: a crouch, which the Mirror Shield turns into the Prism Lens.
[[nodiscard]] static const char* StanceName() {
    return OwnsPrismLens() ? "Prism Lens" : "Crouch";
}

// The label beside the pair names what R does; the plate says how to switch.
[[nodiscard]] static std::string ModeDetail(bool stance) {
    const char* name = stance ? StanceName() : "Parry";
    return ((SamusAbilities_UsesStanceOnR() == stance) ? std::string("R: ") : std::string("A to switch R to ")) + name;
}

// Any shield gives the parry. Without the user's parry icon, the best shield other than the Mirror Shield stands in.
[[nodiscard]] static SlotInfo ParryInfo() {
    const s32 shields[] = { EQUIP_INV_SHIELD_HYLIAN, EQUIP_INV_SHIELD_DEKU, EQUIP_INV_SHIELD_MIRROR };
    for (const s32 shield : shields) {
        if (!CHECK_OWNED_EQUIP(EQUIP_TYPE_SHIELD, shield)) {
            continue;
        }
        const char* icon = SamusItems_IsIconInstalled(SamusIcon::Parry) ? SamusItems_Icon(SamusIcon::Parry)
                                                                        : ItemIcon(ITEM_SHIELD_DEKU + shield);
        const bool stance = SamusAbilities_UsesStanceOnR();
        return { true, icon, stance ? StanceName() : "Parry", stance, ModeDetail(false) };
    }
    return {};
}

[[nodiscard]] static SlotInfo StanceInfo() {
    if (!OwnsAnyShield()) {
        return {};
    }
    const char* icon = SamusItems_Icon(OwnsPrismLens() ? SamusIcon::PrismLens : SamusIcon::Crouch);
    return { true, icon, StanceName(), !SamusAbilities_UsesStanceOnR(), ModeDetail(true) };
}

[[nodiscard]] static bool IsSelectedMode(SlotKind kind) {
    return OwnsAnyShield() && (((kind == SlotKind::Parry) && !SamusAbilities_UsesStanceOnR()) ||
                               ((kind == SlotKind::Stance) && SamusAbilities_UsesStanceOnR()));
}

[[nodiscard]] static SlotInfo AbilityInfo(s32 index) {
    const AbilitySwitch& entry = ABILITIES[index];
    const bool on = SamusAbilities_IsOn(entry.ability);
    std::string name = entry.name;
    if (entry.ability == SamusAbility::PowerBomb) {
        name += " " + std::to_string(SamusPowerBombs_GetCount()) + "/" + std::to_string(SAMUS_POWER_BOMB_CAPACITY);
    }
    name += on ? ": on" : ": off";
    return { SamusAbilities_Owns(entry.ability),
             entry.customIcon.has_value() ? SamusItems_Icon(*entry.customIcon) : entry.icon, name, !on };
}

[[nodiscard]] static SlotInfo UpgradeInfo(s32 index) {
    switch (index) {
        case 0:
            return { SamusAbilities_Owns(SamusAbility::Missiles), SamusItems_Icon(SamusIcon::Missile),
                     "Missiles " + std::to_string(SamusMissiles_GetCount()) + "/" +
                         std::to_string(SamusMissiles_GetCapacity()) };
        case 1: {
            const s32 strength = CUR_UPG_VALUE(UPG_STRENGTH);
            return { strength > 0, ItemIcon((strength == 1) ? ITEM_BRACELET : ITEM_GAUNTLETS_SILVER),
                     (strength == 1) ? "Goron's Bracelet" : "Silver Gauntlets" };
        }
        default: {
            const s32 scale = CUR_UPG_VALUE(UPG_SCALE);
            return { scale > 0, ItemIcon(ITEM_SCALE_SILVER + std::max(scale, 1) - 1),
                     (scale == 1) ? "Silver Scale" : "Golden Scale" };
        }
    }
}

[[nodiscard]] static SlotInfo AbsorbedInfo(s32 index) {
    switch (index) {
        case 0:
            return { INV_CONTENT(ITEM_BOW) == ITEM_BOW, ItemIcon(ITEM_BOW), "Bow: Missiles" };
        case 1:
            return { INV_CONTENT(ITEM_HAMMER) == ITEM_HAMMER, ItemIcon(ITEM_HAMMER), "Megaton Hammer: Super Missiles" };
        case 2: {
            const s32 hookshot = INV_CONTENT(ITEM_HOOKSHOT);
            return { hookshot != ITEM_NONE, ItemIcon((hookshot == ITEM_LONGSHOT) ? ITEM_LONGSHOT : ITEM_HOOKSHOT),
                     (hookshot == ITEM_LONGSHOT) ? "Longshot: Grapple Beam" : "Hookshot: Grapple Beam" };
        }
        case 3:
            return { INV_CONTENT(ITEM_SLINGSHOT) == ITEM_SLINGSHOT, ItemIcon(ITEM_SLINGSHOT), "Slingshot: Long Beam" };
        case 4:
            return { CHECK_OWNED_EQUIP(EQUIP_TYPE_BOOTS, EQUIP_INV_BOOTS_HOVER) != 0, ItemIcon(ITEM_BOOTS_HOVER),
                     "Hover Boots: Space Jump" };
        case 5:
            return { CUR_UPG_VALUE(UPG_STRENGTH) >= 3, gItemIconGoldenGauntletsTex, "Golden Gauntlets: Power Bomb" };
        case 6:
            return { INV_CONTENT(ITEM_NAYRUS_LOVE) == ITEM_NAYRUS_LOVE, ItemIcon(ITEM_NAYRUS_LOVE),
                     "Nayru's Love: Speed Booster" };
        case 7:
            return { INV_CONTENT(ITEM_ARROW_ICE) == ITEM_ARROW_ICE, ItemIcon(ITEM_ARROW_ICE), "Ice Arrows: Ice Beam" };
        case 8:
            return { INV_CONTENT(ITEM_ARROW_FIRE) == ITEM_ARROW_FIRE, ItemIcon(ITEM_ARROW_FIRE),
                     "Fire Arrows: Fire Beam" };
        case 9:
            return { INV_CONTENT(ITEM_ARROW_LIGHT) == ITEM_ARROW_LIGHT, ItemIcon(ITEM_ARROW_LIGHT),
                     "Light Arrows: Light Beam" };
        case 10: {
            const s32 bag = CUR_UPG_VALUE(UPG_BOMB_BAG);
            return { bag > 0, ItemIcon(ITEM_BOMB_BAG_20 + std::max(bag, 1) - 1), "Bomb Bag: Bombs" };
        }
        case 11:
            return { INV_CONTENT(ITEM_DINS_FIRE) == ITEM_DINS_FIRE, ItemIcon(ITEM_DINS_FIRE),
                     "Din's Fire: Fire Burst" };
        default:
            return { INV_CONTENT(ITEM_FARORES_WIND) == ITEM_FARORES_WIND, ItemIcon(ITEM_FARORES_WIND),
                     "Farore's Wind: Warp Point" };
    }
}

[[nodiscard]] static SlotInfo InfoOf(const Slot& slot) {
    switch (slot.kind) {
        case SlotKind::BeamPower:
            return BeamPowerInfo();
        case SlotKind::Suit:
            return SuitInfo();
        case SlotKind::Parry:
            return ParryInfo();
        case SlotKind::Stance:
            return StanceInfo();
        case SlotKind::Ability:
            return AbilityInfo(slot.index);
        case SlotKind::Upgrade:
            return UpgradeInfo(slot.index);
        default:
            return AbsorbedInfo(slot.index);
    }
}

[[nodiscard]] static SamusPausePoint CenterOf(const Slot& slot) {
    return { slot.left + slot.size * 0.5f, slot.top - slot.size * 0.5f };
}

[[nodiscard]] static bool HasLabel(SlotKind kind) {
    return (kind == SlotKind::BeamPower) || (kind == SlotKind::Suit) || (kind == SlotKind::Parry);
}

[[nodiscard]] static bool AcceptsInput(const PauseContext& pauseCtx) {
    return (pauseCtx.state == SAMUS_PAUSE_STATE_MAIN) && (pauseCtx.unk_1E4 == 0) && (pauseCtx.pageIndex == PAUSE_EQUIP);
}

static void KeepCursorOnOwnedSlot() {
    if ((sCursor < SLOTS.size()) && InfoOf(SLOTS[sCursor]).owned) {
        return;
    }
    sCursor = 0;
}

[[nodiscard]] static std::optional<SamusPausePoint> SelectableCenter(size_t index) {
    if (!InfoOf(SLOTS[index]).owned) {
        return std::nullopt;
    }
    return CenterOf(SLOTS[index]);
}

static void UpdateInput(PlayState* play) {
    const SamusPauseDirections directions = SamusPauseUi_ReadDirections(play);
    if (SamusPauseUi_UpdatePageArrow(play, directions)) {
        return;
    }
    if (directions.left || directions.right || directions.up || directions.down) {
        SamusPauseUi_MoveCursor(play, directions, SLOTS.size(), SelectableCenter, sCursor);
        return;
    }
    const Slot& slot = SLOTS[sCursor];
    if (!CHECK_BTN_ALL(play->state.input[0].press.button, BTN_A)) {
        return;
    }
    if ((slot.kind == SlotKind::Parry) || (slot.kind == SlotKind::Stance)) {
        if (OwnsAnyShield() && !IsSelectedMode(slot.kind)) {
            SamusAbilities_ToggleStanceOnR();
            SamusPauseUi_PlaySfx(NA_SE_SY_DECIDE);
        }
        return;
    }
    if (slot.kind != SlotKind::Ability) {
        return;
    }
    const SamusAbility ability = ABILITIES[slot.index].ability;
    SamusAbilities_ToggleOn(ability);
    SamusPauseUi_PlaySfx(SamusAbilities_IsOn(ability) ? NA_SE_SY_DECIDE : NA_SE_SY_CANCEL);
}

static void DrawBackdrop(PlayState* play, const std::array<SlotInfo, SLOTS.size()>& infos) {
    const f32 pulse = 0.5f + 0.5f * sinf(static_cast<f32>(play->state.frames) * 0.2f);
    SamusPauseCanvas canvas(play);
    for (const Slot& slot : SLOTS) {
        SamusPauseUi_AddSquare(canvas, slot.left + 1.0f, slot.top - 1.0f, slot.size - 2.0f, 1.0f,
                               SAMUS_PAUSE_SOCKET_COLOR);
        if (IsSelectedMode(slot.kind)) {
            SamusPauseUi_AddSquare(canvas, slot.left, slot.top, slot.size, 2.0f,
                                   { SELECTED_MODE_COLOR.r, SELECTED_MODE_COLOR.g, SELECTED_MODE_COLOR.b,
                                     static_cast<u8>(140 + 115 * pulse) });
        }
    }
    canvas.Flush();

    SamusPauseUi_DrawLabel(play, "Abilities", static_cast<s16>((ABILITY_LEFT[0] + ABILITY_LEFT[1] + ABILITY_SIZE) / 2),
                           ABILITY_LABEL_TOP, HEADING_COLOR.r, HEADING_COLOR.g, HEADING_COLOR.b);
    SamusPauseUi_DrawLabel(play, "Absorbed", static_cast<s16>(ABSORBED_LEFT + ABSORBED_PITCH * ABSORBED_COLUMNS / 2),
                           ABSORBED_LABEL_TOP, HEADING_COLOR.r, HEADING_COLOR.g, HEADING_COLOR.b);
    for (size_t i = 0; i < SLOTS.size(); i++) {
        const Slot& slot = SLOTS[i];
        if (!HasLabel(slot.kind) || !infos[i].owned) {
            continue;
        }
        const Slot& rightmost = (slot.kind == SlotKind::Parry) ? STANCE_SLOT : slot;
        const f32 left = rightmost.left + rightmost.size + ENTRY_LABEL_GAP;
        SamusPauseUi_DrawLabel(play, infos[i].name, static_cast<s16>(left + SamusPauseUi_LabelWidth(infos[i].name) / 2),
                               static_cast<s16>(slot.top) - ENTRY_LABEL_DROP, ENTRY_LABEL_COLOR.r, ENTRY_LABEL_COLOR.g,
                               ENTRY_LABEL_COLOR.b);
    }
}

static void DrawPreview(PlayState* play) {
    PauseContext& pauseCtx = play->pauseCtx;
    Vtx* vtx = &pauseCtx.equipVtx[MODEL_VTX];
    const s16 top = static_cast<s16>(MODEL_TOP + pauseCtx.offsetY);
    const s16 bottom = static_cast<s16>(MODEL_TOP - MODEL_HEIGHT + MODEL_IMAGE_STRETCH + pauseCtx.offsetY);
    vtx[0].v.ob[0] = vtx[2].v.ob[0] = static_cast<s16>(MODEL_LEFT);
    vtx[1].v.ob[0] = vtx[3].v.ob[0] = static_cast<s16>(MODEL_LEFT + MODEL_WIDTH);
    vtx[0].v.ob[1] = vtx[1].v.ob[1] = top;
    vtx[2].v.ob[1] = vtx[3].v.ob[1] = bottom;

    KaleidoScope_DrawPlayerWork(play);
    Gfx_SetupDL_42Opa(play->state.gfxCtx);
    KaleidoScope_DrawEquipmentImage(play, pauseCtx.playerSegment, PAUSE_EQUIP_PLAYER_WIDTH, PAUSE_EQUIP_PLAYER_HEIGHT);
}

static void DrawIcons(PlayState* play, const std::array<SlotInfo, SLOTS.size()>& infos) {
    for (size_t i = 0; i < SLOTS.size(); i++) {
        const Slot& slot = SLOTS[i];
        const SlotInfo& info = infos[i];
        const f32 inset = (slot.size > ENTRY_SIZE) ? ICON_INSET : SMALL_ICON_INSET;
        if (slot.kind == SlotKind::BeamPower) {
            SamusPauseUi_DrawBeamIcon(
                play, SamusPauseUi_IconQuad(play, slot.left + inset, slot.top - inset, slot.size - inset * 2.0f),
                SamusPauseUi_SwordPowerColor(SamusAbilities_GetSwordPower()));
            continue;
        }
        if (!info.owned || (info.icon == nullptr)) {
            continue;
        }
        SamusPauseUi_DrawIcon(
            play, SamusPauseUi_IconQuad(play, slot.left + inset, slot.top - inset, slot.size - inset * 2.0f), info.icon,
            info.greyed);
    }
}

static void DrawPage(PlayState* play) {
    PauseContext& pauseCtx = play->pauseCtx;
    const bool current = pauseCtx.pageIndex == PAUSE_EQUIP;

    KeepCursorOnOwnedSlot();
    if (current && AcceptsInput(pauseCtx)) {
        UpdateInput(play);
    }
    if (current) {
        pauseCtx.cursorItem[PAUSE_EQUIP] = PAUSE_ITEM_NONE;
        pauseCtx.nameColorSet = 0;
    }

    std::array<SlotInfo, SLOTS.size()> infos;
    for (size_t i = 0; i < SLOTS.size(); i++) {
        infos[i] = InfoOf(SLOTS[i]);
    }

    Gfx_SetupDL_42Opa(play->state.gfxCtx);
    DrawBackdrop(play, infos);
    DrawPreview(play);
    DrawIcons(play, infos);

    if (!current || (pauseCtx.cursorSpecialPos != 0)) {
        return;
    }
    const Slot& slot = SLOTS[sCursor];
    const SlotInfo& info = infos[sCursor];
    SamusPauseUi_DrawCursor(play, slot.left, slot.top, slot.size);
    if (!info.detail.empty()) {
        SamusPauseUi_DrawNamePlate(play, info.detail);
    } else if (!HasLabel(slot.kind)) {
        SamusPauseUi_DrawNamePlate(play, info.name);
    }
}

[[nodiscard]] static u32 FillColor(Color_RGBA8 color) {
    const u32 packed = GPACK_RGBA5551(color.r, color.g, color.b, 1);
    return (packed << 16) | packed;
}

// One span of the preview image, in pixels; the right and bottom edges are inclusive, as gDPFillRectangle takes them.
static void FillSpan(PlayState* play, s32 left, s32 top, s32 right, s32 bottom) {
    left = std::max(left, 0);
    top = std::max(top, 0);
    right = std::min(right, MODEL_WIDTH - 1);
    bottom = std::min(bottom, MODEL_HEIGHT - 1);
    if ((left > right) || (top > bottom)) {
        return;
    }
    OPEN_DISPS(play->state.gfxCtx);
    gDPFillRectangle(POLY_OPA_DISP++, left, top, right, bottom);
    CLOSE_DISPS(play->state.gfxCtx);
}

static void SetFillColor(PlayState* play, Color_RGBA8 color) {
    OPEN_DISPS(play->state.gfxCtx);
    gDPPipeSync(POLY_OPA_DISP++);
    gDPSetFillColor(POLY_OPA_DISP++, FillColor(color));
    CLOSE_DISPS(play->state.gfxCtx);
}

static void FillRing(PlayState* play, f32 radius) {
    const f32 outer = radius + 0.5f;
    const f32 inner = radius - 0.5f;
    for (s32 row = 0; row < MODEL_HEIGHT; row++) {
        const f32 dy = row + 0.5f - RINGS_CENTER_Y;
        if (fabsf(dy) >= outer) {
            continue;
        }
        const f32 outerHalf = sqrtf(outer * outer - dy * dy);
        const f32 innerHalf = (fabsf(dy) < inner) ? sqrtf(inner * inner - dy * dy) : 0.0f;
        FillSpan(play, static_cast<s32>(ceilf(RINGS_CENTER_X + innerHalf - 0.5f)), row,
                 static_cast<s32>(floorf(RINGS_CENTER_X + outerHalf - 0.5f)), row);
        FillSpan(play, static_cast<s32>(ceilf(RINGS_CENTER_X - outerHalf - 0.5f)), row,
                 static_cast<s32>(floorf(RINGS_CENTER_X - innerHalf - 0.5f)), row);
    }
}

// The preview image can't be see-through, so it is filled with the panel, grid and Chozo rings it covers.
static void FillPreviewBackground(PlayState* play) {
    const s32 step = static_cast<s32>(SAMUS_PAUSE_GRID_STEP);
    SetFillColor(play, SAMUS_PAUSE_PANEL_COLOR);
    FillSpan(play, 0, 0, MODEL_WIDTH - 1, MODEL_HEIGHT - 1);

    SetFillColor(play, SAMUS_PAUSE_GRID_COLOR);
    for (s32 x = -step * 6; x <= step * 6; x += step) {
        FillSpan(play, x - MODEL_LEFT, 0, x - MODEL_LEFT, MODEL_HEIGHT - 1);
    }
    for (s32 y = -step * 4; y <= step * 4; y += step) {
        FillSpan(play, 0, MODEL_TOP - y, MODEL_WIDTH - 1, MODEL_TOP - y);
    }
    for (const f32 radius : RING_RADII) {
        FillRing(play, radius);
    }

    const s32 cx = static_cast<s32>(RINGS_CENTER_X);
    const s32 cy = static_cast<s32>(RINGS_CENTER_Y);
    const s32 reach = static_cast<s32>(RING_RADII[0]);
    const s32 tick = reach - static_cast<s32>(RING_RADII[1]);
    SetFillColor(play, SAMUS_PAUSE_AMBER_COLOR);
    FillSpan(play, cx - 1, cy - reach, cx, cy - reach + tick);
    FillSpan(play, cx - reach, cy - 1, cx - reach + tick, cy);
    FillSpan(play, cx + reach - tick, cy - 1, cx + reach, cy);
}

#define CVAR_PAUSE_MENU_ANIMATED_PLAYER CVAR_ENHANCEMENT("PauseMenuAnimatedLink")

// Samus's preview is animated unless the player has set the option themselves.
static void DefaultToAnimatedPreview() {
    if (!CVAR_PLAYABLE_SAMUS_VALUE || (CVarGet(CVAR_PAUSE_MENU_ANIMATED_PLAYER) != nullptr)) {
        return;
    }
    CVarSetInteger(CVAR_PAUSE_MENU_ANIMATED_PLAYER, 1);
    Ship::Context::GetRawInstance()->GetWindow()->GetGui()->SaveConsoleVariablesNextFrame();
}

static void RegisterSamusSuitPage() {
    DefaultToAnimatedPreview();
    COND_VB_SHOULD(VB_KALEIDO_DRAW_EQUIPMENT, CVAR_PLAYABLE_SAMUS_VALUE, {
        PlayState* play = va_arg(args, PlayState*);
        if (PlayableSamus_UsesSamusSkeleton(GET_PLAYER(play)->skelAnime)) {
            *should = false;
            DrawPage(play);
        }
    });
    COND_VB_SHOULD(VB_FILL_PAUSE_PLAYER_BACKGROUND, CVAR_PLAYABLE_SAMUS_VALUE, {
        PlayState* play = va_arg(args, PlayState*);
        const s32 width = va_arg(args, s32);
        const s32 height = va_arg(args, s32);
        if ((width == MODEL_WIDTH) && (height == MODEL_HEIGHT) &&
            PlayableSamus_UsesSamusSkeleton(GET_PLAYER(play)->skelAnime)) {
            *should = false;
            FillPreviewBackground(play);
        }
    });
}

static RegisterShipInitFunc initFunc(RegisterSamusSuitPage, { CVAR_PLAYABLE_SAMUS_NAME });
