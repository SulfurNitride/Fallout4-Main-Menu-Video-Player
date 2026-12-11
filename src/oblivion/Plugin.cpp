#include "PCH.h"

#include "Config.h"
#include "InputRouter.h"
#include "HelpCard.h"
#include "Log.h"
#include "MenuMusic.h"
#include "MenuPlayback.h"
#include "OBSEMinimal.h"
#include "PlaybackGate.h"

#include <MinHook.h>

#define DIRECTINPUT_VERSION 0x0800
#include <initguid.h>
#include <dinput.h>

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
    using BinkWaitFn = std::int32_t(__stdcall*)(void*);
    using BinkDoFrameFn = std::int32_t(__stdcall*)(void*);
    using BinkPauseFn = std::int32_t(__stdcall*)(void*, std::int32_t);
    using BinkGotoFn = void(__stdcall*)(void*, std::uint32_t, std::int32_t);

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
    BinkWaitFn originalWait{};
    BinkDoFrameFn originalDoFrame{};
    BinkPauseFn originalPause{};
    BinkGotoFn binkGoto{};  // not hooked; resynchronizes Bink's decoder after skipped decodes

    std::atomic<void*> menuHandle{};
    std::atomic<void*> introHandle{};  // the logo movie that precedes the menu loop
    std::atomic<std::uint64_t> closedTick{};  // 0 while the menu movie is open
    std::atomic<std::uint32_t> menuWidth{}, menuHeight{};
    std::atomic<bool> stopWatchdog{ false };
    std::atomic<bool> menuPaused{ false };  // the game paused the menu movie (credits play over it)
    // Bink decoding was skipped for this movie while our frames replaced it.
    std::atomic<bool> menuDecodeSkipped{ false }, introDecodeSkipped{ false };
    // The movie whose BinkWait already advanced playback for this game frame.
    void* advancedFor{};
    bool needPaint{};  // a new session has not painted its first tiles yet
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

    // Oblivion takes the keyboard through DirectInput in exclusive mode (unless
    // bBackground Keyboard=1), and then Windows sends the window no WM_KEYDOWN.
    // The controls are read from the keyboard snapshot the game polls every
    // frame (GetDeviceState with 256 bytes) instead.
    using GetDeviceStateFn = HRESULT(__stdcall*)(void*, DWORD, void*);
    GetDeviceStateFn originalGetDeviceStateA{}, originalGetDeviceStateW{};
    std::atomic<bool> keyboardSeen{ false };
    struct WatchedKey
    {
        std::uint32_t virtualKey;
        std::uint8_t scanCode;  // DirectInput key index (DIK_*)
    };
    std::vector<WatchedKey> watchedKeys;
    std::array<std::uint8_t, 256> previousKeys{};

    std::uint8_t DirectInputKey(const std::uint32_t virtualKey)
    {
        // Extended keys carry 0x80 in DirectInput; MapVirtualKey gives their
        // numeric-keypad twins.
        switch (virtualKey) {
        case VK_PRIOR: return DIK_PRIOR;
        case VK_NEXT: return DIK_NEXT;
        case VK_HOME: return DIK_HOME;
        case VK_END: return DIK_END;
        case VK_INSERT: return DIK_INSERT;
        case VK_DELETE: return DIK_DELETE;
        case VK_UP: return DIK_UP;
        case VK_DOWN: return DIK_DOWN;
        case VK_LEFT: return DIK_LEFT;
        case VK_RIGHT: return DIK_RIGHT;
        default: return static_cast<std::uint8_t>(MapVirtualKeyW(virtualKey, MAPVK_VK_TO_VSC) & 0x7F);
        }
    }

    // The keyboard state is shared by both hooks: when one entry point calls
    // the other, the second call sees no new presses.
    HRESULT ObserveKeyboard(const HRESULT result, const DWORD size, const void* data)
    {
        if (size != 256 || FAILED(result) || !data) return result;  // not the keyboard
        if (!keyboardSeen.exchange(true)) spdlog::info("Reading main-menu keys from Oblivion's DirectInput keyboard");
        const auto* keys = static_cast<const std::uint8_t*>(data);
        for (const WatchedKey& key : watchedKeys) {
            if ((keys[key.scanCode] & 0x80) && !(previousKeys[key.scanCode] & 0x80)) {
                (void)MenuPlayback::Get().QueueKey(key.virtualKey, false);
            }
        }
        std::memcpy(previousKeys.data(), keys, previousKeys.size());
        return result;
    }

    HRESULT __stdcall HookedGetDeviceStateA(void* device, DWORD size, void* data)
    {
        return ObserveKeyboard(originalGetDeviceStateA(device, size, data), size, data);
    }

    HRESULT __stdcall HookedGetDeviceStateW(void* device, DWORD size, void* data)
    {
        return ObserveKeyboard(originalGetDeviceStateW(device, size, data), size, data);
    }

    // IDirectInputDevice8::GetDeviceState of a keyboard device created through
    // the given interface (A or W).
    void* FindGetDeviceState(decltype(&DirectInput8Create) create, const IID& interfaceId)
    {
        IDirectInput8W* input{};  // A and W share the vtable layout used here
        if (FAILED(create(GetModuleHandleW(nullptr), DIRECTINPUT_VERSION, interfaceId,
                reinterpret_cast<void**>(&input), nullptr))) {
            throw std::runtime_error("DirectInput8Create failed");
        }
        IDirectInputDevice8W* keyboard{};
        const HRESULT created = input->CreateDevice(GUID_SysKeyboard, &keyboard, nullptr);
        if (FAILED(created)) {
            input->Release();
            throw std::runtime_error("the keyboard device could not be created");
        }
        void* target = (*reinterpret_cast<void***>(keyboard))[9];
        keyboard->Release();
        input->Release();
        return target;
    }

    // Finds dinput8's GetDeviceState through a keyboard device of our own and
    // hooks it; xOBSE's DirectInput wrapper also ends up there.
    void HookKeyboard()
    {
        for (const std::uint32_t key : { Config::MainMenuStopKey(), Config::MainMenuNextKey(),
                 Config::MainMenuVolumeUpKey(), Config::MainMenuVolumeDownKey(),
                 Config::MainMenuNextAudioKey(), Config::MainMenuToggleOriginalAudioKey() }) {
            if (key == 0) continue;
            const std::uint8_t scanCode = DirectInputKey(key);
            if (scanCode) watchedKeys.push_back({ key, scanCode });
        }
        const HMODULE dinput = LoadLibraryW(L"dinput8.dll");  // kept loaded
        const auto create = dinput ? reinterpret_cast<decltype(&DirectInput8Create)>(
                                         GetProcAddress(dinput, "DirectInput8Create"))
                                   : nullptr;
        if (!create) throw std::runtime_error("dinput8.dll is unavailable");
        void* targetA = FindGetDeviceState(create, IID_IDirectInput8A);
        void* targetW = FindGetDeviceState(create, IID_IDirectInput8W);
        auto status = MH_CreateHook(targetA, reinterpret_cast<void*>(HookedGetDeviceStateA),
            reinterpret_cast<void**>(&originalGetDeviceStateA));
        if (status == MH_OK && targetW != targetA) {
            status = MH_CreateHook(targetW, reinterpret_cast<void*>(HookedGetDeviceStateW),
                reinterpret_cast<void**>(&originalGetDeviceStateW));
        }
        if (status != MH_OK) {
            throw std::runtime_error(std::format("GetDeviceState could not be hooked ({})",
                MH_StatusToString(status)));
        }
    }

    bool HandleInput(UINT message, WPARAM key, LPARAM flags)
    {
        // Once the DirectInput snapshot carries the keys, window messages (sent
        // too with bBackground Keyboard=1) would only press them twice.
        return message == WM_KEYDOWN && !keyboardSeen.load() &&
               MenuPlayback::Get().QueueKey(static_cast<std::uint32_t>(key), (flags & (1LL << 30)) != 0);
    }

    // The game pauses the menu movie, rather than closing it, while another movie plays over it:
    // the intro logo (which this adapter also fills) and the credits (which it does not). Freeze
    // the video and its audio only for the latter, and give the menu music back meanwhile.
    void RefreshEnginePause()
    {
        const bool paused = menuPaused.load() && !introHandle.load();
        PlaybackGate::SetEnginePaused(paused);
        if (paused) MenuMusic::Set(false);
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
            RefreshEnginePause();
        } else if (handle && IsMovie(path, kMenuMovie)) {
            const auto* header = static_cast<const BinkHeader*>(handle);
            menuWidth.store(header->width);
            menuHeight.store(header->height);
            closedTick.store(0);
            menuDecodeSkipped.store(false);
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
            introDecodeSkipped.store(false);
            spdlog::info("Intro movie closed");
            RefreshEnginePause();
        } else if (handle && handle == menuHandle.load()) {
            menuHandle.store(nullptr);
            menuPaused.store(false);
            closedTick.store(GetTickCount64());
            spdlog::info("Main-menu movie closed");
            RefreshEnginePause();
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

    void EnsureSession(MenuPlayback& playback)
    {
        if (!playback.Active()) {
            playback.Enter();
            tileFrame.reset();  // never show the previous session's last frame
            needPaint = true;
        }
        if (!inputInstalled) inputInstalled = InputRouter::Install(HandleInput, L"Oblivion");
    }

    // Our frames replace this movie's pixels, so Bink's own decode is unnecessary.
    bool Serving(MenuPlayback& playback) { return playback.Active() && (tileFrame || playback.ExpectsVideo()); }

    // Takes the player's picture for this game frame. Returns whether the tiles need repainting.
    bool AdvanceFrame(MenuPlayback& playback)
    {
        const auto presentation = playback.Update(menuWidth.load(), menuHeight.load());
        bool changed = std::exchange(needPaint, false);
        if (presentation.frame) {
            changed |= presentation.frame != tileFrame;
            tileFrame = presentation.frame;
        } else if (tileFrame && !playback.ExpectsVideo()) {
            tileFrame.reset();  // no playable video remains: hand the picture back to Bink
            changed = true;
        }
        if (presentation.help != helpText) {
            helpText = presentation.help;
            helpCard = HelpCard::Render(helpText, menuWidth.load() / 2, int(menuHeight.load() / 56));
            changed = true;
        }
        MenuMusic::Set(playback.SuppressMenuMusic());
        return changed;
    }

    // Movie::Pass (0x004106C0) refreshes the movie's tiles only when BinkWait reports a frame as due,
    // which would cap our video at the menu movie's frame rate (29.97 fps for the original). The menu
    // movie loops in the background, so its timing can follow our video instead: report a frame as due
    // whenever the picture changed. The intro logo keeps Bink's timing, because its frame count decides
    // how long the game shows it.
    std::int32_t __stdcall HookedWait(void* handle)
    {
        if (handle && handle == menuHandle.load()) {
            try {
                auto& playback = MenuPlayback::Get();
                EnsureSession(playback);
                if (Serving(playback)) {
                    const bool repaint = AdvanceFrame(playback);
                    advancedFor = handle;
                    return repaint ? 0 : 1;
                }
            } catch (const std::exception& error) {
                spdlog::error("Menu frame update failed: {}", error.what());
            }
        }
        return originalWait(handle);
    }

    // While our frames replace a movie, skip Bink's decode of it (Bink's documented way to skip a
    // frame is BinkNextFrame without BinkDoFrame). Should the original picture be needed again,
    // BinkGoto rebuilds the decoder state from the preceding key frame instead.
    std::int32_t __stdcall HookedDoFrame(void* handle)
    {
        if (handle) {
            const bool menu = handle == menuHandle.load();
            if (menu || handle == introHandle.load()) {
                auto& skipped = menu ? menuDecodeSkipped : introDecodeSkipped;
                try {
                    if (Serving(MenuPlayback::Get())) {
                        if (!skipped.exchange(true)) spdlog::info("Skipping Bink decoding of the {} movie",
                                                                  menu ? "menu" : "intro");
                        return 0;
                    }
                } catch (const std::exception& error) {
                    spdlog::error("Menu decode check failed: {}", error.what());
                }
                if (skipped.exchange(false) && binkGoto) {
                    // BinkGoto decodes from the preceding key frame up to and including this frame.
                    const auto frame = static_cast<const BinkHeader*>(handle)->frameNum;
                    spdlog::info("Resuming Bink decoding at frame {}", frame);
                    binkGoto(handle, frame, 0);
                    return 0;
                }
            }
        }
        return originalDoFrame(handle);
    }

    std::int32_t __stdcall HookedPause(void* handle, std::int32_t pause)
    {
        if (handle && handle == menuHandle.load()) {
            menuPaused.store(pause != 0);
            spdlog::info("Main-menu movie {}", pause ? "paused by the game" : "resumed by the game");
            RefreshEnginePause();
        }
        return originalPause(handle, pause);
    }

    std::int32_t __stdcall HookedCopy(void* handle, void* destination, std::int32_t pitch,
        std::uint32_t destHeight, std::uint32_t destX, std::uint32_t destY, std::uint32_t srcX,
        std::uint32_t srcY, std::uint32_t srcWidth, std::uint32_t srcHeight, std::uint32_t flags)
    {
        if (handle && (handle == menuHandle.load() || handle == introHandle.load()) &&
            (flags & kSurfaceMask) == kSurface32) {
            try {
                auto& playback = MenuPlayback::Get();
                EnsureSession(playback);
                // The game requests every tile of a frame in order, starting at the origin; take one
                // picture per refresh so all tiles match. For the menu movie, BinkWait already did.
                if (srcX == 0 && srcY == 0 && std::exchange(advancedFor, nullptr) != handle)
                    AdvanceFrame(playback);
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

    // The menu movie loops inside Bink, but the game closes and at once reopens it around a D3D9 device
    // reset (alt-tab, Main::ResetDeviceCallback 0x00405440). Only end the video session once it has
    // stayed closed, so the chosen video carries on across a reset.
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
        Hook("_BinkWait@4", HookedWait, originalWait);
        Hook("_BinkDoFrame@4", HookedDoFrame, originalDoFrame);
        Hook("_BinkPause@8", HookedPause, originalPause);
        binkGoto = reinterpret_cast<BinkGotoFn>(GetProcAddress(GetModuleHandleW(L"binkw32.dll"), "_BinkGoto@12"));
        if (!binkGoto) spdlog::warn("binkw32.dll has no BinkGoto; a resumed original movie may show artifacts");
        MenuPlayback::Get().Initialize();
        try {
            HookKeyboard();
        } catch (const std::exception& error) {
            spdlog::warn("Main-menu keys may not work while Oblivion holds the keyboard: {}", error.what());
        }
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
