#include <cstdint>

#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusAudio.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusIvan.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ShipInit.hpp"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
extern PlayState* gPlayState;
}

static u32 sLastHealFrame = UINT32_MAX;

[[nodiscard]] static bool IsSfxInRange(u16 sfxId, u16 first, u16 last) {
    return (sfxId >= first) && (sfxId <= last);
}

[[nodiscard]] static bool IsDamageVoice(u16 sfxId) {
    switch (sfxId) {
        case NA_SE_VO_LI_DAMAGE_S:
        case NA_SE_VO_LI_FREEZE:
        case NA_SE_VO_LI_LAND_DAMAGE_S:
        case NA_SE_VO_LI_DEMO_DAMAGE:
        case NA_SE_VO_LI_ELECTRIC_SHOCK_LV:
            return true;
        default:
            return false;
    }
}

// Each returns whether the vanilla sound should still play.
[[nodiscard]] static bool ReplacePlayerSfx(u16 sfxId) {
    if (IsSfxInRange(sfxId, NA_SE_VO_LI_SWORD_N, NA_SE_VO_LI_ELECTRIC_SHOCK_LV)) {
        if (IsDamageVoice(sfxId)) {
            SamusAudio_PlayUnlessPlaying(SamusSfx::Damage);
        }
        return false;
    }

    if (IsSfxInRange(sfxId, NA_SE_PL_JUMP, NA_SE_PL_JUMP_ICE)) {
        return !SamusAudio_Play(SamusSfx::Jump);
    }

    if (IsSfxInRange(sfxId, NA_SE_PL_LAND, NA_SE_PL_LAND_ICE) || (sfxId == NA_SE_PL_LAND_METAL)) {
        return !SamusAudio_Play(SamusSfx::Land);
    }

    switch (sfxId) {
        case NA_SE_IT_HOOKSHOT_CHAIN:
            return !SamusAudio_SustainLoop(SamusLoop::Grapple, SamusSfx::GrappleLoop, SamusSfx::GrappleLoop);
        case NA_SE_IT_HOOKSHOT_READY:
        case NA_SE_IT_HOOKSHOT_RECEIVE:
            return false;
        default:
            return true;
    }
}

[[nodiscard]] static bool ReplaceSystemSfx(u16 sfxId) {
    if (IsSfxInRange(sfxId, NA_SE_VO_LI_SWORD_N, NA_SE_VO_LI_ELECTRIC_SHOCK_LV)) {
        return false;
    }

    switch (sfxId) {
        case NA_SE_SY_HITPOINT_ALARM:
            return !SamusAudio_PlayUnlessPlaying(SamusSfx::LowHealth);
        case NA_SE_SY_HP_RECOVER:
            if (!SamusAudio_PlayUnlessPlaying(SamusSfx::PickupHeal)) {
                return true;
            }
            sLastHealFrame = gPlayState->gameplayFrames;
            return false;
        case NA_SE_SY_GET_ITEM:
            // A recovery heart plays both sounds in the same frame; the heal sound covers it.
            if (sLastHealFrame == gPlayState->gameplayFrames) {
                return false;
            }
            return !SamusAudio_Play(SamusSfx::PickupAmmo);
        case NA_SE_SY_WIN_OPEN:
        case NA_SE_SY_WIN_CLOSE:
            return !SamusAudio_Play(SamusSfx::MenuSelect);
        default:
            return true;
    }
}

static void ReplaceVanillaSfx(va_list args, bool* should) {
    const u16 sfxId = static_cast<u16>(va_arg(args, s32)) | SFX_FLAG;
    const Vec3f* pos = va_arg(args, Vec3f*);

    if (gPlayState == nullptr) {
        return;
    }

    if (const std::optional<bool> ivan = SamusIvan_ReplaceSfx(sfxId, pos)) {
        *should = *ivan;
        return;
    }

    const Player* player = GET_PLAYER(gPlayState);
    if ((player == nullptr) || !PlayableSamus_UsesSamusSkeleton(player->skelAnime)) {
        return;
    }

    *should = (pos == &player->actor.projectedPos) ? ReplacePlayerSfx(sfxId) : ReplaceSystemSfx(sfxId);
}

static void StopLowHealthWhenRecovered() {
    if (!HealthMeter_IsCritical()) {
        SamusAudio_Stop(SamusSfx::LowHealth);
    }
}

static void RegisterSamusSounds() {
    COND_VB_SHOULD(VB_PLAY_SFX, CVAR_PLAYABLE_SAMUS_VALUE, { ReplaceVanillaSfx(args, should); });
    COND_HOOK(OnPlayerUpdate, CVAR_PLAYABLE_SAMUS_VALUE, StopLowHealthWhenRecovered);
}

static RegisterShipInitFunc initFunc(RegisterSamusSounds, { CVAR_PLAYABLE_SAMUS_NAME });
