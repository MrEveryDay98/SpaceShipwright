#include <array>
#include <optional>

#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/MorphBall.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusAbilities.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusAudio.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusBombs.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusBossBongo.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusBossBongoAttacks.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusDamageRules.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ShipInit.hpp"
#include "soh/frame_interpolation.h"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "overlays/actors/ovl_Boss_Sst/z_boss_sst.h"
#include "overlays/effects/ovl_Effect_Ss_HitMark/z_eff_ss_hitmark.h"
extern PlayState* gPlayState;
void BossSst_HeadReadyCharge(BossSst* head, PlayState* play);
void BossSst_HeadCharge(BossSst* head, PlayState* play);
void BossSst_HeadFrozenHand(BossSst* head, PlayState* play);
void BossSst_HeadStunned(BossSst* head, PlayState* play);
void BossSst_HeadVulnerable(BossSst* head, PlayState* play);
void BossSst_HandReadySlam(BossSst* hand, PlayState* play);
void BossSst_HandSlam(BossSst* hand, PlayState* play);
void BossSst_HandReadySweep(BossSst* hand, PlayState* play);
void BossSst_HandSweep(BossSst* hand, PlayState* play);
void BossSst_HandReadyPunch(BossSst* hand, PlayState* play);
void BossSst_HandReadyClap(BossSst* hand, PlayState* play);
void BossSst_HandClap(BossSst* hand, PlayState* play);
void BossSst_HandReadyGrab(BossSst* hand, PlayState* play);
void BossSst_HandGrab(BossSst* hand, PlayState* play);
void BossSst_HandCrush(BossSst* hand, PlayState* play);
}

// The hands' attacks run 1.3x as fast: an extra step of their action on 3 frames in 10, the same frames for both hands
// so a clap still meets. Resting after an impact, holding Samus, reeling and shaking keep vanilla time, and so does the
// punch, which stops at the first wall its collision check finds and could skip one with an extra step.
static constexpr u64 EXTRA_STEPS = 3;
static constexpr u64 STEP_PERIOD = 10;

// The eye floats out of reach with only a missile able to knock it down onto the drum, where it takes 2 a hit from any
// weapon, missiles included, 4 hits a window, for 24 health in all.
static constexpr u8 EYE_HIT_DAMAGE = 2;
static constexpr s32 HITS_PER_WINDOW = 4;
static constexpr s16 EYE_WINDOW_FRAMES = 90;

// A hand shrugs off hits until they add up to this much damage (3 Master Sword-tier beam hits), then reels as in
// vanilla. Freezing, and the blast that frees her from its grip, still work at once.
static constexpr s32 HAND_ARMOR = 6;
static constexpr s16 HAND_FLASH_FRAMES = 6;

// While the drum is cursed all of Bongo is tinted purple, since nothing lands on it then.
static constexpr Color_RGB8 CURSE_TINT = { 190, 90, 255 };
static constexpr f32 CURSE_TINT_AMOUNT = 0.6f;

// Gripped, she can only get out by curling into the ball and blasting the fist open with a bomb, pinned in the fist.
static constexpr f32 BOMB_PIN_REACH = 60.0f;

namespace {

struct Fight {
    BossSstActionFunc headAction = nullptr;
    s32 eyeHits = 0;
    std::array<s32, 2> handArmor = {};
    u32 gripFrame = 0;
    bool gripped = false;
    bool tinted = false;
    std::array<bool, 2> handUntargetable = {};
};

} // namespace

static Fight sFight;

[[nodiscard]] static bool IsActive() {
    return CVAR_PLAYABLE_SAMUS_VALUE && CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_VALUE;
}

[[nodiscard]] static bool IsHead(const BossSst& part) {
    return part.actor.params == BONGO_HEAD;
}

[[nodiscard]] static bool CanBombOut() {
    return (gPlayState != nullptr) && PlayableSamus_UsesSamusSkeleton(GET_PLAYER(gPlayState)->skelAnime) &&
           SamusAbilities_IsOn(SamusAbility::MorphBall);
}

bool SamusBossBongo_LetsBallLayBombs() {
    return IsActive() && sFight.gripped && (gPlayState != nullptr) &&
           (gPlayState->gameplayFrames - sFight.gripFrame <= 1);
}

[[nodiscard]] static bool IsExtraStepFrame() {
    const u64 frame = gPlayState->gameplayFrames;
    return ((frame + 1) * EXTRA_STEPS / STEP_PERIOD) != (frame * EXTRA_STEPS / STEP_PERIOD);
}

