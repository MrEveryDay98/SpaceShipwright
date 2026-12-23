#include <array>

#include <libultraship/bridge/consolevariablebridge.h>
#include <ship/Context.h>
#include <ship/resource/ResourceManager.h>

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

struct HudTextureSwap {
    const char* vanilla;
    const char* samus;
};

// Each replacement has the vanilla texture's format and size, so the HUD keeps its own colors and layout. The
// renderer looks textures up by path on every load and caches them by their data, so a swap shows up straight away.
static constexpr std::array<HudTextureSwap, 8> HUD_TEXTURES = { {
    { "textures/parameter_static/gButtonBackgroundTex", "textures/samus/gSamusHudButtonTex" },
    { "textures/parameter_static/gEmptyCLeftArrowTex", "textures/samus/gSamusHudCLeftTex" },
    { "textures/parameter_static/gEmptyCDownArrowTex", "textures/samus/gSamusHudCDownTex" },
    { "textures/parameter_static/gEmptyCRightArrowTex", "textures/samus/gSamusHudCRightTex" },
    { "textures/parameter_static/gRupeeCounterIconTex", "textures/samus/gSamusHudRupeeTex" },
    { "textures/parameter_static/gDPad", "textures/samus/gSamusHudDpadTex" },
    { "textures/icon_item_static/gItemIconLensOfTruthTex", "textures/samus/gSamusShadowVisorIconTex" },
    { "textures/icon_item_static/gItemIconBoomerangTex", "textures/samus/gSamusLassoIconTex" },
} };

static bool sSwapped = false;

static void SetSamusHudTextures(bool samus) {
    if (samus == sSwapped) {
        return;
    }
    const auto resourceManager = Ship::Context::GetRawInstance()->GetResourceManager();
    for (const HudTextureSwap& swap : HUD_TEXTURES) {
        const auto texture = samus ? resourceManager->LoadResource(swap.samus) : nullptr;
        if (texture != nullptr) {
            resourceManager->CacheExternalResource(swap.vanilla, texture);
        } else {
            resourceManager->UnloadResource(swap.vanilla);
        }
    }
    sSwapped = samus;
}

static void RegisterSamusHudTextures() {
    const bool samus = CVAR_PLAYABLE_SAMUS_VALUE;
    if (!samus) {
        SetSamusHudTextures(false);
    }
    COND_HOOK(OnInterfaceUpdate, samus, [] {
        SetSamusHudTextures((gPlayState != nullptr) &&
                            PlayableSamus_UsesSamusSkeleton(GET_PLAYER(gPlayState)->skelAnime));
    });
    COND_HOOK(OnExitGame, samus, [](int32_t) { SetSamusHudTextures(false); });
}

static RegisterShipInitFunc initFunc(RegisterSamusHudTextures, { CVAR_PLAYABLE_SAMUS_NAME });
