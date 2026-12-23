#include <algorithm>
#include <array>
#include <cmath>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include <libultraship/bridge/consolevariablebridge.h>
#include <libultraship/bridge/resourcebridge.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusAbilities.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ResourceManagerHelpers.h"
#include "soh/ShipInit.hpp"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
extern PlayState* gPlayState;
}

namespace {

enum class StripeColor : uint8_t {
    Yellow,
    Red,
    Blue,
    White,
    Green,
    Count,
    Unchanged = Count,
};

// The glowing material's texture reference inside its display list, before any recolor.
struct StripeMaterial {
    size_t index = 0;
    Gfx original = {};
    std::string texture;
};

} // namespace

// The cannon's glowing stripes are the material whose name ends this way, drawn on the forearm in every suit.
static constexpr std::string_view STRIPE_MATERIAL_SUFFIX = "_beam_layerOpaque";
static constexpr const char* PATCH_NAME = "SamusCannonStripes";
// The stripes' flare runs from red to orange-yellow; recolored, it keeps half that spread around the new hue.
static constexpr f32 SOURCE_HUE_CENTER = 24.0f;
static constexpr f32 HUE_SPREAD = 0.5f;
static constexpr std::array<f32, static_cast<size_t>(StripeColor::Count)> TARGET_HUES = { 55.0f, 0.0f, 215.0f, 0.0f,
                                                                                          120.0f };
static constexpr u8 OPCODE_SHIFT = 24;
static constexpr uintptr_t OPCODE_MASK = 0xFF;
static constexpr uintptr_t PARAMS_MASK = 0x00FFFFFF;
static constexpr u32 FMT_SHIFT = 21;
static constexpr u32 SIZ_SHIFT = 19;
static constexpr u32 FMT_MASK = 7;
static constexpr u32 SIZ_MASK = 3;
static constexpr f32 CHANNEL_MAX = 31.0f;

static std::unordered_map<std::string, StripeMaterial> sMaterials;
static std::unordered_map<std::string, std::array<std::vector<u16>, static_cast<size_t>(StripeColor::Count)>> sRecolors;

[[nodiscard]] static u8 Opcode(const Gfx& gfx) {
    return static_cast<u8>((gfx.words.w0 >> OPCODE_SHIFT) & OPCODE_MASK);
}

// Fire, Ice and Light color the stripes by element; the Power Beam by the sword power Samus has absorbed, its full
// power keeping the model's own color.
[[nodiscard]] static StripeColor ChooseColor() {
    switch (SamusAbilities_GetBeam()) {
        case SamusBeamKind::Fire:
            return StripeColor::Red;
        case SamusBeamKind::Ice:
            return StripeColor::Blue;
        case SamusBeamKind::Light:
            return StripeColor::White;
        case SamusBeamKind::Power:
            break;
    }
    switch (SamusAbilities_GetSwordPower()) {
        case SamusSwordPower::None:
            return StripeColor::Yellow;
        case SamusSwordPower::BigSword:
            return StripeColor::Green;
        case SamusSwordPower::MasterSword:
            break;
    }
    return StripeColor::Unchanged;
}

[[nodiscard]] static u16 Recolor(u16 texel, StripeColor color) {
    const f32 r = ((texel >> 11) & 0x1F) / CHANNEL_MAX;
    const f32 g = ((texel >> 6) & 0x1F) / CHANNEL_MAX;
    const f32 b = ((texel >> 1) & 0x1F) / CHANNEL_MAX;
    const f32 value = std::max({ r, g, b });
    const f32 range = value - std::min({ r, g, b });
    f32 saturation = (value > 0.0f) ? range / value : 0.0f;
    f32 hue = 0.0f;
    if (range > 0.0f) {
        if (value == r) {
            hue = 60.0f * std::fmod((g - b) / range, 6.0f);
        } else if (value == g) {
            hue = 60.0f * ((b - r) / range + 2.0f);
        } else {
            hue = 60.0f * ((r - g) / range + 4.0f);
        }
    }
    if (color == StripeColor::White) {
        saturation = 0.0f;
    }
    hue = TARGET_HUES[static_cast<size_t>(color)] + (hue - SOURCE_HUE_CENTER) * HUE_SPREAD;
    hue = std::fmod(std::fmod(hue, 360.0f) + 360.0f, 360.0f);

    const f32 chroma = value * saturation;
    const f32 x = chroma * (1.0f - std::fabs(std::fmod(hue / 60.0f, 2.0f) - 1.0f));
    const f32 m = value - chroma;
    std::array<f32, 3> rgb;
    switch (static_cast<s32>(hue / 60.0f)) {
        case 0:
            rgb = { chroma, x, 0.0f };
            break;
        case 1:
            rgb = { x, chroma, 0.0f };
            break;
        case 2:
            rgb = { 0.0f, chroma, x };
            break;
        case 3:
            rgb = { 0.0f, x, chroma };
            break;
        case 4:
            rgb = { x, 0.0f, chroma };
            break;
        default:
            rgb = { chroma, 0.0f, x };
            break;
    }
    const auto channel = [m](f32 c) { return static_cast<u16>(std::lround((c + m) * CHANNEL_MAX)); };
    return static_cast<u16>((channel(rgb[0]) << 11) | (channel(rgb[1]) << 6) | (channel(rgb[2]) << 1) | (texel & 1));
}

