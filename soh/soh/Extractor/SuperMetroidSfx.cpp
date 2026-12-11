#include "SuperMetroidSfx.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <map>
#include <memory>
#include <tuple>
#include <utility>

#include <ship/Context.h>
#include <spdlog/spdlog.h>
#include <zip.h>

#include "soh/OTRGlobals.h"
#include "soh/Extractor/SuperMetroidMusic.h"

#include <Snes_Spc.h>

#ifdef _WIN32
#include <Windows.h>
#else
#include "portable-file-dialogs.h"
#endif

namespace SuperMetroidSfx {

// Super Metroid (Japan, USA) (En,Ja), headerless: the No-Intro / Metroid Construction / TASVideos hash.
static constexpr uint32_t ROM_CRC32 = 0xD63ED5F8;
static constexpr size_t ROM_SIZE = 0x300000;
static constexpr size_t COPIER_HEADER_SIZE = 0x200;
static constexpr size_t COPIER_HEADER_ALIGNMENT = 0x8000;

// $CF:8000 (LoROM): the boot APU upload of the SPC engine with its shared instruments, trackers and samples.
static constexpr size_t SPC_UPLOAD_OFFSET = 0x278000;
static constexpr size_t SPC_UPLOAD_MAX_BLOCKS = 64;
static constexpr uint16_t SPC_ENTRY_MIN = 0x0200;
static constexpr uint16_t SPC_ENTRY_MAX = 0xFFC0;
// $D6:98B7: the Tourian music data upload (PJBoy's music pointers at $8F:E7E1, entry 1Eh), in the same block format.
// It brings the song-specific instruments the Metroid cries use.
static constexpr size_t TOURIAN_MUSIC_OFFSET = 0x2B18B7;
// The music pointer table at $8F:E7E1, indexed by music data value; each entry is a long pointer to a song set.
static constexpr size_t MUSIC_POINTER_TABLE_OFFSET = 0x7E7E1;
static constexpr uint8_t TOURIAN_MUSIC_DATA = 0x1E;
static constexpr uint8_t INTRO_MUSIC_DATA = 0x36;
static constexpr uint8_t INTRO_MUSIC_TRACK = 0x05;

static constexpr size_t SPC_RAM_SIZE = 0x10000;
static constexpr size_t SPC_FILE_SIZE = 0x10200;
static constexpr size_t SPC_FILE_RAM = 0x100;
static constexpr size_t SPC_FILE_DSP = 0x10100;
static constexpr uint8_t SPC_FILE_NO_ID666 = 27;
static constexpr uint8_t SPC_FILE_MINOR_VERSION = 30;
static constexpr uint8_t SPC_STACK_POINTER = 0xEF;
static constexpr uint8_t SPC_TEST_REGISTER_DEFAULT = 0x0A;
static constexpr size_t SPC_REG_TEST = 0xF0;
static constexpr size_t DSP_REG_FLG = 0x6C;
static constexpr uint8_t DSP_FLG_POWER_ON = 0xE0;

static constexpr const char* ARCHIVE_NAME = "samus-sfx.o2r";
static constexpr const char* ARCHIVE_SOUND_DIR = "sounds/samus/";
static constexpr const char* MUSIC_PACK_NAME = "samus-intro-music.ootrs";
// Soundfont 0x20 (Ganondorf Battle), as a background music track.
static constexpr const char* MUSIC_META = "Super Metroid Intro\n20\nbgm\n";

static constexpr int SAMPLE_RATE = Snes_Spc::sample_rate;
static constexpr int CHANNELS = 2;
static constexpr size_t CHUNK_FRAMES = 512;
static constexpr int SILENCE_LEVEL = 16;
static constexpr size_t WARMUP_FRAMES = SAMPLE_RATE / 4;
static constexpr size_t ONE_SHOT_MAX_FRAMES = SAMPLE_RATE * 6;
static constexpr size_t ONE_SHOT_SILENT_TAIL_FRAMES = SAMPLE_RATE / 2;
static constexpr size_t NOTHING_PLAYED_FRAMES = SAMPLE_RATE;
static constexpr size_t LOOP_RENDER_FRAMES = SAMPLE_RATE * 8;
static constexpr size_t ENVELOPE_BLOCK_FRAMES = 64;
static constexpr size_t LOOP_MIN_FRAMES = SAMPLE_RATE / 25;
static constexpr size_t LOOP_MAX_FRAMES = SAMPLE_RATE * 3 / 2;
static constexpr size_t LOOP_CORRELATION_FRAMES = 16384;
static constexpr float LOOP_MATCH_LIMIT = 0.15f;
static constexpr size_t CROSSFADE_FRAMES = 512;
static constexpr size_t INTRO_MIN_FRAMES = SAMPLE_RATE / 10;
static constexpr size_t FADE_OUT_FRAMES = 64;

enum class Capture : uint8_t {
    OneShot,
    Intro,
    Loop,
};

typedef struct SfxSpec {
    const char* name;
    int library; // CPU IO port of the sound library
    uint8_t index;
    Capture capture;
    bool needsTourian = false; // uses a song-specific instrument from the Tourian music data
} SfxSpec;

// Library and index numbers from PJBoy's "Sound effects by library" list (patrickjohnston.org).
// clang-format off
static constexpr std::array<SfxSpec, 39> sSfxSpecs = { {
    { "ammo_missile_shot",      1, 0x03, Capture::OneShot },
    { "ammo_powerbomb_shot",    1, 0x01, Capture::OneShot },
    { "ammo_select",            1, 0x39, Capture::OneShot },
    { "ammo_supermissile_shot", 1, 0x04, Capture::OneShot },
    { "beam_charge_loop",       1, 0x41, Capture::Loop },
    { "beam_charge_start",      1, 0x08, Capture::Intro },
    { "beam_grapple_loop",      1, 0x06, Capture::Loop },
    { "beam_hyper_shot",        1, 0x17, Capture::OneShot },
    { "beam_hyper_shot2",       1, 0x1F, Capture::OneShot },
    { "beam_ice_charge_shot",   1, 0x18, Capture::OneShot },
    { "beam_ice_charge_start",  1, 0x08, Capture::Intro },
    { "beam_ice_shot",          1, 0x0C, Capture::OneShot },
    { "beam_ice_shot2",         1, 0x0E, Capture::OneShot },
    { "beam_plasma_shot",       1, 0x13, Capture::OneShot },
    { "beam_shot",              1, 0x0B, Capture::OneShot },
    { "beam_shot2",             1, 0x12, Capture::OneShot },
    { "beam_shot3",             1, 0x16, Capture::OneShot },
    { "beam_spazer_shot",       1, 0x0F, Capture::OneShot },
    { "beam_wave_shot",         1, 0x0D, Capture::OneShot },
    { "enemy_dud_shot",         1, 0x3D, Capture::OneShot },
    { "enemy_frozen",           3, 0x0A, Capture::OneShot },
    { "enemy_killed",           2, 0x09, Capture::OneShot },
    { "metroid_cry",            2, 0x58, Capture::OneShot, true },
    { "metroid_drain",          2, 0x50, Capture::OneShot, true },
    { "metroid_shot",           2, 0x5A, Capture::OneShot, true },
    { "menu_select",            1, 0x38, Capture::OneShot },
    { "pickup_ammo",            2, 0x03, Capture::OneShot },
    { "pickup_heal",            2, 0x01, Capture::OneShot },
    { "samus_damage",           1, 0x35, Capture::OneShot },
    { "samus_flip",             1, 0x31, Capture::Loop },
    { "samus_flip_slow",        1, 0x2F, Capture::Loop },
    { "samus_flip_start",       1, 0x31, Capture::Intro },
    { "samus_land",             3, 0x05, Capture::OneShot },
    { "samus_lowhealth",        3, 0x02, Capture::Loop },
    { "screwattack_loop",       1, 0x33, Capture::Loop },
    { "screwattack_start",      1, 0x33, Capture::Intro },
    { "speedbooster_loop",      3, 0x03, Capture::Loop },
    { "speedbooster_start",     3, 0x03, Capture::Intro },
    { "station_disengaged",     2, 0x38, Capture::OneShot },
} };
// clang-format on

typedef std::vector<int16_t> Pcm;

typedef struct LoopPoints {
    size_t start;
    size_t length;
} LoopPoints;

[[nodiscard]] static uint32_t Crc32(const std::vector<uint8_t>& data) {
    uint32_t crc = 0xFFFFFFFF;
    for (const uint8_t byte : data) {
        crc ^= byte;
        for (int bit = 0; bit < 8; bit++) {
            crc = (crc >> 1) ^ (0xEDB88320 & (0u - (crc & 1)));
        }
    }
    return ~crc;
}

[[nodiscard]] static uint16_t Read16(const std::vector<uint8_t>& data, size_t offset) {
    return static_cast<uint16_t>(data.at(offset) | (data.at(offset + 1) << 8));
}

std::optional<std::string> PickRomPath() {
#ifdef _WIN32
    static constexpr char filter[] = "SNES ROMs\x00*.sfc;*.smc\x00"
                                     "All Files\x00*.*\x00";
    std::array<char, 512> nameBuffer = {};
    OPENFILENAMEA box = {};
    box.lStructSize = sizeof(box);
    box.lpstrFile = nameBuffer.data();
    box.nMaxFile = static_cast<DWORD>(nameBuffer.size());
    box.lpstrTitle = "Open Super Metroid ROM";
    box.lpstrFilter = filter;
    box.Flags =
        OFN_NOCHANGEDIR | OFN_ENABLESIZING | OFN_FILEMUSTEXIST | OFN_LONGNAMES | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY;
    if (!GetOpenFileNameA(&box) || (nameBuffer.at(0) == '\0')) {
        return std::nullopt;
    }
    return std::string(nameBuffer.data());
#else
    if (!pfd::settings::available()) {
        SPDLOG_ERROR("No file picker is available to select a Super Metroid ROM");
        return std::nullopt;
    }
    const auto selection =
        pfd::open_file("Select a Super Metroid ROM", ".", { "SNES ROMs", "*.sfc *.smc", "All Files", "*" }).result();
    if (selection.empty()) {
        return std::nullopt;
    }
    return selection.at(0);
#endif
}

std::variant<std::vector<uint8_t>, std::string> LoadRom(const std::string& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file.is_open()) {
        return std::string("The file could not be opened.");
    }

