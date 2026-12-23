#include <algorithm>
#include <cmath>
#include <optional>

#include <libultraship/bridge/consolevariablebridge.h>
#include <libultraship/libultraship.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/ArmCannon.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/MorphBall.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusAbilities.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusItems.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusMissiles.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusPauseUi.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusSuits.h"
#include "soh/Enhancements/cosmetics/cosmeticsTypes.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ShipInit.hpp"
#include "soh/frame_interpolation.h"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "variables.h"
#include "textures/icon_item_static/icon_item_static.h"
#include "textures/parameter_static/parameter_static.h"
float OTRGetDimensionFromRightEdge(float v);
int16_t OTRGetRectDimensionFromRightEdge(float v);
extern PlayState* gPlayState;
void Interface_DrawItemIconTexture(PlayState* play, void* texture, s16 button);
void Interface_DrawAmmoCount(PlayState* play, s16 button, s16 alpha);
extern const char* _gAmmoDigit0Tex[];
Gfx* Gfx_TextureIA8(Gfx* displayListHead, void* texture, s16 textureWidth, s16 textureHeight, s16 rectLeft, s16 rectTop,
                    s16 rectWidth, s16 rectHeight, u16 dsdx, u16 dtdy);
}

static constexpr f32 BUTTON_TO_ICON_SCALE = 32.0f * 0.87f / 24.0f;
static constexpr f32 GLOW_INNER_SCALE = 1.2f;
static constexpr f32 GLOW_OUTER_SCALE = 1.45f;

#define CVAR_CLEFT_COLOR(suffix) CVAR_COSMETIC("HUD.CLeftButton." suffix)
#define CVAR_SAMUS_CLEFT_COLOR_APPLIED CVAR_ENHANCEMENT("PlayableSamus.CLeftColorApplied")

[[nodiscard]] static bool IsSamus(PlayState* play) {
    return PlayableSamus_UsesSamusSkeleton(GET_PLAYER(play)->skelAnime);
}

// Older builds locked C-Left red for a dedicated missile button.
static void RestoreCLeftButtonColor() {
    if (!CVarGetInteger(CVAR_SAMUS_CLEFT_COLOR_APPLIED, 0)) {
        return;
    }

    CVarClear(CVAR_CLEFT_COLOR("Value"));
    CVarClear(CVAR_CLEFT_COLOR("Changed"));
    CVarClear(CVAR_CLEFT_COLOR("Locked"));
    CVarClear(CVAR_CLEFT_COLOR("Rainbow"));
    CVarClear(CVAR_SAMUS_CLEFT_COLOR_APPLIED);
    Ship::Context::GetRawInstance()->GetWindow()->GetGui()->SaveConsoleVariablesNextFrame();
}

static constexpr s32 DPAD_UP_BUTTON = 4;
static constexpr s32 DPAD_DOWN_BUTTON = 5;
static constexpr s32 DPAD_LEFT_BUTTON = 6;
static constexpr s32 DPAD_RIGHT_BUTTON = 7;
static constexpr u8 DPAD_ABILITY_OFF_SHADE = 110;
// Vanilla centers D-pad item icons on the pad's outer edge; the smaller ability icons move this far in, onto the arm.
static constexpr s32 DPAD_ARM_ICON_SHIFT = 4;
static constexpr f32 DPAD_ABILITY_ICON_SCALE = 0.75f;
static constexpr s32 DPAD_SIZE = 32;
static constexpr s32 DPAD_ITEM_SIZE = 16;

// D-Up and D-Down hold the Gravity Suit's water walking and the Morph Ball, so items can't sit there.
[[nodiscard]] static bool IsAbilityDpadButton(s32 button) {
    return (button == DPAD_UP_BUTTON) || (button == DPAD_DOWN_BUTTON);
}

