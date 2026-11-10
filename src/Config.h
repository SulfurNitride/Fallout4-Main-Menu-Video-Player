#pragma once

#include "ScalingAlgorithm.h"

namespace Config
{
    void Load(HMODULE module);
    [[nodiscard]] bool EnableNativeMainMenuBink() noexcept;
    [[nodiscard]] bool KeepPlayingWhenBorderless() noexcept;
    [[nodiscard]] bool MuteVanillaMenuMusic() noexcept;
    // Skyrim only: false keeps the game's own menu music and plays video silently.
    [[nodiscard]] bool PlayVideoAudio() noexcept;
    [[nodiscard]] bool RecursiveMediaScan() noexcept;
    // Skyrim only: attempt Skyrim AE releases newer than the tested list.
    [[nodiscard]] bool AllowUnlistedRuntimes() noexcept;
    [[nodiscard]] bool MatchWindowAspect() noexcept;
    [[nodiscard]] ScalingAlgorithm ScalerAlgorithm() noexcept;
    // Convert HDR (PQ/HLG) video to SDR. Fallout's menu surface is SDR only.
    [[nodiscard]] bool HdrToneMapping() noexcept;
    [[nodiscard]] std::filesystem::path MainMenuDirectory();
    [[nodiscard]] std::filesystem::path MainMenuAudioDirectory();
    [[nodiscard]] std::uint32_t MainMenuHelpMilliseconds() noexcept;
    [[nodiscard]] std::uint32_t MainMenuStopKey() noexcept;
    [[nodiscard]] std::uint32_t MainMenuNextKey() noexcept;
    [[nodiscard]] std::uint32_t MainMenuVolumeUpKey() noexcept;
    [[nodiscard]] std::uint32_t MainMenuVolumeDownKey() noexcept;
    [[nodiscard]] std::uint32_t MainMenuNextAudioKey() noexcept;
    [[nodiscard]] std::uint32_t MainMenuToggleOriginalAudioKey() noexcept;
    [[nodiscard]] float MainMenuVolume() noexcept;
    [[nodiscard]] float MainMenuVolumeStep() noexcept;
}