    std::vector<uint8_t> rom{ std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>() };
    if ((rom.size() % COPIER_HEADER_ALIGNMENT) == COPIER_HEADER_SIZE) {
        rom.erase(rom.begin(), rom.begin() + COPIER_HEADER_SIZE);
    }

    if ((rom.size() != ROM_SIZE) || (Crc32(rom) != ROM_CRC32)) {
        return std::string("This is not a supported Super Metroid ROM.\n\n"
                           "The sound extractor needs the unmodified Super Metroid (Japan, USA) ROM, "
                           "CRC32 D63ED5F8 without a copier header.");
    }
    return rom;
}

size_t GetSoundCount() {
    return sSfxSpecs.size() + 1;
}

[[nodiscard]] static std::filesystem::path GetModsPath() {
    std::string modsPath = Ship::Context::LocateFileAcrossAppDirs("mods", appShortName);
    if (!std::filesystem::exists(modsPath)) {
        modsPath = Ship::Context::GetPathRelativeToAppDirectory("mods", appShortName);
        std::error_code ec;
        std::filesystem::create_directories(modsPath, ec);
    }
    return modsPath;
}

std::string GetArchivePath() {
    return (GetModsPath() / ARCHIVE_NAME).string();
}

std::string GetMusicPackPath() {
    return (GetModsPath() / MUSIC_PACK_NAME).string();
}