// The Lens of Truth and the Ocarina live on D-Left and D-Right instead of the C buttons.
[[nodiscard]] static bool IsDpadItem(u8 item) {
    return (item == ITEM_LENS) || (item == ITEM_OCARINA_FAIRY) || (item == ITEM_OCARINA_TIME);
}

static void PutItemOnDpad(s32 button, s32 slot) {
    const u8 item = gSaveContext.inventory.items[slot];
    gSaveContext.equips.buttonItems[button] = item;
    gSaveContext.equips.cButtonSlots[button - 1] = (item == ITEM_NONE) ? SLOT_NONE : static_cast<u8>(slot);
}

static void RemoveUnequippableItemsFromButtons() {
    if (!IsSamus(gPlayState)) {
        return;
    }

    for (size_t button = 1; button < ARRAY_COUNT(gSaveContext.equips.buttonItems); button++) {
        const u8 item = gSaveContext.equips.buttonItems[button];
        const std::optional<SamusBeamKind> beam = SamusItems_Beam(item);
        if (IsAbilityDpadButton(static_cast<s32>(button)) || SamusItems_IsUnequippable(item) || IsDpadItem(item) ||
            ((item == SAMUS_ITEM_MISSILE) && !SamusAbilities_Owns(SamusAbility::Missiles)) ||
            ((item == SAMUS_ITEM_SUPER_MISSILE) && !SamusAbilities_Owns(SamusAbility::SuperMissile)) ||
            (beam.has_value() && !SamusAbilities_OwnsBeam(*beam))) {
            gSaveContext.equips.buttonItems[button] = ITEM_NONE;
            gSaveContext.equips.cButtonSlots[button - 1] = SLOT_NONE;
        }
    }
    PutItemOnDpad(DPAD_LEFT_BUTTON, SLOT_LENS);
    PutItemOnDpad(DPAD_RIGHT_BUTTON, SLOT_OCARINA);
}

static void BlockUnequippableItemEquips(va_list args, bool* should) {
    PlayState* play = va_arg(args, PlayState*);
    va_arg(args, int);
    const int cursorItem = va_arg(args, int);

    if ((!SamusItems_IsUnequippable(cursorItem) && !IsDpadItem(static_cast<u8>(cursorItem))) || !IsSamus(play)) {
        return;
    }

    *should = false;
    Audio_PlaySfxGeneral(NA_SE_SY_ERROR, &gSfxDefaultPos, 4, &gSfxDefaultFreqAndVolScale, &gSfxDefaultFreqAndVolScale,
                         &gSfxDefaultReverb);
}

[[nodiscard]] static s16 CButtonAlpha(const InterfaceContext& interfaceCtx, s32 button) {
    switch (button) {
        case 1:
            return interfaceCtx.cLeftAlpha;
        case 2:
            return interfaceCtx.cDownAlpha;
        default:
            return interfaceCtx.cRightAlpha;
    }
}

struct IconRect {
    s32 left;
    s32 top;
    s32 right;
    s32 bottom;
};

[[nodiscard]] static s32 SignExtend24(u32 value) {
    return static_cast<s32>(value << 8) >> 8;
}

// Interface_DrawItemIconTexture applies the HUD layout settings; its texture rectangle is found among the commands it
// wrote, since debug builds close the list with a marker after it.
[[nodiscard]] static Gfx* DrawIconRect(PlayState* play, const char* icon, s32 button) {
    Gfx* start = play->state.gfxCtx->overlay.p;
    Interface_DrawItemIconTexture(play, const_cast<char*>(icon), static_cast<s16>(button));
    for (Gfx* cmd = play->state.gfxCtx->overlay.p - 3; cmd >= start; cmd--) {
        if (((cmd->words.w0 >> 24) & 0xFF) == G_TEXRECT_WIDE) {
            return cmd;
        }
    }
    return nullptr;
}

