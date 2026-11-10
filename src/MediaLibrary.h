#pragma once

class MediaLibrary
{
public:
    explicit MediaLibrary(
        std::filesystem::path root = {},
        bool recursive = true);

    void SetRoot(std::filesystem::path root);
    [[nodiscard]] std::vector<std::filesystem::path> Scan() const;
    [[nodiscard]] std::vector<std::filesystem::path>
        ScanAudioSources() const;
    [[nodiscard]] static bool IsSupported(
        const std::filesystem::path& path);
    [[nodiscard]] static bool IsAudioSourceSupported(
        const std::filesystem::path& path);
    // ASCII-lowercased extension. Unlike path::string(), this cannot throw on
    // names that are not representable in the system ANSI code page; any
    // non-ASCII character is replaced so it can never match a known extension.
    [[nodiscard]] static std::string LowercaseExtension(
        const std::filesystem::path& path);
    // Walks `root` and returns every regular file accepted by `predicate`,
    // sorted case-insensitively. Shared by every media scan in the plugin.
    [[nodiscard]] static std::vector<std::filesystem::path> ScanWhere(
        const std::filesystem::path& root,
        bool recursive,
        const std::function<bool(const std::filesystem::path&)>& predicate);

private:
    [[nodiscard]] std::vector<std::filesystem::path> ScanMatching(
        bool audioSources) const;
    std::filesystem::path root_;
    bool recursive_{ true };
};
