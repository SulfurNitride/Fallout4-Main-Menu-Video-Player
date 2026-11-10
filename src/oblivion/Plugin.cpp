#include "PCH.h"

#include "Config.h"
#include "InputRouter.h"
#include "HelpCard.h"
#include "Log.h"
#include "MenuMusic.h"
#include "MenuPlayback.h"
#include "OBSEMinimal.h"

#include <MinHook.h>

extern "C" IMAGE_DOS_HEADER __ImageBase;

// Oblivion plays its main-menu background (Data\Video\Map loop.bik) through Bink 1. The
// engine pulls each frame as 256x256 BGRA tiles with BinkCopyToBufferRect and builds its
// own textures from them. For that one movie this adapter fills the destination tiles from
// the shared FFmpeg player instead of Bink's pixels, so the game keeps handling layering,
// scaling and device resets. Everything else about Bink is left alone.
namespace
{
    using BinkOpenFn = void*(__stdcall*)(const char*, std::uint32_t);
    using BinkCloseFn = void(__stdcall*)(void*);
    using BinkCopyFn = std::int32_t(__stdcall*)(void*, void*, std::int32_t, std::uint32_t,
        std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t,
        std::uint32_t, std::uint32_t);

    // Leading fields of Bink 1's BINK structure.
    struct BinkHeader
    {
        std::uint32_t width, height, frames, frameNum, lastFrameNum, frameRate, frameRateDiv;
    };

    constexpr std::uint32_t kSurfaceMask = 0x0FU;
    constexpr std::uint32_t kSurface32 = 3U;  // BINKSURFACE32: B, G, R, A bytes
    constexpr std::uint64_t kLeaveAfterMilliseconds = 1500;
    constexpr std::string_view kMenuMovie = "map loop.bik";
    constexpr std::string_view kIntroMovie = "oblivion iv logo.bik";

    BinkOpenFn originalOpen{};
    BinkCloseFn originalClose{};
    BinkCopyFn originalCopy{};

    std::atomic<void*> menuHandle{};
    std::atomic<void*> introHandle{};  // the logo movie that precedes the menu loop
    std::atomic<std::uint64_t> closedTick{};  // 0 while the menu movie is open
    std::atomic<std::uint32_t> menuWidth{}, menuHeight{};
    std::atomic<bool> stopWatchdog{ false };
    bool inputInstalled{};
    std::shared_ptr<const VideoFrame> tileFrame;  // frame served for the current game frame
    std::atomic<unsigned> fallbackLogged{};
    HelpCard::Bitmap helpCard;  // controls card composited into the top-left of the frame
    std::wstring helpText;
    constexpr std::uint32_t kCardMargin = 24;

    // True if the file name is `wanted` (lower case); the game's own Video folder is not checked, since
    // other mods supply replacements under the same names.
    bool IsMovie(const char* path, std::string_view wanted)
    {
        if (!path) return false;
        std::string name(path);
        const auto slash = name.find_last_of("\\/");
        if (slash != std::string::npos) name.erase(0, slash + 1);
        std::ranges::transform(name, name.begin(), [](unsigned char c) { return char(std::tolower(c)); });
        return name == wanted;
    }

    bool HandleInput(UINT message, WPARAM key, LPARAM flags)
    {
        return message == WM_KEYDOWN &&
               MenuPlayback::Get().QueueKey(static_cast<std::uint32_t>(key), (flags & (1LL << 30)) != 0);
    }

    void* __stdcall HookedOpen(const char* path, std::uint32_t flags)
    {
        void* handle = originalOpen(path, flags);
        if (handle && IsMovie(path, kIntroMovie)) {
            introHandle.store(handle);
            const auto* header = static_cast<const BinkHeader*>(handle);
            menuWidth.store(header->width);
            menuHeight.store(header->height);
            spdlog::info("Intro movie opened: {} ({}x{}, {} frames)", path, header->width, header->height,
                         header->frames);
        } else if (handle && IsMovie(path, kMenuMovie)) {
            const auto* header = static_cast<const BinkHeader*>(handle);
            menuWidth.store(header->width);
            menuHeight.store(header->height);
            closedTick.store(0);
            menuHandle.store(handle);
            spdlog::info("Main-menu movie opened: {} ({}x{}, {} frames at {}/{})", path, header->width,
                         header->height, header->frames, header->frameRate, header->frameRateDiv);
        }
        return handle;
    }