[[nodiscard]] static IconRect ReadIconRect(const Gfx* rect) {
    return { SignExtend24(rect[1].words.w0 & 0xFFFFFF), SignExtend24(rect[1].words.w1 & 0xFFFFFF),
             SignExtend24(rect[0].words.w0 & 0xFFFFFF), SignExtend24(rect[0].words.w1 & 0xFFFFFF) };
}

static void ScaleIconRect(Gfx* rect, f32 scale) {
    if (rect == nullptr) {
        return;
    }
    const IconRect r = ReadIconRect(rect);
    const s32 halfWidth = static_cast<s32>((r.right - r.left) * scale / 2.0f);
    const s32 halfHeight = static_cast<s32>((r.bottom - r.top) * scale / 2.0f);
    const s32 centerX = (r.left + r.right) / 2;
    const s32 centerY = (r.top + r.bottom) / 2;
    const u16 dsdx = static_cast<u16>((rect[2].words.w1 >> 16) / scale);
    const u16 dtdy = static_cast<u16>((rect[2].words.w1 & 0xFFFF) / scale);

    rect[0].words.w0 = _SHIFTL(G_TEXRECT_WIDE, 24, 8) | ((centerX + halfWidth) & 0xFFFFFF);
    rect[0].words.w1 = (centerY + halfHeight) & 0xFFFFFF;
    rect[1].words.w0 = (rect[1].words.w0 & 0xFF000000) | ((centerX - halfWidth) & 0xFFFFFF);
    rect[1].words.w1 = (centerY - halfHeight) & 0xFFFFFF;
    rect[2].words.w1 = _SHIFTL(dsdx, 16, 16) | _SHIFTL(dtdy, 0, 16);
}

static void MoveIconRect(Gfx* rect, s32 dx, s32 dy) {
    if (rect == nullptr) {
        return;
    }
    const IconRect r = ReadIconRect(rect);
    rect[0].words.w0 = _SHIFTL(G_TEXRECT_WIDE, 24, 8) | ((r.right + (dx << 2)) & 0xFFFFFF);
    rect[0].words.w1 = (r.bottom + (dy << 2)) & 0xFFFFFF;
    rect[1].words.w0 = (rect[1].words.w0 & 0xFF000000) | ((r.left + (dx << 2)) & 0xFFFFFF);
    rect[1].words.w1 = (r.top + (dy << 2)) & 0xFFFFFF;
}

// The pad's position is rounded up and its items' positions down, which leaves the items up to a pixel left of its
// middle; the custom HUD layouts place them a pixel left of it.
[[nodiscard]] static s32 DpadItemCenterOffset() {
    if (CVarGetInteger(CVAR_COSMETIC("HUD.Dpad.PosType"), ORIGINAL_LOCATION) != ORIGINAL_LOCATION) {
        return 1;
    }
    const s32 padCenter = OTRGetRectDimensionFromRightEdge(DPAD_X) + DPAD_SIZE / 2;
    const s32 itemCenter = static_cast<s16>(OTRGetDimensionFromRightEdge(DPAD_UP_X)) + DPAD_ITEM_SIZE / 2;
    return padCenter - itemCenter;
}

