#include "PCH.h"

#include "Config.h"
#include "MainMenuMedia.h"

namespace
{
    bool enableNativeMainMenuBink{ true };
    bool keepPlayingWhenBorderless{ true };
    bool muteVanillaMenuMusic{ true };
    bool playVideoAudio{ true };
    bool recursiveMediaScan{ true };
    bool allowUnlistedRuntimes{ true };
    bool matchWindowAspect{ true };
    ScalingAlgorithm scalerAlgorithm{ ScalingAlgorithm::Bicubic };
    bool hdrToneMapping{ true };
    std::uint32_t decoderThreads{ 0 };
    HardwareDecoding hardwareDecoding{ HardwareDecoding::Auto };
    std::uint32_t decodeAheadFrames{ 20 };
    bool fitWholeVideo{ true };
    std::filesystem::path mainMenuDirectory{
        "Data/MainMenuVideos"
    };
    std::filesystem::path mainMenuAudioDirectory{
        "Data/MainMenuAudio"
    };
    std::uint32_t mainMenuHelpMilliseconds{ 5000 };
    std::uint32_t mainMenuStopKey{ VK_BACK };
    std::uint32_t mainMenuNextKey{ VK_TAB };
    std::uint32_t mainMenuVolumeUpKey{ VK_PRIOR };
    std::uint32_t mainMenuVolumeDownKey{ VK_NEXT };
    std::uint32_t mainMenuNextAudioKey{ 'N' };
    std::uint32_t mainMenuToggleOriginalAudioKey{ 'M' };
    float mainMenuVolume{ 1.0F };
    float mainMenuVolumeStep{ 0.1F };

    bool ReadBoolean(
        const std::filesystem::path& path,
        const wchar_t* key,
        const bool defaultValue)
    {
        return GetPrivateProfileIntW(
                   L"Playback",
                   key,
                   defaultValue ? 1 : 0,
                   path.c_str()) != 0;
    }

    std::uint32_t ReadUnsigned(
        const std::filesystem::path& path,
        const wchar_t* section,
        const wchar_t* key,
        const std::uint32_t defaultValue,
        const std::uint32_t minimum,
        const std::uint32_t maximum)
    {
        const auto value = GetPrivateProfileIntW(
            section,
            key,
            static_cast<int>(defaultValue),
            path.c_str());
        return std::clamp(
            value < 0 ? minimum : static_cast<std::uint32_t>(value),
            minimum,
            maximum);
    }

    float ReadFloat(
        const std::filesystem::path& path,
        const wchar_t* section,
        const wchar_t* key,
        const float defaultValue,
        const float minimum,
        const float maximum)
    {
        std::array<wchar_t, 64> buffer{};
        const std::wstring fallback = std::format(L"{:.3f}", defaultValue);
        GetPrivateProfileStringW(
            section,
            key,
            fallback.c_str(),
            buffer.data(),
            static_cast<DWORD>(buffer.size()),
            path.c_str());
        wchar_t* end = nullptr;
        const float value = std::wcstof(buffer.data(), &end);
        while (end && std::iswspace(*end)) {
            ++end;
        }
        if (end == buffer.data() || (end && *end != L'\0') ||
            !std::isfinite(value)) {
            return defaultValue;
        }
        return std::clamp(value, minimum, maximum);
    }

    std::filesystem::path ReadPath(
        const std::filesystem::path& path,
        const wchar_t* key,
        const wchar_t* fallback)
    {
        std::array<wchar_t, 32768> buffer{};
        GetPrivateProfileStringW(
            L"Media",
            key,
            fallback,
            buffer.data(),
            static_cast<DWORD>(buffer.size()),
            path.c_str());
        return std::filesystem::path(buffer.data()).lexically_normal();
    }

    ScalingAlgorithm ReadScalingAlgorithm(const std::filesystem::path& path)
    {
        std::array<wchar_t, 64> buffer{};
        GetPrivateProfileStringW(L"Video", L"ScalingAlgorithm", L"Bicubic",
                                 buffer.data(),
                                 static_cast<DWORD>(buffer.size()),
                                 path.c_str());
        struct Choice
        {
            const wchar_t* name;
            ScalingAlgorithm algorithm;
        };
        constexpr Choice choices[]{
            { L"Bicubic", ScalingAlgorithm::Bicubic },
            { L"Spline36", ScalingAlgorithm::Spline36 },
            { L"Lanczos", ScalingAlgorithm::Lanczos },
            { L"Bilinear", ScalingAlgorithm::Bilinear },
            { L"FastBilinear", ScalingAlgorithm::FastBilinear },
            { L"Area", ScalingAlgorithm::Area },
            { L"Point", ScalingAlgorithm::Point },
        };
        for (const auto& choice : choices) {
            if (_wcsicmp(buffer.data(), choice.name) == 0) {
                return choice.algorithm;
            }
        }
        spdlog::warn("Unknown ScalingAlgorithm value; using Bicubic");
        return ScalingAlgorithm::Bicubic;
    }

