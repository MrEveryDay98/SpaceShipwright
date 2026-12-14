#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <unordered_map>
#include <vector>

#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/ActorDB.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/MorphBall.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusBeam.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusDamageRules.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ShipInit.hpp"
#include "soh/cvar_prefixes.h"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "overlays/effects/ovl_Effect_Ss_HitMark/z_eff_ss_hitmark.h"
extern PlayState* gPlayState;
void Player_Action_808502D0(Player* thisx, PlayState* play);
void Player_Action_80844AF4(Player* thisx, PlayState* play);
void Player_Action_8084411C(Player* thisx, PlayState* play);
void Player_Action_Roll(Player* thisx, PlayState* play);
}

// It mirrors her: backing off, it backs off too and throws sword beams; closing in, it lunges at her.
static constexpr f32 MIRROR_SPEED = 2.0f;
static constexpr f32 MIRROR_SMOOTHING = 0.25f;
static constexpr s16 MIRROR_HOLD_FRAMES = 20;
static constexpr f32 BACKFLIP_DISTANCE = 220.0f;
static constexpr s16 BACKFLIP_COOLDOWN_FRAMES = 40;
static constexpr f32 BACK_FLOOR_CHECK = 90.0f;
static constexpr s16 BACK_STRAFE_ANGLE = 0x2800;
static constexpr s16 MIN_STRAFE_FRAMES = 30;
static constexpr f32 STRAFE_FRAMES_RANGE = 30.0f;
// Sword beams: flat slash waves thrown with a horizontal slash, at her waist so she can jump over or roll under them.
static constexpr f32 WAVE_MIN_DISTANCE = 140.0f;
static constexpr f32 WAVE_MAX_DISTANCE = 600.0f;
static constexpr s16 WAVE_COOLDOWN_FRAMES = 30;
static constexpr s16 RIPOSTE_READY_FRAMES = 15;
static constexpr f32 LONG_RANGE_DISTANCE = 300.0f;
static constexpr f32 LONG_RANGE_WAVE_CHANCE = 0.08f;
static constexpr f32 WAVE_SPEED = 18.0f;
static constexpr s16 WAVE_LIFE_FRAMES = 30;
static constexpr f32 WAVE_HEIGHT = 35.0f;
static constexpr f32 WAVE_FORWARD = 30.0f;
static constexpr f32 WAVE_HALF_WIDTH = 55.0f;
static constexpr f32 WAVE_TIP_LAG = 25.0f;
static constexpr u8 WAVE_DAMAGE = 8;
static constexpr f32 MAX_LEAD_FRAMES = 12.0f;
// Up close it slashes on a cadence instead of only backflipping away while it fades in.
static constexpr f32 MELEE_REACH = 85.0f;
static constexpr f32 MAX_MELEE_HEIGHT = 50.0f;
static constexpr s16 MIN_MELEE_COOLDOWN_FRAMES = 14;
static constexpr f32 MELEE_COOLDOWN_RANGE = 8.0f;
static constexpr s16 BACKFLIP_INVINCIBILITY = 10;
// The Space Jump: it leaps to her height when she's in the air, steers at her and jump-slashes, and can jump again
// once at the top if she's still above it. Lunges are the same leap along the ground.
static constexpr f32 ANTI_AIR_MIN_RISE = 40.0f;
static constexpr f32 ANTI_AIR_MAX_RISE = 260.0f;
static constexpr f32 ANTI_AIR_MAX_DISTANCE = 300.0f;
static constexpr f32 ANTI_AIR_CHANCE = 0.25f;
static constexpr f32 LUNGE_MIN_DISTANCE = 130.0f;
static constexpr f32 LUNGE_MAX_DISTANCE = 280.0f;
static constexpr f32 MAX_LUNGE_HEIGHT = 60.0f;
static constexpr f32 ADVANCE_LUNGE_CHANCE = 0.15f;
static constexpr f32 NEUTRAL_LUNGE_CHANCE = 0.03f;
static constexpr s16 LEAP_COOLDOWN_FRAMES = 50;
static constexpr f32 LEAP_TARGET_HEIGHT = 25.0f;
static constexpr f32 MIN_LEAP_LAUNCH_SPEED = 10.0f;
static constexpr f32 MAX_LEAP_LAUNCH_SPEED = 28.0f;
static constexpr f32 LUNGE_LAUNCH_SPEED = 10.0f;
static constexpr f32 LEAP_LANDING_GAP = 50.0f;
static constexpr f32 MAX_LEAP_SPEED = 16.0f;
static constexpr s16 LEAP_STEER = 0x1000;
static constexpr f32 AIR_SLASH_REACH = 90.0f;
static constexpr f32 AIR_SLASH_HEIGHT = 60.0f;
static constexpr f32 SPACE_JUMP_MIN_RISE = 50.0f;
static constexpr f32 SPACE_JUMP_MAX_DISTANCE = 160.0f;
static constexpr u8 MAX_SPACE_JUMPS = 1;
// Uncharged shots are dodged, except while it recovers from its own attack or leap; those shots land.
static constexpr s16 RECOVERY_FRAMES = 10;
static constexpr s16 LANDING_RECOVERY_FRAMES = 8;
static constexpr u32 SHOT_MEMORY_FRAMES = 40;
static constexpr f32 FLOOR_CHECK_STEP = 50.0f;
static constexpr f32 FLOOR_PROBE_HEIGHT = 50.0f;
static constexpr f32 MAX_FLOOR_STEP = 60.0f;