// The active missile item's button takes its tint, and its icon gets a pulsing glow.
static void DrawActiveModeHighlight(PlayState* play, const char* icon, s32 button, Color_RGB8 tint, s16 alpha) {
    GraphicsContext* gfxCtx = play->state.gfxCtx;
    Gfx* start = gfxCtx->overlay.p;
    const Gfx* measured = DrawIconRect(play, icon, button);
    gfxCtx->overlay.p = start;

    if (measured == nullptr) {
        return;
    }
    const IconRect icRect = ReadIconRect(measured);
    if (icRect.right < 0) {
        return;
    }

    const s16 buttonSize = static_cast<s16>((icRect.right - icRect.left) * BUTTON_TO_ICON_SCALE / 4.0f);
    const f32 pulse = 0.5f + 0.5f * sinf(play->gameplayFrames * 0.25f);

    OPEN_DISPS(gfxCtx);
    gDPPipeSync(OVERLAY_DISP++);
    gDPSetCombineMode(OVERLAY_DISP++, G_CC_MODULATEIA_PRIM, G_CC_MODULATEIA_PRIM);
    gDPSetPrimColor(OVERLAY_DISP++, 0, 0, tint.r, tint.g, tint.b, alpha);
    OVERLAY_DISP = Gfx_TextureIA8(OVERLAY_DISP, const_cast<char*>(gButtonBackgroundTex), 32, 32,
                                  static_cast<s16>(icRect.left >> 2), static_cast<s16>(icRect.top >> 2), buttonSize,
                                  buttonSize, static_cast<u16>((32 << 10) / std::max<s16>(buttonSize, 1)),
                                  static_cast<u16>((32 << 10) / std::max<s16>(buttonSize, 1)));

    gDPPipeSync(OVERLAY_DISP++);
    gDPSetCombineMode(OVERLAY_DISP++, G_CC_MODULATERGBA_PRIM, G_CC_MODULATERGBA_PRIM);
    gDPSetPrimColor(OVERLAY_DISP++, 0, 0, 255, 255, 255, static_cast<u8>(alpha * (0.25f + 0.25f * pulse)));
    ScaleIconRect(DrawIconRect(play, icon, button), GLOW_OUTER_SCALE);
    gDPPipeSync(OVERLAY_DISP++);
    gDPSetPrimColor(OVERLAY_DISP++, 0, 0, 255, 255, 255, static_cast<u8>(alpha * (0.45f + 0.35f * pulse)));
    ScaleIconRect(DrawIconRect(play, icon, button), GLOW_INNER_SCALE);
    gDPPipeSync(OVERLAY_DISP++);
    CLOSE_DISPS(gfxCtx);
}

// A count the ammo count hook reports in place of the button item's own.
static std::optional<s16> sAmmoCountOverride;

[[nodiscard]] static const Gfx* FirstTexRect(const Gfx* start, const Gfx* end) {
    for (const Gfx* cmd = start; cmd < end; cmd++) {
        if (((cmd->words.w0 >> 24) & 0xFF) == G_TEXRECT_WIDE) {
            return cmd;
        }
    }
    return nullptr;
}

// The HUD count has two digits, so a missile count past 99 is drawn here: a measuring two-digit count gives the HUD's
// digit spot, and the three digits are centered on it.
static void DrawMissileCount(PlayState* play, s32 button, s16 alpha) {
    static constexpr s32 DIGIT_SIZE = 8;
    static constexpr s32 DIGIT_PITCH = 6;
    const s32 count = SamusMissiles_GetCount();
    if (count < 100) {
        Interface_DrawAmmoCount(play, static_cast<s16>(button), alpha);
        return;
    }

    GraphicsContext* gfxCtx = play->state.gfxCtx;
    Gfx* start = gfxCtx->overlay.p;
    sAmmoCountOverride = 11;
    Interface_DrawAmmoCount(play, static_cast<s16>(button), alpha);
    sAmmoCountOverride.reset();
    const Gfx* rect = FirstTexRect(start, gfxCtx->overlay.p);
    const std::optional<IconRect> tens = (rect != nullptr) ? std::optional<IconRect>(ReadIconRect(rect)) : std::nullopt;
    gfxCtx->overlay.p = start;
    if (!tens.has_value()) {
        return;
    }

    const s32 left = (tens->left >> 2) - DIGIT_PITCH / 2;
    const s32 top = tens->top >> 2;
    const s32 digits[] = { (count / 100) % 10, (count / 10) % 10, count % 10 };
    OPEN_DISPS(gfxCtx);
    gDPPipeSync(OVERLAY_DISP++);
    if (SamusMissiles_IsFull()) {
        gDPSetPrimColor(OVERLAY_DISP++, 0, 0, 120, 255, 0, alpha);
    } else {
        gDPSetPrimColor(OVERLAY_DISP++, 0, 0, 255, 255, 255, alpha);
    }
    for (s32 i = 0; i < 3; i++) {
        OVERLAY_DISP = Gfx_TextureIA8(OVERLAY_DISP, const_cast<char*>(_gAmmoDigit0Tex[digits[i]]), DIGIT_SIZE,
                                      DIGIT_SIZE, static_cast<s16>(left + i * DIGIT_PITCH), static_cast<s16>(top),
                                      DIGIT_SIZE, DIGIT_SIZE, 1 << 10, 1 << 10);
    }
    CLOSE_DISPS(gfxCtx);
}

