#include <algorithm>
#include <cmath>
#include <optional>

#include <fast/resource/type/DisplayList.h>
#include <libultraship/bridge/consolevariablebridge.h>
#include <ship/Context.h>
#include <ship/resource/ResourceManager.h>

#include "soh/ActorDB.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/ArmCannon.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusMissiles.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusPickup.h"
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
}

static constexpr s16 PICKUP_LIFETIME = 400;
static constexpr s16 PICKUP_BLINK_FRAMES = 60;
static constexpr s16 PICKUP_COLLECT_DELAY = 10;
static constexpr f32 PICKUP_COLLECT_XZ_DIST = 30.0f;
static constexpr f32 PICKUP_COLLECT_Y_DIST = 60.0f;
static constexpr f32 PICKUP_SPAWN_HEIGHT = 25.0f;
static constexpr f32 PICKUP_BOB_HEIGHT = 3.0f;
static constexpr s16 PICKUP_SPIN_SPEED = 0x3C0;
static constexpr u8 MISSILE_PICKUP_AMOUNT = 5;
static constexpr f32 DROP_CHANCE = 0.4f;
static constexpr f32 LARGE_ENERGY_CHANCE = 0.2f;
static constexpr f32 MAGNET_RANGE = 250.0f;
static constexpr f32 MAGNET_START_SPEED = 4.0f;
static constexpr f32 MAGNET_ACCEL = 1.0f;
static constexpr f32 MAGNET_MAX_SPEED = 25.0f;
static constexpr f32 MAGNET_COLLECT_DIST = 20.0f;

// Model-space sizes from the user's exports: the missile spans Y -28..98, the energy orb has a radius of 29.
static constexpr f32 MISSILE_PICKUP_SCALE = 0.15f;
static constexpr f32 MISSILE_MODEL_CENTER_Y = 35.0f;
static constexpr f32 ENERGY_PICKUP_SCALE = 0.3f;

struct SamusPickupInfo {
    s16 healAmount;
    Color_RGB8 shellColor;
};

static constexpr SamusPickupInfo sPickupInfo[SAMUS_PICKUP_MAX] = {
    { 0, { 0, 0, 0 } },
    { 0x10, { 190, 70, 255 } },
    { 0x30, { 255, 210, 40 } },
};

typedef struct SamusPickup {
    Actor actor;
    s16 timer;
    f32 pullSpeed;
} SamusPickup;

static void SamusPickup_Init(Actor* thisx, PlayState* play) {
    SamusPickup& pickup = *reinterpret_cast<SamusPickup*>(thisx);

    if ((pickup.actor.params < 0) || (pickup.actor.params >= SAMUS_PICKUP_MAX)) {
        Actor_Kill(&pickup.actor);
        return;
    }

    pickup.timer = PICKUP_LIFETIME;
    pickup.actor.shape.rot.y = static_cast<s16>(Rand_CenteredFloat(65536.0f));
}

static void SamusPickup_Collect(SamusPickup& pickup, PlayState* play) {
    if (pickup.actor.params == SAMUS_PICKUP_MISSILE) {
        SamusMissiles_Add(MISSILE_PICKUP_AMOUNT);
        Sfx_PlaySfxCentered(NA_SE_SY_GET_ITEM);
    } else {
        Health_ChangeBy(play, sPickupInfo[pickup.actor.params].healAmount);
    }
    Actor_Kill(&pickup.actor);
}

