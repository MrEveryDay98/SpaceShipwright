#include <optional>

#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/ActorDB.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/custom-message/CustomMessageManager.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ShipInit.hpp"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "variables.h"
extern PlayState* gPlayState;
}

// Items Samus absorbs into her suit get their own pickup text and a flash of light around her.
static constexpr s16 FLASH_FRAMES = 30;
static constexpr s16 FLASH_LIGHT_RADIUS = 220;
static constexpr f32 SPARKLE_SPREAD = 30.0f;

typedef struct SamusAbsorbFlash {
    Actor actor;
    LightNode* lightNode;
    LightInfo lightInfo;
    s16 timer;
} SamusAbsorbFlash;

[[nodiscard]] static const char* AbsorbText(s32 item) {
    switch (item) {
        case ITEM_HOOKSHOT:
            return "Samus absorbed the %rHookshot%w!&The %gGrapple Beam%w is ready to&equip from the Items page.";
        case ITEM_LONGSHOT:
            return "Samus absorbed the %rLongshot%w!&The %gGrapple Beam%w now reaches&twice as far.";
        case ITEM_HAMMER:
            return "Samus absorbed the %rMegaton Hammer%w!&%gSuper Missiles%w acquired! Each&one uses 5 missiles.";
        case ITEM_BOMB_BAG_20:
            return "Samus absorbed the %rBomb Bag%w!&%gMorph Ball Bombs%w acquired!&Press B while rolling.";
        case ITEM_BOW:
            return "Samus absorbed the %rFairy Bow%w!&Its power flows into her&%gArm Cannon%w.";
        case ITEM_ARROW_ICE:
            return "Samus absorbed the %rIce Arrows%w!&The %cIce Beam%w is ready. Press %rA%w&on them in the Items "
                   "page.";
        default:
            return nullptr;
    }
}

[[nodiscard]] static bool IsSamus() {
    return PlayableSamus_UsesSamusSkeleton(GET_PLAYER(gPlayState)->skelAnime);
}

static void ReplaceGetItemText(uint16_t* textId, bool* loadFromMessageTable) {
    const GetItemEntry& entry = GET_PLAYER(gPlayState)->getItemEntry;
    const char* text = AbsorbText(entry.itemId);

    if ((text == nullptr) || (entry.modIndex != MOD_NONE) || (*textId != entry.textId) || !IsSamus()) {
        return;
    }

    CustomMessage msg(text);
    msg.AutoFormat(static_cast<ItemID>(entry.itemId));
    msg.LoadIntoFont();
    *loadFromMessageTable = false;
}

static void SamusAbsorbFlash_Init(Actor* thisx, PlayState* play) {
    SamusAbsorbFlash& flash = *reinterpret_cast<SamusAbsorbFlash*>(thisx);

    flash.actor.room = -1;
    flash.timer = FLASH_FRAMES;
    Lights_PointGlowSetInfo(&flash.lightInfo, 0, 0, 0, 0, 0, 0, 0);
    flash.lightNode = LightContext_InsertLight(play, &play->lightCtx, &flash.lightInfo);
}

static void SamusAbsorbFlash_Destroy(Actor* thisx, PlayState* play) {
    SamusAbsorbFlash& flash = *reinterpret_cast<SamusAbsorbFlash*>(thisx);

    LightContext_RemoveLight(play, &play->lightCtx, flash.lightNode);
}

static void SamusAbsorbFlash_Update(Actor* thisx, PlayState* play) {
    SamusAbsorbFlash& flash = *reinterpret_cast<SamusAbsorbFlash*>(thisx);
    const Player& player = *GET_PLAYER(play);

    if (DECR(flash.timer) == 0) {
        Actor_Kill(thisx);
        return;
    }

    Vec3f waist = player.bodyPartsPos[PLAYER_BODYPART_WAIST];
    const f32 strength = static_cast<f32>(flash.timer) / FLASH_FRAMES;
    LightPoint& point = flash.lightInfo.params.point;
    point.x = static_cast<s16>(waist.x);
    point.y = static_cast<s16>(waist.y);
    point.z = static_cast<s16>(waist.z);
    Lights_PointSetColorAndRadius(&flash.lightInfo, 255, 255, 220,
                                  static_cast<s16>(FLASH_LIGHT_RADIUS * strength * (0.8f + Rand_ZeroOne() * 0.2f)));

    if ((flash.timer % 2) == 0) {
        Vec3f pos = { waist.x + Rand_CenteredFloat(SPARKLE_SPREAD), waist.y + Rand_CenteredFloat(SPARKLE_SPREAD * 2),
                      waist.z + Rand_CenteredFloat(SPARKLE_SPREAD) };
        Vec3f velocity = { 0.0f, 1.5f, 0.0f };
        Vec3f accel = { 0.0f, 0.0f, 0.0f };
        Color_RGBA8 primColor = { 255, 255, 255, 255 };
        Color_RGBA8 envColor = { 120, 255, 120, 255 };
        EffectSsKiraKira_SpawnDispersed(play, &pos, &velocity, &accel, &primColor, &envColor, 3000, 16);
    }
}

static s16 SamusAbsorbFlash_GetActorId() {
    static std::optional<s16> sActorId;

    if (!sActorId.has_value()) {
        ActorDBInit init;
        init.name = "En_Samus_Absorb";
        init.desc = "Samus Item Absorption Flash";
        init.category = ACTORCAT_ITEMACTION;
        init.flags = ACTOR_FLAG_UPDATE_CULLING_DISABLED | ACTOR_FLAG_DRAW_CULLING_DISABLED;
        init.objectId = OBJECT_GAMEPLAY_KEEP;
        init.instanceSize = sizeof(SamusAbsorbFlash);
        init.init = SamusAbsorbFlash_Init;
        init.destroy = SamusAbsorbFlash_Destroy;
        init.update = SamusAbsorbFlash_Update;
        sActorId = static_cast<s16>(ActorDB::Instance->AddEntry(init).entry.id);
    }

    return *sActorId;
}

static void FlashOnAbsorb(GetItemEntry itemEntry) {
    if ((itemEntry.modIndex != MOD_NONE) || (AbsorbText(itemEntry.itemId) == nullptr) || !IsSamus()) {
        return;
    }

    const Player& player = *GET_PLAYER(gPlayState);
    Actor_Spawn(&gPlayState->actorCtx, gPlayState, SamusAbsorbFlash_GetActorId(), player.actor.world.pos.x,
                player.actor.world.pos.y, player.actor.world.pos.z, 0, 0, 0, 0);
}

static void RegisterSamusAbsorb() {
    COND_HOOK(OnOpenText, CVAR_PLAYABLE_SAMUS_VALUE, ReplaceGetItemText);
    COND_HOOK(OnItemReceive, CVAR_PLAYABLE_SAMUS_VALUE, FlashOnAbsorb);
}

static RegisterShipInitFunc initFunc(RegisterSamusAbsorb, { CVAR_PLAYABLE_SAMUS_NAME });
