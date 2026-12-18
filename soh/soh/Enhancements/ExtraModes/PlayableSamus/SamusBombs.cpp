#include <cmath>
#include <cstdlib>

#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusAbilities.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusBombs.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusBossBongo.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusBossMorpha.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusPowerBomb.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ResourceManagerHelpers.h"
#include "soh/ShipInit.hpp"
#include "soh/frame_interpolation.h"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "variables.h"
#include "objects/gameplay_keep/gameplay_keep.h"
#include "overlays/actors/ovl_En_Bom/z_en_bom.h"
#include "overlays/actors/ovl_Boss_Dodongo/z_boss_dodongo.h"
void BossDodongo_Inhale(BossDodongo* thisx, PlayState* play);
extern PlayState* gPlayState;
}

static constexpr s32 MAX_BOMBS = 3;
static constexpr s16 BOMB_FUSE_FRAMES = 24;
static constexpr u32 DROP_COOLDOWN_FRAMES = 6;
// Samus bombs are vanilla bombs tagged through their unused home rotation.
static constexpr s16 SAMUS_BOMB_MARKER = 0x5A3B;
static constexpr f32 BOMB_JUMP_REACH_XZ = 40.0f;
static constexpr f32 BOMB_JUMP_REACH_BELOW = -10.0f;
static constexpr f32 BOMB_JUMP_REACH_ABOVE = 50.0f;
static constexpr f32 FLARE_HEIGHT = 12.0f;
static constexpr f32 FLARE_SCALE = 0.85f;
static constexpr f32 FLARE_INNER_SCALE = 0.6f;
static constexpr f32 HALO_SCALE = 0.016f;
static constexpr s32 FLARE_SPIN_SPEED = 0x2400;
// King Dodongo's inhale, on the frames he can swallow a bomb.
static constexpr s16 INHALE_FIRST_FRAME = 21;
static constexpr s16 INHALE_LAST_FRAME = 81;
static constexpr f32 INHALE_REACH = 300.0f;
static constexpr s16 INHALE_HALF_ANGLE = 0x2800;
static constexpr f32 INHALE_PULL_SPEED = 10.0f;
static constexpr u32 POWER_BOMB_HOLD_FRAMES = 30;
static constexpr u32 POWER_BOMB_CHARGE_SHOWN_FRAMES = 8;
static constexpr f32 CHARGE_SPARKLE_SPREAD = 14.0f;

static u32 sLastDropFrame = 0;
static bool sHoldingB = false;
static u32 sHoldFrames = 0;
static u32 sLastButtonFrame = 0;

[[nodiscard]] static bool IsSamusBomb(const Actor& actor) {
    return (actor.id == ACTOR_EN_BOM) && (actor.home.rot.x == SAMUS_BOMB_MARKER);
}

bool SamusBombs_IsSamusBomb(const Actor& actor) {
    return IsSamusBomb(actor);
}

[[nodiscard]] static s32 CountSamusBombs(PlayState* play) {
    s32 count = 0;
    for (Actor* actor = play->actorCtx.actorLists[ACTORCAT_EXPLOSIVE].head; actor != nullptr; actor = actor->next) {
        if (IsSamusBomb(*actor) && (actor->params == BOMB_BODY)) {
            count++;
        }
    }
    return count;
}

void SamusBombs_TryDrop(Player& player, PlayState* play) {
    const bool coolingDown =
        (play->gameplayFrames >= sLastDropFrame) && (play->gameplayFrames - sLastDropFrame < DROP_COOLDOWN_FRAMES);
    const bool hasBombs = (INV_CONTENT(ITEM_BOMB) == ITEM_BOMB) || SamusBossMorpha_LetsBallLayBombs() ||
                          SamusBossBongo_LetsBallLayBombs();
    if (!hasBombs || coolingDown || (CountSamusBombs(play) >= MAX_BOMBS)) {
        return;
    }

    Actor* actor = Actor_Spawn(&play->actorCtx, play, ACTOR_EN_BOM, player.actor.world.pos.x, player.actor.world.pos.y,
                               player.actor.world.pos.z, 0, 0, 0, BOMB_BODY);
    if (actor == nullptr) {
        return;
    }

    EnBom* bomb = reinterpret_cast<EnBom*>(actor);
    actor->home.rot.x = SAMUS_BOMB_MARKER;
    actor->home.rot.z = 0;
    bomb->timer = BOMB_FUSE_FRAMES;
    Actor_SetScale(actor, 0.01f);
    // Player-owned, so the blast hits enemies and walls but not Samus.
    bomb->explosionCollider.base.atFlags = AT_ON | AT_TYPE_PLAYER | AT_TYPE_OTHER;
    sLastDropFrame = play->gameplayFrames;
    Audio_PlayActorSound2(actor, NA_SE_PL_TAKE_OUT_SHIELD);
}

