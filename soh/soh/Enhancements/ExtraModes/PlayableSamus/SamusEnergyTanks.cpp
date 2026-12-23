#include <array>
#include <span>
#include <cstring>
#include <string>
#include <string_view>

#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusReflection.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusItems.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusVanillaPlacements.h"
#include "soh/Enhancements/custom-message/CustomMessageManager.h"
#include "soh/Enhancements/custom-message/CustomMessageTypes.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ResourceManagerHelpers.h"
#include "soh/ShipInit.hpp"
#include "soh/frame_interpolation.h"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "variables.h"
extern PlayState* gPlayState;
void EnItem00_Draw(Actor* thisx, PlayState* play);
void ItemBHeart_Draw(Actor* thisx, PlayState* play);
Gfx* KaleidoScope_QuadTextureIA8(Gfx* gfx, void* texture, s16 width, s16 height, u16 point);
}

// Pieces of Heart are Energy Tank Parts and Heart Containers are Energy Tanks. The vanilla piece texts (four in a row,
// for the treasure chest game too) are picked by the pieces held before this one, as is the replacement.
static constexpr u16 TEXT_HEART_PIECE_WIN = 0x00FA;
static constexpr s32 PARTS_PER_TANK = 4;
// Sized like the get-item models; a part is the tank at half size with pink materials.
static constexpr f32 TANK_MODEL_SCALE = 0.5f;
static constexpr f32 PART_MODEL_SCALE = TANK_MODEL_SCALE * 0.5f;
// The scale En_Item00 draws get-item models at for 3D drops.
static constexpr f32 ITEM00_GET_ITEM_SCALE = 21.0f;
static constexpr const char* PART_NAME_TEX = "__OTR__textures/samus/gSamusEnergyTankPartNameTex";
static constexpr s16 QUEST_ICON_SIZE = 48;
static constexpr Color_RGB8 PART_FILL_COLOR = { 255, 80, 160 };
static constexpr u16 FIRST_CREDITS_TEXT = 0x0500;
static constexpr u16 LAST_CREDITS_TEXT = 0x05FF;
static constexpr char LINE_BREAK = '\x01';
static constexpr char COLOR_CODE = '\x05';

struct TermSwap {
    std::string_view from;
    std::string_view to;
};

// Every English message (NPCs, shops, randomizer hints) names Samus's pickups. Plurals come first.
static constexpr std::array<TermSwap, 7> TERM_SWAPS = { {
    { "Pieces of Heart", "Energy Tank Parts" },
    { "Piece of Heart", "Energy Tank Part" },
    { "Heart Containers", "Energy Tanks" },
    { "Heart Container", "Energy Tank" },
    { "a Recovery Heart", "Large Energy" },
    { "Recovery Hearts", "Large Energy" },
    { "Recovery Heart", "Large Energy" },
} };

// In the randomizer, items are named for the abilities Samus gets from them. The bigger bomb bags keep their names.
static constexpr std::array<TermSwap, 25> ITEM_SWAPS = { {
    { "Progressive Hookshot", "Progressive Grapple Beam" },
    { "Hookshot", "Grapple Beam" },
    { "Longshot", "Long Grapple Beam" },
    { "Megaton Hammer", "Super Missiles" },
    { "Biggest Bomb Bag", "Biggest Bomb Bag" },
    { "Big Bomb Bag", "Big Bomb Bag" },
    { "Bomb Bag", "Morph Ball Bombs" },
    { "Fairy Bow", "Missiles" },
    { "Fairy Slingshot", "Long Beam" },
    { "Goron Tunic", "Varia Suit" },
    { "Zora Tunic", "Gravity Suit" },
    { "Double Defense", "Screw Attack" },
    { "Golden Gauntlets", "Power Bombs" },
    { "Nayru's Love", "Speed Booster" },
    { "Hover Boots", "Space Jump" },
    { "Fire Arrows", "Fire Beam" },
    { "Fire Arrow", "Fire Beam" },
    { "Ice Arrows", "Ice Beam" },
    { "Ice Arrow", "Ice Beam" },
    { "Light Arrows", "Light Beam" },
    { "Light Arrow", "Light Beam" },
    { "Kokiri Sword", "Arm Cannon" },
    { "Mirror Shield", "Prism Lens" },
    { "Boomerang", "Plasma Lasso" },
    { "Lens of Truth", "Shadow Visor" },
} };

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

