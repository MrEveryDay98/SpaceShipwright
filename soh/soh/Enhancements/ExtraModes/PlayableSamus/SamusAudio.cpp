#include <algorithm>
#include <array>
#include <cstdlib>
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
    "sounds/samus/beam_shot.wav",
    "sounds/samus/beam_charge_start.wav",
    "sounds/samus/beam_charge_loop.wav",
    "sounds/samus/beam_hyper_shot.wav",
    "sounds/samus/ammo_missile_shot.wav",
    "sounds/samus/ammo_select.wav",
    "sounds/samus/samus_damage.wav",
    "sounds/samus/samus_flip_start.wav",
    "sounds/samus/samus_land.wav",
    "sounds/samus/samus_lowhealth.wav",
    "sounds/samus/pickup_heal.wav",
    "sounds/samus/pickup_ammo.wav",
    "sounds/samus/beam_grapple_loop.wav",
    "sounds/samus/samus_flip.wav",
    "sounds/samus/screwattack_start.wav",
    "sounds/samus/screwattack_loop.wav",
    "sounds/samus/beam_ice_shot.wav",
    "sounds/samus/beam_ice_charge_shot.wav",
    "sounds/samus/enemy_frozen.wav",
    "sounds/samus/enemy_dud_shot.wav",
    "sounds/samus/metroid_cry.wav",
    "sounds/samus/metroid_drain.wav",
    "sounds/samus/metroid_shot.wav",
    "sounds/samus/enemy_killed.wav",
    "sounds/samus/ammo_powerbomb_shot.wav",
    "sounds/samus/speedbooster_start.wav",
    "sounds/samus/speedbooster_loop.wav",
    "sounds/samus/menu_select.wav",
    "sounds/samus/station_disengaged.wav",
    "sounds/samus/station_disengaged.wav",
    // Made by SynthesizeSound instead of loaded.
    nullptr,
    nullptr,
    nullptr,
    nullptr,
};
// Below this level the end of a sound counts as silence, which would otherwise lead a reversed sound.
static constexpr s16 REVERSE_SILENCE_LEVEL = 64;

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

[[nodiscard]] static bool IsReversed(SamusSfx sfx) {
    return sfx == SamusSfx::IvanTeleportIn;
}

static void Reverse(SamusSound& sound) {
    size_t frames = sound.size() / OUTPUT_CHANNELS;
    const auto isSilent = [&sound](size_t frame) {
        for (u32 ch = 0; ch < OUTPUT_CHANNELS; ch++) {
            if (std::abs(sound[(frame * OUTPUT_CHANNELS) + ch]) >= REVERSE_SILENCE_LEVEL) {
                return false;
            }
        }
        return true;
    };
    while ((frames > 1) && isSilent(frames - 1)) {
        frames--;
    }
    sound.resize(frames * OUTPUT_CHANNELS);
    for (size_t i = 0; i < (frames / 2); i++) {
        std::swap_ranges(sound.begin() + (i * OUTPUT_CHANNELS), sound.begin() + ((i + 1) * OUTPUT_CHANNELS),
                         sound.begin() + ((frames - 1 - i) * OUTPUT_CHANNELS));
    }
}

static constexpr f32 SYNTH_ATTACK_SECONDS = 0.004f;
static constexpr f32 SYNTH_RELEASE_SECONDS = 0.025f;
static constexpr f32 BEEP_PEAK = 2000.0f;
static constexpr f32 TWO_PI = 6.2831853f;

[[nodiscard]] static size_t SecondsToFrames(f32 seconds) {
    return static_cast<size_t>(seconds * OUTPUT_SAMPLE_RATE);
}

static void MixSample(SamusSound& sound, size_t frame, f32 value) {
    for (u32 ch = 0; ch < OUTPUT_CHANNELS; ch++) {
        s16& sample = sound[(frame * OUTPUT_CHANNELS) + ch];
        sample = static_cast<s16>(std::clamp(sample + value, -32768.0f, 32767.0f));
    }
}