[[nodiscard]] static bool IsAttacking(const BossSst& hand) {
    const BossSstActionFunc action = hand.actionFunc;
    if ((action == BossSst_HandSlam) || (action == BossSst_HandClap)) {
        return (hand.timer == 0) && !hand.ready;
    }
    return (action == BossSst_HandReadySlam) || (action == BossSst_HandReadySweep) || (action == BossSst_HandSweep) ||
           (action == BossSst_HandReadyPunch) || (action == BossSst_HandReadyClap) ||
           (action == BossSst_HandReadyGrab) || (action == BossSst_HandGrab);
}

[[nodiscard]] static bool IsFloating(const BossSst& head) {
    const BossSstActionFunc action = head.actionFunc;
    return (action == BossSst_HeadReadyCharge) || (action == BossSst_HeadCharge) || (action == BossSst_HeadFrozenHand);
}

[[nodiscard]] static Vec3f ToVec3f(const Vec3s& v) {
    return { static_cast<f32>(v.x), static_cast<f32>(v.y), static_cast<f32>(v.z) };
}

static void Deflect(BossSst& head) {
    ColliderCylinder& collider = head.colliderCyl;
    Vec3f hitPos = ToVec3f(collider.info.bumper.hitPos);
    collider.base.acFlags &= ~AC_HIT;
    collider.info.bumperFlags &= ~BUMP_HIT;
    EffectSsHitMark_SpawnFixedScale(gPlayState, EFFECT_HITMARK_METAL, &hitPos);
    if (!SamusAudio_Play(SamusSfx::DudShot)) {
        Audio_PlayActorSound2(&head.actor, NA_SE_IT_SHIELD_REFLECT_SW);
    }
}

// Floating, the eye only falls to a missile; without missiles, any hit brings it down as in vanilla. Down on the drum,
// every weapon lands 2 until the window's hits are used up.
static void JudgeEyeHit(BossSst& head) {
    ColliderCylinder& collider = head.colliderCyl;
    if (!(collider.base.acFlags & AC_HIT) || (collider.info.acHitInfo == nullptr)) {
        return;
    }
    const bool grapple = collider.info.acHitInfo->toucher.dmgFlags & DMG_HOOKSHOT;
    const std::optional<SamusWeapon> weapon = SamusDamageRules_GetWeapon(collider.info.acHit);
    if (IsFloating(head)) {
        const bool missile = (weapon == SamusWeapon::Missile) || (weapon == SamusWeapon::SuperMissile);
        if (!missile && (grapple || weapon.has_value()) && SamusAbilities_Owns(SamusAbility::Missiles)) {
            Deflect(head);
        }
        return;
    }
    if ((head.actionFunc != BossSst_HeadVulnerable) || (!grapple && !weapon.has_value())) {
        return;
    }
    if (sFight.eyeHits >= HITS_PER_WINDOW) {
        Deflect(head);
        return;
    }
    head.actor.colChkInfo.damage = EYE_HIT_DAMAGE;
    head.actor.colChkInfo.damageEffect = 0;
    if (++sFight.eyeHits >= HITS_PER_WINDOW) {
        head.timer = 1;
    }
}

[[nodiscard]] static bool HoldsSamus(const BossSst& hand, const Player& player) {
    return ((hand.actionFunc == BossSst_HandGrab) || (hand.actionFunc == BossSst_HandCrush)) &&
           (player.actor.parent == &hand.actor) && (player.stateFlags2 & PLAYER_STATE2_GRABBED_BY_ENEMY);
}

[[nodiscard]] static Vec3f HandHitPos(const BossSst& hand) {
    const ColliderJntSph& collider = hand.colliderJntSph;
    for (s32 i = 0; i < collider.count; i++) {
        if (collider.elements[i].info.bumperFlags & BUMP_HIT) {
            return ToVec3f(collider.elements[i].info.bumper.hitPos);
        }
    }
    return hand.actor.focus.pos;
}

static void ShrugOff(BossSst& hand, bool shielded) {
    ColliderJntSph& collider = hand.colliderJntSph;
    Vec3f hitPos = HandHitPos(hand);
    collider.base.acFlags &= ~AC_HIT;
    for (s32 i = 0; i < collider.count; i++) {
        collider.elements[i].info.bumperFlags &= ~BUMP_HIT;
    }
    if (shielded) {
        EffectSsHitMark_SpawnFixedScale(gPlayState, EFFECT_HITMARK_METAL, &hitPos);
        if (!SamusAudio_Play(SamusSfx::DudShot)) {
            Audio_PlayActorSound2(&hand.actor, NA_SE_IT_SHIELD_REFLECT_SW);
        }
    } else {
        EffectSsHitMark_SpawnFixedScale(gPlayState, EFFECT_HITMARK_RED, &hitPos);
        Actor_SetColorFilter(&hand.actor, 0x4000, 255, 0, HAND_FLASH_FRAMES);
    }
}

