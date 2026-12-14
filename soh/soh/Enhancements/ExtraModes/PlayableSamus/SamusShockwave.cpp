#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusShockwave.h"

#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusFloorRing.h"

#include <cmath>

extern "C" {
#include "macros.h"
#include "functions.h"
}

static constexpr s32 DUST_EVERY = 2;
static constexpr s32 DUST_COUNT = 16;
static constexpr u8 RING_ALPHA = 230;
// The ring fades over the last part of its run.
static constexpr f32 FADE_SHARE = 0.3f;

void SamusShockwave_Update(std::optional<SamusShockwave>& wave, Actor& source, PlayState* play,
                           const SamusShockwaveStyle& style) {
    if (!wave.has_value()) {
        return;
    }
    wave->radius += style.speed;
    if (wave->radius > style.maxRadius) {
        wave.reset();
        return;
    }
    if ((play->gameplayFrames % DUST_EVERY) == 0) {
        Actor_SpawnFloorDustRing(play, &source, &wave->center, wave->radius, DUST_COUNT - 1, 6.0f, 500, 10, true);
    }
    Player& player = *GET_PLAYER(play);
    Vec3f center = wave->center;
    Vec3f playerPos = player.actor.world.pos;
    const f32 distance = Math_Vec3f_DistXZ(&center, &playerPos);
    const bool grounded = (player.actor.bgCheckFlags & BGCHECKFLAG_GROUND) != 0;
    if (!wave->hit && grounded && (std::fabs(distance - wave->radius) < style.halfWidth) &&
        (std::fabs(playerPos.y - center.y) < style.hitHeight)) {
        wave->hit = true;
        Actor_SetPlayerKnockbackLarge(play, &source, style.knockbackSpeed, Math_Vec3f_Yaw(&center, &playerPos),
                                      style.knockbackYVelocity, style.damage);
    }
}

void SamusShockwave_Draw(const std::optional<SamusShockwave>& wave, PlayState* play, const SamusShockwaveStyle& style) {
    if (!wave.has_value()) {
        return;
    }
    const f32 left = (style.maxRadius - wave->radius) / (style.maxRadius * FADE_SHARE);
    const u8 alpha = static_cast<u8>(RING_ALPHA * std::fmin(left, 1.0f));
    const SamusFloorRing ring = {
        .inner = std::fmax(wave->radius - style.halfWidth, 0.0f),
        .peak = wave->radius,
        .outer = wave->radius + style.halfWidth,
        .color = { style.color.r, style.color.g, style.color.b, alpha },
    };
    SamusFloorRing_Draw(play, wave->center, ring);
}
