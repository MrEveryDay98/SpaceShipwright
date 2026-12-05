#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

typedef struct SamusSfxRom {
    std::string path;
    std::vector<uint8_t> data;
} SamusSfxRom;

[[nodiscard]] bool SamusSfxSetup_ShouldOfferAtBoot();
void SamusSfxSetup_DeclineAtBoot();
// Asks for a Super Metroid ROM, with an error box when the file isn't the supported version.
[[nodiscard]] std::optional<SamusSfxRom> SamusSfxSetup_PickRom();
void SamusSfxSetup_ExtractFromMenu();
