#include <algorithm>
#include <array>
#include <mutex>
#include <optional>
#include <vector>

#include <dr_wav.h>
#include <libultraship/bridge/consolevariablebridge.h>
#include <ship/Context.h>
#include <ship/resource/ResourceManager.h>
#include <ship/resource/archive/ArchiveManager.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusAudio.h"
#include "soh/Enhancements/audio/AudioSettings.h"
#include "soh/cvar_prefixes.h"

static constexpr u32 OUTPUT_SAMPLE_RATE = 32000;
static constexpr u32 OUTPUT_CHANNELS = 2;
static constexpr f32 SAMUS_SFX_GAIN = 2.5f;
static constexpr size_t LOOP_VOICES = static_cast<size_t>(SamusLoop::Count);
static constexpr size_t MAX_VOICES = LOOP_VOICES + 8;
static constexpr u8 LOOP_TIMEOUT_MIXES = 6;

static constexpr std::array<const char*, static_cast<size_t>(SamusSfx::Count)> sSfxPaths = {
    "sounds/samus/beam_shot.wav",           "sounds/samus/beam_charge_start.wav",
    "sounds/samus/beam_charge_loop.wav",    "sounds/samus/beam_hyper_shot.wav",
    "sounds/samus/ammo_missile_shot.wav",   "sounds/samus/ammo_select.wav",
    "sounds/samus/samus_damage.wav",        "sounds/samus/samus_flip_start.wav",
    "sounds/samus/samus_land.wav",          "sounds/samus/samus_lowhealth.wav",
    "sounds/samus/pickup_heal.wav",         "sounds/samus/pickup_ammo.wav",
    "sounds/samus/beam_grapple_loop.wav",   "sounds/samus/samus_flip.wav",
    "sounds/samus/screwattack_start.wav",   "sounds/samus/screwattack_loop.wav",
    "sounds/samus/beam_ice_shot.wav",       "sounds/samus/beam_ice_charge_shot.wav",
    "sounds/samus/enemy_frozen.wav",        "sounds/samus/enemy_dud_shot.wav",
    "sounds/samus/metroid_cry.wav",         "sounds/samus/metroid_drain.wav",
    "sounds/samus/metroid_shot.wav",        "sounds/samus/enemy_killed.wav",
    "sounds/samus/ammo_powerbomb_shot.wav", "sounds/samus/speedbooster_start.wav",
    "sounds/samus/speedbooster_loop.wav",   "sounds/samus/menu_select.wav",
};

using SamusSound = std::vector<s16>;

struct SamusVoice {
    const SamusSound* sound = nullptr;
    const SamusSound* loop = nullptr;
    size_t frame = 0;
    f32 volume = 0.0f;
    u8 mixesSinceSustain = 0;
};

static std::array<std::optional<SamusSound>, static_cast<size_t>(SamusSfx::Count)> sSounds;
static std::array<bool, static_cast<size_t>(SamusSfx::Count)> sSoundLoaded = {};
static std::array<SamusVoice, MAX_VOICES> sVoices;
static std::mutex sVoiceMutex;

[[nodiscard]] static std::optional<SamusSound> DecodeWav(const std::vector<char>& data) {
    drwav wav;
    if (!drwav_init_memory(&wav, data.data(), data.size(), nullptr)) {
        return std::nullopt;
    }

    const u32 channels = wav.channels;
    const f64 step = static_cast<f64>(wav.sampleRate) / OUTPUT_SAMPLE_RATE;
    std::vector<s16> source(static_cast<size_t>(wav.totalPCMFrameCount) * channels);
    const size_t sourceFrames =
        static_cast<size_t>(drwav_read_pcm_frames_s16(&wav, wav.totalPCMFrameCount, source.data()));
    drwav_uninit(&wav);

    if ((sourceFrames == 0) || (channels == 0)) {
        return std::nullopt;
    }

    const size_t outputFrames = static_cast<size_t>(sourceFrames / step);
    if (outputFrames == 0) {
        return std::nullopt;
    }

    SamusSound output(outputFrames * OUTPUT_CHANNELS);
    for (size_t i = 0; i < outputFrames; i++) {
        const f64 position = i * step;
        const size_t frame0 = std::min(static_cast<size_t>(position), sourceFrames - 1);
        const size_t frame1 = std::min(frame0 + 1, sourceFrames - 1);
        const f32 t = static_cast<f32>(position - frame0);
        for (u32 ch = 0; ch < OUTPUT_CHANNELS; ch++) {
            const u32 sourceCh = std::min(ch, channels - 1);
            const f32 s0 = source[frame0 * channels + sourceCh];
            const f32 s1 = source[frame1 * channels + sourceCh];
            output[i * OUTPUT_CHANNELS + ch] = static_cast<s16>(s0 + (s1 - s0) * t);
        }
    }
    return output;
}