// Copies an APU upload's blocks into the SPC RAM; returns the destination word of its zero-size terminator.
[[nodiscard]] static std::optional<uint16_t> ApplyUpload(const std::vector<uint8_t>& rom, size_t offset,
                                                         std::vector<uint8_t>& image) {
    for (size_t block = 0; block < SPC_UPLOAD_MAX_BLOCKS; block++) {
        if (offset + 4 > rom.size()) {
            break;
        }
        const uint16_t size = Read16(rom, offset);
        const uint16_t destination = Read16(rom, offset + 2);
        offset += 4;

        if (size == 0) {
            return destination;
        }
        if ((static_cast<size_t>(destination) + size > SPC_RAM_SIZE) || (offset + size > rom.size())) {
            SPDLOG_ERROR("Super Metroid SPC upload block {:04X} bytes at {:04X} is out of range", size, destination);
            return std::nullopt;
        }
        std::copy_n(rom.begin() + offset, size, image.begin() + SPC_FILE_RAM + destination);
        offset += size;
    }

    SPDLOG_ERROR("Super Metroid SPC upload at {:06X} has no terminator", offset);
    return std::nullopt;
}

// Starts the engine as the boot ROM would after the upload: RAM loaded, DSP at its power-on state, PC at the entry.
[[nodiscard]] static std::optional<std::vector<uint8_t>> BuildSpcImage(const std::vector<uint8_t>& rom) {
    static constexpr char signature[] = "SNES-SPC700 Sound File Data v0.30\x1A\x1A";
    std::vector<uint8_t> image(SPC_FILE_SIZE, 0);
    std::copy_n(signature, sizeof(signature) - 1, image.begin());
    image.at(0x23) = SPC_FILE_NO_ID666;
    image.at(0x24) = SPC_FILE_MINOR_VERSION;

    const std::optional<uint16_t> entry = ApplyUpload(rom, SPC_UPLOAD_OFFSET, image);
    if (!entry.has_value()) {
        return std::nullopt;
    }
    if ((*entry < SPC_ENTRY_MIN) || (*entry >= SPC_ENTRY_MAX)) {
        SPDLOG_ERROR("Super Metroid SPC entry point {:04X} is out of range", *entry);
        return std::nullopt;
    }
    image.at(0x25) = static_cast<uint8_t>(*entry & 0xFF);
    image.at(0x26) = static_cast<uint8_t>(*entry >> 8);
    image.at(0x2B) = SPC_STACK_POINTER;
    image.at(SPC_FILE_RAM + SPC_REG_TEST) = SPC_TEST_REGISTER_DEFAULT;
    image.at(SPC_FILE_DSP + DSP_REG_FLG) = DSP_FLG_POWER_ON;
    return image;
}