    void __stdcall HookedClose(void* handle)
    {
        if (handle && handle == introHandle.load()) {
            introHandle.store(nullptr);
            spdlog::info("Intro movie closed");
        } else if (handle && handle == menuHandle.load()) {
            menuHandle.store(nullptr);
            closedTick.store(GetTickCount64());
            spdlog::info("Main-menu movie closed");
        }
        originalClose(handle);
    }

    // Copies the requested tile of the current video frame into the game's buffer. Like Bink, a request
    // that runs past the picture (the last tile row of a 1440-line movie) is clamped to it.
    bool FillTile(const VideoFrame& frame, void* destination, std::int32_t pitch, std::uint32_t destHeight,
                  std::uint32_t destX, std::uint32_t destY, std::uint32_t srcX, std::uint32_t srcY,
                  std::uint32_t srcWidth, std::uint32_t srcHeight)
    {
        if (srcX >= frame.width || srcY >= frame.height) return true;  // wholly outside the picture
        const auto width = std::min(srcWidth, frame.width - srcX);
        const auto height = std::min(srcHeight, frame.height - srcY);
        if (!destination || pitch <= 0 || std::uint64_t(pitch) < (std::uint64_t(destX) + width) * 4 ||
            std::uint64_t(destY) + height > destHeight ||
            frame.pixels.size() < std::uint64_t(frame.rowPitch) * frame.height) return false;
        auto* out = static_cast<std::uint8_t*>(destination) + std::uint64_t(destY) * pitch + std::uint64_t(destX) * 4;
        const auto* in = frame.pixels.data() + std::uint64_t(srcY) * frame.rowPitch + std::uint64_t(srcX) * 4;
        for (std::uint32_t y = 0; y < height; ++y) {
            auto* outPixels = reinterpret_cast<std::uint32_t*>(out);
            const auto* inPixels = reinterpret_cast<const std::uint32_t*>(in);
            for (std::uint32_t x = 0; x < width; ++x) outPixels[x] = inPixels[x] | 0xFF000000U;
            out += pitch;
            in += frame.rowPitch;
        }
        // Controls card: copy the part of it that falls inside this tile.
        if (!helpCard.pixels.empty()) {
            const auto left = std::max(srcX, kCardMargin), top = std::max(srcY, kCardMargin);
            const auto right = std::min({ srcX + width, kCardMargin + helpCard.width });
            const auto bottom = std::min({ srcY + height, kCardMargin + helpCard.height });
            if (left < right && top < bottom) {
                auto* row = static_cast<std::uint8_t*>(destination) + std::uint64_t(destY + top - srcY) * pitch +
                            std::uint64_t(destX + left - srcX) * 4;
                for (auto y = top; y < bottom; ++y, row += pitch)
                    std::memcpy(row, &helpCard.pixels[std::size_t(y - kCardMargin) * helpCard.width + (left - kCardMargin)],
                                std::size_t(right - left) * 4);
            }
        }
        return true;
    }

    std::int32_t __stdcall HookedCopy(void* handle, void* destination, std::int32_t pitch,
        std::uint32_t destHeight, std::uint32_t destX, std::uint32_t destY, std::uint32_t srcX,
        std::uint32_t srcY, std::uint32_t srcWidth, std::uint32_t srcHeight, std::uint32_t flags)
    {
        if (handle && (handle == menuHandle.load() || handle == introHandle.load()) &&
            (flags & kSurfaceMask) == kSurface32) {
            try {
                auto& playback = MenuPlayback::Get();
                if (!playback.Active()) playback.Enter();
                if (!inputInstalled) inputInstalled = InputRouter::Install(HandleInput, L"Oblivion");
                // The game requests every tile of a frame in order, starting at the origin; take
                // one decoded frame per game frame so all tiles come from the same picture.
                if (srcX == 0 && srcY == 0) {
                    const auto presentation = playback.Update(menuWidth.load(), menuHeight.load());
                    if (presentation.frame) tileFrame = presentation.frame;
                    else if (!playback.Active()) tileFrame.reset();
                    if (presentation.help != helpText) {
                        helpText = presentation.help;
                        helpCard = HelpCard::Render(helpText, menuWidth.load() / 2, int(menuHeight.load() / 56));
                    }
                    MenuMusic::Set(playback.SuppressMenuMusic());
                }
                if (tileFrame && FillTile(*tileFrame, destination, pitch, destHeight, destX, destY, srcX,
                                          srcY, srcWidth, srcHeight))
                    return 0;
                // First frame still decoding: hold black rather than flash the game's own movie.
                if (!tileFrame && playback.ExpectsVideo() && destination && pitch > 0 &&
                    std::uint64_t(pitch) >= (std::uint64_t(destX) + srcWidth) * 4 &&
                    std::uint64_t(destY) + srcHeight <= destHeight) {
                    auto* row = static_cast<std::uint8_t*>(destination) + std::uint64_t(destY) * pitch +
                                std::uint64_t(destX) * 4;
                    for (std::uint32_t y = 0; y < srcHeight; ++y, row += pitch)
                        std::fill_n(reinterpret_cast<std::uint32_t*>(row), srcWidth, 0xFF000000U);
                    return 0;
                }
            } catch (const std::exception& error) {
                spdlog::error("Menu tile fill failed: {}", error.what());
            }
            if (fallbackLogged.fetch_add(1) < 3)
                spdlog::info("Using the original menu movie for this tile (no decoded frame yet, or no "
                             "playable video)");
        }
        return originalCopy(handle, destination, pitch, destHeight, destX, destY, srcX, srcY, srcWidth,
                            srcHeight, flags);
    }