// Ice and the blast inside the fist land at once; other hits bounce off while the drum is cursed and otherwise wear
// down the hand's armor first.
static void JudgeHandHit(BossSst& hand) {
    const ColliderJntSph& collider = hand.colliderJntSph;
    const CollisionCheckInfo& info = hand.actor.colChkInfo;
    if (!(collider.base.acFlags & AC_HIT) || (collider.base.colType == COLTYPE_HARD) ||
        ((info.damage == 0) && (info.damageEffect == 0))) {
        return;
    }
    s32& armor = sFight.handArmor[hand.actor.params];
    if (HoldsSamus(hand, *GET_PLAYER(gPlayState))) {
        armor = 0;
        return;
    }
    if (SamusBossBongoAttacks_IsDrumCursed()) {
        ShrugOff(hand, true);
        return;
    }
    armor += info.damage;
    if ((info.damageEffect == 3) || (armor >= HAND_ARMOR)) {
        armor = 0;
        return;
    }
    ShrugOff(hand, false);
}

static void BeforeBongoUpdate(void* actorPtr, bool*) {
    BossSst& part = *static_cast<BossSst*>(actorPtr);
    if (IsHead(part)) {
        JudgeEyeHit(part);
    } else {
        JudgeHandHit(part);
    }
}

static void PinBombs(PlayState* play, Vec3f ball) {
    for (Actor* actor = play->actorCtx.actorLists[ACTORCAT_EXPLOSIVE].head; actor != nullptr; actor = actor->next) {
        if (SamusBombs_IsSamusBomb(*actor) && (Math_Vec3f_DistXYZ(&actor->world.pos, &ball) < BOMB_PIN_REACH)) {
            actor->world.pos = ball;
            actor->velocity = { 0.0f, 0.0f, 0.0f };
            actor->speedXZ = 0.0f;
            actor->gravity = 0.0f;
        }
    }
}

// Mashing doesn't free her: vanilla's own grab clears the player's struggle counter the same way.
static void Grip(PlayState* play, const BossSst& hand) {
    Player& player = *GET_PLAYER(play);
    if (!CanBombOut() || !HoldsSamus(hand, player)) {
        return;
    }
    player.av2.actionVar2 = 0;
    const Vec3f ball = { hand.actor.world.pos.x, hand.actor.world.pos.y + MORPH_BALL_RADIUS, hand.actor.world.pos.z };
    MorphBall_GripAt(ball);
    if (MorphBall_IsActive()) {
        PinBombs(play, ball);
    }
    sFight.gripped = true;
    sFight.gripFrame = play->gameplayFrames;
}

[[nodiscard]] static std::array<BossSst*, 2> FindHands(PlayState* play) {
    std::array<BossSst*, 2> hands = {};
    for (Actor* actor = play->actorCtx.actorLists[ACTORCAT_BOSS].head; actor != nullptr; actor = actor->next) {
        if ((actor->id == ACTOR_BOSS_SST) &&
            ((actor->params == BONGO_LEFT_HAND) || (actor->params == BONGO_RIGHT_HAND))) {
            hands[actor->params] = reinterpret_cast<BossSst*>(actor);
        }
    }
    return hands;
}

static void UpdateHead(BossSst& head) {
    if ((sFight.headAction == BossSst_HeadStunned) && (head.actionFunc == BossSst_HeadVulnerable)) {
        head.timer = EYE_WINDOW_FRAMES;
        sFight.eyeHits = 0;
    }
    // Vanilla lets only sword-type hits reach the eye on the drum; missiles and bombs now land too.
    if (head.actionFunc == BossSst_HeadVulnerable) {
        head.colliderCyl.info.bumper.dmgFlags |= DMG_EXPLOSIVE;
    }
    sFight.headAction = head.actionFunc;
    std::array<BossSst*, 2> hands = FindHands(gPlayState);
    if ((hands[0] != nullptr) && (hands[1] != nullptr)) {
        SamusBossBongoAttacks_Update(gPlayState, head, hands.data());
    }
    if (SamusBossBongoAttacks_IsDrumCursed() && (head.actor.colChkInfo.health > 0)) {
        head.actor.flags |= ACTOR_FLAG_ATTENTION_ENABLED;
    }
}