// The boot image with the Tourian music data loaded on top, as it is in the Metroid rooms.
[[nodiscard]] static std::optional<std::vector<uint8_t>> BuildTourianImage(const std::vector<uint8_t>& rom,
                                                                           const std::vector<uint8_t>& bootImage) {
    std::vector<uint8_t> image = bootImage;
    if (!ApplyUpload(rom, TOURIAN_MUSIC_OFFSET, image).has_value()) {
        return std::nullopt;
    }
    return image;
}

// The file offset of a song set, from the LoROM long pointer in the music pointer table.
[[nodiscard]] static size_t MusicDataOffset(const std::vector<uint8_t>& rom, uint8_t musicData) {
    const size_t entry = MUSIC_POINTER_TABLE_OFFSET + musicData;
    const size_t bank = rom.at(entry + 2) & 0x7F;
    const size_t address = rom.at(entry) | (rom.at(entry + 1) << 8);
    return (bank * 0x8000) + (address & 0x7FFF);
}

[[nodiscard]] static std::optional<std::vector<uint8_t>> ConvertIntroMusic(const std::vector<uint8_t>& rom,
                                                                           const std::vector<uint8_t>& bootImage) {
    if (MusicDataOffset(rom, TOURIAN_MUSIC_DATA) != TOURIAN_MUSIC_OFFSET) {
        SPDLOG_ERROR("Super Metroid's music pointer table is not where it was expected");
        return std::nullopt;
    }
    std::vector<uint8_t> image = bootImage;
    if (!ApplyUpload(rom, MusicDataOffset(rom, INTRO_MUSIC_DATA), image).has_value()) {
        return std::nullopt;
    }
    return SuperMetroidMusic::ConvertSong(image, INTRO_MUSIC_TRACK);
}

