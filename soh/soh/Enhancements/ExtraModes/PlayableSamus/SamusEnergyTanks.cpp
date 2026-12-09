#include <string>

#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/custom-message/CustomMessageManager.h"
#include "soh/Enhancements/custom-message/CustomMessageTypes.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ShipInit.hpp"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "variables.h"
extern PlayState* gPlayState;
}

// Pieces of Heart are Energy Tank Parts and Heart Containers are Energy Tanks. The vanilla piece texts (four in a row,
// for the treasure chest game too) are picked by the pieces held before this one, as is the replacement.
static constexpr u16 TEXT_HEART_PIECE_WIN = 0x00FA;
static constexpr s32 PARTS_PER_TANK = 4;

[[nodiscard]] static bool IsSamus() {
    return PlayableSamus_UsesSamusSkeleton(GET_PLAYER(gPlayState)->skelAnime);
}

[[nodiscard]] static s32 PartsHeld() {
    return static_cast<s32>((gSaveContext.inventory.questItems & 0xF0000000) >> 0x1C);
}

static void ReplaceTankPartText(uint16_t* textId, bool* loadFromMessageTable) {
    if (!IsSamus()) {
        return;
    }
    const bool won = *textId >= TEXT_HEART_PIECE_WIN;
    const s32 remaining = PARTS_PER_TANK - 1 - PartsHeld();
    std::string text = won ? "You won an %rEnergy Tank Part%w!&" : "You got an %rEnergy Tank Part%w!&";
    if (remaining <= 0) {
        text += "That makes four: Samus's suit assembled a new %rEnergy Tank%w!";
    } else {
        text += "Collect %r" + std::to_string(remaining) + "%w more to assemble an %rEnergy Tank%w.";
    }
    CustomMessage msg(text, TEXTBOX_TYPE_BLUE);
    msg.AutoFormat(ITEM_HEART_PIECE);
    msg.LoadIntoFont();
    *loadFromMessageTable = false;
}

static void ReplaceTankText([[maybe_unused]] uint16_t* textId, bool* loadFromMessageTable) {
    if (!IsSamus()) {
        return;
    }
    CustomMessage msg("You got an %rEnergy Tank%w!&Samus's maximum energy rose by one tank.");
    msg.AutoFormat(ITEM_HEART_CONTAINER);
    msg.LoadIntoFont();
    *loadFromMessageTable = false;
}

static void RegisterSamusEnergyTanks() {
    COND_ID_HOOK(OnOpenText, TEXT_HEART_PIECE, CVAR_PLAYABLE_SAMUS_VALUE, ReplaceTankPartText);
    COND_ID_HOOK(OnOpenText, TEXT_HEART_PIECE + 1, CVAR_PLAYABLE_SAMUS_VALUE, ReplaceTankPartText);
    COND_ID_HOOK(OnOpenText, TEXT_HEART_PIECE + 2, CVAR_PLAYABLE_SAMUS_VALUE, ReplaceTankPartText);
    COND_ID_HOOK(OnOpenText, TEXT_HEART_PIECE + 3, CVAR_PLAYABLE_SAMUS_VALUE, ReplaceTankPartText);
    COND_ID_HOOK(OnOpenText, TEXT_HEART_PIECE_WIN, CVAR_PLAYABLE_SAMUS_VALUE, ReplaceTankPartText);
    COND_ID_HOOK(OnOpenText, TEXT_HEART_PIECE_WIN + 1, CVAR_PLAYABLE_SAMUS_VALUE, ReplaceTankPartText);
    COND_ID_HOOK(OnOpenText, TEXT_HEART_PIECE_WIN + 2, CVAR_PLAYABLE_SAMUS_VALUE, ReplaceTankPartText);
    COND_ID_HOOK(OnOpenText, TEXT_HEART_PIECE_WIN + 3, CVAR_PLAYABLE_SAMUS_VALUE, ReplaceTankPartText);
    COND_ID_HOOK(OnOpenText, TEXT_HEART_CONTAINER, CVAR_PLAYABLE_SAMUS_VALUE, ReplaceTankText);
}

static RegisterShipInitFunc initFunc(RegisterSamusEnergyTanks, { CVAR_PLAYABLE_SAMUS_NAME });