static EffectBlureInit2 sWaveTrailInit = {
    0, 8, 0, { 255, 220, 255, 255 }, { 150, 0, 200, 160 },  { 120, 0, 160, 0 }, { 40, 0, 80, 0 }, 5,
    0, 2, 0, { 255, 255, 255, 255 }, { 255, 255, 255, 64 }, TRAIL_TYPE_REST,
};

static ColliderQuadInit sWaveColliderInit = {
    { COLTYPE_NONE, AT_ON | AT_TYPE_ENEMY, AC_NONE, OC1_NONE, OC2_NONE, COLSHAPE_QUAD },
    { ELEMTYPE_UNK0,
      { 0xFFCFFFFF, 0x00, WAVE_DAMAGE },
      { 0xFFCFFFFF, 0x00, 0x00 },
      TOUCH_ON | TOUCH_NEAREST | TOUCH_SFX_NORMAL,
      BUMP_NONE,
      OCELEM_NONE },
    { { { 0.0f, 0.0f, 0.0f }, { 0.0f, 0.0f, 0.0f }, { 0.0f, 0.0f, 0.0f }, { 0.0f, 0.0f, 0.0f } } },
};

enum class Mirror { Neutral, Retreat, Advance };
namespace {

enum class Leap { None, Pending, Airborne, Slashing };

struct DarkLinkState {
    f32 retreatSpeed = 0.0f;
    s16 retreatHold = 0;
    s16 advanceHold = 0;
    s16 waveCooldown = 0;
    s16 meleeCooldown = 0;
    s16 leapCooldown = 0;
    s16 backflipCooldown = 0;
    s16 strafeTimer = 0;
    bool strafeLeft = false;
    s16 recovery = 0;
    bool riposte = false;
    bool dodgeStarted = false;
    bool attackInjected = false;
    bool throwing = false;
    bool waveThrown = false;
    Leap leap = Leap::None;
    bool antiAir = false;
    u8 spaceJumps = 0;
    PlayerActionFunc previousAction = nullptr;
    std::vector<std::pair<const Actor*, u32>> landingShots;
};

} // namespace

typedef struct DarkLinkWave {
    Actor actor;
    ColliderQuad collider;
    std::array<s32, 2> trails;
    s16 timer;
    bool reflected;
    Vec3f prevCenter;
    Vec3f prevLeft;
    Vec3f prevRight;
} DarkLinkWave;

static std::unordered_map<const Actor*, DarkLinkState> sStates;

[[nodiscard]] static bool IsActive() {
    return CVAR_PLAYABLE_SAMUS_VALUE && CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_VALUE;
}

[[nodiscard]] static f32 Gravity(const Actor& actor) {
    return (actor.gravity < 0.0f) ? -actor.gravity : 1.0f;
}

[[nodiscard]] static bool HasFloorToward(const Actor& actor, s16 yaw, f32 distance) {
    for (f32 step = FLOOR_CHECK_STEP;; step += FLOOR_CHECK_STEP) {
        const f32 reach = std::min(step, distance);
        Vec3f point = { actor.world.pos.x + Math_SinS(yaw) * reach, actor.world.pos.y + FLOOR_PROBE_HEIGHT,
                        actor.world.pos.z + Math_CosS(yaw) * reach };
        CollisionPoly* poly;
        const f32 floor = BgCheck_EntityRaycastFloor1(&gPlayState->colCtx, &poly, &point);
        if ((floor <= BGCHECK_Y_MIN + 1.0f) || (fabsf(floor - actor.floorHeight) > MAX_FLOOR_STEP)) {
            return false;
        }
        if (reach >= distance) {
            return true;
        }
    }
}

[[nodiscard]] static bool IsAirborne(const Player& player) {
    return !(player.actor.bgCheckFlags & BGCHECKFLAG_GROUND) &&
           !(player.stateFlags1 & (PLAYER_STATE1_HANGING_OFF_LEDGE | PLAYER_STATE1_CLIMBING_LEDGE |
                                   PLAYER_STATE1_CLIMBING_LADDER | PLAYER_STATE1_IN_WATER | PLAYER_STATE1_DEAD)) &&
           !(player.stateFlags2 & PLAYER_STATE2_UNDERWATER);
}

