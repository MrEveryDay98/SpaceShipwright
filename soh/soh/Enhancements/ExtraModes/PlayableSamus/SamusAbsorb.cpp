#include <algorithm>
#include <array>
#include <optional>

#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/ActorDB.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusAbsorb.h"
#include "soh/Enhancements/custom-message/CustomMessageManager.h"
#include "soh/Enhancements/randomizer/randomizerTypes.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ShipInit.hpp"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "variables.h"
extern PlayState* gPlayState;
extern s16 D_8015FCC6; // The camera a cutscene returns to
GetItemEntry ItemTable_Retrieve(int16_t getItemID);
}

// After the vanilla hold-up, Samus absorbs the item into her suit in a short scene with its own text box.
// The suit draws sparkles in, pulsing white, then lets out a burst of light.
static constexpr s16 FLASH_FRAMES = 75;
static constexpr s16 BURST_FRAME = 25;
static constexpr s16 PULSE_INTERVAL = 10;
static constexpr s16 ABSORB_LIGHT_RADIUS = 200;
static constexpr s16 BURST_LIGHT_RADIUS = 450;
static constexpr f32 ABSORB_RADIUS = 80.0f;
static constexpr s16 ABSORB_TRAVEL_FRAMES = 12;
static constexpr s32 ABSORB_SPARKLES_PER_FRAME = 3;
static constexpr s32 BURST_SPARKLES = 20;
static constexpr s16 WHITE_FILTER = static_cast<s16>(0x8000);
static constexpr s16 ABSORB_TEXT_DELAY = 60;
static constexpr char SKIPPED_TEXT_HOLD_FRAMES = 40;
// Double Defense's text, shown when it's held up and in the Great Fairy's cutscene.
static constexpr u16 DOUBLE_DEFENSE_TEXT_ID = 0x00E9;
// The three spells' texts, likewise.
static constexpr u16 DINS_FIRE_TEXT_ID = 0x00AD;
static constexpr u16 FARORES_WIND_TEXT_ID = 0x00AE;
static constexpr u16 NAYRUS_LOVE_TEXT_ID = 0x00AF;
// The Light Arrows' text, shown in Zelda's cutscene when they aren't held up.
static constexpr u16 LIGHT_ARROWS_TEXT_ID = 0x0072;
// Any message id: the absorb text replaces it.
static constexpr u16 SWORD_POWER_TEXT_ID = 0x000C;
static constexpr f32 ITEM_CAMERA_DISTANCE = 150.0f;
static constexpr f32 ITEM_CAMERA_EYE_HEIGHT = 60.0f;
static constexpr f32 ITEM_CAMERA_AT_HEIGHT = 45.0f;
static constexpr f32 ITEM_CAMERA_WALL_GAP = 10.0f;
static constexpr f32 OPENED_CHEST_RADIUS = 120.0f;
static constexpr s16 ITEM_CAMERA_BLEND_FRAMES = 20;
static constexpr f32 ITEM_CAMERA_FOV = 60.0f;

enum class AbsorbStep : u8 {
    None,
    HoldingUp,
    Absorbing,
    Telling,
};

static AbsorbStep sStep = AbsorbStep::None;
static s32 sItem = ITEM_NONE;
static u16 sTextId = 0;
static s16 sTimer = 0;
static bool sBurstDone = false;
static s16 sItemCamId = SUBCAM_NONE;
static s16 sItemCamYaw = 0;
static s16 sItemCamBlendFrame = 0;
static Vec3f sItemCamFromAt;
static Vec3f sItemCamFromEye;
static f32 sItemCamFromFov = ITEM_CAMERA_FOV;

typedef struct SamusAbsorbFlash {
    Actor actor;
    LightNode* lightNode;
    LightInfo lightInfo;
    s16 timer;
} SamusAbsorbFlash;

