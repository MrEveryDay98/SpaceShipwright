#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <variant>
#include <vector>

// Renders Super Metroid's sound effects from the user's own ROM into a mod archive of WAVs.
namespace SuperMetroidSfx {

[[nodiscard]] std::optional<std::string> PickRomPath();

// The headerless ROM if it is the supported version, otherwise why it was rejected.
[[nodiscard]] std::variant<std::vector<uint8_t>, std::string> LoadRom(const std::string& path);

// The sound effects plus the intro music.
[[nodiscard]] size_t GetSoundCount();
[[nodiscard]] std::string GetArchivePath();
// The intro music, converted to a sequence on the game's own instruments, as a custom music pack.
[[nodiscard]] std::string GetMusicPackPath();

inline constexpr const char* INTRO_MUSIC_NAME = "Super Metroid Intro";

// Also writes the music pack. Increments progress once per sound.
[[nodiscard]] bool WriteArchive(const std::vector<uint8_t>& rom, const std::string& archivePath,
                                std::atomic<size_t>* progress);

} // namespace SuperMetroidSfx