[[nodiscard]] static bool IsAttacking(const Player& darkLink) {
    return (darkLink.meleeWeaponState != 0) || (darkLink.actionFunc == Player_Action_808502D0) ||
           (darkLink.actionFunc == Player_Action_80844AF4);
}

// Mid-swing, just after one, or committed to a leap: shots fired now land.
[[nodiscard]] static bool IsRecovering(const Player& darkLink, const DarkLinkState& state) {
    return (state.recovery > 0) || IsAttacking(darkLink) || (state.leap != Leap::None) ||
           (!(darkLink.actor.bgCheckFlags & BGCHECKFLAG_GROUND) && !(darkLink.stateFlags2 & PLAYER_STATE2_HOPPING));
}

[[nodiscard]] static bool IsBusy(const Player& darkLink) {
    return !(darkLink.actor.bgCheckFlags & BGCHECKFLAG_GROUND) || IsAttacking(darkLink) ||
           (darkLink.actionFunc == Player_Action_Roll) || (darkLink.actionFunc == Player_Action_8084411C) ||
           (darkLink.stateFlags2 & PLAYER_STATE2_HOPPING);
}

// Vanilla holds Z only while it's fighting and locked onto her, so the override never runs while it waits, reels from
// a hit, fades away, is frozen, or shields from magic.
[[nodiscard]] static bool CanAct(const Player& darkLink, const Input& input, Player& samus) {
    return CHECK_BTN_ALL(input.cur.button, BTN_Z) &&
           CHECK_FLAG_ALL(darkLink.actor.flags, ACTOR_FLAG_ATTENTION_ENABLED | ACTOR_FLAG_HOSTILE) &&
           (darkLink.actor.colChkInfo.health > 0) && (darkLink.invincibilityTimer >= 0) &&
           !(darkLink.stateFlags1 & PLAYER_STATE1_DAMAGED) &&
           !(darkLink.stateFlags3 & PLAYER_STATE3_PAUSE_ACTION_FUNC) && (darkLink.csAction == 0) &&
           !(samus.stateFlags1 & PLAYER_STATE1_DEAD) && !Player_InBlockingCsMode(gPlayState, &samus);
}

[[nodiscard]] static Mirror GetMirror(const DarkLinkState& state) {
    if (state.retreatHold > 0) {
        return Mirror::Retreat;
    }
    return (state.advanceHold > 0) ? Mirror::Advance : Mirror::Neutral;
}

[[nodiscard]] static Vec3f LeadTarget(Actor& from, Player& samus, f32 speed) {
    const f32 frames = std::min(Actor_WorldDistXZToActor(&from, &samus.actor) / speed, MAX_LEAD_FRAMES);
    Vec3f target = samus.actor.world.pos;
    target.x += (samus.actor.world.pos.x - samus.actor.prevPos.x) * frames;
    target.z += (samus.actor.world.pos.z - samus.actor.prevPos.z) * frames;
    return target;
}

// The stick is given in world yaw and turned camera-relative, as vanilla does for its own stick.
static void SetStick(Input& input, s16 worldYaw, f32 tilt) {
    const s16 cameraRelative = Play_GetCamera(gPlayState, 0)->camDir.y - worldYaw;
    input.cur.stick_x = static_cast<s8>(tilt * Math_SinS(cameraRelative));
    input.cur.stick_y = static_cast<s8>(tilt * Math_CosS(cameraRelative));
    PadUtils_UpdateRelXY(&input);
    if (CVarGetInteger(CVAR_ENHANCEMENT("MirroredWorld"), 0)) {
        input.rel.stick_x *= -1;
    }
}

static void SetButtons(Input& input, u16 pressed) {
    input.cur.button = BTN_Z | pressed;
    input.press.button = (input.press.button & BTN_Z) | pressed;
}

[[nodiscard]] static Actor* FindDarkLink(Vec3f near) {
    Actor* closest = nullptr;
    f32 closestDistance = 0.0f;
    for (const s32 category : { ACTORCAT_BOSS, ACTORCAT_ENEMY }) {
        for (Actor* actor = gPlayState->actorCtx.actorLists[category].head; actor != nullptr; actor = actor->next) {
            if ((actor->id != ACTOR_EN_TORCH2) || (actor->update == nullptr)) {
                continue;
            }
            const f32 distance = Math_Vec3f_DistXYZ(&actor->world.pos, &near);
            if ((closest == nullptr) || (distance < closestDistance)) {
                closest = actor;
                closestDistance = distance;
            }
        }
    }
    return closest;
}