// A beep gliding from one pitch to another, with a little square-wave edge (odd harmonics) for a digital tone.
static void AddBeep(SamusSound& sound, f32 start, f32 seconds, f32 fromHz, f32 toHz, f32 edge) {
    const size_t first = SecondsToFrames(start);
    const size_t frames = SecondsToFrames(seconds);
    f32 phase = 0.0f;
    for (size_t i = 0; (i < frames) && ((first + i) < (sound.size() / OUTPUT_CHANNELS)); i++) {
        const f32 t = static_cast<f32>(i) / OUTPUT_SAMPLE_RATE;
        const f32 hz = fromHz + ((toHz - fromHz) * (t / seconds));
        phase += TWO_PI * hz / OUTPUT_SAMPLE_RATE;
        const f32 attack = std::min(t / SYNTH_ATTACK_SECONDS, 1.0f);
        const f32 release = std::min((seconds - t) / SYNTH_RELEASE_SECONDS, 1.0f);
        const f32 wave = sinf(phase) + (edge * ((sinf(3.0f * phase) / 3.0f) + (sinf(5.0f * phase) / 5.0f)));
        MixSample(sound, first + i, wave * attack * release * BEEP_PEAK);
    }
}

// Ivan's sounds are made here rather than taken from a game.
[[nodiscard]] static std::optional<SamusSound> SynthesizeSound(SamusSfx sfx) {
    switch (sfx) {
        // Soft chirps: pure tones sliding in pitch, chosen by the user from three previewed sets.
        case SamusSfx::IvanHello: {
            SamusSound sound(SecondsToFrames(0.17f) * OUTPUT_CHANNELS);
            AddBeep(sound, 0.0f, 0.06f, 700.0f, 950.0f, 0.0f);
            AddBeep(sound, 0.09f, 0.07f, 1000.0f, 1350.0f, 0.0f);
            return sound;
        }
        case SamusSfx::IvanHey: {
            SamusSound sound(SecondsToFrames(0.15f) * OUTPUT_CHANNELS);
            AddBeep(sound, 0.0f, 0.05f, 950.0f, 1250.0f, 0.0f);
            AddBeep(sound, 0.09f, 0.05f, 950.0f, 1250.0f, 0.0f);
            return sound;
        }
        case SamusSfx::IvanWatchOut: {
            SamusSound sound(SecondsToFrames(0.18f) * OUTPUT_CHANNELS);
            AddBeep(sound, 0.0f, 0.07f, 1300.0f, 900.0f, 0.0f);
            AddBeep(sound, 0.1f, 0.07f, 1300.0f, 900.0f, 0.0f);
            return sound;
        }
        // Three level beeps and a rising one, as he switches over to playing Navi.
        case SamusSfx::IvanBeeps: {
            SamusSound sound(SecondsToFrames(0.46f) * OUTPUT_CHANNELS);
            AddBeep(sound, 0.0f, 0.05f, 1100.0f, 1100.0f, 0.0f);
            AddBeep(sound, 0.12f, 0.05f, 1100.0f, 1100.0f, 0.0f);
            AddBeep(sound, 0.24f, 0.05f, 1100.0f, 1100.0f, 0.0f);
            AddBeep(sound, 0.36f, 0.09f, 1000.0f, 1500.0f, 0.0f);
            return sound;
        }
        default:
            return std::nullopt;
    }
}

[[nodiscard]] static const SamusSound* GetSound(SamusSfx sfx) {
    const size_t index = static_cast<size_t>(sfx);

    if (!sSoundLoaded[index] && (sSfxPaths[index] == nullptr)) {
        sSoundLoaded[index] = true;
        sSounds[index] = SynthesizeSound(sfx);
    }
    if (!sSoundLoaded[index]) {
        sSoundLoaded[index] = true;
        auto file =
            Ship::Context::GetRawInstance()->GetResourceManager()->GetArchiveManager()->LoadFile(sSfxPaths[index]);
        if ((file != nullptr) && (file->Buffer != nullptr)) {
            sSounds[index] = DecodeWav(*file->Buffer);
            if (sSounds[index].has_value() && IsReversed(sfx)) {
                Reverse(*sSounds[index]);
            }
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
