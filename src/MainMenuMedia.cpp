#include "PCH.h"

#include "MainMenuMedia.h"
#include "MediaLibrary.h"

#include <fstream>

namespace MainMenuMedia
{
    namespace
    {
        struct CachedCatalog
        {
            std::filesystem::path directory;
            bool recursive{ true };
            bool includeBink{ true };
            std::vector<std::filesystem::path> videos;
            std::chrono::steady_clock::time_point lastScan;
        };

        std::mutex catalogMutex;
        std::vector<CachedCatalog> catalogs;
        std::optional<CachedCatalog> audioCatalog;

        std::string Lowercase(std::string value)
        {
            std::ranges::transform(
                value, value.begin(), [](const unsigned char character) {
                    return static_cast<char>(std::tolower(character));
                });
            return value;
        }

        std::vector<std::filesystem::path> ScanBinkVideos(
            const std::filesystem::path& directory,
            const bool recursive)
        {
            return MediaLibrary::ScanWhere(directory, recursive, &IsBinkVideo);
        }
    } // namespace

    bool IsCarrierPath(const char* path)
    {
        if (!path) {
            return false;
        }

        constexpr std::size_t kMaximumPathLength{ 4096 };
        const std::size_t length = strnlen(path, kMaximumPathLength);
        if (length == 0 || length == kMaximumPathLength) {
            return false;
        }

        std::string normalized(path, length);
        normalized = Lowercase(std::move(normalized));
        const auto separator = normalized.find_last_of("\\/");
        const std::string_view filename =
            separator == std::string::npos
                ? std::string_view(normalized)
                : std::string_view(normalized).substr(separator + 1);
        return filename == "mainmenuloop.bk2";
    }

    bool EqualsInsensitive(const std::wstring_view left,
        const std::wstring_view right)
    {
        return std::ranges::equal(
            left, right, [](const wchar_t a, const wchar_t b) {
                return std::towlower(a) == std::towlower(b);
            });
    }

    bool IsBinkVideo(const std::filesystem::path& path)
    {
        return MediaLibrary::LowercaseExtension(path) == ".bk2";
    }

    std::optional<BinkHeaderInfo> ParseBinkHeader(
        const std::span<const std::uint8_t> bytes) noexcept
    {
        // Bink 1 ("BIK") and Bink 2 ("KB2") share this layout: a three-letter
        // signature and revision letter, then little-endian 32-bit fields.
        constexpr std::size_t kWidthOffset{ 20 };
        constexpr std::size_t kHeightOffset{ 24 };
        constexpr std::size_t kMinimumSize{ 28 };
        if (bytes.size() < kMinimumSize) {
            return std::nullopt;
        }
        const bool bink1 =
            bytes[0] == 'B' && bytes[1] == 'I' && bytes[2] == 'K';
        const bool bink2 =
            bytes[0] == 'K' && bytes[1] == 'B' && bytes[2] == '2';
        if (!bink1 && !bink2) {
            return std::nullopt;
        }
        const auto read32 = [&](const std::size_t offset) {
            return static_cast<std::uint32_t>(bytes[offset]) |
                   (static_cast<std::uint32_t>(bytes[offset + 1]) << 8U) |
                   (static_cast<std::uint32_t>(bytes[offset + 2]) << 16U) |
                   (static_cast<std::uint32_t>(bytes[offset + 3]) << 24U);
        };
        const BinkHeaderInfo info{ read32(kWidthOffset), read32(kHeightOffset) };
        if (info.width == 0 || info.height == 0 || info.width > 16384 ||
            info.height > 16384) {
            return std::nullopt;
        }
        return info;
    }

    std::optional<BinkHeaderInfo> ReadBinkHeader(
        const std::filesystem::path& path)
    {
        struct CachedHeader
        {
            std::filesystem::file_time_type modified;
            std::uintmax_t size{ 0 };
            std::optional<BinkHeaderInfo> info;
        };
        static std::mutex cacheMutex;
        static std::unordered_map<std::string, CachedHeader> cache;

        const std::string key = Utf8Path(path);
        std::error_code error;
        const auto modified = std::filesystem::last_write_time(path, error);
        const bool hasModified = !error;
        error.clear();
        const auto size = std::filesystem::file_size(path, error);
        const bool metadataValid = hasModified && !error;
        if (metadataValid) {
            std::scoped_lock lock(cacheMutex);
            const auto found = cache.find(key);
            if (found != cache.end() && found->second.modified == modified &&
                found->second.size == size) {
                return found->second.info;
            }
        }

        std::array<std::uint8_t, 64> bytes{};
        std::size_t count = 0;
        {
            std::ifstream file(path, std::ios::binary);
            if (file) {
                file.read(reinterpret_cast<char*>(bytes.data()),
                          static_cast<std::streamsize>(bytes.size()));
                count = static_cast<std::size_t>(std::max<std::streamsize>(
                    file.gcount(), 0));
            }
        }
        const auto info =
            ParseBinkHeader(std::span<const std::uint8_t>(bytes.data(), count));
        if (metadataValid) {
            std::scoped_lock lock(cacheMutex);
            cache[key] = { modified, size, info };
        }
        return info;
    }