// A beam's C button shows its core in the beam's color inside the ring, as B does.
static void DrawBeamIcon(PlayState* play, SamusBeamKind beam, s32 button, s16 alpha) {
    const Color_RGBA8 color = SamusPauseUi_BeamColor(beam);
    OPEN_DISPS(play->state.gfxCtx);
    gDPPipeSync(OVERLAY_DISP++);
    gDPSetCombineMode(OVERLAY_DISP++, G_CC_MODULATERGBA_PRIM, G_CC_MODULATERGBA_PRIM);
    gDPSetPrimColor(OVERLAY_DISP++, 0, 0, color.r, color.g, color.b, alpha);
    Interface_DrawItemIconTexture(play, const_cast<char*>(SamusItems_Icon(SamusIcon::BeamCore)),
                                  static_cast<s16>(button));
    gDPPipeSync(OVERLAY_DISP++);
    gDPSetPrimColor(OVERLAY_DISP++, 0, 0, 255, 255, 255, alpha);
    Interface_DrawItemIconTexture(play, const_cast<char*>(SamusItems_Icon(SamusIcon::BeamRing)),
                                  static_cast<s16>(button));
    gDPPipeSync(OVERLAY_DISP++);
    gDPSetCombineLERP(OVERLAY_DISP++, PRIMITIVE, ENVIRONMENT, TEXEL0, ENVIRONMENT, TEXEL0, 0, PRIMITIVE, 0, PRIMITIVE,
                      ENVIRONMENT, TEXEL0, ENVIRONMENT, TEXEL0, 0, PRIMITIVE, 0);
    CLOSE_DISPS(play->state.gfxCtx);
}

static void DrawSamusCButtonItem(va_list args, bool* should) {
    PlayState* play = va_arg(args, PlayState*);
    const s32 button = va_arg(args, s32);
    const s32 item = gSaveContext.equips.buttonItems[button];
    const char* icon = SamusItems_ButtonIcon(item);

    if ((icon == nullptr) || !IsSamus(play)) {
        return;
    }

    const s16 alpha = CButtonAlpha(play->interfaceCtx, button);
    if (const std::optional<SamusBeamKind> beam = SamusItems_Beam(item)) {
        DrawBeamIcon(play, *beam, button, alpha);
        *should = false;
        return;
    }
    const Color_RGB8 tint = ArmCannon_GetButtonTint(static_cast<u8>(item));
    if (ArmCannon_IsActiveModeItem(static_cast<u8>(item))) {
        DrawActiveModeHighlight(play, icon, button, tint, alpha);
    }
    OPEN_DISPS(play->state.gfxCtx);
    gDPSetPrimColor(OVERLAY_DISP++, 0, 0, tint.r, tint.g, tint.b, alpha);
    gDPSetCombineMode(OVERLAY_DISP++, G_CC_MODULATERGBA_PRIM, G_CC_MODULATERGBA_PRIM);
    Interface_DrawItemIconTexture(play, const_cast<char*>(icon), static_cast<s16>(button));
    gDPPipeSync(OVERLAY_DISP++);
    gDPSetCombineLERP(OVERLAY_DISP++, PRIMITIVE, ENVIRONMENT, TEXEL0, ENVIRONMENT, TEXEL0, 0, PRIMITIVE, 0, PRIMITIVE,
                      ENVIRONMENT, TEXEL0, ENVIRONMENT, TEXEL0, 0, PRIMITIVE, 0);
    CLOSE_DISPS(play->state.gfxCtx);

    if (item == SAMUS_ITEM_MISSILE) {
        DrawMissileCount(play, button, alpha);
    } else if (SamusItems_IsMissile(item)) {
        Interface_DrawAmmoCount(play, static_cast<s16>(button), alpha);
    }
    *should = false;
}

