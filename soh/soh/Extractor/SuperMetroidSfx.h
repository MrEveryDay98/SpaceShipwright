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

[[nodiscard]] size_t GetSoundCount();
[[nodiscard]] std::string GetArchivePath();

// Increments progress once per sound.
[[nodiscard]] bool WriteArchive(const std::vector<uint8_t>& rom, const std::string& archivePath,
                                std::atomic<size_t>* progress);

} // namespace SuperMetroidSfx