[[nodiscard]] static bool IsLoud(const Pcm& pcm, size_t frame) {
    return (std::abs(pcm.at(frame * CHANNELS)) > SILENCE_LEVEL) ||
           (std::abs(pcm.at(frame * CHANNELS + 1)) > SILENCE_LEVEL);
}

[[nodiscard]] static std::optional<Pcm> Render(const std::vector<uint8_t>& image, const SfxSpec& spec) {
    auto spc = std::make_unique<Snes_Spc>();
    if ((spc->init() != nullptr) || (spc->load_spc(image.data(), static_cast<long>(image.size())) != nullptr)) {
        SPDLOG_ERROR("The SPC emulator could not load the Super Metroid sound engine");
        return std::nullopt;
    }

    std::array<Snes_Spc::sample_t, CHUNK_FRAMES* CHANNELS> chunk = {};
    const auto runChunk = [&spc, &chunk]() -> size_t {
        spc->set_output(chunk.data(), static_cast<int>(chunk.size()));
        spc->end_frame(static_cast<int>(CHUNK_FRAMES) * Snes_Spc::clocks_per_sample);
        return std::min(static_cast<size_t>(spc->sample_count()), chunk.size());
    };

    for (size_t frame = 0; frame < WARMUP_FRAMES; frame += CHUNK_FRAMES) {
        runChunk();
    }
    spc->write_port(0, spec.library, spec.index);

    const bool oneShot = spec.capture == Capture::OneShot;
    const size_t maxFrames = oneShot ? ONE_SHOT_MAX_FRAMES : LOOP_RENDER_FRAMES;
    Pcm output;
    output.reserve(maxFrames * CHANNELS);
    bool started = false;
    size_t silentFrames = 0;
    while (output.size() < maxFrames * CHANNELS) {
        const size_t count = runChunk();
        const size_t firstFrame = output.size() / CHANNELS;
        output.insert(output.end(), chunk.begin(), chunk.begin() + count);

        if (!oneShot) {
            continue;
        }
        for (size_t frame = firstFrame; frame < output.size() / CHANNELS; frame++) {
            if (IsLoud(output, frame)) {
                started = true;
                silentFrames = 0;
            } else if (started) {
                silentFrames++;
            }
        }
        if ((started && (silentFrames >= ONE_SHOT_SILENT_TAIL_FRAMES)) ||
            (!started && (output.size() / CHANNELS >= NOTHING_PLAYED_FRAMES))) {
            break;
        }
    }
    return output;
}

[[nodiscard]] static Pcm Slice(const Pcm& pcm, size_t startFrame, size_t endFrame) {
    return Pcm(pcm.begin() + startFrame * CHANNELS, pcm.begin() + endFrame * CHANNELS);
}

[[nodiscard]] static Pcm TrimLeadingSilence(const Pcm& pcm) {
    const size_t frames = pcm.size() / CHANNELS;
    size_t start = 0;
    while ((start < frames) && !IsLoud(pcm, start)) {
        start++;
    }
    return Slice(pcm, start, frames);
}

[[nodiscard]] static std::optional<Pcm> FinishOneShot(const Pcm& pcm) {
    size_t end = pcm.size() / CHANNELS;
    while ((end > 0) && !IsLoud(pcm, end - 1)) {
        end--;
    }
    if (end == 0) {
        return std::nullopt;
    }

    Pcm output = Slice(pcm, 0, end);
    const size_t fadeFrames = std::min(FADE_OUT_FRAMES, end);
    for (size_t i = 0; i < fadeFrames; i++) {
        const size_t frame = end - fadeFrames + i;
        const float gain = 1.0f - static_cast<float>(i + 1) / static_cast<float>(fadeFrames);
        for (int ch = 0; ch < CHANNELS; ch++) {
            int16_t& sample = output.at(frame * CHANNELS + ch);
            sample = static_cast<int16_t>(sample * gain);
        }
    }
    return output;
}

[[nodiscard]] static float EnvelopeDifference(const std::vector<float>& envelope, size_t a, size_t b, size_t count) {
    float difference = 0.0f;
    float total = 0.0f;
    for (size_t i = 0; i < count; i++) {
        difference += std::fabs(envelope.at(a + i) - envelope.at(b + i));
        total += envelope.at(a + i) + envelope.at(b + i);
    }
    return (total > 0.0f) ? (difference / total) : std::numeric_limits<float>::max();
}