    HardwareDecoding ReadHardwareDecoding(const std::filesystem::path& path)
    {
        std::array<wchar_t, 64> buffer{};
        GetPrivateProfileStringW(L"Video", L"HardwareDecoding", L"Auto", buffer.data(),
            static_cast<DWORD>(buffer.size()), path.c_str());
        struct Choice
        {
            const wchar_t* name;
            HardwareDecoding mode;
        };
        constexpr Choice choices[]{
            { L"Auto", HardwareDecoding::Auto },
            { L"Off", HardwareDecoding::Off },
            { L"0", HardwareDecoding::Off },
            { L"D3D11VA", HardwareDecoding::D3D11VA },
            { L"D3D12VA", HardwareDecoding::D3D12VA },
            { L"DXVA2", HardwareDecoding::DXVA2 },
        };
        for (const auto& choice : choices) {
            if (_wcsicmp(buffer.data(), choice.name) == 0) return choice.mode;
        }
        spdlog::warn("Unknown HardwareDecoding value; using Auto");
        return HardwareDecoding::Auto;
    }
}

void Config::Load(const HMODULE module)
{
    std::array<wchar_t, 32768> modulePath{};
    const DWORD length = GetModuleFileNameW(
        module,
        modulePath.data(),
        static_cast<DWORD>(modulePath.size()));
    std::filesystem::path path{
        "Data/F4SE/Plugins/MainMenuVideoPlayer.ini"
    };
    if (length > 0 && length < modulePath.size()) {
        path = std::filesystem::path{
            std::wstring_view(modulePath.data(), length)
        }.parent_path() / L"MainMenuVideoPlayer.ini";
    }

    enableNativeMainMenuBink = ReadBoolean(
        path,
        L"EnableNativeMainMenuBink",
        true);
    keepPlayingWhenBorderless = ReadBoolean(
        path,
        L"KeepPlayingWhenBorderless",
        true);
    muteVanillaMenuMusic = ReadBoolean(
        path,
        L"MuteVanillaMenuMusic",
        true);
    playVideoAudio = ReadBoolean(
        path,
        L"PlayVideoAudio",
        true);
    allowUnlistedRuntimes = ReadBoolean(
        path,
        L"AllowUnlistedRuntimes",
        true);
    recursiveMediaScan = ReadBoolean(
        path,
        L"RecursiveMediaScan",
        true);
    matchWindowAspect = ReadBoolean(path, L"MatchWindowAspect", true);
    scalerAlgorithm = ReadScalingAlgorithm(path);
    hdrToneMapping =
        GetPrivateProfileIntW(L"Video", L"HdrToneMapping", 1, path.c_str()) != 0;
    decoderThreads = ReadUnsigned(path, L"Video", L"DecoderThreads", 0, 0, 64);
    hardwareDecoding = ReadHardwareDecoding(path);
    decodeAheadFrames = ReadUnsigned(path, L"Video", L"DecodeAheadFrames", 20, 1, 240);
    {
        std::array<wchar_t, 16> fit{};
        GetPrivateProfileStringW(L"Video", L"VideoFit", L"Fit", fit.data(),
            static_cast<DWORD>(fit.size()), path.c_str());
        if (_wcsicmp(fit.data(), L"Fill") == 0) {
            fitWholeVideo = false;
        } else if (_wcsicmp(fit.data(), L"Fit") == 0) {
            fitWholeVideo = true;
        } else {
            spdlog::warn("Unknown VideoFit value; using Fit");
            fitWholeVideo = true;
        }
    }
    mainMenuDirectory = ReadPath(
        path,
        L"MainMenuDirectory",
        L"Data\\MainMenuVideos");
    mainMenuAudioDirectory = ReadPath(
        path,
        L"MainMenuAudioDirectory",
        L"Data\\MainMenuAudio");
    mainMenuHelpMilliseconds = ReadUnsigned(
        path, L"MainMenuControls", L"HelpMilliseconds", 5000, 0, 30000);
    mainMenuStopKey = ReadUnsigned(
        path, L"MainMenuControls", L"StopKey", VK_BACK, 0, 255);
    mainMenuNextKey = ReadUnsigned(
        path, L"MainMenuControls", L"NextKey", VK_TAB, 0, 255);
    mainMenuVolumeUpKey = ReadUnsigned(
        path, L"MainMenuControls", L"VolumeUpKey", VK_PRIOR, 0, 255);
    mainMenuVolumeDownKey = ReadUnsigned(
        path, L"MainMenuControls", L"VolumeDownKey", VK_NEXT, 0, 255);
    mainMenuNextAudioKey = ReadUnsigned(
        path, L"MainMenuControls", L"NextAudioKey", 'N', 0, 255);
    mainMenuToggleOriginalAudioKey = ReadUnsigned(
        path,
        L"MainMenuControls",
        L"ToggleOriginalAudioKey",
        'M',
        0,
        255);
    mainMenuVolume = ReadFloat(
        path, L"Audio", L"MainMenuVolume", 1.0F, 0.0F, 2.0F);
    mainMenuVolumeStep = ReadFloat(
        path, L"MainMenuControls", L"VolumeStep", 0.1F, 0.01F, 1.0F);
    spdlog::info(
        "Configuration: EnableNativeMainMenuBink={}, "
        "MuteVanillaMenuMusic={}, PlayVideoAudio={}, KeepPlayingWhenBorderless={}, "
        "RecursiveMediaScan={}, MatchWindowAspect={}, ScalingAlgorithm={}, "
        "HdrToneMapping={}, DecoderThreads={}, HardwareDecoding={}, DecodeAheadFrames={}, "
        "VideoFit={}",
        enableNativeMainMenuBink,
        muteVanillaMenuMusic,
        playVideoAudio,
        keepPlayingWhenBorderless,
        recursiveMediaScan,
        matchWindowAspect,
        ScalingAlgorithmName(scalerAlgorithm),
        hdrToneMapping,
        decoderThreads,
        HardwareDecodingName(hardwareDecoding),
        decodeAheadFrames,
        fitWholeVideo ? "Fit" : "Fill");
    spdlog::info(
        "Media directories: main menu='{}', main-menu audio='{}'",
        MainMenuMedia::Utf8Path(mainMenuDirectory),
        MainMenuMedia::Utf8Path(mainMenuAudioDirectory));
    spdlog::info(
        "Main-menu controls: stop={}, next={}, volume up={}, "
        "volume down={}, next audio={}, toggle original audio={}, "
        "step={:.2f}, help={} ms",
        mainMenuStopKey,
        mainMenuNextKey,
        mainMenuVolumeUpKey,
        mainMenuVolumeDownKey,
        mainMenuNextAudioKey,
        mainMenuToggleOriginalAudioKey,
        mainMenuVolumeStep,
        mainMenuHelpMilliseconds);
}