    std::string Utf8Path(const std::filesystem::path& path)
    {
        const auto utf8 = path.u8string();
        return { reinterpret_cast<const char*>(utf8.data()), utf8.size() };
    }

    std::vector<std::filesystem::path> ScanVideos(
        const std::filesystem::path& directory,
        const bool recursive,
        const bool includeBink,
        const bool forceRefresh)
    {
        const auto normalized = directory.lexically_normal();
        const auto now = std::chrono::steady_clock::now();
        constexpr auto kCatalogLifetime = std::chrono::seconds(15);
        {
            std::scoped_lock lock(catalogMutex);
            const auto cached = std::ranges::find_if(
                catalogs, [&](const CachedCatalog& catalog) {
                    return catalog.directory == normalized &&
                           catalog.recursive == recursive &&
                           catalog.includeBink == includeBink &&
                           now - catalog.lastScan < kCatalogLifetime;
                });
            if (!forceRefresh && cached != catalogs.end()) {
                return cached->videos;
            }
        }

        MediaLibrary ordinaryLibrary(normalized, recursive);
        auto videos = ordinaryLibrary.Scan();
        if (includeBink) {
            auto bink = ScanBinkVideos(normalized, recursive);
            std::ranges::move(bink, std::back_inserter(videos));
        }
        std::ranges::sort(videos, {}, [](const auto& path) {
            return Lowercase(Utf8Path(path));
        });
        videos.erase(
            std::ranges::unique(videos,
                {},
                [](const auto& path) { return Lowercase(Utf8Path(path)); })
                .begin(),
            videos.end());

        {
            std::scoped_lock lock(catalogMutex);
            auto cached = std::ranges::find_if(
                catalogs, [&](const CachedCatalog& catalog) {
                    return catalog.directory == normalized &&
                           catalog.recursive == recursive &&
                           catalog.includeBink == includeBink;
                });
            if (cached == catalogs.end()) {
                catalogs.push_back(
                    { normalized, recursive, includeBink, videos, now });
            } else {
                cached->videos = videos;
                cached->lastScan = now;
            }
        }
        return videos;
    }

    std::vector<std::filesystem::path> ScanAudioSources(
        const std::filesystem::path& directory,
        const bool recursive)
    {
        const auto normalized = directory.lexically_normal();
        const auto now = std::chrono::steady_clock::now();
        constexpr auto kCatalogLifetime = std::chrono::seconds(15);
        {
            std::scoped_lock lock(catalogMutex);
            if (audioCatalog && audioCatalog->directory == normalized &&
                audioCatalog->recursive == recursive &&
                now - audioCatalog->lastScan < kCatalogLifetime) {
                return audioCatalog->videos;
            }
        }

        const MediaLibrary library(normalized, recursive);
        auto sources = library.ScanAudioSources();
        {
            std::scoped_lock lock(catalogMutex);
            audioCatalog =
                CachedCatalog{ normalized, recursive, false, sources, now };
        }
        return sources;
    }

    std::optional<std::filesystem::path> FindXwmSidecar(
        const std::filesystem::path& video)
    {
        auto direct = video;
        direct.replace_extension(L".xwm");
        std::error_code error;
        if (std::filesystem::is_regular_file(direct, error) && !error) {
            return direct.lexically_normal();
        }

        error.clear();
        const auto parent = video.parent_path();
        for (std::filesystem::directory_iterator iterator(parent,
                 std::filesystem::directory_options::skip_permission_denied,
                 error),
            end;
            !error && iterator != end;
            iterator.increment(error)) {
            std::error_code entryError;
            if (!iterator->is_regular_file(entryError) || entryError) {
                continue;
            }
            const auto& candidate = iterator->path();
            if (EqualsInsensitive(candidate.extension().wstring(), L".xwm") &&
                EqualsInsensitive(
                    candidate.stem().wstring(), video.stem().wstring())) {
                return candidate.lexically_normal();
            }
        }
        return std::nullopt;
    }
} // namespace MainMenuMedia