static void SpawnChargeSparkle(const Player& player, PlayState* play) {
    Vec3f pos = { player.actor.world.pos.x + Rand_CenteredFloat(CHARGE_SPARKLE_SPREAD),
                  player.actor.world.pos.y + FLARE_HEIGHT + Rand_CenteredFloat(CHARGE_SPARKLE_SPREAD),
                  player.actor.world.pos.z + Rand_CenteredFloat(CHARGE_SPARKLE_SPREAD) };
    Vec3f velocity = { 0.0f, 1.0f, 0.0f };
    Vec3f accel = { 0.0f, 0.0f, 0.0f };
    Color_RGBA8 primColor = { 255, 255, 200, 255 };
    Color_RGBA8 envColor = { 255, 170, 0, 255 };
    EffectSsKiraKira_SpawnDispersed(play, &pos, &velocity, &accel, &primColor, &envColor, 1500, 12);
}

// With a power bomb ready, a bomb drops on release instead of on press, so holding B can lay the power bomb.
void SamusBombs_UpdateDropButton(Player& player, PlayState* play) {
    // Raw input: the arm cannon masks B on the player's copy.
    const Input& input = play->state.input[0];
    const bool bombsOn = SamusAbilities_IsOn(SamusAbility::Bombs) || SamusBossMorpha_LetsBallLayBombs() ||
                         SamusBossBongo_LetsBallLayBombs();
    const bool consecutive = play->gameplayFrames == sLastButtonFrame + 1;
    sLastButtonFrame = play->gameplayFrames;
    if (!consecutive) {
        sHoldingB = false;
    }

    if (!SamusPowerBomb_CanLay(play)) {
        sHoldingB = false;
        if (bombsOn && CHECK_BTN_ALL(input.press.button, BTN_B)) {
            SamusBombs_TryDrop(player, play);
        }
        return;
    }

    if (CHECK_BTN_ALL(input.press.button, BTN_B)) {
        sHoldingB = true;
        sHoldFrames = 0;
        return;
    }
    if (!sHoldingB) {
        return;
    }
    if (CHECK_BTN_ALL(input.cur.button, BTN_B)) {
        if (++sHoldFrames >= POWER_BOMB_HOLD_FRAMES) {
            sHoldingB = false;
            SamusPowerBomb_Lay(player, play);
        } else if (sHoldFrames >= POWER_BOMB_CHARGE_SHOWN_FRAMES) {
            SpawnChargeSparkle(player, play);
        }
        return;
    }
    sHoldingB = false;
    if (bombsOn) {
        SamusBombs_TryDrop(player, play);
    }
}

bool SamusBombs_ConsumeBombJump(PlayState* play, const Vec3f& ballCenter) {
    bool caught = false;

    for (Actor* actor = play->actorCtx.actorLists[ACTORCAT_EXPLOSIVE].head; actor != nullptr; actor = actor->next) {
        if (!IsSamusBomb(*actor) || (actor->params != BOMB_EXPLOSION) || (actor->home.rot.z != 0)) {
            continue;
        }

        actor->home.rot.z = 1;
        const f32 dx = ballCenter.x - actor->world.pos.x;
        const f32 dz = ballCenter.z - actor->world.pos.z;
        const f32 dy = ballCenter.y - actor->world.pos.y;
        if ((sqrtf(dx * dx + dz * dz) < BOMB_JUMP_REACH_XZ) && (dy > BOMB_JUMP_REACH_BELOW) &&
            (dy < BOMB_JUMP_REACH_ABOVE)) {
            caught = true;
        }
    }
    return caught;
}

static void DrawFlareLayer(EnBom& bomb, PlayState* play, s32 layer, s32 spin, f32 scale, const char* dlName) {
    FrameInterpolation_RecordOpenChild(&bomb, layer);
    OPEN_DISPS(play->state.gfxCtx);

    Matrix_Push();
    Matrix_RotateZ(static_cast<f32>((spin & 0xFFFF) * (M_PI / 0x8000)), MTXMODE_APPLY);
    Matrix_Scale(scale, scale, scale, MTXMODE_APPLY);
    gSPMatrix(POLY_XLU_DISP++, MATRIX_NEWMTX(play->state.gfxCtx), G_MTX_NOPUSH | G_MTX_LOAD | G_MTX_MODELVIEW);
    gSPDisplayList(POLY_XLU_DISP++, ResourceMgr_LoadGfxByName(dlName));
    Matrix_Pop();

    CLOSE_DISPS(play->state.gfxCtx);
    FrameInterpolation_RecordCloseChild();
}