bool Config::EnableNativeMainMenuBink() noexcept
{
    return enableNativeMainMenuBink;
}

bool Config::KeepPlayingWhenBorderless() noexcept
{
    return keepPlayingWhenBorderless;
}

bool Config::PlayVideoAudio() noexcept
{
    return playVideoAudio;
}

bool Config::MuteVanillaMenuMusic() noexcept
{
    return muteVanillaMenuMusic;
}

bool Config::AllowUnlistedRuntimes() noexcept
{
    return allowUnlistedRuntimes;
}

bool Config::RecursiveMediaScan() noexcept
{
    return recursiveMediaScan;
}

bool Config::MatchWindowAspect() noexcept
{
    return matchWindowAspect;
}

ScalingAlgorithm Config::ScalerAlgorithm() noexcept
{
    return scalerAlgorithm;
}

bool Config::HdrToneMapping() noexcept
{
    return hdrToneMapping;
}

std::uint32_t Config::DecoderThreads() noexcept
{
    return decoderThreads;
}

HardwareDecoding Config::VideoHardwareDecoding() noexcept
{
    return hardwareDecoding;
}

std::uint32_t Config::DecodeAheadFrames() noexcept
{
    return decodeAheadFrames;
}

bool Config::FitWholeVideo() noexcept
{
    return fitWholeVideo;
}

std::filesystem::path Config::MainMenuDirectory()
{
    return mainMenuDirectory;
}

std::filesystem::path Config::MainMenuAudioDirectory()
{
    return mainMenuAudioDirectory;
}

std::uint32_t Config::MainMenuHelpMilliseconds() noexcept
{
    return mainMenuHelpMilliseconds;
}

std::uint32_t Config::MainMenuStopKey() noexcept
{
    return mainMenuStopKey;
}

std::uint32_t Config::MainMenuNextKey() noexcept
{
    return mainMenuNextKey;
}

std::uint32_t Config::MainMenuVolumeUpKey() noexcept
{
    return mainMenuVolumeUpKey;
}

std::uint32_t Config::MainMenuVolumeDownKey() noexcept
{
    return mainMenuVolumeDownKey;
}

std::uint32_t Config::MainMenuNextAudioKey() noexcept
{
    return mainMenuNextAudioKey;
}

std::uint32_t Config::MainMenuToggleOriginalAudioKey() noexcept
{
    return mainMenuToggleOriginalAudioKey;
}

float Config::MainMenuVolume() noexcept
{
    return mainMenuVolume;
}

float Config::MainMenuVolumeStep() noexcept
{
    return mainMenuVolumeStep;
}
