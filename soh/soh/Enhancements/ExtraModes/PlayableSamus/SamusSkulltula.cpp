#include <algorithm>
#include <cmath>
#include <unordered_map>

#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ShipInit.hpp"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "overlays/actors/ovl_En_St/z_en_st.h"
#include "overlays/actors/ovl_En_Sw/z_en_sw.h"
extern PlayState* gPlayState;
void EnSt_MoveToGround(EnSt* skulltula, PlayState* play);
void func_80B0E5E0(EnSw* skullwalltula, PlayState* play);
void func_80B0E9BC(EnSw* skullwalltula, PlayState* play);
void func_80B0DB00(EnSw* skullwalltula, PlayState* play);
void func_80B0DC7C(EnSw* skullwalltula, PlayState* play);
}

// Vanilla's sway after a shell hit: a pendulum this long, swinging timer * 7/15 degrees either way, 0xA28 a frame.
static constexpr f32 SWAY_LENGTH = 200.0f;
static constexpr f32 SWAY_DEGREES_PER_FRAME = 7.0f / 15.0f;
static constexpr s16 SWAY_ANGLE_STEP = 0xA28;
// Vanilla drops a Skulltula at 10 a frame.
static constexpr f32 DROP_VELOCITY = -15.0f;
static constexpr f32 DROP_ANIM_SPEED = 1.5f;
// A Skullwalltula lets go when Samus passes beneath it: within this far across, and this far below it.
static constexpr f32 WALL_DROP_RADIUS = 80.0f;
static constexpr f32 WALL_DROP_MIN_HEIGHT = 50.0f;
static constexpr f32 WALL_DROP_MAX_HEIGHT = 300.0f;
static constexpr f32 SIGHT_HEIGHT = 30.0f;
// It shakes and laughs this long, then falls spinning onto where she's heading, its touch doing double damage.
static constexpr s16 WALL_TELEGRAPH_FRAMES = 8;
static constexpr s16 TELEGRAPH_WOBBLE = 0x800;
static constexpr f32 TELEGRAPH_ANIM_SPEED = 6.0f;
static constexpr f32 WALL_DROP_GRAVITY = -1.5f;
static constexpr f32 WALL_DROP_PUSH_OFF = 12.0f;
static constexpr f32 MAX_WALL_DROP_SPEED = 8.0f;
static constexpr f32 MAX_LEAD_DISTANCE = 60.0f;
static constexpr u8 WALL_DROP_DAMAGE_SCALE = 2;
static constexpr f32 DROP_SHADOW_SCALE = 16.0f;

enum class WallDrop : u8 { None, Telegraph, Falling };

struct SkullwalltulaState {
    WallDrop phase = WallDrop::None;
    s16 frames = 0;
};

static std::unordered_map<const Actor*, SkullwalltulaState> sWallStates;

[[nodiscard]] static bool IsActive() {
    return CVAR_PLAYABLE_SAMUS_VALUE && CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_VALUE;
}

static void DropFaster(void* actorPtr) {
    EnSt& skulltula = *static_cast<EnSt*>(actorPtr);
    if (skulltula.actionFunc != EnSt_MoveToGround) {
        return;
    }
    skulltula.actor.velocity.y = std::min(skulltula.actor.velocity.y, DROP_VELOCITY);
    if (skulltula.takeDamageSpinTimer == 0) {
        skulltula.skelAnime.playSpeed = DROP_ANIM_SPEED;
    }
}

// A shell hit swings it away from Samus and back into her, rather than side to side, so its touch answers the hit.
// Vanilla's EnSt_Sway along its facing instead of across it, pitching rather than rolling.
static void SwingBackAndForth(EnSt& skulltula) {
    Actor& actor = skulltula.actor;
    skulltula.swayAngle += SWAY_ANGLE_STEP;
    if (--skulltula.swayTimer == 0) {
        skulltula.swayAngle = 0;
    }
    const s16 swing = static_cast<s16>(Math_SinS(skulltula.swayAngle) *
                                       (skulltula.swayTimer * SWAY_DEGREES_PER_FRAME * (65536.0f / 360.0f)));
    const s16 absSwing = ABS(swing);
    if ((skulltula.absPrevSwayAngle >= absSwing) && (skulltula.playSwayFlag == 0)) {
        Audio_PlayActorSound2(&actor, NA_SE_EN_STALTU_WAVE);
        skulltula.playSwayFlag = 1;
    }
    if (skulltula.absPrevSwayAngle < absSwing) {
        skulltula.playSwayFlag = 0;
    }
    skulltula.absPrevSwayAngle = absSwing;
    const f32 forward = Math_SinS(swing) * -SWAY_LENGTH;
    actor.world.pos.x = skulltula.ceilingPos.x + Math_SinS(actor.world.rot.y) * forward;
    actor.world.pos.z = skulltula.ceilingPos.z + Math_CosS(actor.world.rot.y) * forward;
    actor.shape.rot.x = static_cast<s16>(swing * 2);
}