static void Wave_Tips(const DarkLinkWave& wave, Vec3f& left, Vec3f& right) {
    const Vec3f& center = wave.actor.world.pos;
    const s16 yaw = wave.actor.world.rot.y;
    const f32 sideX = Math_CosS(yaw) * WAVE_HALF_WIDTH;
    const f32 sideZ = -Math_SinS(yaw) * WAVE_HALF_WIDTH;
    const f32 backX = -Math_SinS(yaw) * WAVE_TIP_LAG;
    const f32 backZ = -Math_CosS(yaw) * WAVE_TIP_LAG;
    left = { center.x + sideX + backX, center.y, center.z + sideZ + backZ };
    right = { center.x - sideX + backX, center.y, center.z - sideZ + backZ };
}

static void Wave_Init(Actor* thisx, PlayState* play) {
    DarkLinkWave& wave = *reinterpret_cast<DarkLinkWave*>(thisx);
    Collider_InitQuad(play, &wave.collider);
    Collider_SetQuad(play, &wave.collider, thisx, &sWaveColliderInit);
    for (s32& trail : wave.trails) {
        Effect_Add(play, &trail, EFFECT_BLURE2, 0, 0, &sWaveTrailInit);
    }
    thisx->shape.rot = thisx->world.rot;
    thisx->speedXZ = WAVE_SPEED;
    thisx->gravity = 0.0f;
    wave.timer = WAVE_LIFE_FRAMES;
    wave.reflected = false;
    wave.prevCenter = thisx->world.pos;
    Wave_Tips(wave, wave.prevLeft, wave.prevRight);
    Audio_PlayActorSound2(thisx, NA_SE_IT_ROLLING_CUT_LV1);
}

static void Wave_Destroy(Actor* thisx, PlayState* play) {
    DarkLinkWave& wave = *reinterpret_cast<DarkLinkWave*>(thisx);
    for (const s32 trail : wave.trails) {
        Effect_Delete(play, trail);
    }
    Collider_DestroyQuad(play, &wave.collider);
}

// Off her shield (a parry or the Prism Lens), it turns back at Dark Link and hurts him like a sword.
static void Wave_Reflect(DarkLinkWave& wave, PlayState* play) {
    Collider_ResetQuadAT(play, &wave.collider.base);
    wave.collider.base.atFlags = static_cast<u8>((wave.collider.base.atFlags & ~AT_TYPE_ENEMY) | AT_TYPE_PLAYER);
    wave.collider.info.toucher.dmgFlags = DMG_SLASH_MASTER;
    Actor* darkLink = FindDarkLink(wave.actor.world.pos);
    wave.actor.world.rot.y = (darkLink != nullptr) ? Actor_WorldYawTowardActor(&wave.actor, darkLink)
                                                   : static_cast<s16>(wave.actor.world.rot.y + 0x8000);
    wave.actor.shape.rot.y = wave.actor.world.rot.y;
    wave.timer = WAVE_LIFE_FRAMES;
    wave.reflected = true;
    for (const s32 trail : wave.trails) {
        if (auto* blure = static_cast<EffectBlure*>(Effect_GetByIndex(trail))) {
            EffectBlure_AddSpace(blure);
        }
    }
    Wave_Tips(wave, wave.prevLeft, wave.prevRight);
    Audio_PlayActorSound2(&wave.actor, NA_SE_IT_SHIELD_REFLECT_SW);
}

static void Wave_Burst(DarkLinkWave& wave, PlayState* play) {
    EffectSsHitMark_SpawnFixedScale(play, EFFECT_HITMARK_RED, &wave.actor.world.pos);
    Actor_Kill(&wave.actor);
}

static void Wave_Update(Actor* thisx, PlayState* play) {
    DarkLinkWave& wave = *reinterpret_cast<DarkLinkWave*>(thisx);
    ColliderQuad& collider = wave.collider;
    const Player& samus = *GET_PLAYER(play);
    if (!wave.reflected && (collider.base.atFlags & AT_BOUNCED) && (collider.base.at == &samus.actor)) {
        Wave_Reflect(wave, play);
    } else if (collider.base.atFlags & AT_HIT) {
        Wave_Burst(wave, play);
        return;
    }
    if (DECR(wave.timer) == 0) {
        Actor_Kill(thisx);
        return;
    }

    Actor_MoveXZGravity(thisx);
    Vec3f wallHit;
    CollisionPoly* poly;
    s32 bgId;
    if (BgCheck_EntityLineTest1(&play->colCtx, &wave.prevCenter, &thisx->world.pos, &wallHit, &poly, true, true, false,
                                true, &bgId)) {
        thisx->world.pos = wallHit;
        Wave_Burst(wave, play);
        return;
    }

    Vec3f left;
    Vec3f right;
    Wave_Tips(wave, left, right);
    Collider_SetQuadVertices(&collider, &left, &right, &wave.prevLeft, &wave.prevRight);
    CollisionCheck_SetAT(play, &play->colChkCtx, &collider.base);
    Vec3f center = thisx->world.pos;
    if (auto* trail = static_cast<EffectBlure*>(Effect_GetByIndex(wave.trails[0]))) {
        EffectBlure_AddVertex(trail, &center, &left);
    }
    if (auto* trail = static_cast<EffectBlure*>(Effect_GetByIndex(wave.trails[1]))) {
        EffectBlure_AddVertex(trail, &center, &right);
    }
    wave.prevCenter = center;
    wave.prevLeft = left;
    wave.prevRight = right;
}