struct DpadAbilityIcon {
    const char* texture;
    bool owned;
    bool on;
    u16 alpha;
    Color_RGB8 onColor = { 255, 255, 255 };
};

static constexpr Color_RGB8 GRAVITY_ON_COLOR = { 190, 120, 255 };
static constexpr Color_RGB8 MORPH_BALL_ON_COLOR = { 255, 200, 50 };

// D-Up shows the Gravity Suit, lit in its purple while Samus walks underwater and dimmed while she swims; D-Down shows
// the Morph Ball, lit gold while she's in it.
[[nodiscard]] static DpadAbilityIcon GetDpadAbilityIcon(const InterfaceContext& interfaceCtx, s32 button) {
    if (button == DPAD_UP_BUTTON) {
        return { SamusItems_Icon(SamusIcon::Gravity), CHECK_OWNED_EQUIP(EQUIP_TYPE_TUNIC, EQUIP_INV_TUNIC_ZORA) != 0,
                 SamusSuits_IsWaterWalking(), interfaceCtx.dpadUpAlpha, GRAVITY_ON_COLOR };
    }
    return { SamusItems_Icon(SamusIcon::MorphBall), SamusAbilities_Owns(SamusAbility::MorphBall), MorphBall_IsActive(),
             interfaceCtx.dpadDownAlpha, MORPH_BALL_ON_COLOR };
}

static void DrawSamusDpadAbility(va_list args, bool* should) {
    PlayState* play = va_arg(args, PlayState*);
    const s32 button = va_arg(args, s32);
    if (!IsAbilityDpadButton(button) || !IsSamus(play)) {
        return;
    }

    *should = false;
    const DpadAbilityIcon icon = GetDpadAbilityIcon(play->interfaceCtx, button);
    if (!icon.owned) {
        return;
    }

    const Color_RGB8 color =
        icon.on ? icon.onColor : Color_RGB8{ DPAD_ABILITY_OFF_SHADE, DPAD_ABILITY_OFF_SHADE, DPAD_ABILITY_OFF_SHADE };
    OPEN_DISPS(play->state.gfxCtx);
    gDPSetPrimColor(OVERLAY_DISP++, 0, 0, color.r, color.g, color.b, icon.alpha);
    gDPSetCombineMode(OVERLAY_DISP++, G_CC_MODULATERGBA_PRIM, G_CC_MODULATERGBA_PRIM);
    CLOSE_DISPS(play->state.gfxCtx);
    Gfx* rect = DrawIconRect(play, icon.texture, button);
    MoveIconRect(rect, DpadItemCenterOffset(), (button == DPAD_UP_BUTTON) ? DPAD_ARM_ICON_SHIFT : -DPAD_ARM_ICON_SHIFT);
    ScaleIconRect(rect, DPAD_ABILITY_ICON_SCALE);
    OPEN_DISPS(play->state.gfxCtx);
    gDPPipeSync(OVERLAY_DISP++);
    CLOSE_DISPS(play->state.gfxCtx);
}

// Set while the B button draws the power bomb count, which the ammo count hooks then report.
static bool sDrawingPowerBombCount = false;