[[nodiscard]] static float Correlation(const std::vector<float>& mono, size_t a, size_t b, size_t count) {
    double product = 0.0;
    double energyA = 0.0;
    double energyB = 0.0;
    for (size_t i = 0; i < count; i++) {
        const double sampleA = mono.at(a + i);
        const double sampleB = mono.at(b + i);
        product += sampleA * sampleB;
        energyA += sampleA * sampleA;
        energyB += sampleB * sampleB;
    }
    const double energy = std::sqrt(energyA * energyB);
    return (energy > 0.0) ? static_cast<float>(product / energy) : 0.0f;
}

// Finds the period from the sustained second half of the render, then the earliest point the sound repeats with it.
[[nodiscard]] static std::optional<LoopPoints> FindLoop(const Pcm& pcm) {
    const size_t frames = pcm.size() / CHANNELS;
    std::vector<float> mono(frames);
    for (size_t i = 0; i < frames; i++) {
        mono.at(i) = (static_cast<float>(pcm.at(i * CHANNELS)) + pcm.at(i * CHANNELS + 1)) * 0.5f;
    }

    const size_t blocks = frames / ENVELOPE_BLOCK_FRAMES;
    std::vector<float> envelope(blocks);
    for (size_t block = 0; block < blocks; block++) {
        float sum = 0.0f;
        for (size_t i = 0; i < ENVELOPE_BLOCK_FRAMES; i++) {
            sum += std::fabs(mono.at(block * ENVELOPE_BLOCK_FRAMES + i));
        }
        envelope.at(block) = sum / static_cast<float>(ENVELOPE_BLOCK_FRAMES);
    }

    const size_t analysisStart = blocks / 2;
    const size_t minLag = LOOP_MIN_FRAMES / ENVELOPE_BLOCK_FRAMES;
    const size_t maxLag = std::min(LOOP_MAX_FRAMES / ENVELOPE_BLOCK_FRAMES, (blocks - analysisStart) / 2);
    if (maxLag <= minLag) {
        return std::nullopt;
    }

    float tailLevel = 0.0f;
    for (size_t block = analysisStart; block < blocks; block++) {
        tailLevel += envelope.at(block);
    }
    if (tailLevel / static_cast<float>(blocks - analysisStart) < SILENCE_LEVEL) {
        return std::nullopt;
    }

    std::vector<float> differences(maxLag + 1, std::numeric_limits<float>::max());
    float bestDifference = std::numeric_limits<float>::max();
    for (size_t lag = minLag; lag <= maxLag; lag++) {
        differences.at(lag) = EnvelopeDifference(envelope, analysisStart, analysisStart + lag, maxLag);
        bestDifference = std::min(bestDifference, differences.at(lag));
    }
    if (bestDifference > LOOP_MATCH_LIMIT) {
        return std::nullopt;
    }

    // The shortest lag that matches about as well as the best is the period rather than a multiple of it.
    size_t lag = minLag;
    while (differences.at(lag) > (bestDifference * 1.25f) + 0.01f) {
        lag++;
    }

    const size_t coarse = lag * ENVELOPE_BLOCK_FRAMES;
    const size_t correlationStart = analysisStart * ENVELOPE_BLOCK_FRAMES;
    const size_t correlationLength =
        std::min(LOOP_CORRELATION_FRAMES, frames - correlationStart - coarse - ENVELOPE_BLOCK_FRAMES);
    size_t period = coarse;
    float bestCorrelation = -1.0f;
    for (size_t candidate = coarse - ENVELOPE_BLOCK_FRAMES; candidate <= coarse + ENVELOPE_BLOCK_FRAMES; candidate++) {
        const float correlation = Correlation(mono, correlationStart, correlationStart + candidate, correlationLength);
        if (correlation > bestCorrelation) {
            bestCorrelation = correlation;
            period = candidate;
        }
    }

    const size_t periodBlocks = std::max<size_t>(1, (period + ENVELOPE_BLOCK_FRAMES / 2) / ENVELOPE_BLOCK_FRAMES);
    const float startLimit = std::max(bestDifference * 2.0f, 0.05f);
    size_t startBlock = analysisStart;
    for (size_t block = 0; block + 2 * periodBlocks <= blocks; block++) {
        if (EnvelopeDifference(envelope, block, block + periodBlocks, periodBlocks) <= startLimit) {
            startBlock = block;
            break;
        }
    }

    const size_t start = std::max(startBlock * ENVELOPE_BLOCK_FRAMES, CROSSFADE_FRAMES);
    if (start + period > frames) {
        return std::nullopt;
    }
    return LoopPoints{ start, period };
}

