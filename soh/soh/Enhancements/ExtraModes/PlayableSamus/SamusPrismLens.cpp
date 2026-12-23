#include <cmath>

#include <libultraship/bridge/consolevariablebridge.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/ArmCannon.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusParry.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusPrismLens.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ShipInit.hpp"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "variables.h"
extern PlayState* gPlayState;
}

// R's stance: she stands in the vanilla shield stance with the cannon raised, aiming it with the stick. Crouched, she
// holds no shield, so nothing is blocked. With the Mirror Shield it becomes the Prism Lens in her arm cannon: the
// shield's matrix and collider move to the cannon tip, facing down the barrel. Sunlight, Twinrova's blasts and Anubis's
// fire all read that matrix, so they meet the lens and leave the way the cannon points.
static constexpr f32 LENS_HALF_SIZE = 15.0f;
static constexpr f32 AIM_YAW_RANGE_SCALE = 1.5f;
static constexpr f32 AIM_PITCH_RANGE_SCALE = 2.0f;

static bool sCrouchShieldOff = false;

bool SamusPrismLens_IsStanceRaised() {
    if (gPlayState == nullptr) {
        return false;
    }
    const Player* player = GET_PLAYER(gPlayState);
    return SamusParry_IsStanceRaised() && (player->stateFlags1 & PLAYER_STATE1_SHIELDING) &&
           PlayableSamus_UsesSamusSkeleton(player->skelAnime);
}

bool SamusPrismLens_IsRaised() {
    return SamusPrismLens_IsStanceRaised() && SamusParry_IsMirrorRaised();
}

static void RaiseCannon() {
    if (SamusPrismLens_IsStanceRaised()) {
        ArmCannon_ApplyAimPose(GET_PLAYER(gPlayState));
    }
}

// The stick tilts the shield in the vanilla stance; the lens turns further, so light reaches higher targets.
static void WidenAim(float* yawInput, float* pitchInput) {
    if (SamusPrismLens_IsStanceRaised()) {
        *yawInput *= AIM_YAW_RANGE_SCALE;
        *pitchInput *= AIM_PITCH_RANGE_SCALE;
    }
}

[[nodiscard]] static Vec3f Normalize(const Vec3f& v) {
    const f32 length = sqrtf(SQ(v.x) + SQ(v.y) + SQ(v.z));
    return (length > 0.0f) ? Vec3f{ v.x / length, v.y / length, v.z / length } : Vec3f{ 0.0f, 0.0f, 0.0f };
}

[[nodiscard]] static Vec3f Cross(const Vec3f& a, const Vec3f& b) {
    return { (a.y * b.z) - (a.z * b.y), (a.z * b.x) - (a.x * b.z), (a.x * b.y) - (a.y * b.x) };
}

[[nodiscard]] static Vec3f Offset(const Vec3f& pos, const Vec3f& side, f32 sideScale, const Vec3f& up, f32 upScale) {
    return { pos.x + (side.x * sideScale) + (up.x * upScale), pos.y + (side.y * sideScale) + (up.y * upScale),
             pos.z + (side.z * sideScale) + (up.z * upScale) };
}

// The draw registered the crouch's shield collider; switched off, its hits reach her instead.
static void SetCrouchShieldOff(Player& player, bool off) {
    if (off == sCrouchShieldOff) {
        return;
    }
    ColliderQuad& quad = player.shieldQuad;
    if (off) {
        quad.base.atFlags &= ~AT_ON;
        quad.base.acFlags &= ~AC_ON;
    } else {
        quad.base.atFlags |= AT_ON;
        quad.base.acFlags |= AC_ON;
    }
    sCrouchShieldOff = off;
}

// Runs after the player is drawn, once the vanilla shield has set its matrix and collider from the hand.
static void PlaceLensOnCannon(void* actorPtr) {
    Actor& actor = *static_cast<Actor*>(actorPtr);
    if (actor.id != ACTOR_PLAYER) {
        return;
    }
    Player& player = reinterpret_cast<Player&>(actor);
    SetCrouchShieldOff(player, SamusPrismLens_IsStanceRaised() && !SamusParry_IsMirrorRaised());
    if (!SamusPrismLens_IsRaised()) {
        return;
    }
    const Vec3f& hand = player.bodyPartsPos[PLAYER_BODYPART_R_HAND];
    const Vec3f& forearm = player.bodyPartsPos[PLAYER_BODYPART_R_FOREARM];
    const Vec3f aim = Normalize({ hand.x - forearm.x, hand.y - forearm.y, hand.z - forearm.z });
    if ((aim.x == 0.0f) && (aim.y == 0.0f) && (aim.z == 0.0f)) {
        return;
    }

    // The shield faces along its -Z axis.
    const Vec3f back = { -aim.x, -aim.y, -aim.z };
    Vec3f side = Normalize(Cross({ 0.0f, 1.0f, 0.0f }, back));
    if ((side.x == 0.0f) && (side.z == 0.0f)) {
        side = { 1.0f, 0.0f, 0.0f };
    }
    const Vec3f up = Cross(back, side);
    const Vec3f tip = ArmCannon_GetCannonTip(player);

    // At her model's scale, as vanilla's is: Twinrova's absorb glow and reflected sunlight are drawn with it.
    const f32 scale = player.actor.scale.x;
    MtxF& mf = player.shieldMf;
    mf.xx = side.x * scale;
    mf.yx = side.y * scale;
    mf.zx = side.z * scale;
    mf.xy = up.x * scale;
    mf.yy = up.y * scale;
    mf.zy = up.z * scale;
    mf.xz = back.x * scale;
    mf.yz = back.y * scale;
    mf.zz = back.z * scale;
    mf.xw = tip.x;
    mf.yw = tip.y;
    mf.zw = tip.z;
    mf.wx = mf.wy = mf.wz = 0.0f;
    mf.ww = 1.0f;

    Vec3f leftBottom = Offset(tip, side, -LENS_HALF_SIZE, up, -LENS_HALF_SIZE);
    Vec3f leftTop = Offset(tip, side, -LENS_HALF_SIZE, up, LENS_HALF_SIZE);
    Vec3f rightBottom = Offset(tip, side, LENS_HALF_SIZE, up, -LENS_HALF_SIZE);
    Vec3f rightTop = Offset(tip, side, LENS_HALF_SIZE, up, LENS_HALF_SIZE);
    Collider_SetQuadVertices(&player.shieldQuad, &leftBottom, &leftTop, &rightBottom, &rightTop);
}

static void RegisterSamusPrismLens() {
    sCrouchShieldOff = false;
    COND_HOOK(OnPlayerUpdate, CVAR_PLAYABLE_SAMUS_VALUE, RaiseCannon);
    COND_HOOK(OnPlayerShieldControl, CVAR_PLAYABLE_SAMUS_VALUE, WidenAim);
    COND_HOOK(OnActorDraw, CVAR_PLAYABLE_SAMUS_VALUE, PlaceLensOnCannon);
    // Light caught by the lens leaves at full strength wherever the cannon points, while the cannon is in the light.
    COND_VB_SHOULD(VB_MIRRAY_DIM_REFLECTION_BY_SHIELD_ANGLE, CVAR_PLAYABLE_SAMUS_VALUE, {
        if (SamusPrismLens_IsRaised()) {
            *should = false;
        }
    });
}

static RegisterShipInitFunc initFunc(RegisterSamusPrismLens, { CVAR_PLAYABLE_SAMUS_NAME });