[[nodiscard]] static bool ShowsBombsOnB(PlayState* play) {
    return IsSamus(play) && MorphBall_IsActive() &&
           ((SamusAbilities_IsOn(SamusAbility::Bombs) && (INV_CONTENT(ITEM_BOMB) == ITEM_BOMB)) ||
            SamusAbilities_IsOn(SamusAbility::PowerBomb));
}

// The Light Beam fires only charged, so its core sits dim, brightens as it charges and flashes white when it's ready.
[[nodiscard]] static Color_RGBA8 BeamOnBColor(PlayState* play) {
    static constexpr f32 LIGHT_IDLE_SHADE = 0.3f;
    const SamusBeamKind beam = SamusAbilities_GetBeam();
    const Color_RGBA8 color = SamusPauseUi_BeamColor(beam);
    if (beam != SamusBeamKind::Light) {
        return color;
    }
    const f32 progress = ArmCannon_GetChargeProgress();
    if (progress >= 1.0f) {
        const f32 flash = 0.5f + 0.5f * sinf(play->gameplayFrames * 1.2f);
        auto whiten = [flash](u8 c) { return static_cast<u8>(c + (255 - c) * flash); };
        return { whiten(color.r), whiten(color.g), whiten(color.b), color.a };
    }
    const f32 shade = LIGHT_IDLE_SHADE + (1.0f - LIGHT_IDLE_SHADE) * progress;
    return { static_cast<u8>(color.r * shade), static_cast<u8>(color.g * shade), static_cast<u8>(color.b * shade),
             color.a };
}

// The sword is the arm cannon, so B shows the selected beam: its core in the beam's color inside the ring.
static void DrawBeamOnB(PlayState* play, bool* should) {
    const char* ring = SamusItems_Icon(SamusIcon::BeamRing);
    const char* core = SamusItems_Icon(SamusIcon::BeamCore);
    if (!IsSamus(play) || !ArmCannon_IsCannonOnB() || !SamusAbilities_HasArmCannon() || (ring == nullptr) ||
        (core == nullptr)) {
        return;
    }

    const Color_RGBA8 color = BeamOnBColor(play);
    OPEN_DISPS(play->state.gfxCtx);
    gDPPipeSync(OVERLAY_DISP++);
    gDPSetPrimColor(OVERLAY_DISP++, 0, 0, color.r, color.g, color.b, play->interfaceCtx.bAlpha);
    Interface_DrawItemIconTexture(play, const_cast<char*>(core), 0);
    gDPPipeSync(OVERLAY_DISP++);
    gDPSetPrimColor(OVERLAY_DISP++, 0, 0, 255, 255, 255, play->interfaceCtx.bAlpha);
    Interface_DrawItemIconTexture(play, const_cast<char*>(ring), 0);
    CLOSE_DISPS(play->state.gfxCtx);
    *should = false;
}

static void DrawSamusBButtonItem(va_list args, bool* should) {
    PlayState* play = va_arg(args, PlayState*);

    if (!ShowsBombsOnB(play)) {
        DrawBeamOnB(play, should);
        return;
    }

    Interface_DrawItemIconTexture(play, const_cast<char*>(SamusItems_Icon(SamusIcon::Bomb)), 0);
    *should = false;
    if (!SamusAbilities_IsOn(SamusAbility::PowerBomb)) {
        return;
    }

    OPEN_DISPS(play->state.gfxCtx);
    gDPPipeSync(OVERLAY_DISP++);
    gDPSetPrimColor(OVERLAY_DISP++, 0, 0, 255, 255, 255, play->interfaceCtx.bAlpha);
    gDPSetCombineLERP(OVERLAY_DISP++, PRIMITIVE, ENVIRONMENT, TEXEL0, ENVIRONMENT, TEXEL0, 0, PRIMITIVE, 0, PRIMITIVE,
                      ENVIRONMENT, TEXEL0, ENVIRONMENT, TEXEL0, 0, PRIMITIVE, 0);
    CLOSE_DISPS(play->state.gfxCtx);
    sDrawingPowerBombCount = true;
    Interface_DrawAmmoCount(play, 0, play->interfaceCtx.bAlpha);
    sDrawingPowerBombCount = false;
}