// Drawn at the current matrix, like a get-item model.
static void DrawTankModel(PlayState* play, bool part) {
    Gfx* dList =
        ResourceMgr_LoadGfxByName(part ? PLAYABLE_SAMUS_ENERGY_TANK_PART_DL_PATH : PLAYABLE_SAMUS_ENERGY_TANK_DL_PATH);
    if (dList == nullptr) {
        return;
    }
    const f32 scale = part ? PART_MODEL_SCALE : TANK_MODEL_SCALE;

    // The glass is translucent, so the model draws after every opaque draw, such as a shop's shelves.
    OPEN_DISPS(play->state.gfxCtx);
    Gfx_SetupDL_25Xlu(play->state.gfxCtx);
    Matrix_Push();
    Matrix_Scale(scale, scale, scale, MTXMODE_APPLY);
    gSPMatrix(POLY_XLU_DISP++, MATRIX_NEWMTX(play->state.gfxCtx), G_MTX_NOPUSH | G_MTX_LOAD | G_MTX_MODELVIEW);
    gSPDisplayList(POLY_XLU_DISP++, dList);
    Matrix_Pop();
    CLOSE_DISPS(play->state.gfxCtx);
}

[[nodiscard]] static bool IsTankModelInstalled() {
    return ResourceMgr_FileExists("__OTR__" PLAYABLE_SAMUS_ENERGY_TANK_DL_PATH) != 0;
}

static void DrawTankGetItemModel(va_list args, bool* should) {
    const s16 drawId = static_cast<s16>(va_arg(args, int32_t));
    if (((drawId != GID_HEART_CONTAINER) && (drawId != GID_HEART_PIECE)) || (gPlayState == nullptr) || !IsSamus() ||
        !IsTankModelInstalled()) {
        return;
    }
    DrawTankModel(gPlayState, drawId == GID_HEART_PIECE);
    *should = false;
}

static void DrawPlacedTank(Actor& actor, bool part, bool* result) {
    if (!IsSamus() || !IsTankModelInstalled()) {
        return;
    }
    OPEN_DISPS(gPlayState->state.gfxCtx);
    POLY_XLU_DISP = SamusReflection_Aim(gPlayState, POLY_XLU_DISP, actor.world.pos);
    CLOSE_DISPS(gPlayState->state.gfxCtx);
    DrawTankModel(gPlayState, part);
    *result = false;
}

static void DrawPlacedTankPart(void* actorPtr, bool* result) {
    Actor& actor = *static_cast<Actor*>(actorPtr);
    if ((actor.draw != EnItem00_Draw) ||
        ((actor.params != ITEM00_HEART_PIECE) && (actor.params != ITEM00_HEART_CONTAINER)) ||
        SamusVanillaPlacements_IsIceBeamPickup(actor)) {
        return;
    }
    Matrix_Scale(ITEM00_GET_ITEM_SCALE, ITEM00_GET_ITEM_SCALE, ITEM00_GET_ITEM_SCALE, MTXMODE_APPLY);
    DrawPlacedTank(actor, actor.params == ITEM00_HEART_PIECE, result);
}

static void DrawBossTank(void* actorPtr, bool* result) {
    Actor& actor = *static_cast<Actor*>(actorPtr);
    if (actor.draw == ItemBHeart_Draw) {
        DrawPlacedTank(actor, false, result);
    }
}

// A space in a term also matches a line break. A term can't start mid-word; color codes before it are uppercase.
[[nodiscard]] static bool MatchesTerm(std::string_view text, size_t pos, std::string_view term, bool* brokeLine) {
    if ((text.size() - pos < term.size()) || ((pos > 0) && (text[pos - 1] >= 'a') && (text[pos - 1] <= 'z'))) {
        return false;
    }
    *brokeLine = false;
    for (size_t i = 0; i < term.size(); i++) {
        const char c = text[pos + i];
        if ((term[i] == ' ') && (c == LINE_BREAK)) {
            *brokeLine = true;
        } else if (c != term[i]) {
            return false;
        }
    }
    return true;
}

[[nodiscard]] static bool IsSeparator(char c) {
    return (c == ' ') || (c == LINE_BREAK);
}

[[nodiscard]] static bool IsLetter(char c) {
    return ((c >= 'a') && (c <= 'z')) || ((c >= 'A') && (c <= 'Z'));
}