    // The menu movie may be closed and reopened to loop; only end the video session once it has
    // stayed closed, so the chosen video is not swapped every loop.
    void Watchdog()
    {
        while (!stopWatchdog.load()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(250));
            const auto closed = closedTick.load();
            if (closed && GetTickCount64() - closed >= kLeaveAfterMilliseconds && !menuHandle.load()) {
                closedTick.store(0);
                MenuPlayback::Get().Leave();
                MenuMusic::Set(false);
            }
        }
    }

    template <class Function>
    void Hook(const char* name, Function replacement, Function& original)
    {
        const auto status = MH_CreateHookApi(L"binkw32.dll", name, reinterpret_cast<void*>(replacement),
                                             reinterpret_cast<void**>(&original));
        if (status != MH_OK) throw std::runtime_error(std::format("Could not hook {} ({})", name,
                                                                  MH_StatusToString(status)));
    }
}

extern "C" __declspec(dllexport) bool OBSEPlugin_Query(const OBSE::Interface* obse, OBSE::PluginInfo* info)
{
    info->infoVersion = OBSE::kInfoVersion;
    info->name = "MainMenuVideoPlayer";
    info->version = (MMVP_VERSION_MAJOR << 8U) | MMVP_VERSION_MINOR;
    return !obse->isEditor && obse->oblivionVersion == OBSE::kOblivion1_2_416;
}

extern "C" __declspec(dllexport) bool OBSEPlugin_Load(const OBSE::Interface* obse)
{
    Log::Initialize(reinterpret_cast<HMODULE>(&__ImageBase));
    try {
        Config::Load(reinterpret_cast<HMODULE>(&__ImageBase));
        spdlog::info("MMVP {} loading for Oblivion {:#x} (OBSE {:#x})", MMVP_VERSION, obse->oblivionVersion,
                     obse->obseVersion);
        if (obse->isEditor || obse->oblivionVersion != OBSE::kOblivion1_2_416)
            throw std::runtime_error("Unsupported Oblivion runtime");
        if (!GetModuleHandleW(L"binkw32.dll")) throw std::runtime_error("binkw32.dll is not loaded");
        const auto init = MH_Initialize();
        if (init != MH_OK && init != MH_ERROR_ALREADY_INITIALIZED)
            throw std::runtime_error("MinHook initialization failed");
        Hook("_BinkOpen@8", HookedOpen, originalOpen);
        Hook("_BinkClose@4", HookedClose, originalClose);
        Hook("_BinkCopyToBufferRect@44", HookedCopy, originalCopy);
        MenuPlayback::Get().Initialize();
        try {
            MenuMusic::Install();
        } catch (const std::exception& error) {
            // Only the replacement of the menu music depends on this.
            spdlog::warn("Menu music cannot be replaced: {}", error.what());
        }
        if (MH_EnableHook(MH_ALL_HOOKS) != MH_OK) throw std::runtime_error("Could not enable hooks");
        std::thread(Watchdog).detach();
        spdlog::info("Oblivion main-menu video hooks installed");
        return true;
    } catch (const std::exception& error) {
        spdlog::critical("Oblivion plugin load failed: {}", error.what());
        return false;
    }
}