// While the beam charges, pickups in range fly to the cannon tip. Returns true once one reaches it.
[[nodiscard]] static bool SamusPickup_UpdateMagnet(SamusPickup& pickup, PlayState* play) {
    const Player* player = GET_PLAYER(play);

    if (!ArmCannon_IsCharging() || !PlayableSamus_UsesSamusSkeleton(player->skelAnime)) {
        pickup.pullSpeed = 0.0f;
        return false;
    }

    Vec3f tip = ArmCannon_GetCannonTip(*player);
    const f32 dist = Math_Vec3f_DistXYZ(&pickup.actor.world.pos, &tip);
    if ((pickup.pullSpeed == 0.0f) && (dist > MAGNET_RANGE)) {
        return false;
    }

    pickup.pullSpeed = std::min(std::max(pickup.pullSpeed, MAGNET_START_SPEED) + MAGNET_ACCEL, MAGNET_MAX_SPEED);
    if (dist <= pickup.pullSpeed + MAGNET_COLLECT_DIST) {
        return true;
    }

    const f32 step = pickup.pullSpeed / dist;
    pickup.actor.world.pos.x += (tip.x - pickup.actor.world.pos.x) * step;
    pickup.actor.world.pos.y += (tip.y - pickup.actor.world.pos.y) * step;
    pickup.actor.world.pos.z += (tip.z - pickup.actor.world.pos.z) * step;
    return false;
}

static void SamusPickup_Update(Actor* thisx, PlayState* play) {
    SamusPickup& pickup = *reinterpret_cast<SamusPickup*>(thisx);

    if (DECR(pickup.timer) == 0) {
        Actor_Kill(&pickup.actor);
        return;
    }

    pickup.actor.shape.rot.y += PICKUP_SPIN_SPEED;

    if (SamusPickup_UpdateMagnet(pickup, play)) {
        SamusPickup_Collect(pickup, play);
        return;
    }

    if ((pickup.timer < PICKUP_LIFETIME - PICKUP_COLLECT_DELAY) &&
        (pickup.actor.xzDistToPlayer < PICKUP_COLLECT_XZ_DIST) &&
        (fabsf(pickup.actor.yDistToPlayer) < PICKUP_COLLECT_Y_DIST)) {
        SamusPickup_Collect(pickup, play);
    }
}

// The shell material sets its own primitive color; swap it for a call into segment 8 so each pickup sets its own.
static void PatchEnergyShellColor() {
    auto material = std::static_pointer_cast<Fast::DisplayList>(
        Ship::Context::GetRawInstance()->GetResourceManager()->LoadResource(PLAYABLE_SAMUS_ENERGY_SHELL_MATERIAL_PATH));
    if ((material == nullptr) || (material->Instructions.size() < 2)) {
        return;
    }

    Gfx& primColorCmd = material->Instructions[material->Instructions.size() - 2];
    if (((primColorCmd.words.w0 >> 24) & 0xFF) == G_SETPRIMCOLOR) {
        primColorCmd = gsSPDisplayList(0x08000001);
    }
}

static void SamusPickup_Draw(Actor* thisx, PlayState* play) {
    const SamusPickup& pickup = *reinterpret_cast<SamusPickup*>(thisx);
    const bool isMissile = pickup.actor.params == SAMUS_PICKUP_MISSILE;

    if ((pickup.timer < PICKUP_BLINK_FRAMES) && (pickup.timer & 2)) {
        return;
    }

    Gfx* dList = ResourceMgr_LoadGfxByName(isMissile ? PLAYABLE_SAMUS_MISSILE_DL_PATH : PLAYABLE_SAMUS_ENERGY_DL_PATH);
    if (dList == nullptr) {
        return;
    }

    const f32 bob = PICKUP_BOB_HEIGHT * sinf(play->gameplayFrames * 0.25f);
    const f32 scale = isMissile ? MISSILE_PICKUP_SCALE : ENERGY_PICKUP_SCALE;

    OPEN_DISPS(play->state.gfxCtx);

    Gfx_SetupDL_25Opa(play->state.gfxCtx);
    if (!isMissile) {
        const Color_RGB8& color = sPickupInfo[pickup.actor.params].shellColor;
        Gfx* colorDList = static_cast<Gfx*>(Graph_Alloc(play->state.gfxCtx, 2 * sizeof(Gfx)));
        gDPSetPrimColor(&colorDList[0], 0, 0, color.r, color.g, color.b, 255);
        gSPEndDisplayList(&colorDList[1]);
        gSPSegment(POLY_OPA_DISP++, 0x08, reinterpret_cast<uintptr_t>(colorDList));
        PatchEnergyShellColor();
    }

    Matrix_Translate(pickup.actor.world.pos.x, pickup.actor.world.pos.y + bob, pickup.actor.world.pos.z, MTXMODE_NEW);
    Matrix_RotateY(static_cast<f32>(BINANG_TO_RAD(pickup.actor.shape.rot.y)), MTXMODE_APPLY);
    Matrix_Scale(scale, scale, scale, MTXMODE_APPLY);
    if (isMissile) {
        Matrix_Translate(0.0f, -MISSILE_MODEL_CENTER_Y, 0.0f, MTXMODE_APPLY);
    }
    gSPMatrix(POLY_OPA_DISP++, MATRIX_NEWMTX(play->state.gfxCtx), G_MTX_NOPUSH | G_MTX_LOAD | G_MTX_MODELVIEW);
    gSPDisplayList(POLY_OPA_DISP++, dList);

    CLOSE_DISPS(play->state.gfxCtx);
}

