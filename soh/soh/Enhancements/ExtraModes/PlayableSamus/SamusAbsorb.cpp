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
        case ITEM_SLINGSHOT:
            return "Samus absorbed the %rSlingshot%w and gained&the %gLong Beam%w!";
        case ITEM_BOW:
            return "Samus absorbed the %rFairy Bow%w!&Its power flows into her&%gArm Cannon%w.";
        case ITEM_ARROW_FIRE:
            return "Samus absorbed the %rFire Arrows%w!&The %rFire Beam%w is ready. Press %rA%w&on them in the Items "
                   "page.";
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

static void ReplaceAbsorbText(uint16_t* textId, bool* loadFromMessageTable) {
    if ((sStep != AbsorbStep::Telling) || (*textId != sTextId)) {
        return;
    }

    CustomMessage msg(AbsorbText(sItem));
    msg.AutoFormat(static_cast<ItemID>(sItem));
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

static void QueueAbsorb(GetItemEntry itemEntry) {
    if ((itemEntry.modIndex != MOD_NONE) || (AbsorbText(itemEntry.itemId) == nullptr) || !IsSamus()) {
        return;
    }
    sItem = itemEntry.itemId;
    sTextId = itemEntry.textId;
    sStep = AbsorbStep::HoldingUp;
}

// The vanilla hold-up camera frames Link's face; Samus gets the full-body item framing instead.
static void KeepWideItemCamera(Camera* camera, bool force) {
    if (force && (camera->setting != CAM_SET_TURN_AROUND)) {
        Camera_RequestSetting(camera, CAM_SET_TURN_AROUND);
    }
    if ((camera->setting == CAM_SET_TURN_AROUND) && (force || (camera->data2 == CAM_ITEM_TYPE_9)) &&
        (camera->data2 != CAM_ITEM_TYPE_1)) {
        Camera_SetCameraData(camera, CAM_DATA_SET_2, nullptr, nullptr, CAM_ITEM_TYPE_1, 0, 0);
    }
}

static void StartAbsorbing(Player& player, Camera* camera) {
    // The hold-up has just asked the camera to return to normal; it stays on Samus for the absorb instead.
    camera->unk_14C &= ~8;
    KeepWideItemCamera(camera, true);
    Player_SetCsActionWithHaltedActors(gPlayState, nullptr, PLAYER_CSACTION_1);
    Actor_Spawn(&gPlayState->actorCtx, gPlayState, SamusAbsorbFlash_GetActorId(), player.actor.world.pos.x,
                player.actor.world.pos.y, player.actor.world.pos.z, 0, 0, 0, 0);
    sTimer = ABSORB_TEXT_DELAY;
    sStep = AbsorbStep::Absorbing;
}

static void FinishAbsorbing(Camera* camera) {
    Player_SetCsAction(gPlayState, nullptr, PLAYER_CSACTION_7);
    func_8005B1A4(camera);
    sStep = AbsorbStep::None;
}

static void UpdateAbsorb() {
    Player& player = *GET_PLAYER(gPlayState);
    Camera* camera = Play_GetCamera(gPlayState, CAM_ID_MAIN);

    if (IsSamus()) {
        KeepWideItemCamera(camera, false);
    }

    switch (sStep) {
        case AbsorbStep::HoldingUp:
            if (!(player.stateFlags1 & PLAYER_STATE1_GETTING_ITEM)) {
                StartAbsorbing(player, camera);
            }
            break;
        case AbsorbStep::Absorbing:
            KeepWideItemCamera(camera, true);
            if ((DECR(sTimer) == 0) && (Message_GetState(&gPlayState->msgCtx) == TEXT_STATE_NONE)) {
                sStep = AbsorbStep::Telling;
                Message_StartTextbox(gPlayState, sTextId, nullptr);
            }
            break;
        case AbsorbStep::Telling:
            KeepWideItemCamera(camera, true);
            if (Message_GetState(&gPlayState->msgCtx) == TEXT_STATE_NONE) {
                FinishAbsorbing(camera);
            }
            break;
        default:
            break;
    }
}

static void RegisterSamusAbsorb() {
    sStep = AbsorbStep::None;
    COND_HOOK(OnOpenText, CVAR_PLAYABLE_SAMUS_VALUE, ReplaceAbsorbText);
    COND_HOOK(OnItemReceive, CVAR_PLAYABLE_SAMUS_VALUE, QueueAbsorb);
    COND_HOOK(OnPlayerUpdate, CVAR_PLAYABLE_SAMUS_VALUE, UpdateAbsorb);
    COND_HOOK(OnSceneInit, CVAR_PLAYABLE_SAMUS_VALUE, [](int16_t) { sStep = AbsorbStep::None; });
}

static RegisterShipInitFunc initFunc(RegisterSamusAbsorb, { CVAR_PLAYABLE_SAMUS_NAME });