static void ReplaceEquipAnimationIcon(va_list args, bool* should) {
    const s32 item = va_arg(args, s32);
    void** texture = va_arg(args, void**);
    const char* icon = SamusItems_ButtonIcon(item);

    if ((icon != nullptr) && IsSamus(gPlayState)) {
        *texture = const_cast<char*>(icon);
        *should = false;
    }
}

static void ShowMissileCount(va_list args, bool* should) {
    const s16* item = va_arg(args, s16*);

    if (sDrawingPowerBombCount || SamusItems_IsMissile(*item)) {
        *should = true;
    }
}

static void OverrideMissileCount(va_list args, bool* should) {
    const s16* item = va_arg(args, s16*);
    s16* ammo = va_arg(args, s16*);

    if (sAmmoCountOverride.has_value()) {
        *ammo = *sAmmoCountOverride;
        *should = false;
    } else if (sDrawingPowerBombCount) {
        *ammo = SamusPowerBombs_GetCount();
        *should = false;
    } else if (*item == SAMUS_ITEM_SUPER_MISSILE) {
        *ammo = SamusMissiles_GetSuperCount();
        *should = false;
    } else if (SamusItems_IsMissile(*item)) {
        *ammo = SamusMissiles_GetCount();
        *should = false;
    }
}

static void ColorFullMissileCount(va_list args, bool* should) {
    const s32 item = va_arg(args, s32);

    const bool full = (item == SAMUS_ITEM_SUPER_MISSILE) ? SamusMissiles_IsSuperFull() : SamusMissiles_IsFull();
    if (sDrawingPowerBombCount ? SamusPowerBombs_IsFull() : (SamusItems_IsMissile(item) && full)) {
        *should = true;
    }
}

static void RegisterSamusButtons() {
    RestoreCLeftButtonColor();

    COND_HOOK(OnPlayerUpdate, CVAR_PLAYABLE_SAMUS_VALUE, RemoveUnequippableItemsFromButtons);
    COND_VB_SHOULD(VB_EQUIP_ITEM_TO_C_BUTTON, CVAR_PLAYABLE_SAMUS_VALUE,
                   { BlockUnequippableItemEquips(args, should); });
    COND_VB_SHOULD(VB_DRAW_C_BUTTON_ITEM, CVAR_PLAYABLE_SAMUS_VALUE, { DrawSamusCButtonItem(args, should); });
    COND_VB_SHOULD(VB_DRAW_B_BUTTON_ITEM, CVAR_PLAYABLE_SAMUS_VALUE, { DrawSamusBButtonItem(args, should); });
    COND_VB_SHOULD(VB_DRAW_DPAD_BUTTON_ITEM, CVAR_PLAYABLE_SAMUS_VALUE, { DrawSamusDpadAbility(args, should); });
    COND_VB_SHOULD(VB_DRAW_EQUIP_ANIMATION_ITEM_ICON, CVAR_PLAYABLE_SAMUS_VALUE,
                   { ReplaceEquipAnimationIcon(args, should); });
    COND_VB_SHOULD(VB_DRAW_AMMO_COUNT, CVAR_PLAYABLE_SAMUS_VALUE, { ShowMissileCount(args, should); });
    COND_VB_SHOULD(VB_OVERRIDE_AMMO_COUNT, CVAR_PLAYABLE_SAMUS_VALUE, { OverrideMissileCount(args, should); });
    COND_VB_SHOULD(VB_COLOR_AMMO_GREEN, CVAR_PLAYABLE_SAMUS_VALUE, { ColorFullMissileCount(args, should); });
}

static RegisterShipInitFunc initFunc(RegisterSamusButtons, { CVAR_PLAYABLE_SAMUS_NAME });