static s16 Wave_GetActorId() {
    static std::optional<s16> sActorId;

    if (!sActorId.has_value()) {
        ActorDBInit init;
        init.name = "En_Samus_Dark_Link_Wave";
        init.desc = "Samus Dark Link Sword Beam";
        init.category = ACTORCAT_MISC;
        init.flags = ACTOR_FLAG_UPDATE_CULLING_DISABLED | ACTOR_FLAG_DRAW_CULLING_DISABLED;
        init.objectId = OBJECT_GAMEPLAY_KEEP;
        init.instanceSize = sizeof(DarkLinkWave);
        init.init = Wave_Init;
        init.destroy = Wave_Destroy;
        init.update = Wave_Update;
        sActorId = static_cast<s16>(ActorDB::Instance->AddEntry(init).entry.id);
    }
    return *sActorId;
}

static void ThrowWave(Player& darkLink, Player& samus) {
    Actor& actor = darkLink.actor;
    Vec3f target = LeadTarget(actor, samus, WAVE_SPEED);
    const s16 yaw = Actor_WorldYawTowardPoint(&actor, &target);
    const Vec3f origin = { actor.world.pos.x + Math_SinS(yaw) * WAVE_FORWARD, actor.world.pos.y + WAVE_HEIGHT,
                           actor.world.pos.z + Math_CosS(yaw) * WAVE_FORWARD };
    Actor_Spawn(&gPlayState->actorCtx, gPlayState, Wave_GetActorId(), origin.x, origin.y, origin.z, 0, yaw, 0, 0);
}

// Charged shots and missiles always land, as do shots fired while it recovers. Arrows and the hookshot are vanilla.
static void DecideDodge(va_list args, bool* should) {
    Player& darkLink = *va_arg(args, Player*);
    const Actor* projectile = va_arg(args, Actor*);
    if (!*should || (projectile == nullptr) || (projectile->id != SamusBeam_GetActorId())) {
        return;
    }
    DarkLinkState& state = sStates[&darkLink.actor];
    const bool remembered = std::any_of(state.landingShots.begin(), state.landingShots.end(),
                                        [projectile](const auto& entry) { return entry.first == projectile; });
    if (remembered || SamusDamageRules_BreaksGuard(projectile)) {
        *should = false;
        return;
    }
    if (IsRecovering(darkLink, state)) {
        state.landingShots.emplace_back(projectile, gPlayState->gameplayFrames);
        *should = false;
        return;
    }
    if ((darkLink.invincibilityTimer == 0) && (darkLink.actor.bgCheckFlags & BGCHECKFLAG_GROUND)) {
        state.dodgeStarted = true;
    }
}

static void UpdateMirror(Player& darkLink, DarkLinkState& state, Player& samus) {
    const s16 yaw = Actor_WorldYawTowardActor(&darkLink.actor, &samus.actor);
    const f32 away = (samus.actor.world.pos.x - samus.actor.prevPos.x) * Math_SinS(yaw) +
                     (samus.actor.world.pos.z - samus.actor.prevPos.z) * Math_CosS(yaw);
    state.retreatSpeed += (away - state.retreatSpeed) * MIRROR_SMOOTHING;
    if (state.retreatSpeed > MIRROR_SPEED) {
        state.retreatHold = MIRROR_HOLD_FRAMES;
        state.advanceHold = 0;
    } else if (state.retreatSpeed < -MIRROR_SPEED) {
        state.advanceHold = MIRROR_HOLD_FRAMES;
        state.retreatHold = 0;
    }
}

static void Press(Input& input, DarkLinkState& state, s16 stickYaw, f32 tilt, u16 pressed) {
    SetStick(input, stickYaw, tilt);
    SetButtons(input, pressed);
    if (pressed & BTN_B) {
        state.attackInjected = true;
    }
}

static void StartWave(Input& input, DarkLinkState& state, s16 yaw) {
    const s16 side = (Rand_ZeroOne() < 0.5f) ? 0x4000 : -0x4000;
    Press(input, state, yaw + side, 127.0f, BTN_B);
    state.throwing = true;
    state.waveThrown = false;
    state.waveCooldown = WAVE_COOLDOWN_FRAMES;
    state.riposte = false;
}

