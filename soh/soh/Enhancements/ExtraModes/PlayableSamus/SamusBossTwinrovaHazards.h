#pragma once

#include <vector>

#include <libultraship/color.h>
#include <libultraship/libultra/types.h>

extern "C" {
#include "z64math.h"
}

struct PlayState;
struct Player;

// What the sisters' and Twinrova's own attacks share: aiming, parries, burning or frozen patches, and noise meshes.

// Numbered as vanilla's blasts and effects are.
enum class TwinrovaElement : s16 { Ice, Fire };

inline constexpr f32 TWINROVA_PLATFORM_Y = 240.0f;
inline constexpr f32 TWINROVA_PLATFORM_HALF_WIDTH = 350.0f;
inline constexpr f32 TWINROVA_CHEST_HEIGHT = 40.0f;

[[nodiscard]] const Color_RGB8& SamusTwinrova_CoreColor(TwinrovaElement element);
[[nodiscard]] const Color_RGB8& SamusTwinrova_GlowColor(TwinrovaElement element);
[[nodiscard]] bool SamusTwinrova_IsOnPlatform(const Vec3f& pos);
[[nodiscard]] bool SamusTwinrova_CanBeHit(const Player& player);
// Above her feet; lower in Morph Ball.
[[nodiscard]] f32 SamusTwinrova_HeadHeight();
[[nodiscard]] Vec3f SamusTwinrova_Direction(s16 yaw, s16 pitch);
// Where she'll be in `frames` if she keeps running, at most `maxLead` away.
[[nodiscard]] Vec3f SamusTwinrova_LeadSamus(const Player& player, f32 frames, f32 maxLead);

struct TwinrovaAim {
    Vec3f point;
    s16 yaw;
    s16 pitch;
};

[[nodiscard]] TwinrovaAim SamusTwinrova_AimAt(const Vec3f& from, const Vec3f& target);
// Whether an open parry window meets a body about to move by `step`.
[[nodiscard]] bool SamusTwinrova_IsParried(const Player& player, const Vec3f& body, const Vec3f& step);
void SamusTwinrova_SpawnFlames(PlayState* play, TwinrovaElement element, const Vec3f& center, s32 count, f32 spread,
                               f32 speed);

// A spot left burning or frozen.
struct TwinrovaPatch {
    TwinrovaElement element;
    Vec3f pos;
    s16 frames;
    f32 size;
    bool harmful;
    s16 age;
    s16 yaw;
    s32 id;
};

using TwinrovaPatches = std::vector<TwinrovaPatch>;

void SamusTwinrova_AddPatch(TwinrovaPatches& patches, TwinrovaElement element, const Vec3f& pos, s16 frames, f32 size,
                            bool harmful);
void SamusTwinrova_UpdatePatches(TwinrovaPatches& patches, PlayState* play);
void SamusTwinrova_DrawPatches(PlayState* play, const TwinrovaPatches& patches);

// The cone starts at its tip and opens backward; the sphere and the lance are centered.
enum class TwinrovaMesh { Cone, Sphere, Lance };

struct TwinrovaMeshPose {
    Vec3f pos;
    s16 yaw;
    s16 pitch;
    f32 radius;
    f32 length;
    Color_RGB8 color;
    u8 alpha;
};

// Sets up the scrolling noise for meshes and floors drawn after it. `solid` keeps the dark parts of the noise visible.
void SamusTwinrova_BeginNoise(PlayState* play, const Color_RGB8& glow, s32 scrollRate, bool solid);
void SamusTwinrova_BeginNoise(PlayState* play, TwinrovaElement element, s32 scrollRate, bool solid);
void SamusTwinrova_DrawMesh(PlayState* play, TwinrovaMesh mesh, const TwinrovaMeshPose& pose);

struct TwinrovaCone {
    Vec3f center;
    s16 yaw;
    s16 pitch;
    f32 ahead;
    f32 behind;
    f32 radius;
    f32 strength;
};

// The elemental cone around anything charging or falling, its noise streaming from the tip.
void SamusTwinrova_DrawCone(PlayState* play, TwinrovaElement element, const TwinrovaCone& cone);