[[nodiscard]] static const char* AbsorbText(s32 item) {
    switch (item) {
        case ITEM_HOOKSHOT:
            return "Samus absorbed the %rHookshot%w!&The %gGrapple Beam%w is ready to equip from the Items page.";
        case ITEM_LONGSHOT:
            return "Samus absorbed the %rLongshot%w!&The %gGrapple Beam%w now reaches twice as far.";
        case ITEM_HAMMER:
            return "Samus absorbed the %rMegaton Hammer%w!&%gSuper Missiles%w acquired! Each one uses 5 missiles.";
        case ITEM_BOMB_BAG_20:
            return "Samus absorbed the %rBomb Bag%w!&%gMorph Ball Bombs%w acquired! Press B while rolling.";
        case ITEM_SLINGSHOT:
            return "Samus absorbed the %rSlingshot%w and gained the %gLong Beam%w!";
        case ITEM_TUNIC_GORON:
            return "Samus absorbed the %rGoron Tunic%w!&The %rVaria Suit%w shields her from heat and fire.";
        case ITEM_TUNIC_ZORA:
            return "Samus absorbed the %bZora Tunic%w!&The %pGravity Suit%w resists heat and lets her breathe "
                   "underwater. Press %yD-Up%w to move through water freely.";
        case ITEM_DOUBLE_DEFENSE:
            return "Samus absorbed the %rGreat Fairy's power%w!&The %gScrew Attack%w lets her spin jump through "
                   "enemies.";
        case ITEM_GAUNTLETS_GOLD:
            return "Samus absorbed the %rGolden Gauntlets%w!&%gPower Bombs%w acquired! Hold B while rolling to lay "
                   "one.";
        case ITEM_NAYRUS_LOVE:
            return "Samus absorbed %bNayru's Love%w!&The %gSpeed Booster%w kicks in after running flat out in a "
                   "straight line.";
        case ITEM_DINS_FIRE:
            return "Samus absorbed %rDin's Fire%w!&Release a full %rFire Beam%w charge on the ground to unleash a "
                   "%rfire burst%w.";
        case ITEM_FARORES_WIND:
            return "Samus absorbed %gFarore's Wind%w!&Set a %gwarp point%w and return to it from the Items page.";
        case ITEM_BOOTS_HOVER:
            return "Samus absorbed the %rHover Boots%w!&The %gSpace Jump%w lets her jump again in midair.";
        case ITEM_BOW:
            return "Samus absorbed the %rFairy Bow%w!&%gMissiles%w acquired! Equip them from the Items page.";
        case ITEM_ARROW_FIRE:
            return "Samus absorbed the %rFire Arrows%w!&The %rFire Beam%w is ready. Press %rA%w on them in the Items "
                   "page.";
        case ITEM_ARROW_LIGHT:
            return "Samus absorbed the %yLight Arrows%w!&The %yLight Beam%w is ready. Pick it on the Items page and "
                   "hold %rB%w to charge each shot.";
        case ITEM_SWORD_KOKIRI:
            return "Samus absorbed the %gKokiri Sword%w!&Her %gArm Cannon%w is online! Press %rB%w to fire.";
        case ITEM_SHIELD_MIRROR:
            return "Samus absorbed the %rMirror Shield%w!&Her cannon gained the %cPrism Lens%w. Pick it beside the "
                   "parry on the Suit page to hold it up with %gR%w.";
        case ITEM_ARROW_ICE:
            return "Samus absorbed the %rIce Arrows%w!&The %cIce Beam%w is ready. Press %rA%w on them in the Items "
                   "page.";
        case ITEM_BOOMERANG:
            return "Samus absorbed the %rBoomerang%w!&The %pPlasma Lasso%w is ready to equip from the Items page.";
        case ITEM_LENS:
            return "Samus absorbed the %pLens of Truth%w!&Her %pShadow Visor%w reveals what's hidden. Equip it from "
                   "the Items page.";
        default:
            return nullptr;
    }
}

// Swords aren't absorbed when found; their power is, once Samus is free again (SamusSwordPower).
[[nodiscard]] static const char* SwordPowerText(s32 item) {
    switch (item) {
        case ITEM_SWORD_MASTER:
            return "Samus absorbed power from the %rBlade of Evil's Bane%w!&Her shots are now %gstronger%w!";
        case ITEM_SWORD_BGS:
            return "Samus absorbed power from the %rBiggoron's Sword%w!&Her shots are now %geven stronger%w!";
        case ITEM_SWORD_KNIFE:
            return "Samus absorbed power from the %rGiant's Knife%w!&Her shots are now %geven stronger%w!";
        default:
            return nullptr;
    }
}