[[nodiscard]] static const SamusSound* GetSound(SamusSfx sfx) {
    const size_t index = static_cast<size_t>(sfx);

    if (!sSoundLoaded[index]) {
        sSoundLoaded[index] = true;
        auto file =
            Ship::Context::GetRawInstance()->GetResourceManager()->GetArchiveManager()->LoadFile(sSfxPaths[index]);
        if ((file != nullptr) && (file->Buffer != nullptr)) {
            sSounds[index] = DecodeWav(*file->Buffer);
        }
    }

    return sSounds[index].has_value() ? &*sSounds[index] : nullptr;
}

[[nodiscard]] static f32 GetSfxVolume() {
    return AudioSettings_GetMasterVolume() * (CVarGetInteger(CVAR_SETTING("Volume.SFX"), 100) / 100.0f) *
           SAMUS_SFX_GAIN;
}

static bool StartOneShot(SamusSfx sfx, bool skipIfPlaying) {
    const SamusSound* sound = GetSound(sfx);
    if (sound == nullptr) {
        return false;
    }

    std::lock_guard lock(sVoiceMutex);
    const auto oneShots = sVoices.begin() + LOOP_VOICES;
    if (skipIfPlaying &&
        std::any_of(oneShots, sVoices.end(), [sound](const SamusVoice& voice) { return voice.sound == sound; })) {
        return true;
    }

    const auto free =
        std::find_if(oneShots, sVoices.end(), [](const SamusVoice& voice) { return voice.sound == nullptr; });
    SamusVoice& voice = (free != sVoices.end()) ? *free : *oneShots;
    voice = { sound, nullptr, 0, GetSfxVolume(), 0 };
    return true;
}

bool SamusAudio_Play(SamusSfx sfx) {
    return StartOneShot(sfx, false);
}

bool SamusAudio_PlayUnlessPlaying(SamusSfx sfx) {
    return StartOneShot(sfx, true);
}

void SamusAudio_Stop(SamusSfx sfx) {
    const SamusSound* sound = GetSound(sfx);
    std::lock_guard lock(sVoiceMutex);
    for (auto voice = sVoices.begin() + LOOP_VOICES; voice != sVoices.end(); voice++) {
        if ((sound != nullptr) && (voice->sound == sound)) {
            *voice = {};
        }
    }
}

bool SamusAudio_SustainLoop(SamusLoop channel, SamusSfx intro, SamusSfx loop) {
    const SamusSound* introSound = GetSound(intro);
    const SamusSound* loopSound = GetSound(loop);
    if ((introSound == nullptr) || (loopSound == nullptr)) {
        return false;
    }

    std::lock_guard lock(sVoiceMutex);
    SamusVoice& voice = sVoices[static_cast<size_t>(channel)];
    if (voice.loop != loopSound) {
        voice = { introSound, loopSound, 0, GetSfxVolume(), 0 };
    }
    voice.mixesSinceSustain = 0;
    return true;
}

void SamusAudio_StopLoop(SamusLoop channel) {
    std::lock_guard lock(sVoiceMutex);
    sVoices[static_cast<size_t>(channel)] = {};
}

void SamusAudio_StopAll() {
    std::lock_guard lock(sVoiceMutex);
    sVoices.fill({});
}

void SamusAudio_ReloadSounds() {
    std::lock_guard lock(sVoiceMutex);
    sVoices.fill({});
    sSounds.fill(std::nullopt);
    sSoundLoaded.fill(false);
}

// Called on the audio thread; the game update can stop without warning (pause, focus loss), so loops time out.
extern "C" void SamusAudio_Mix(s16* samples, u32 frameCount) {
    std::lock_guard lock(sVoiceMutex);

    for (SamusVoice& voice : sVoices) {
        if ((voice.loop != nullptr) && (++voice.mixesSinceSustain > LOOP_TIMEOUT_MIXES)) {
            voice = {};
        }

        if (voice.sound == nullptr) {
            continue;
        }

        for (u32 i = 0; i < frameCount; i++) {
            if (voice.frame * OUTPUT_CHANNELS >= voice.sound->size()) {
                voice.sound = voice.loop;
                voice.frame = 0;
                if (voice.sound == nullptr) {
                    break;
                }
            }

            for (u32 ch = 0; ch < OUTPUT_CHANNELS; ch++) {
                s16& out = samples[i * OUTPUT_CHANNELS + ch];
                const s32 mixed =
                    out + static_cast<s32>((*voice.sound)[voice.frame * OUTPUT_CHANNELS + ch] * voice.volume);
                out = static_cast<s16>(std::clamp(mixed, -32768, 32767));
            }
            voice.frame++;
        }
    }
}