// Through the curse only the eye can be targeted, so she can watch it for the beam; the hands get their targeting
// back as they had it.
static void HideHandFromTargeting(BossSst& hand) {
    bool& hidden = sFight.handUntargetable[hand.actor.params];
    if (SamusBossBongoAttacks_IsDrumCursed()) {
        if (hand.actor.flags & ACTOR_FLAG_ATTENTION_ENABLED) {
            hand.actor.flags &= ~ACTOR_FLAG_ATTENTION_ENABLED;
            hidden = true;
        }
    } else if (hidden) {
        hand.actor.flags |= ACTOR_FLAG_ATTENTION_ENABLED;
        hidden = false;
    }
}

static void UpdateHand(BossSst& hand) {
    if (IsAttacking(hand) && IsExtraStepFrame()) {
        hand.actionFunc(&hand, gPlayState);
    }
    Grip(gPlayState, hand);
    HideHandFromTargeting(hand);
}

static void UpdateBongo(void* actorPtr) {
    BossSst& part = *static_cast<BossSst*>(actorPtr);
    if (IsHead(part)) {
        UpdateHead(part);
    } else {
        UpdateHand(part);
    }
}

static void InitBongo(void* actorPtr) {
    BossSst& part = *static_cast<BossSst*>(actorPtr);
    if (IsHead(part)) {
        part.actor.colChkInfo.health = SAMUS_BONGO_EYE_HEALTH;
    }
}

static void TintBongo(void* actorPtr, bool* result) {
    sFight.tinted = false;
    const f32 strength = SamusBossBongoAttacks_CurseStrength();
    if (!*result || (strength <= 0.0f)) {
        return;
    }
    const u8 amount = static_cast<u8>(255 * CURSE_TINT_AMOUNT * strength);
    OPEN_DISPS(gPlayState->state.gfxCtx);
    gDPSetGrayscaleColor(POLY_OPA_DISP++, CURSE_TINT.r, CURSE_TINT.g, CURSE_TINT.b, amount);
    gSPGrayscale(POLY_OPA_DISP++, true);
    gDPSetGrayscaleColor(POLY_XLU_DISP++, CURSE_TINT.r, CURSE_TINT.g, CURSE_TINT.b, amount);
    gSPGrayscale(POLY_XLU_DISP++, true);
    CLOSE_DISPS(gPlayState->state.gfxCtx);
    sFight.tinted = true;
}

static void UntintBongo() {
    if (!sFight.tinted) {
        return;
    }
    sFight.tinted = false;
    OPEN_DISPS(gPlayState->state.gfxCtx);
    gSPGrayscale(POLY_OPA_DISP++, false);
    gSPGrayscale(POLY_XLU_DISP++, false);
    CLOSE_DISPS(gPlayState->state.gfxCtx);
}

static void DrawBongo(void* actorPtr) {
    UntintBongo();
    const BossSst& part = *static_cast<BossSst*>(actorPtr);
    if (IsHead(part)) {
        SamusBossBongoAttacks_DrawEyeOverlay(gPlayState, part, IsFloating(part) && (part.actor.colChkInfo.health > 0));
    } else {
        SamusBossBongoAttacks_Draw(gPlayState, part);
    }
}

static void ResetFight() {
    sFight = {};
    SamusBossBongoAttacks_Reset();
}

static void OnBongoSceneInit(int16_t) {
    ResetFight();
}

static void RegisterSamusBossBongo() {
    const bool active = IsActive();
    ResetFight();
    COND_ID_HOOK(OnActorInit, ACTOR_BOSS_SST, active, InitBongo);
    COND_ID_HOOK(ShouldActorUpdate, ACTOR_BOSS_SST, active, BeforeBongoUpdate);
    COND_ID_HOOK(OnActorUpdate, ACTOR_BOSS_SST, active, UpdateBongo);
    COND_ID_HOOK(ShouldActorDraw, ACTOR_BOSS_SST, active, TintBongo);
    COND_ID_HOOK(OnActorDraw, ACTOR_BOSS_SST, active, DrawBongo);
    COND_HOOK(OnSceneInit, active, OnBongoSceneInit);
    COND_VB_SHOULD(VB_BONGO_BONGO_CRUSH_PLAYER, active, {
        if (CanBombOut()) {
            *should = true;
        }
    });
}

static RegisterShipInitFunc initFunc(RegisterSamusBossBongo,
                                     { CVAR_PLAYABLE_SAMUS_NAME, CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_NAME });