// Crossfades the loop's end into the audio just before its start, which the period makes nearly identical.
[[nodiscard]] static Pcm MakeLoop(const Pcm& pcm, const LoopPoints& loop) {
    Pcm output = Slice(pcm, loop.start, loop.start + loop.length);
    const size_t fadeFrames = std::min(CROSSFADE_FRAMES, loop.length / 4);
    for (size_t i = 0; i < fadeFrames; i++) {
        const size_t frame = loop.length - fadeFrames + i;
        const float blend = static_cast<float>(i + 1) / static_cast<float>(fadeFrames + 1);
        for (int ch = 0; ch < CHANNELS; ch++) {
            const float current = pcm.at((loop.start + frame) * CHANNELS + ch);
            const float previous = pcm.at((loop.start + frame - loop.length) * CHANNELS + ch);
            output.at(frame * CHANNELS + ch) =
                static_cast<int16_t>(std::lround(current + (previous - current) * blend));
        }
    }
    return output;
}

[[nodiscard]] static std::optional<Pcm> CaptureSound(const Pcm& rendered, const SfxSpec& spec) {
    const Pcm pcm = TrimLeadingSilence(rendered);
    if (spec.capture == Capture::OneShot) {
        return FinishOneShot(pcm);
    }

    const std::optional<LoopPoints> loop = FindLoop(pcm);
    if (!loop.has_value()) {
        SPDLOG_WARN("No loop found in Super Metroid sound {}; saving it as a one-shot", spec.name);
        return FinishOneShot(pcm);
    }

    if (spec.capture == Capture::Loop) {
        return MakeLoop(pcm, *loop);
    }
    // A short intro is extended by one period so it still ends where the loop starts.
    const size_t introEnd = (loop->start >= INTRO_MIN_FRAMES) ? loop->start : (loop->start + loop->length);
    return Slice(pcm, 0, introEnd);
}

[[nodiscard]] static std::vector<uint8_t> EncodeWav(const Pcm& pcm) {
    const uint32_t dataSize = static_cast<uint32_t>(pcm.size() * sizeof(int16_t));
    std::vector<uint8_t> wav;
    wav.reserve(44 + dataSize);
    const auto put = [&wav](uint32_t value, int bytes) {
        for (int i = 0; i < bytes; i++) {
            wav.push_back(static_cast<uint8_t>(value >> (i * 8)));
        }
    };
    const auto putTag = [&wav](const char* tag) { wav.insert(wav.end(), tag, tag + 4); };

    putTag("RIFF");
    put(36 + dataSize, 4);
    putTag("WAVE");
    putTag("fmt ");
    put(16, 4);
    put(1, 2);
    put(CHANNELS, 2);
    put(SAMPLE_RATE, 4);
    put(static_cast<uint32_t>(SAMPLE_RATE * CHANNELS * sizeof(int16_t)), 4);
    put(static_cast<uint32_t>(CHANNELS * sizeof(int16_t)), 2);
    put(16, 2);
    putTag("data");
    put(dataSize, 4);
    for (const int16_t sample : pcm) {
        put(static_cast<uint16_t>(sample), 2);
    }
    return wav;
}