// "a" before a name now starting with a vowel becomes "an", also across a color code.
static void FixArticle(std::string& text) {
    size_t end = text.size();
    if ((end >= 2) && (text[end - 2] == COLOR_CODE)) {
        end -= 2;
    }
    if ((end < 2) || !IsSeparator(text[end - 1]) || ((text[end - 2] != 'a') && (text[end - 2] != 'A'))) {
        return;
    }
    const size_t article = end - 2;
    if ((article > 0) && IsLetter(text[article - 1])) {
        return;
    }
    text.insert(end - 1, 1, 'n');
}

[[nodiscard]] static bool StartsWithVowel(std::string_view term) {
    return std::string_view("AEIOU").find(term.front()) != std::string_view::npos;
}

// Tries each swap at this spot, in order. A term split over two lines keeps one line break, in place of the
// replacement's last space.
[[nodiscard]] static bool SwapTermAt(std::string_view text, size_t* pos, std::span<const TermSwap> swaps,
                                     std::string* result) {
    for (const TermSwap& swap : swaps) {
        bool brokeLine;
        if (!MatchesTerm(text, *pos, swap.from, &brokeLine)) {
            continue;
        }
        std::string to(swap.to);
        const size_t lastSpace = to.rfind(' ');
        if (brokeLine && (lastSpace != std::string::npos)) {
            to[lastSpace] = LINE_BREAK;
        }
        if (StartsWithVowel(to) && !StartsWithVowel(swap.from)) {
            FixArticle(*result);
        }
        *result += to;
        *pos += swap.from.size();
        return true;
    }
    return false;
}

[[nodiscard]] static std::string ReplaceTerms(std::string_view text, bool renameItems) {
    std::string result;
    result.reserve(text.size());
    size_t pos = 0;
    while (pos < text.size()) {
        if (!SwapTermAt(text, &pos, TERM_SWAPS, &result) &&
            !(renameItems && SwapTermAt(text, &pos, ITEM_SWAPS, &result))) {
            result += text[pos++];
        }
    }
    return result;
}

static void RenameHeartTerms(uint16_t textId) {
    if ((gSaveContext.language != LANGUAGE_ENG) || ((textId >= FIRST_CREDITS_TEXT) && (textId <= LAST_CREDITS_TEXT)) ||
        !IsSamus()) {
        return;
    }
    MessageContext& msgCtx = gPlayState->msgCtx;
    const std::string_view text(msgCtx.font.msgBuf, msgCtx.font.msgLength);
    const std::string renamed = ReplaceTerms(text, IS_RANDO);
    if ((renamed == text) || (renamed.size() > sizeof(msgCtx.font.msgBuf))) {
        return;
    }
    memcpy(msgCtx.font.msgBuf, renamed.data(), renamed.size());
    msgCtx.font.msgLength = static_cast<u32>(renamed.size());
    msgCtx.msgLength = static_cast<s32>(renamed.size());
}

// Notifications, like the randomizer's quick item pickup, name the item too.
static void RenameNotificationHeartTerms(std::string* message, std::string* suffix) {
    if ((gPlayState == nullptr) || (gSaveContext.language != LANGUAGE_ENG) || !IsSamus()) {
        return;
    }
    *message = ReplaceTerms(*message, IS_RANDO);
    *suffix = ReplaceTerms(*suffix, IS_RANDO);
}

// The Quest page names the heart pieces with the heart container item.
static void NameQuestTankParts(va_list args, bool* should) {
    const s32 namedItem = va_arg(args, s32);
    if ((namedItem != ITEM_HEART_CONTAINER) || (gSaveContext.language != LANGUAGE_ENG) || !IsSamus() ||
        !ResourceMgr_FileExists(PART_NAME_TEX)) {
        return;
    }
    memcpy(gPlayState->pauseCtx.nameSegment, PART_NAME_TEX, strlen(PART_NAME_TEX) + 1);
    *should = true;
}