// Items given outside play, such as a new randomizer file's starting items, have no player.
[[nodiscard]] static bool IsSamus() {
    return (gPlayState != nullptr) && PlayableSamus_UsesSamusSkeleton(GET_PLAYER(gPlayState)->skelAnime);
}

// AutoFormat reads the icon's item id as a text code, and an id like the Fire Arrows' (the box break) makes it loop
// forever, so it formats with a stand-in icon that isn't one and the real id goes in after.
static void AutoFormatWithIcon(CustomMessage& msg, ItemID item) {
    static constexpr ItemID STAND_IN_ICON = ITEM_SWORD_MASTER;
    msg.AutoFormat(STAND_IN_ICON);
    msg.Replace(CustomMessage::ITEM_OBTAINED(STAND_IN_ICON), CustomMessage::ITEM_OBTAINED(item));
}

static void LoadText(CustomMessage msg, bool* loadFromMessageTable) {
    msg.LoadIntoFont();
    *loadFromMessageTable = false;
}

// Double Defense is the Screw Attack. Its text says so whether it's held up (and absorbed after) or given in the Great
// Fairy's cutscene.
static void ReplaceDoubleDefenseText(bool* loadFromMessageTable) {
    if (GET_PLAYER(gPlayState)->stateFlags1 & PLAYER_STATE1_GETTING_ITEM) {
        CustomMessage msg("You got the %rGreat Fairy's power%w!");
        msg.AutoFormat();
        LoadText(msg, loadFromMessageTable);
    } else {
        CustomMessage msg("Your suit gained the %gScrew Attack%w! Spin jump into enemies to tear through them.");
        msg.AutoFormat();
        LoadText(msg, loadFromMessageTable);
    }
}

struct SpellText {
    u16 textId;
    ItemID item;
    const char* got;
    const char* gained;
    bool flashInCutscene;
};

static s16 SamusAbsorbFlash_GetActorId();

// Each of these is held up and absorbed, or given in a cutscene (a Great Fairy's, or Zelda's for the Light Arrows).
static constexpr std::array<SpellText, 4> SPELL_TEXTS = { {
    { DINS_FIRE_TEXT_ID, ITEM_DINS_FIRE, "You got %rDin's Fire%w!",
      "Your suit gained a %rfire burst%w! Release a full %rFire Beam%w charge on the ground to unleash it.", false },
    { FARORES_WIND_TEXT_ID, ITEM_FARORES_WIND, "You got %gFarore's Wind%w!",
      "Your suit can now hold a %gwarp point%w! Set it and return to it from the Items page.", false },
    { NAYRUS_LOVE_TEXT_ID, ITEM_NAYRUS_LOVE, "You got %bNayru's Love%w!",
      "Your suit gained the %gSpeed Booster%w! Run flat out in a straight line to charge it.", false },
    { LIGHT_ARROWS_TEXT_ID, ITEM_ARROW_LIGHT, "You got the %yLight Arrows%w!",
      "Samus absorbed the %yLight Arrows%w! The %yLight Beam%w is ready. Pick it on the Items page and hold %rB%w to "
      "charge each shot.",
      true },
} };

static void ReplaceSpellText(const SpellText& spell, bool* loadFromMessageTable) {
    const bool holdingUp = GET_PLAYER(gPlayState)->stateFlags1 & PLAYER_STATE1_GETTING_ITEM;
    CustomMessage msg(holdingUp ? spell.got : spell.gained);
    AutoFormatWithIcon(msg, spell.item);
    LoadText(msg, loadFromMessageTable);
    if (!holdingUp && spell.flashInCutscene) {
        const Vec3f& pos = GET_PLAYER(gPlayState)->actor.world.pos;
        Actor_Spawn(&gPlayState->actorCtx, gPlayState, SamusAbsorbFlash_GetActorId(), pos.x, pos.y, pos.z, 0, 0, 0, 0);
    }
}