// A blue glow behind white-hot sparkles, pulsing faster as the fuse runs down.
static void DrawBombFlare(EnBom& bomb, PlayState* play) {
    const f32 fuseLeft = std::fmax(static_cast<f32>(bomb.timer) / BOMB_FUSE_FRAMES, 0.0f);
    const f32 pulseRate = 0.9f + 1.6f * (1.0f - fuseLeft);
    const f32 pulse = 0.5f + 0.5f * sinf(play->gameplayFrames * pulseRate);
    const f32 scale = 0.8f + 0.4f * pulse;
    const s32 spin = static_cast<s32>((play->gameplayFrames * static_cast<u32>(FLARE_SPIN_SPEED)) & 0xFFFF);

    Matrix_Push();
    Matrix_Translate(bomb.actor.world.pos.x, bomb.actor.world.pos.y + FLARE_HEIGHT, bomb.actor.world.pos.z,
                     MTXMODE_NEW);
    Matrix_Mult(&play->billboardMtxF, MTXMODE_APPLY);

    OPEN_DISPS(play->state.gfxCtx);
    Gfx_SetupDL_25Xlu(play->state.gfxCtx);
    gDPSetPrimColor(POLY_XLU_DISP++, 128, 128, 170, 225, 255, static_cast<u8>(200 + 55 * pulse));
    gDPSetEnvColor(POLY_XLU_DISP++, 0, 90, 255, 255);
    CLOSE_DISPS(play->state.gfxCtx);
    DrawFlareLayer(bomb, play, 0, spin / 3, HALO_SCALE * scale, gEffFlash1DL);
    DrawFlareLayer(bomb, play, 1, -spin / 4, HALO_SCALE * scale * 0.8f, gEffFlash1DL);

    OPEN_DISPS(play->state.gfxCtx);
    Gfx_SetupDL_25Xlu2(play->state.gfxCtx);
    gDPSetPrimColor(POLY_XLU_DISP++, 0, 0, 255, 255, 255, 255);
    gDPSetEnvColor(POLY_XLU_DISP++, 60, 150, 255, 255);
    CLOSE_DISPS(play->state.gfxCtx);
    DrawFlareLayer(bomb, play, 2, spin, FLARE_SCALE * scale, gEffSparklesDL);
    DrawFlareLayer(bomb, play, 3, spin * -3 / 2, FLARE_SCALE * scale * FLARE_INNER_SCALE, gEffSparklesDL);

    Matrix_Pop();
}

static void ReplaceBombDraw(va_list args, bool* should) {
    EnBom* bomb = va_arg(args, EnBom*);
    PlayState* play = va_arg(args, PlayState*);

    if (IsSamusBomb(bomb->actor)) {
        *should = false;
        DrawBombFlare(*bomb, play);
    }
}

static void SkipFuseEffects(va_list args, bool* should) {
    const EnBom* bomb = va_arg(args, EnBom*);

    if (IsSamusBomb(bomb->actor)) {
        *should = false;
    }
}

[[nodiscard]] static BossDodongo* FindInhalingDodongo(PlayState* play) {
    for (Actor* actor = play->actorCtx.actorLists[ACTORCAT_BOSS].head; actor != nullptr; actor = actor->next) {
        if (actor->id != ACTOR_BOSS_DODONGO) {
            continue;
        }
        BossDodongo* dodongo = reinterpret_cast<BossDodongo*>(actor);
        if ((dodongo->actionFunc == BossDodongo_Inhale) && (dodongo->unk_1AC >= INHALE_FIRST_FRAME) &&
            (dodongo->unk_1AC <= INHALE_LAST_FRAME)) {
            return dodongo;
        }
    }
    return nullptr;
}

static void PullTowardMouth(Vec3f& pos, BossDodongo& dodongo) {
    const f32 distance = Math_Vec3f_DistXYZ(&pos, &dodongo.mouthPos);
    const s16 yawFromDodongo = Math_Vec3f_Yaw(&dodongo.actor.world.pos, &pos);
    if ((distance > INHALE_REACH) || (distance <= 0.0f) ||
        (std::abs(static_cast<s16>(yawFromDodongo - dodongo.actor.shape.rot.y)) > INHALE_HALF_ANGLE)) {
        return;
    }
    const f32 step = std::fmin(INHALE_PULL_SPEED, distance) / distance;
    pos.x += (dodongo.mouthPos.x - pos.x) * step;
    pos.y += (dodongo.mouthPos.y - pos.y) * step;
    pos.z += (dodongo.mouthPos.z - pos.z) * step;
}

// Samus bombs hang where they were dropped, unless King Dodongo breathes them in.
static void HoldBombInPlace(void* actorPtr) {
    Actor& bomb = *static_cast<Actor*>(actorPtr);
    if (!IsSamusBomb(bomb) || (bomb.params != BOMB_BODY) || (bomb.update == nullptr)) {
        return;
    }
    if (BossDodongo* dodongo = FindInhalingDodongo(gPlayState)) {
        PullTowardMouth(bomb.home.pos, *dodongo);
    }
    bomb.world.pos = bomb.home.pos;
    bomb.velocity = { 0.0f, 0.0f, 0.0f };
    bomb.speedXZ = 0.0f;
}

static void RegisterSamusBombs() {
    COND_ID_HOOK(OnActorUpdate, ACTOR_EN_BOM, CVAR_PLAYABLE_SAMUS_VALUE, HoldBombInPlace);
    COND_VB_SHOULD(VB_DRAW_BOMB, CVAR_PLAYABLE_SAMUS_VALUE, { ReplaceBombDraw(args, should); });
    COND_VB_SHOULD(VB_SPAWN_BOMB_FUSE_EFFECTS, CVAR_PLAYABLE_SAMUS_VALUE, { SkipFuseEffects(args, should); });
}

static RegisterShipInitFunc initFunc(RegisterSamusBombs, { CVAR_PLAYABLE_SAMUS_NAME });