// Written to a new file and swapped in, since libzip can't rename over an existing archive on Windows.
[[nodiscard]] static bool WriteZip(const std::string& archivePath,
                                   const std::vector<std::pair<std::string, std::vector<uint8_t>>>& files) {
    const std::string tempPath = archivePath + ".tmp";
    std::error_code fsError;
    std::filesystem::remove(tempPath, fsError);

    int error = 0;
    zip_t* zip = zip_open(tempPath.c_str(), ZIP_CREATE | ZIP_EXCL, &error);
    if (zip == nullptr) {
        SPDLOG_ERROR("Could not create {} (libzip error {})", tempPath, error);
        return false;
    }

    for (const auto& [path, data] : files) {
        zip_source_t* source = zip_source_buffer(zip, data.data(), data.size(), 0);
        if ((source == nullptr) || (zip_file_add(zip, path.c_str(), source, ZIP_FL_ENC_UTF_8 | ZIP_FL_OVERWRITE) < 0)) {
            SPDLOG_ERROR("Could not add {} to {}: {}", path, archivePath, zip_strerror(zip));
            if (source != nullptr) {
                zip_source_free(source);
            }
            zip_discard(zip);
            return false;
        }
    }

    if (zip_close(zip) < 0) {
        SPDLOG_ERROR("Could not write {}: {}", tempPath, zip_strerror(zip));
        zip_discard(zip);
        std::filesystem::remove(tempPath, fsError);
        return false;
    }

    std::filesystem::rename(tempPath, archivePath, fsError);
    if (fsError) {
        SPDLOG_ERROR("Could not replace {}: {}", archivePath, fsError.message());
        std::filesystem::remove(tempPath, fsError);
        return false;
    }
    return true;
}

bool WriteArchive(const std::vector<uint8_t>& rom, const std::string& archivePath, std::atomic<size_t>* progress) {
    const std::optional<std::vector<uint8_t>> image = BuildSpcImage(rom);
    if (!image.has_value()) {
        return false;
    }

    std::optional<std::optional<std::vector<uint8_t>>> tourianImage;
    std::map<std::tuple<int, uint8_t, bool, bool>, std::optional<Pcm>> renders;
    std::vector<std::pair<std::string, std::vector<uint8_t>>> files;
    for (const SfxSpec& spec : sSfxSpecs) {
        const auto key = std::make_tuple(spec.library, spec.index, spec.capture == Capture::OneShot, spec.needsTourian);
        if (!renders.contains(key)) {
            if (spec.needsTourian && !tourianImage.has_value()) {
                tourianImage = BuildTourianImage(rom, *image);
            }
            const std::optional<std::vector<uint8_t>>& source = spec.needsTourian ? *tourianImage : image;
            renders.emplace(key, source.has_value() ? Render(*source, spec) : std::nullopt);
        }

        const std::optional<Pcm>& rendered = renders.at(key);
        const std::optional<Pcm> sound = rendered.has_value() ? CaptureSound(*rendered, spec) : std::nullopt;
        if (sound.has_value() && !sound->empty()) {
            files.emplace_back(std::string(ARCHIVE_SOUND_DIR) + spec.name + ".wav", EncodeWav(*sound));
        } else {
            SPDLOG_WARN("Super Metroid sound {} (library {}, {:02X}) rendered silent", spec.name, spec.library,
                        spec.index);
        }

        if (progress != nullptr) {
            (*progress)++;
        }
    }

    const std::optional<std::vector<uint8_t>> music = ConvertIntroMusic(rom, *image);
    if (music.has_value()) {
        const std::string meta = MUSIC_META;
        const std::string name = INTRO_MUSIC_NAME;
        if (!WriteZip(GetMusicPackPath(), { { name + ".seq", *music },
                                            { name + ".meta", std::vector<uint8_t>(meta.begin(), meta.end()) } })) {
            SPDLOG_WARN("The Super Metroid intro music could not be written to {}", GetMusicPackPath());
        }
    } else {
        SPDLOG_WARN("The Super Metroid intro music could not be converted");
    }
    if (progress != nullptr) {
        (*progress)++;
    }

    if (files.empty()) {
        SPDLOG_ERROR("No Super Metroid sounds were rendered");
        return false;
    }
    SPDLOG_INFO("Writing {} of {} Super Metroid sounds to {}", files.size(), sSfxSpecs.size(), archivePath);
    return WriteZip(archivePath, files);
}

} // namespace SuperMetroidSfx