s16 SamusPickup_GetActorId() {
    static std::optional<s16> sActorId;

    if (!sActorId.has_value()) {
        ActorDBInit init;
        init.name = "En_Samus_Pickup";
        init.desc = "Samus Missile or Energy Pickup";
        init.category = ACTORCAT_MISC;
        init.flags = ACTOR_FLAG_UPDATE_CULLING_DISABLED;
        init.objectId = OBJECT_GAMEPLAY_KEEP;
        init.instanceSize = sizeof(SamusPickup);
        init.init = SamusPickup_Init;
        init.update = SamusPickup_Update;
        init.draw = SamusPickup_Draw;
        sActorId = static_cast<s16>(ActorDB::Instance->AddEntry(init).entry.id);
    }

    return *sActorId;
}

// Only drops what Samus is missing.
[[nodiscard]] static std::optional<s16> RollDropType() {
    const bool needsMissiles = !SamusMissiles_IsFull();
    const bool needsEnergy = gSaveContext.health < gSaveContext.healthCapacity;

    if (needsMissiles && (!needsEnergy || (Rand_ZeroOne() < 0.5f))) {
        return SAMUS_PICKUP_MISSILE;
    }
    if (needsEnergy) {
        return (Rand_ZeroOne() < LARGE_ENERGY_CHANCE) ? SAMUS_PICKUP_ENERGY_LARGE : SAMUS_PICKUP_ENERGY_SMALL;
    }
    return std::nullopt;
}

static void DropPickupFromEnemy(void* refActor) {
    const Actor* enemy = static_cast<Actor*>(refActor);

    if (!PlayableSamus_UsesSamusSkeleton(GET_PLAYER(gPlayState)->skelAnime) || (Rand_ZeroOne() >= DROP_CHANCE)) {
        return;
    }

    const std::optional<s16> type = RollDropType();
    if (!type.has_value()) {
        return;
    }

    Actor_Spawn(&gPlayState->actorCtx, gPlayState, SamusPickup_GetActorId(), enemy->world.pos.x,
                enemy->world.pos.y + PICKUP_SPAWN_HEIGHT, enemy->world.pos.z, 0, 0, 0, *type);
}

static void BlockHeartDrop(va_list args, bool* should) {
    const s16 dropId = static_cast<s16>(va_arg(args, int));

    if ((dropId == ITEM00_HEART) && (gPlayState != nullptr) &&
        PlayableSamus_UsesSamusSkeleton(GET_PLAYER(gPlayState)->skelAnime)) {
        *should = false;
    }
}

static void RegisterSamusPickups() {
    COND_HOOK(OnEnemyDefeat, CVAR_PLAYABLE_SAMUS_VALUE, DropPickupFromEnemy);
    COND_VB_SHOULD(VB_DROP_COLLECTIBLE, CVAR_PLAYABLE_SAMUS_VALUE, { BlockHeartDrop(args, should); });
}

static RegisterShipInitFunc initFunc(RegisterSamusPickups, { CVAR_PLAYABLE_SAMUS_NAME });