// The Quest page's heart pieces: the tank outline, filled from the bottom in pink a quarter per part held.
static void DrawQuestTankParts(va_list args, bool* should) {
    Gfx** gfx = va_arg(args, Gfx**);
    if (!IsSamus() || !SamusItems_IsIconInstalled(SamusIcon::EnergyTankQuest)) {
        return;
    }
    static constexpr std::array<SamusIcon, PARTS_PER_TANK - 1> FILLS = { SamusIcon::EnergyTankQuestFill1,
                                                                         SamusIcon::EnergyTankQuestFill2,
                                                                         SamusIcon::EnergyTankQuestFill3 };
    const s32 parts = PartsHeld();
    const u8 alpha = static_cast<u8>(gPlayState->pauseCtx.alpha);
    if ((parts > 0) && (parts < PARTS_PER_TANK)) {
        gDPPipeSync((*gfx)++);
        gDPSetPrimColor((*gfx)++, 0, 0, PART_FILL_COLOR.r, PART_FILL_COLOR.g, PART_FILL_COLOR.b, alpha);
        *gfx = KaleidoScope_QuadTextureIA8(*gfx, const_cast<char*>(SamusItems_Icon(FILLS[parts - 1])), QUEST_ICON_SIZE,
                                           QUEST_ICON_SIZE, 0);
        gDPPipeSync((*gfx)++);
        gDPSetPrimColor((*gfx)++, 0, 0, 255, 255, 255, alpha);
    }
    *gfx = KaleidoScope_QuadTextureIA8(*gfx, const_cast<char*>(SamusItems_Icon(SamusIcon::EnergyTankQuest)),
                                       QUEST_ICON_SIZE, QUEST_ICON_SIZE, 0);
    *should = false;
}

static void RegisterSamusEnergyTanks() {
    const bool samus = CVAR_PLAYABLE_SAMUS_VALUE;
    const bool vanillaSave = samus && !IS_RANDO;

    COND_ID_HOOK(OnOpenText, TEXT_HEART_PIECE, CVAR_PLAYABLE_SAMUS_VALUE, ReplaceTankPartText);
    COND_ID_HOOK(OnOpenText, TEXT_HEART_PIECE + 1, CVAR_PLAYABLE_SAMUS_VALUE, ReplaceTankPartText);
    COND_ID_HOOK(OnOpenText, TEXT_HEART_PIECE + 2, CVAR_PLAYABLE_SAMUS_VALUE, ReplaceTankPartText);
    COND_ID_HOOK(OnOpenText, TEXT_HEART_PIECE + 3, CVAR_PLAYABLE_SAMUS_VALUE, ReplaceTankPartText);
    COND_ID_HOOK(OnOpenText, TEXT_HEART_PIECE_WIN, CVAR_PLAYABLE_SAMUS_VALUE, ReplaceTankPartText);
    COND_ID_HOOK(OnOpenText, TEXT_HEART_PIECE_WIN + 1, CVAR_PLAYABLE_SAMUS_VALUE, ReplaceTankPartText);
    COND_ID_HOOK(OnOpenText, TEXT_HEART_PIECE_WIN + 2, CVAR_PLAYABLE_SAMUS_VALUE, ReplaceTankPartText);
    COND_ID_HOOK(OnOpenText, TEXT_HEART_PIECE_WIN + 3, CVAR_PLAYABLE_SAMUS_VALUE, ReplaceTankPartText);
    COND_ID_HOOK(OnOpenText, TEXT_HEART_CONTAINER, CVAR_PLAYABLE_SAMUS_VALUE, ReplaceTankText);
    COND_VB_SHOULD(VB_DRAW_GET_ITEM_MODEL, samus, { DrawTankGetItemModel(args, should); });
    COND_HOOK(OnTextLoaded, samus, RenameHeartTerms);
    COND_HOOK(OnNotificationEmit, samus, RenameNotificationHeartTerms);
    COND_VB_SHOULD(VB_DRAW_CUSTOM_ITEM_NAME, samus, { NameQuestTankParts(args, should); });
    COND_VB_SHOULD(VB_KALEIDO_DRAW_HEART_PIECES, samus, { DrawQuestTankParts(args, should); });
    // Randomized pieces and containers draw their own item, so only vanilla saves swap the placed models.
    COND_ID_HOOK(ShouldActorDraw, ACTOR_EN_ITEM00, vanillaSave, DrawPlacedTankPart);
    COND_ID_HOOK(ShouldActorDraw, ACTOR_ITEM_B_HEART, vanillaSave, DrawBossTank);
}

static RegisterShipInitFunc initFunc(RegisterSamusEnergyTanks, { CVAR_PLAYABLE_SAMUS_NAME, "IS_RANDO" });
