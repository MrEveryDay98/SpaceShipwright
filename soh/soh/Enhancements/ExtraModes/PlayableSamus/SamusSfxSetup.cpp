#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusSfxSetup.h"

#include <filesystem>
#include <memory>
#include <utility>
#include <variant>

#include <libultraship/bridge/consolevariablebridge.h>
#include <ship/Context.h>
#include <ship/resource/ResourceManager.h>
#include <ship/resource/archive/Archive.h>
#include <ship/resource/archive/ArchiveManager.h>
#include <ship/window/Window.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusAudio.h"
#include "soh/Extractor/Extract.h"
#include "soh/Extractor/SuperMetroidSfx.h"
#include "soh/SohGui/SohGui.hpp"

#define CVAR_SAMUS_SFX_PROMPT_DECLINED_NAME CVAR_ENHANCEMENT("PlayableSamus.SfxPromptDeclined")

bool SamusSfxSetup_ShouldOfferAtBoot() {
    return CVAR_PLAYABLE_SAMUS_VALUE && !CVarGetInteger(CVAR_SAMUS_SFX_PROMPT_DECLINED_NAME, 0) &&
           !std::filesystem::exists(SuperMetroidSfx::GetArchivePath());
}

void SamusSfxSetup_DeclineAtBoot() {
    CVarSetInteger(CVAR_SAMUS_SFX_PROMPT_DECLINED_NAME, 1);
    Ship::Context::GetRawInstance()->GetWindow()->GetGui()->SaveConsoleVariablesNextFrame();
}

std::optional<SamusSfxRom> SamusSfxSetup_PickRom() {
    const std::optional<std::string> path = SuperMetroidSfx::PickRomPath();
    if (!path.has_value()) {
        return std::nullopt;
    }

    auto rom = SuperMetroidSfx::LoadRom(*path);
    if (const std::string* error = std::get_if<std::string>(&rom)) {
        Extractor::ShowErrorBox("Super Metroid ROM Rejected", error->c_str());
        return std::nullopt;
    }
    return SamusSfxRom{ *path, std::move(std::get<std::vector<uint8_t>>(rom)) };
}

[[nodiscard]] static std::shared_ptr<Ship::Archive> FindMountedArchive(Ship::ArchiveManager& manager,
                                                                       const std::string& path) {
    const auto archives = manager.GetArchives();
    for (const auto& archive : *archives) {
        std::error_code ec;
        if (std::filesystem::equivalent(archive->GetPath(), path, ec)) {
            return archive;
        }
    }
    return nullptr;
}

void SamusSfxSetup_ExtractFromMenu() {
    const std::optional<SamusSfxRom> rom = SamusSfxSetup_PickRom();
    if (!rom.has_value()) {
        return;
    }

    const std::string archivePath = SuperMetroidSfx::GetArchivePath();
    const auto manager = Ship::Context::GetRawInstance()->GetResourceManager()->GetArchiveManager();
    // libzip can't replace an archive that is still open, so the old one is unmounted first.
    const std::shared_ptr<Ship::Archive> mounted = FindMountedArchive(*manager, archivePath);
    if (mounted != nullptr) {
        manager->RemoveArchive(mounted);
    }
    // Custom music is only registered at startup, so a replaced music pack is picked up on the next launch.
    const std::shared_ptr<Ship::Archive> musicPack = FindMountedArchive(*manager, SuperMetroidSfx::GetMusicPackPath());
    if (musicPack != nullptr) {
        manager->RemoveArchive(musicPack);
    }

    const bool written = SuperMetroidSfx::WriteArchive(rom->data, archivePath, nullptr);
    if (written || (mounted != nullptr)) {
        manager->AddArchive(archivePath);
    }
    SamusAudio_ReloadSounds();

    if (written) {
        SohGui::RegisterPopup("Samus Sounds", "The Super Metroid sounds were extracted to\n" + archivePath +
                                                  "\nRestart the game to hear the intro music.");
    } else {
        SohGui::RegisterPopup("Samus Sounds", "The Super Metroid sounds could not be extracted. Check the log for "
                                              "details.");
    }
}
