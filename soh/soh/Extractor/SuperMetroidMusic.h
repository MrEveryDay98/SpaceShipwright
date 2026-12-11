#pragma once

#include <cstdint>
#include <optional>
#include <vector>

// Converts a Super Metroid song into an Ocarina of Time sequence played with the game's own instruments.
namespace SuperMetroidMusic {

// Plays the track on an SPC image with its song set loaded and returns the sequence data, for soundfont 0x20.
[[nodiscard]] std::optional<std::vector<uint8_t>> ConvertSong(const std::vector<uint8_t>& spcImage, uint8_t track);

} // namespace SuperMetroidMusic