static void StartLeap(Input& input, DarkLinkState& state, s16 yaw, bool antiAir) {
    Press(input, state, yaw, 0.0f, BTN_A);
    state.leap = Leap::Pending;
    state.antiAir = antiAir;
    state.spaceJumps = 0;
    state.leapCooldown = LEAP_COOLDOWN_FRAMES;
}

// Vanilla rolls toward her; it backflips if she's backing off and sidesteps if she's holding still.
static void SteerDodge(const Player& darkLink, Input& input, const DarkLinkState& state, s16 yaw) {
    switch (GetMirror(state)) {
        case Mirror::Advance:
            return;
        case Mirror::Retreat:
            if (HasFloorToward(darkLink.actor, yaw + 0x8000, BACK_FLOOR_CHECK)) {
                SetStick(input, yaw + 0x8000, 127.0f);
                return;
            }
            break;
        case Mirror::Neutral:
            break;
    }
    const s16 side = (Rand_ZeroOne() < 0.5f) ? 0x4000 : -0x4000;
    for (const s16 hop : { side, static_cast<s16>(-side) }) {
        if (HasFloorToward(darkLink.actor, yaw + hop, BACK_FLOOR_CHECK)) {
            SetStick(input, yaw + hop, 127.0f);
            return;
        }
    }
}

[[nodiscard]] static bool ReadyToAirSlash(Player& darkLink, const DarkLinkState& state, Player& samus) {
    const f32 distance = Actor_WorldDistXZToActor(&darkLink.actor, &samus.actor);
    const f32 height = fabsf(samus.actor.world.pos.y - darkLink.actor.world.pos.y);
    if ((distance < AIR_SLASH_REACH) && (height < AIR_SLASH_HEIGHT)) {
        return true;
    }
    const f32 rise = samus.actor.world.pos.y - darkLink.actor.world.pos.y;
    return (darkLink.actor.velocity.y <= 0.0f) && (distance < AIR_SLASH_REACH + LEAP_LANDING_GAP) &&
           (!state.antiAir || (rise < SPACE_JUMP_MIN_RISE) || (state.spaceJumps >= MAX_SPACE_JUMPS));
}

static void Retreat(const Player& darkLink, Input& input, DarkLinkState& state, s16 yaw, f32 distance) {
    const bool floorBehind = HasFloorToward(darkLink.actor, yaw + 0x8000, BACK_FLOOR_CHECK);
    if ((distance < BACKFLIP_DISTANCE) && (state.backflipCooldown == 0) && floorBehind) {
        Press(input, state, yaw + 0x8000, 127.0f, BTN_A);
        state.backflipCooldown = BACKFLIP_COOLDOWN_FRAMES;
        state.riposte = true;
        return;
    }
    if ((state.waveCooldown == 0) && (distance >= WAVE_MIN_DISTANCE) && (distance <= WAVE_MAX_DISTANCE)) {
        StartWave(input, state, yaw);
        return;
    }
    if (DECR(state.strafeTimer) == 0) {
        state.strafeLeft = !state.strafeLeft;
        state.strafeTimer = MIN_STRAFE_FRAMES + static_cast<s16>(Rand_ZeroOne() * STRAFE_FRAMES_RANGE);
    }
    const s16 side = state.strafeLeft ? BACK_STRAFE_ANGLE : -BACK_STRAFE_ANGLE;
    Press(input, state, floorBehind ? (yaw + 0x8000 + side) : (yaw + (state.strafeLeft ? 0x4000 : -0x4000)), 127.0f, 0);
}

