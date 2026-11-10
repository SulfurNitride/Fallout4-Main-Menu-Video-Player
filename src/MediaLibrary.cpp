#include "PCH.h"

#include "MediaLibrary.h"

namespace
{
    constexpr std::array kVideoExtensions{
        ".3g2"sv,  ".3gp"sv, ".asf"sv,  ".avi"sv, ".f4v"sv,
        ".flv"sv,  ".m4v"sv, ".mkv"sv,  ".mov"sv, ".mp4"sv,
        ".mpeg"sv, ".mpg"sv, ".ogv"sv,  ".qt"sv,  ".vob"sv,
        ".webm"sv, ".wmv"sv
    };

    constexpr std::array kAudioExtensions{
        ".aac"sv,  ".ac3"sv, ".aif"sv,  ".aiff"sv, ".flac"sv,
        ".m4a"sv,  ".mp2"sv, ".mp3"sv,  ".ogg"sv,  ".opus"sv,
        ".wav"sv,  ".wma"sv, ".xma"sv,  ".xwm"sv
    };

    std::string Lowercase(std::string value)
    {
        std::ranges::transform(value, value.begin(), [](unsigned char c) {
            return static_cast<char>(std::tolower(c));
        });
        return value;
    }

    std::string ComparablePath(const std::filesystem::path& path)
    {
        auto value = path.generic_u8string();
        std::string result(
            reinterpret_cast<const char*>(value.data()),
            value.size());
        return Lowercase(std::move(result));
    }
}

MediaLibrary::MediaLibrary(
    std::filesystem::path root,
    const bool recursive) :
    root_(std::move(root)),
    recursive_(recursive)
{}

void MediaLibrary::SetRoot(std::filesystem::path root)
{
    root_ = std::move(root);
}

std::vector<std::filesystem::path> MediaLibrary::Scan() const
{
    return ScanMatching(false);
}

std::vector<std::filesystem::path> MediaLibrary::ScanAudioSources() const
{
    return ScanMatching(true);
}

std::vector<std::filesystem::path> MediaLibrary::ScanMatching(
    const bool audioSources) const
{
    return ScanWhere(
        root_, recursive_, [audioSources](const std::filesystem::path& path) {
            return audioSources ? IsAudioSourceSupported(path)
                                : IsSupported(path);
        });
}

std::vector<std::filesystem::path> MediaLibrary::ScanWhere(
    const std::filesystem::path& root,
    const bool recursive,
    const std::function<bool(const std::filesystem::path&)>& predicate)
{
    std::vector<std::filesystem::path> files;
    std::error_code error;
    if (!std::filesystem::is_directory(root, error)) {
        return files;
    }

    const auto append = [&](const std::filesystem::directory_entry& entry) {
        std::error_code entryError;
        if (entry.is_regular_file(entryError) && !entryError &&
            predicate(entry.path())) {
            files.push_back(entry.path().lexically_normal());
        }
    };

    constexpr auto options =
        std::filesystem::directory_options::skip_permission_denied;
    if (recursive) {
        for (std::filesystem::recursive_directory_iterator iterator(
                 root, options, error),
             end;
             !error && iterator != end; iterator.increment(error)) {
            append(*iterator);
        }
    } else {
        for (std::filesystem::directory_iterator iterator(root, options, error),
             end;
             !error && iterator != end; iterator.increment(error)) {
            append(*iterator);
        }
    }

    std::ranges::sort(files, {}, [](const auto& path) {
        return ComparablePath(path);
    });
    return files;
}

std::string MediaLibrary::LowercaseExtension(const std::filesystem::path& path)
{
    const auto extension = path.extension().native();
    std::string result;
    result.reserve(extension.size());
    for (const auto character : extension) {
        const auto code = static_cast<std::uint32_t>(character);
        result.push_back(code < 0x80
                             ? static_cast<char>(std::tolower(
                                   static_cast<unsigned char>(code)))
                             : '\x01');
    }
    return result;
}

bool MediaLibrary::IsSupported(const std::filesystem::path& path)
{
    const std::string extension = LowercaseExtension(path);
    return std::ranges::find(kVideoExtensions, extension) !=
           kVideoExtensions.end();
}

bool MediaLibrary::IsAudioSourceSupported(
    const std::filesystem::path& path)
{
    const std::string extension = LowercaseExtension(path);
    return extension == ".bk2" ||
           std::ranges::find(kAudioExtensions, extension) !=
               kAudioExtensions.end() ||
           std::ranges::find(kVideoExtensions, extension) !=
               kVideoExtensions.end();
}