// Gold Skulltulas (any type but 0) are token checks and stay vanilla.
[[nodiscard]] static bool IsPlainSkullwalltula(const EnSw& skullwalltula) {
    return ((skullwalltula.actor.params & 0xE000) >> 0xD) == 0;
}

// A plain one faces straight out from its wall.
[[nodiscard]] static Vec3f OffWall(const Actor& actor) {
    return { actor.world.pos.x + Math_SinS(actor.world.rot.y) * WALL_DROP_PUSH_OFF, actor.world.pos.y,
             actor.world.pos.z + Math_CosS(actor.world.rot.y) * WALL_DROP_PUSH_OFF };
}

[[nodiscard]] static bool SeesBelow(const EnSw& skullwalltula, const Player& player) {
    Vec3f from = OffWall(skullwalltula.actor);
    Vec3f to = { player.actor.world.pos.x, player.actor.world.pos.y + SIGHT_HEIGHT, player.actor.world.pos.z };
    Vec3f hitPos;
    CollisionPoly* poly;
    s32 bgId;
    return !BgCheck_EntityLineTest1(&gPlayState->colCtx, &from, &to, &hitPos, &poly, true, true, true, true, &bgId);
}

[[nodiscard]] static bool ShouldLetGo(const EnSw& skullwalltula, const Player& player) {
    const Actor& actor = skullwalltula.actor;
    if (((skullwalltula.actionFunc != func_80B0E5E0) && (skullwalltula.actionFunc != func_80B0E9BC)) ||
        (actor.colChkInfo.health == 0) || (player.stateFlags1 & PLAYER_STATE1_CLIMBING_LADDER) ||
        Player_InBlockingCsMode(gPlayState, const_cast<Player*>(&player))) {
        return false;
    }
    const f32 height = actor.world.pos.y - player.actor.world.pos.y;
    if ((height < WALL_DROP_MIN_HEIGHT) || (height > WALL_DROP_MAX_HEIGHT)) {
        return false;
    }
    const f32 dx = player.actor.world.pos.x - actor.world.pos.x;
    const f32 dz = player.actor.world.pos.z - actor.world.pos.z;
    return (sqrtf(dx * dx + dz * dz) < WALL_DROP_RADIUS) && SeesBelow(skullwalltula, player);
}

static void LetGo(EnSw& skullwalltula, const Player& player) {
    Actor& actor = skullwalltula.actor;
    actor.world.pos = OffWall(actor);
    const f32 height = std::max(actor.world.pos.y - player.actor.floorHeight, 1.0f);
    const f32 fallFrames = sqrtf(2.0f * height / -WALL_DROP_GRAVITY);
    Vec3f target = player.actor.world.pos;
    f32 leadX = (player.actor.world.pos.x - player.actor.prevPos.x) * fallFrames;
    f32 leadZ = (player.actor.world.pos.z - player.actor.prevPos.z) * fallFrames;
    const f32 lead = sqrtf(leadX * leadX + leadZ * leadZ);
    if (lead > MAX_LEAD_DISTANCE) {
        leadX *= MAX_LEAD_DISTANCE / lead;
        leadZ *= MAX_LEAD_DISTANCE / lead;
    }
    target.x += leadX;
    target.z += leadZ;
    actor.world.rot.y = Math_Vec3f_Yaw(&actor.world.pos, &target);
    actor.speedXZ = std::min(Math_Vec3f_DistXZ(&actor.world.pos, &target) / fallFrames, MAX_WALL_DROP_SPEED);
    actor.velocity.y = 0.0f;
    actor.gravity = WALL_DROP_GRAVITY;
    actor.shape.shadowDraw = ActorShadow_DrawCircle;
    actor.shape.shadowAlpha = 255;
    actor.shape.shadowScale = DROP_SHADOW_SCALE;
    skullwalltula.collider.elements[0].info.toucher.damage *= WALL_DROP_DAMAGE_SCALE;
    // No bounces: it dies where it lands.
    skullwalltula.unk_38A = 0;
    skullwalltula.skelAnime.playSpeed = TELEGRAPH_ANIM_SPEED;
    skullwalltula.actionFunc = func_80B0DB00;
}