// The recolored copies of a texture, made once and kept, so the renderer's cache of each stays valid.
[[nodiscard]] static const u16* RecoloredTexture(const std::string& texture, StripeColor color) {
    auto [it, made] = sRecolors.try_emplace(texture);
    if (made) {
        const u8* data = reinterpret_cast<const u8*>(ResourceMgr_LoadTexOrDListByName(texture.c_str()));
        const size_t bytes = ResourceGetTexSizeByName(texture.c_str());
        const size_t count = ((data != nullptr) && (bytes != static_cast<size_t>(-1))) ? bytes / sizeof(u16) : 0;
        for (size_t kind = 0; kind < it->second.size(); kind++) {
            std::vector<u16>& copy = it->second[kind];
            copy.resize(count);
            for (size_t i = 0; i < count; i++) {
                const u16 texel = static_cast<u16>((data[i * 2] << 8) | data[i * 2 + 1]);
                const u16 recolored = Recolor(texel, static_cast<StripeColor>(kind));
                // Stored in the N64's byte order, as the texture was.
                reinterpret_cast<u8*>(copy.data())[i * 2] = static_cast<u8>(recolored >> 8);
                reinterpret_cast<u8*>(copy.data())[i * 2 + 1] = static_cast<u8>(recolored & 0xFF);
            }
        }
    }
    const std::vector<u16>& copy = it->second[static_cast<size_t>(color)];
    return copy.empty() ? nullptr : copy.data();
}

// Finds the texture reference in the stripe material, read once while it's still the model's own.
[[nodiscard]] static const StripeMaterial* FindMaterial(const std::string& path) {
    if (auto it = sMaterials.find(path); it != sMaterials.end()) {
        return &it->second;
    }
    const Gfx* dl = ResourceMgr_LoadGfxByName(path.c_str());
    for (size_t i = 0; (dl != nullptr) && (Opcode(dl[i]) != G_ENDDL); i++) {
        if (Opcode(dl[i]) != G_SETTIMG_OTR_FILEPATH) {
            continue;
        }
        const u32 fmt = (dl[i].words.w0 >> FMT_SHIFT) & FMT_MASK;
        const u32 siz = (dl[i].words.w0 >> SIZ_SHIFT) & SIZ_MASK;
        if ((fmt != G_IM_FMT_RGBA) || (siz != G_IM_SIZ_16b)) {
            return nullptr;
        }
        return &(sMaterials[path] = { i, dl[i], reinterpret_cast<const char*>(dl[i].words.w1) });
    }
    return nullptr;
}

static void ColorMaterial(const std::string& path, StripeColor color) {
    if (color == StripeColor::Unchanged) {
        ResourceMgr_UnpatchGfxByName(path.c_str(), PATCH_NAME);
        return;
    }
    const StripeMaterial* material = FindMaterial(path);
    if (material == nullptr) {
        return;
    }
    const u16* texture = RecoloredTexture(material->texture, color);
    if (texture == nullptr) {
        return;
    }
    Gfx patch;
    patch.words.w0 = (material->original.words.w0 & PARAMS_MASK) | (static_cast<uintptr_t>(G_SETTIMG) << OPCODE_SHIFT);
    patch.words.w1 = reinterpret_cast<uintptr_t>(texture);
    ResourceMgr_PatchCustomGfxByName(path.c_str(), PATCH_NAME, static_cast<int>(material->index), patch);
}

static void ColorStripes(const SkelAnime& skelAnime, StripeColor color) {
    if (!PlayableSamus_UsesSamusSkeleton(skelAnime)) {
        return;
    }
    const LodLimb* limb = static_cast<LodLimb*>(skelAnime.skeleton[PLAYER_LIMB_R_FOREARM - 1]);
    if (limb->dLists[0] == nullptr) {
        return;
    }
    const Gfx* forearm = ResourceMgr_LoadGfxByName(reinterpret_cast<const char*>(limb->dLists[0]));
    for (size_t i = 0; (forearm != nullptr) && (Opcode(forearm[i]) != G_ENDDL); i++) {
        if (Opcode(forearm[i]) != G_DL_OTR_FILEPATH) {
            continue;
        }
        const std::string_view material = reinterpret_cast<const char*>(forearm[i].words.w1);
        if (material.ends_with(STRIPE_MATERIAL_SUFFIX)) {
            ColorMaterial(std::string(material), color);
        }
    }
}

static void ColorCannonStripes() {
    const StripeColor color = ChooseColor();
    ColorStripes(GET_PLAYER(gPlayState)->skelAnime, color);
    if (gPlayState->pauseCtx.state != 0) {
        ColorStripes(gPlayState->pauseCtx.playerSkelAnime, color);
    }
}

static void RestoreStripes() {
    for (const auto& [path, material] : sMaterials) {
        ResourceMgr_UnpatchGfxByName(path.c_str(), PATCH_NAME);
    }
}

static void RegisterSamusCannonStripes() {
    if (!CVAR_PLAYABLE_SAMUS_VALUE) {
        RestoreStripes();
    }
    COND_HOOK(OnPlayDrawBegin, CVAR_PLAYABLE_SAMUS_VALUE, ColorCannonStripes);
}

static RegisterShipInitFunc initFunc(RegisterSamusCannonStripes, { CVAR_PLAYABLE_SAMUS_NAME });