static void SteerInput(va_list args) {
    Player& darkLink = *va_arg(args, Player*);
    Input& input = *va_arg(args, Input*);
    DarkLinkState& state = sStates[&darkLink.actor];
    const bool dodgeStarted = state.dodgeStarted;
    state.dodgeStarted = false;
    state.attackInjected = false;
    Player& samus = *GET_PLAYER(gPlayState);
    if (!CanAct(darkLink, input, samus)) {
        return;
    }
    const s16 yaw = Actor_WorldYawTowardActor(&darkLink.actor, &samus.actor);
    const f32 distance = Actor_WorldDistXZToActor(&darkLink.actor, &samus.actor);
    const f32 rise = samus.actor.world.pos.y - darkLink.actor.world.pos.y;

    if (dodgeStarted) {
        SteerDodge(darkLink, input, state, yaw);
        state.riposte = true;
        return;
    }
    if (state.leap == Leap::Airborne) {
        Vec3f target = LeadTarget(darkLink.actor, samus, MAX_LEAP_SPEED);
        const s16 leadYaw = Actor_WorldYawTowardPoint(&darkLink.actor, &target);
        if (ReadyToAirSlash(darkLink, state, samus)) {
            Press(input, state, leadYaw, 127.0f, BTN_B);
            state.leap = Leap::Slashing;
        } else {
            Press(input, state, leadYaw, 127.0f, 0);
        }
        return;
    }
    if (IsBusy(darkLink) || (state.leap != Leap::None)) {
        return;
    }

    if (IsAirborne(samus) && (rise >= ANTI_AIR_MIN_RISE) && (rise <= ANTI_AIR_MAX_RISE) &&
        (distance <= ANTI_AIR_MAX_DISTANCE) && (state.leapCooldown == 0) && (Rand_ZeroOne() < ANTI_AIR_CHANCE) &&
        HasFloorToward(darkLink.actor, yaw, distance)) {
        StartLeap(input, state, yaw, true);
        return;
    }
    if ((distance <= MELEE_REACH) && (fabsf(rise) < MAX_MELEE_HEIGHT)) {
        if (state.meleeCooldown == 0) {
            // A vertical chop reaches the morph ball; a horizontal slash would pass over it.
            const f32 roll = Rand_ZeroOne();
            const bool chop = MorphBall_IsActive() || (roll < 1.0f / 3.0f);
            Press(input, state, yaw + ((roll < 2.0f / 3.0f) ? 0x4000 : -0x4000), chop ? 0.0f : 127.0f, BTN_B);
            state.meleeCooldown = MIN_MELEE_COOLDOWN_FRAMES + static_cast<s16>(Rand_ZeroOne() * MELEE_COOLDOWN_RANGE);
        }
        return;
    }
    if (state.riposte && (state.waveCooldown <= RIPOSTE_READY_FRAMES) && (distance >= WAVE_MIN_DISTANCE) &&
        (distance <= WAVE_MAX_DISTANCE)) {
        StartWave(input, state, yaw);
        return;
    }
    state.riposte = false;

    const Mirror mirror = GetMirror(state);
    if (mirror == Mirror::Retreat) {
        Retreat(darkLink, input, state, yaw, distance);
        return;
    }
    if ((distance >= LUNGE_MIN_DISTANCE) && (distance <= LUNGE_MAX_DISTANCE) && (fabsf(rise) < MAX_LUNGE_HEIGHT) &&
        (state.leapCooldown == 0) &&
        (Rand_ZeroOne() < ((mirror == Mirror::Advance) ? ADVANCE_LUNGE_CHANCE : NEUTRAL_LUNGE_CHANCE)) &&
        HasFloorToward(darkLink.actor, yaw, distance)) {
        StartLeap(input, state, yaw, false);
        return;
    }
    if ((mirror == Mirror::Neutral) && (distance > LONG_RANGE_DISTANCE) && (distance <= WAVE_MAX_DISTANCE) &&
        (state.waveCooldown == 0) && (Rand_ZeroOne() < LONG_RANGE_WAVE_CHANCE)) {
        StartWave(input, state, yaw);
    }
}

// Reaches her height at the top of the leap, or lands just short of her on a lunge.
static void SteerLeap(Player& darkLink, const DarkLinkState& state, Player& samus) {
    Actor& actor = darkLink.actor;
    const f32 fall = Gravity(actor);
    f32 frames;
    if (state.antiAir && (actor.velocity.y > 0.0f)) {
        frames = actor.velocity.y / fall;
    } else {
        const f32 height = std::max(actor.world.pos.y - actor.floorHeight, 0.0f);
        frames = (actor.velocity.y + sqrtf(SQ(actor.velocity.y) + 2.0f * fall * height)) / fall;
    }
    Vec3f target = LeadTarget(actor, samus, MAX_LEAP_SPEED);
    const f32 distance = Actor_WorldDistXZToPoint(&actor, &target) - LEAP_LANDING_GAP;
    Math_SmoothStepToS(&darkLink.yaw, Actor_WorldYawTowardPoint(&actor, &target), 1, LEAP_STEER, 0);
    actor.world.rot.y = darkLink.yaw;
    darkLink.linearVelocity = std::clamp(distance / std::max(frames, 1.0f), 0.0f, MAX_LEAP_SPEED);
}

[[nodiscard]] static f32 LaunchSpeedToReach(f32 rise, f32 fall) {
    return std::clamp(sqrtf(2.0f * fall * std::max(rise + LEAP_TARGET_HEIGHT, 0.0f)), MIN_LEAP_LAUNCH_SPEED,
                      MAX_LEAP_LAUNCH_SPEED);
}