static void ReplaceAbsorbText(uint16_t* textId, bool* loadFromMessageTable) {
    for (const SpellText& spell : SPELL_TEXTS) {
        if ((*textId == spell.textId) && IsSamus() && (sStep != AbsorbStep::Telling)) {
            ReplaceSpellText(spell, loadFromMessageTable);
            return;
        }
    }
    if ((*textId == DOUBLE_DEFENSE_TEXT_ID) && IsSamus() && (sStep != AbsorbStep::Telling)) {
        ReplaceDoubleDefenseText(loadFromMessageTable);
        return;
    }
    if ((sStep != AbsorbStep::Telling) || (*textId != sTextId)) {
        return;
    }

    CustomMessage msg((SwordPowerText(sItem) != nullptr) ? SwordPowerText(sItem) : AbsorbText(sItem));
    if (sItem == ITEM_DOUBLE_DEFENSE) {
        msg.AutoFormat();
    } else {
        AutoFormatWithIcon(msg, static_cast<ItemID>(sItem));
    }
    LoadText(msg, loadFromMessageTable);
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

static void SpawnInwardSparkles(PlayState* play, const Vec3f& waist) {
    static Color_RGBA8 primColor = { 255, 255, 255, 255 };
    static Color_RGBA8 envColor = { 120, 255, 120, 255 };

    for (s32 i = 0; i < ABSORB_SPARKLES_PER_FRAME; i++) {
        const s16 yaw = static_cast<s16>(Rand_CenteredFloat(65536.0f));
        const s16 pitch = static_cast<s16>(Rand_CenteredFloat(0x6000));
        Vec3f offset = { Math_SinS(yaw) * Math_CosS(pitch) * ABSORB_RADIUS, Math_SinS(pitch) * ABSORB_RADIUS,
                         Math_CosS(yaw) * Math_CosS(pitch) * ABSORB_RADIUS };
        Vec3f pos = { waist.x + offset.x, waist.y + offset.y, waist.z + offset.z };
        Vec3f velocity = { -offset.x / ABSORB_TRAVEL_FRAMES, -offset.y / ABSORB_TRAVEL_FRAMES,
                           -offset.z / ABSORB_TRAVEL_FRAMES };
        Vec3f accel = { 0.0f, 0.0f, 0.0f };
        EffectSsKiraKira_SpawnDispersed(play, &pos, &velocity, &accel, &primColor, &envColor, 2500,
                                        ABSORB_TRAVEL_FRAMES);
    }
}

static void SpawnBurst(PlayState* play, Vec3f waist) {
    static Color_RGBA8 primColor = { 255, 255, 255, 255 };
    static Color_RGBA8 envColor = { 100, 255, 120, 255 };
    Vec3f zero = { 0.0f, 0.0f, 0.0f };

    EffectSsBlast_Spawn(play, &waist, &zero, &zero, &primColor, &envColor, 100, 400, 30, 12);
    for (s32 i = 0; i < BURST_SPARKLES; i++) {
        Vec3f velocity = { Rand_CenteredFloat(14.0f), Rand_CenteredFloat(14.0f), Rand_CenteredFloat(14.0f) };
        Vec3f accel = { 0.0f, -0.3f, 0.0f };
        EffectSsKiraKira_SpawnDispersed(play, &waist, &velocity, &accel, &primColor, &envColor, 3000, 18);
    }
    SoundSource_PlaySfxAtFixedWorldPos(play, &waist, 40, NA_SE_IT_EXPLOSION_LIGHT);
}

static void SamusAbsorbFlash_Update(Actor* thisx, PlayState* play) {
    SamusAbsorbFlash& flash = *reinterpret_cast<SamusAbsorbFlash*>(thisx);
    Player& player = *GET_PLAYER(play);

    if (DECR(flash.timer) == 0) {
        Actor_Kill(thisx);
        return;
    }

    const Vec3f waist = player.bodyPartsPos[PLAYER_BODYPART_WAIST];
    s16 radius;
    if (flash.timer > BURST_FRAME) {
        const f32 charge = 1.0f - static_cast<f32>(flash.timer - BURST_FRAME) / (FLASH_FRAMES - BURST_FRAME);
        radius = static_cast<s16>(ABSORB_LIGHT_RADIUS * charge * (0.8f + Rand_ZeroOne() * 0.2f));
        SpawnInwardSparkles(play, waist);
        if ((flash.timer % PULSE_INTERVAL) == 0) {
            Actor_SetColorFilter(&player.actor, WHITE_FILTER, 255, 0, PULSE_INTERVAL - 2);
        }
    } else {
        if (flash.timer == BURST_FRAME) {
            sBurstDone = true;
            SpawnBurst(play, waist);
            Actor_SetColorFilter(&player.actor, WHITE_FILTER, 255, 0, BURST_FRAME / 2);
        }
        radius = static_cast<s16>(BURST_LIGHT_RADIUS * flash.timer / BURST_FRAME);
    }

    LightPoint& point = flash.lightInfo.params.point;
    point.x = static_cast<s16>(waist.x);
    point.y = static_cast<s16>(waist.y);
    point.z = static_cast<s16>(waist.z);
    Lights_PointSetColorAndRadius(&flash.lightInfo, 200, 255, 200, radius);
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

bool SamusAbsorb_IsHoldingBack(int32_t item) {
    return (sItem == item) && !sBurstDone && ((sStep == AbsorbStep::HoldingUp) || (sStep == AbsorbStep::Absorbing));
}

// The randomizer's Double Defense item, which the time saver also gives in place of the Great Fairy's cutscene.
[[nodiscard]] static s32 AbsorbedItem(const GetItemEntry& itemEntry) {
    if (itemEntry.modIndex == MOD_NONE) {
        return itemEntry.itemId;
    }
    if ((itemEntry.modIndex == MOD_RANDOMIZER) && (itemEntry.getItemId == RG_DOUBLE_DEFENSE)) {
        return ITEM_DOUBLE_DEFENSE;
    }
    return ITEM_NONE;
}

// The item held up right now, picked the way the player's hold-up does. Its text opens before the item is given.
[[nodiscard]] static GetItemEntry HeldUpEntry(const Player& player) {
    if ((player.getItemEntry.objectId == OBJECT_INVALID) || (player.getItemId != player.getItemEntry.getItemId)) {
        return ItemTable_Retrieve(player.getItemId);
    }
    return player.getItemEntry;
}

// Swaps the hold-up's text for an invisible one that closes itself after a moment, so the absorb follows the fanfare.
static void SkipHeldUpItemText(uint16_t textId) {
    const Player& player = *GET_PLAYER(gPlayState);
    // The randomizer shows no absorb text, so its hold-up text is the one that names the item.
    if (!(player.stateFlags1 & PLAYER_STATE1_GETTING_ITEM) || (gSaveContext.language == LANGUAGE_JPN) || !IsSamus() ||
        IS_RANDO) {
        return;
    }
    const GetItemEntry entry = HeldUpEntry(player);
    const s32 item = AbsorbedItem(entry);
    if ((entry.textId != textId) || (AbsorbText(item) == nullptr) || (gPlayState->csCtx.state != CS_STATE_IDLE)) {
        return;
    }
    CustomMessage msg(std::string("\x0E") + SKIPPED_TEXT_HOLD_FRAMES + CustomMessage::MESSAGE_END(),
                      TEXTBOX_TYPE_NONE_NO_SHADOW);
    msg.LoadIntoFont();
}

static void QueueAbsorb(GetItemEntry itemEntry) {
    const s32 item = AbsorbedItem(itemEntry);
    if ((AbsorbText(item) == nullptr) || !IsSamus()) {
        return;
    }
    // An item given without a hold-up, like the randomizer's quick item pickup, skips the absorb too.
    if (!(GET_PLAYER(gPlayState)->stateFlags1 & PLAYER_STATE1_GETTING_ITEM)) {
        return;
    }
    // Zelda's cutscene shows the Light Arrows' absorb in its own text box.
    if ((item == ITEM_ARROW_LIGHT) && (gPlayState->csCtx.state != CS_STATE_IDLE)) {
        return;
    }
    sItem = item;
    sTextId = itemEntry.textId;
    sBurstDone = false;
    sStep = AbsorbStep::HoldingUp;
}

[[nodiscard]] static Actor* FindOpenedChest(Player& player) {
    for (Actor* actor = gPlayState->actorCtx.actorLists[ACTORCAT_CHEST].head; actor != nullptr; actor = actor->next) {
        if ((actor->id == ACTOR_EN_BOX) && (Actor_WorldDistXZToActor(&player.actor, actor) < OPENED_CHEST_RADIUS)) {
            return actor;
        }
    }
    return nullptr;
}

[[nodiscard]] static bool WantsItemCamera(const Player& player) {
    const bool holdsUpItem = (player.stateFlags1 & PLAYER_STATE1_GETTING_ITEM) && (player.unk_862 != 0);
    return holdsUpItem || (sStep == AbsorbStep::Absorbing) || (sStep == AbsorbStep::Telling);
}

// Faces Samus from her side of the chest she opened, so the chest stays behind her, or else from the side the camera
// was already on.
static void StartItemCamera(Player& player) {
    Actor* chest = FindOpenedChest(player);
    sItemCamYaw = (chest != nullptr) ? Math_Vec3f_Yaw(&chest->world.pos, &player.actor.world.pos)
                                     : Math_Vec3f_Yaw(&player.actor.world.pos, &GET_ACTIVE_CAM(gPlayState)->eye);
    sItemCamId = Play_CreateSubCamera(gPlayState);
    if (sItemCamId == SUBCAM_NONE) {
        return;
    }
    const Camera* mainCam = Play_GetCamera(gPlayState, CAM_ID_MAIN);
    sItemCamFromAt = mainCam->at;
    sItemCamFromEye = mainCam->eye;
    sItemCamFromFov = mainCam->fov;
    sItemCamBlendFrame = 0;
    Play_ChangeCameraStatus(gPlayState, CAM_ID_MAIN, CAM_STAT_WAIT);
    Play_ChangeCameraStatus(gPlayState, sItemCamId, CAM_STAT_ACTIVE);
}

// A cutscene that starts as the item text closes (like the Ocarina of Time's) saves this camera to return to and may
// already have its own running.
static void StopItemCamera() {
    if (D_8015FCC6 == sItemCamId) {
        D_8015FCC6 = CAM_ID_MAIN;
    }
    const bool wasActive = gPlayState->activeCamera == sItemCamId;
    Play_ClearCamera(gPlayState, sItemCamId);
    if (wasActive) {
        Play_ChangeCameraStatus(gPlayState, CAM_ID_MAIN, CAM_STAT_ACTIVE);
    }
    sItemCamId = SUBCAM_NONE;
}

[[nodiscard]] static Vec3f Lerp(const Vec3f& from, const Vec3f& to, f32 t) {
    return { from.x + ((to.x - from.x) * t), from.y + ((to.y - from.y) * t), from.z + ((to.z - from.z) * t) };
}

// Eases from wherever the camera was, like the big chest's opening shot, into the item framing.
static void PlaceItemCamera(const Player& player) {
    const Vec3f& pos = player.actor.world.pos;
    Vec3f at = { pos.x, pos.y + ITEM_CAMERA_AT_HEIGHT, pos.z };
    Vec3f eye = { pos.x + (Math_SinS(sItemCamYaw) * ITEM_CAMERA_DISTANCE), pos.y + ITEM_CAMERA_EYE_HEIGHT,
                  pos.z + (Math_CosS(sItemCamYaw) * ITEM_CAMERA_DISTANCE) };
    Vec3f wall;
    CollisionPoly* poly;
    s32 bgId;
    if (BgCheck_CameraLineTest1(&gPlayState->colCtx, &at, &eye, &wall, &poly, true, true, true, true, &bgId)) {
        const f32 distance = Math_Vec3f_DistXYZ(&at, &wall);
        const f32 scale = std::max(distance - ITEM_CAMERA_WALL_GAP, 0.0f) / std::max(distance, 1.0f);
        eye = Lerp(at, wall, scale);
    }

    const f32 t = static_cast<f32>(sItemCamBlendFrame) / ITEM_CAMERA_BLEND_FRAMES;
    const f32 eased = t * t * (3.0f - (2.0f * t));
    sItemCamBlendFrame = std::min<s16>(sItemCamBlendFrame + 1, ITEM_CAMERA_BLEND_FRAMES);
    at = Lerp(sItemCamFromAt, at, eased);
    eye = Lerp(sItemCamFromEye, eye, eased);
    Play_CameraSetAtEye(gPlayState, sItemCamId, &at, &eye);
    Play_GetCamera(gPlayState, sItemCamId)->fov = sItemCamFromFov + ((ITEM_CAMERA_FOV - sItemCamFromFov) * eased);
}

// A room drawn as a pre-rendered picture only lines up with its own fixed camera.
[[nodiscard]] static bool IsPrerenderedRoom() {
    const MeshHeader* mesh = gPlayState->roomCtx.curRoom.meshHeader;
    return (mesh != nullptr) && (mesh->base.type == 1);
}

static void UpdateItemCamera(Player& player) {
    const bool wanted = IsSamus() && WantsItemCamera(player) && !IsPrerenderedRoom();
    if (wanted && (sItemCamId == SUBCAM_NONE) && (gPlayState->activeCamera == CAM_ID_MAIN)) {
        StartItemCamera(player);
    } else if (!wanted && (sItemCamId != SUBCAM_NONE)) {
        StopItemCamera();
    }
    if (sItemCamId != SUBCAM_NONE) {
        PlaceItemCamera(player);
    }
}

static void StartAbsorbing(Player& player) {
    Player_SetCsActionWithHaltedActors(gPlayState, nullptr, PLAYER_CSACTION_1);
    Actor_Spawn(&gPlayState->actorCtx, gPlayState, SamusAbsorbFlash_GetActorId(), player.actor.world.pos.x,
                player.actor.world.pos.y, player.actor.world.pos.z, 0, 0, 0, 0);
    sTimer = ABSORB_TEXT_DELAY;
    sStep = AbsorbStep::Absorbing;
}

bool SamusAbsorb_Start(int32_t item) {
    if ((sStep != AbsorbStep::None) || (SwordPowerText(item) == nullptr)) {
        return false;
    }
    sItem = item;
    sTextId = SWORD_POWER_TEXT_ID;
    sBurstDone = false;
    StartAbsorbing(*GET_PLAYER(gPlayState));
    return true;
}

static void FinishAbsorbing(Camera* camera) {
    Player_SetCsAction(gPlayState, nullptr, PLAYER_CSACTION_7);
    func_8005B1A4(camera);
    sStep = AbsorbStep::None;
}

static void UpdateAbsorb() {
    Player& player = *GET_PLAYER(gPlayState);
    Camera* camera = Play_GetCamera(gPlayState, CAM_ID_MAIN);

    switch (sStep) {
        case AbsorbStep::HoldingUp:
            if (!(player.stateFlags1 & PLAYER_STATE1_GETTING_ITEM)) {
                StartAbsorbing(player);
            }
            break;
        case AbsorbStep::Absorbing:
            if ((DECR(sTimer) != 0) || (Message_GetState(&gPlayState->msgCtx) != TEXT_STATE_NONE)) {
                break;
            }
            // The randomizer already calls the item by Samus's name, so there's nothing to tell.
            if (IS_RANDO && (SwordPowerText(sItem) == nullptr)) {
                FinishAbsorbing(camera);
                break;
            }
            sStep = AbsorbStep::Telling;
            Message_StartTextbox(gPlayState, sTextId, nullptr);
            break;
        case AbsorbStep::Telling:
            if (Message_GetState(&gPlayState->msgCtx) == TEXT_STATE_NONE) {
                FinishAbsorbing(camera);
            }
            break;
        default:
            break;
    }
    UpdateItemCamera(player);
}

static void RegisterSamusAbsorb() {
    sStep = AbsorbStep::None;
    COND_HOOK(OnOpenText, CVAR_PLAYABLE_SAMUS_VALUE, ReplaceAbsorbText);
    COND_HOOK(OnItemReceive, CVAR_PLAYABLE_SAMUS_VALUE, QueueAbsorb);
    COND_HOOK(OnPlayerUpdate, CVAR_PLAYABLE_SAMUS_VALUE, UpdateAbsorb);
    COND_HOOK(OnTextLoaded, CVAR_PLAYABLE_SAMUS_VALUE && CVAR_PLAYABLE_SAMUS_SKIP_ITEM_TEXT_VALUE, SkipHeldUpItemText);
    COND_HOOK(OnSceneInit, CVAR_PLAYABLE_SAMUS_VALUE, [](int16_t) {
        sStep = AbsorbStep::None;
        sItemCamId = SUBCAM_NONE;
    });
}

static RegisterShipInitFunc initFunc(RegisterSamusAbsorb,
                                     { CVAR_PLAYABLE_SAMUS_NAME, CVAR_PLAYABLE_SAMUS_SKIP_ITEM_TEXT_NAME });
