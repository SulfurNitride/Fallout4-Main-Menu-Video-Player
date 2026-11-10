#pragma once

namespace MainMenuMedia
{
    [[nodiscard]] bool IsCarrierPath(const char* path);
    [[nodiscard]] bool IsBinkVideo(const std::filesystem::path& path);
    [[nodiscard]] std::string Utf8Path(const std::filesystem::path& path);
    // Case-insensitive comparison of two file stems or names.
    [[nodiscard]] bool EqualsInsensitive(std::wstring_view left,
                                         std::wstring_view right);
    // Picture size stored in a Bink (BIK/KB2) file header. Reading it needs no
    // Bink handle, so many candidate files can be checked cheaply. Results are
    // cached until the file's size or modification time changes.
    struct BinkHeaderInfo
    {
        std::uint32_t width{ 0 };
        std::uint32_t height{ 0 };
    };
    [[nodiscard]] std::optional<BinkHeaderInfo> ReadBinkHeader(
        const std::filesystem::path& path);
    // Parses the first bytes of a Bink file. Exposed so tests can feed bytes.
    [[nodiscard]] std::optional<BinkHeaderInfo> ParseBinkHeader(
        std::span<const std::uint8_t> bytes) noexcept;
    [[nodiscard]] std::vector<std::filesystem::path> ScanVideos(
        const std::filesystem::path& directory,
        bool recursive,
        bool includeBink,
        bool forceRefresh = false);
    [[nodiscard]] std::vector<std::filesystem::path>
    ScanAudioSources(const std::filesystem::path& directory, bool recursive);
    [[nodiscard]] std::optional<std::filesystem::path> FindXwmSidecar(
        const std::filesystem::path& video);
} // namespace MainMenuMedia