// The shake before it lets go; its own update still takes hits around this.
static void Telegraph(EnSw* skullwalltula, PlayState* play) {
    auto it = sWallStates.find(&skullwalltula->actor);
    if (it == sWallStates.end()) {
        skullwalltula->actionFunc = func_80B0E5E0;
        return;
    }
    SkullwalltulaState& state = it->second;
    skullwalltula->skelAnime.playSpeed = TELEGRAPH_ANIM_SPEED;
    skullwalltula->actor.shape.rot.z = static_cast<s16>(
        skullwalltula->actor.world.rot.z + (((state.frames & 1) != 0) ? TELEGRAPH_WOBBLE : -TELEGRAPH_WOBBLE));
    if (--state.frames > 0) {
        return;
    }
    state.phase = WallDrop::Falling;
    LetGo(*skullwalltula, *GET_PLAYER(play));
}

static void UpdateSkullwalltula(void* actorPtr) {
    EnSw& skullwalltula = *static_cast<EnSw*>(actorPtr);
    if (!IsPlainSkullwalltula(skullwalltula)) {
        return;
    }
    SkullwalltulaState& state = sWallStates[&skullwalltula.actor];
    switch (state.phase) {
        case WallDrop::None:
            if (ShouldLetGo(skullwalltula, *GET_PLAYER(gPlayState))) {
                Audio_PlayActorSound2(&skullwalltula.actor, NA_SE_EN_STALWALL_LAUGH);
                state.phase = WallDrop::Telegraph;
                state.frames = WALL_TELEGRAPH_FRAMES;
                skullwalltula.actionFunc = Telegraph;
            }
            break;
        case WallDrop::Telegraph:
            break;
        case WallDrop::Falling:
            // Landing alive is a fall it doesn't survive; its touch ends with it.
            if ((skullwalltula.actionFunc == func_80B0DC7C) && (skullwalltula.actor.colChkInfo.health != 0)) {
                skullwalltula.actor.colChkInfo.health = 0;
                skullwalltula.actor.flags &= ~ACTOR_FLAG_ATTENTION_ENABLED;
                Audio_PlayActorSound2(&skullwalltula.actor, NA_SE_EN_STALWALL_DEAD);
            }
            break;
    }
}

// Turned off mid-shake, it holds on.
static void RestoreAll() {
    for (auto& [actor, state] : sWallStates) {
        EnSw& skullwalltula = *reinterpret_cast<EnSw*>(const_cast<Actor*>(actor));
        if (skullwalltula.actionFunc == Telegraph) {
            skullwalltula.actor.shape.rot.z = skullwalltula.actor.world.rot.z;
            skullwalltula.actionFunc = func_80B0E5E0;
        }
    }
    sWallStates.clear();
}

static void RegisterSamusSkulltula() {
    const bool active = IsActive();
    RestoreAll();
    COND_ID_HOOK(OnActorUpdate, ACTOR_EN_ST, active, DropFaster);
    COND_VB_SHOULD(VB_SKULLTULA_SWAY, active, {
        SwingBackAndForth(*va_arg(args, EnSt*));
        *should = false;
    });
    COND_ID_HOOK(OnActorUpdate, ACTOR_EN_SW, active, UpdateSkullwalltula);
    COND_ID_HOOK(OnActorDestroy, ACTOR_EN_SW, active,
                 [](void* actor) { sWallStates.erase(static_cast<const Actor*>(actor)); });
    COND_HOOK(OnSceneInit, active, [](int16_t) { sWallStates.clear(); });
}

static RegisterShipInitFunc initFunc(RegisterSamusSkulltula,
                                     { CVAR_PLAYABLE_SAMUS_NAME, CVAR_PLAYABLE_SAMUS_TOUGHER_ENEMIES_NAME });