static void UpdateLeap(Player& darkLink, DarkLinkState& state, Player& samus) {
    Actor& actor = darkLink.actor;
    const f32 rise = samus.actor.world.pos.y - actor.world.pos.y;
    switch (state.leap) {
        case Leap::None:
            return;
        case Leap::Pending:
            if ((darkLink.actionFunc == Player_Action_8084411C) && (darkLink.stateFlags1 & PLAYER_STATE1_JUMPING)) {
                actor.velocity.y = state.antiAir ? LaunchSpeedToReach(rise, Gravity(actor)) : LUNGE_LAUNCH_SPEED;
                state.leap = Leap::Airborne;
                SteerLeap(darkLink, state, samus);
            } else {
                state.leap = Leap::None;
            }
            return;
        case Leap::Airborne:
            if (darkLink.actionFunc == Player_Action_80844AF4) {
                state.leap = Leap::Slashing;
                return;
            }
            if ((darkLink.actionFunc != Player_Action_8084411C) ||
                ((actor.bgCheckFlags & BGCHECKFLAG_GROUND) && (actor.velocity.y <= 0.0f))) {
                state.leap = Leap::None;
                state.recovery = LANDING_RECOVERY_FRAMES;
                return;
            }
            if (state.antiAir && (actor.velocity.y <= 0.0f) && (state.spaceJumps < MAX_SPACE_JUMPS) &&
                IsAirborne(samus) && (rise >= SPACE_JUMP_MIN_RISE) &&
                (Actor_WorldDistXZToActor(&actor, &samus.actor) <= SPACE_JUMP_MAX_DISTANCE)) {
                actor.velocity.y = LaunchSpeedToReach(rise, Gravity(actor));
                state.spaceJumps++;
                Audio_PlayActorSound2(&actor, NA_SE_VO_LI_AUTO_JUMP);
            }
            SteerLeap(darkLink, state, samus);
            return;
        case Leap::Slashing:
            if ((actor.bgCheckFlags & BGCHECKFLAG_GROUND) || !IsAttacking(darkLink)) {
                state.leap = Leap::None;
            }
            return;
    }
}

static void UpdateDarkLink(void* actorPtr) {
    Player& darkLink = *static_cast<Player*>(actorPtr);
    DarkLinkState& state = sStates[&darkLink.actor];
    Player& samus = *GET_PLAYER(gPlayState);
    DECR(state.retreatHold);
    DECR(state.advanceHold);
    DECR(state.waveCooldown);
    DECR(state.meleeCooldown);
    DECR(state.leapCooldown);
    DECR(state.backflipCooldown);
    DECR(state.recovery);
    const u32 frame = gPlayState->gameplayFrames;
    std::erase_if(state.landingShots, [frame](const auto& entry) { return frame - entry.second > SHOT_MEMORY_FRAMES; });

    const bool wasAttacking =
        (state.previousAction == Player_Action_808502D0) || (state.previousAction == Player_Action_80844AF4);
    state.previousAction = darkLink.actionFunc;
    if (wasAttacking && !IsAttacking(darkLink)) {
        state.recovery = RECOVERY_FRAMES;
    }
    if (!CHECK_FLAG_ALL(darkLink.actor.flags, ACTOR_FLAG_ATTENTION_ENABLED | ACTOR_FLAG_HOSTILE) ||
        (darkLink.actor.colChkInfo.health == 0)) {
        state.leap = Leap::None;
        state.throwing = false;
        return;
    }
    UpdateMirror(darkLink, state, samus);

    // Vanilla's backflip that frame gave it a moment of invulnerability; an attack in its place doesn't keep it.
    if (state.attackInjected && (darkLink.invincibilityTimer > 0) &&
        (darkLink.invincibilityTimer <= BACKFLIP_INVINCIBILITY)) {
        darkLink.invincibilityTimer = 0;
    }
    if (state.throwing) {
        if (!state.waveThrown && (darkLink.meleeWeaponState != 0)) {
            ThrowWave(darkLink, samus);
            state.waveThrown = true;
        }
        if (darkLink.actionFunc != Player_Action_808502D0) {
            state.throwing = false;
        }
    }
    UpdateLeap(darkLink, state, samus);
}

static void RegisterSamusDarkLink() {
    const bool active = IsActive();
    sStates.clear();
    static_cast<void>(Wave_GetActorId());
    COND_VB_SHOULD(VB_TORCH2_DODGE_PROJECTILE, active, { DecideDodge(args, should); });
    COND_VB_SHOULD(VB_TORCH2_RUN_PLAYER_UPDATE, active, { SteerInput(args); });
    COND_ID_HOOK(OnActorUpdate, ACTOR_EN_TORCH2, active, UpdateDarkLink);
    COND_ID_HOOK(OnActorDestroy, ACTOR_EN_TORCH2, active,
                 [](void* actor) { sStates.erase(static_cast<const Actor*>(actor)); });
    COND_HOOK(OnSceneInit, active, [](int16_t) { sStates.clear(); });
}

static RegisterShipInitFunc initFunc(RegisterSamusDarkLink,
                                     { CVAR_PLAYABLE_SAMUS_NAME, CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_NAME });
