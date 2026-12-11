#pragma once

#include <libultraship/libultra/types.h>

enum class SamusSfx : u8 {
    BeamShot,
    ChargeStart,
    ChargeLoop,
    ChargedShot,
    MissileShot,
    MissileSelect,
    Damage,
    Jump,
    Land,
    LowHealth,
    PickupHeal,
    PickupAmmo,
    GrappleLoop,
    Flip,
    ScrewAttackStart,
    ScrewAttackLoop,
    IceBeamShot,
    ChargedIceShot,
    EnemyFrozen,
    DudShot,
    MetroidCry,
    MetroidDrain,
    MetroidHurt,
    EnemyKilled,
    PowerBombExplosion,
    SpeedBoosterStart,
    SpeedBoosterLoop,
    MenuSelect,
    IvanTeleportOut,
    IvanTeleportIn,
    IvanHello,
    IvanHey,
    IvanWatchOut,
    IvanBeeps,
    Count,
};

enum class SamusLoop : u8 {
    Charge,
    Grapple,
    Spin,
    SpeedBooster,
    Count,
};

// Each returns false when the sound isn't in the mod archive, so the caller can fall back to a vanilla sound.
bool SamusAudio_Play(SamusSfx sfx);
bool SamusAudio_PlayUnlessPlaying(SamusSfx sfx);
bool SamusAudio_SustainLoop(SamusLoop channel, SamusSfx intro, SamusSfx loop);
void SamusAudio_Stop(SamusSfx sfx);
void SamusAudio_StopLoop(SamusLoop channel);
void SamusAudio_StopAll();
// Drops decoded sounds so they're read again from the archives, e.g. after a new sound archive is mounted.
void SamusAudio_ReloadSounds();

extern "C" void SamusAudio_Mix(s16* samples, u32 frameCount);
