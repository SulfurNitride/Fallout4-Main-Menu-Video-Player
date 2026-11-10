#include "PCH.h"

#include "AddressLibrary.h"
#include "Renderer.h"
#include "SKSEMinimal.h"
#include "Config.h"
#include "InputRouter.h"
#include "Log.h"
#include "MainMenuMedia.h"
#include "MenuPlayback.h"
#include "PlaybackGate.h"

#include <MinHook.h>
#include <mutex>
#include <stdexcept>

extern "C" IMAGE_DOS_HEADER __ImageBase;

namespace
{
    using namespace Skyrim;
    const SKSE::Interface* extender{};
    // SKSE only permits GetPluginHandle() inside Query/Load, so cache it there.
    SKSE::PluginHandle pluginHandle{};
    AddressLibrary addresses;
    AddressIDs ids{};
    Renderer renderer;
    std::uintptr_t imageBase{};
    std::size_t imageSize{};
    std::atomic<bool> enabled{ false }, loading{ false }, consoleOpen{ false };
    std::atomic<bool> mainMenuVisible{ false };
    std::atomic<bool> renderFault{ false };
    bool inputInstalled{};
    // Startup timing diagnostics: when does each menu actually get displayed?
    std::atomic<std::uint64_t> mainShownTick{}, firstMainDisplay{};
    // True from startup until the main menu first draws: the video also covers the
    // startup loading screen, as PO3's Main Menu Video does.
    std::atomic<bool> bootPhase{ true };
    std::mutex drawMutex;

    // Stable prefix shared by the supported SE/AE renderer layouts. Do not use
    // later fields, whose offsets differ between Skyrim runtime families.
    struct RendererPrefix
    {
        std::byte beforeBorderless[0x31];
        bool borderless;
        std::byte beforeDevice[0x16];
        ID3D11Device* device;             // 48
        ID3D11DeviceContext* context;     // 50
    };
    static_assert(offsetof(RendererPrefix, device) == 0x48);
    static_assert(offsetof(RendererPrefix, context) == 0x50);
    RendererPrefix* gameRenderer{};

    struct UIMessagePrefix
    {
        const char* menu;
        std::uint32_t type;
    };
    static_assert(offsetof(UIMessagePrefix, type) == 8);
    using ProcessMessage = std::uint32_t (*)(void*, UIMessagePrefix&);
    using DisplayMenu = void (*)(void*);
    using EndRender = void (*)(void*);
    using MusicQuery = bool (*)();
    ProcessMessage mainMessage{}, loadingMessage{}, consoleMessage{};
    DisplayMenu mainDisplay{}, loadingDisplay{};
    EndRender endRender{};
    std::array<MusicQuery, 2> musicQueries{};

    struct Patch
    {
        void* location{};
        std::vector<std::byte> original;
    };
    std::vector<Patch> patches;

    bool Readable(const void* pointer, std::size_t size)
    {
        MEMORY_BASIC_INFORMATION region{};
        if (!pointer || VirtualQuery(pointer, &region, sizeof(region)) != sizeof(region) ||
            region.State != MEM_COMMIT || (region.Protect & (PAGE_GUARD | PAGE_NOACCESS))) return false;
        const auto offset = reinterpret_cast<std::uintptr_t>(pointer) -
                            reinterpret_cast<std::uintptr_t>(region.BaseAddress);
        return offset <= region.RegionSize && size <= region.RegionSize - offset;
    }

    bool Executable(const void* pointer)
    {
        MEMORY_BASIC_INFORMATION region{};
        return VirtualQuery(pointer, &region, sizeof(region)) == sizeof(region) &&
               region.State == MEM_COMMIT && !(region.Protect & PAGE_GUARD) &&
               (region.Protect & (PAGE_EXECUTE | PAGE_EXECUTE_READ |
                                  PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY));
    }

    void* Address(std::uint64_t id, std::size_t size = 1, std::size_t extra = 0)
    {
        const auto offset = addresses.Offset(id);
        if (offset >= imageSize || extra > imageSize - offset ||
            size > imageSize - offset - extra)
            throw std::runtime_error("Address Library offset is outside SkyrimSE.exe");
        auto* pointer = reinterpret_cast<void*>(imageBase + offset + extra);
        if (!Readable(pointer, size)) throw std::runtime_error("Unreadable Skyrim address");
        return pointer;
    }

    bool Write(void* destination, const void* source, std::size_t size)
    {
        DWORD protection{};
        if (!VirtualProtect(destination, size, PAGE_EXECUTE_READWRITE, &protection)) return false;
        std::memcpy(destination, source, size);
        FlushInstructionCache(GetCurrentProcess(), destination, size);
        DWORD ignored{};
        if (!VirtualProtect(destination, size, protection, &ignored))
            spdlog::warn("Could not restore memory protection after a Skyrim hook write");
        return true;
    }

    void RecordPatch(void* location, const void* replacement, std::size_t size)
    {
        Patch patch{ location, std::vector<std::byte>(size) };
        std::memcpy(patch.original.data(), location, size);
        // Allocate rollback storage before changing any engine bytes.
        patches.push_back(std::move(patch));
        if (!Write(location, replacement, size)) {
            patches.pop_back();
            throw std::runtime_error("Could not write Skyrim hook");
        }
    }

    template <class Function>
    void HookVirtual(std::uint64_t id, std::size_t slot, Function replacement, Function& original)
    {
        auto* location = Address(id, sizeof(void*), slot * sizeof(void*));
        std::memcpy(&original, location, sizeof(original));
        if (!Executable(reinterpret_cast<void*>(original)))
            throw std::runtime_error("Skyrim vtable entry is not executable");
        RecordPatch(location, &replacement, sizeof(replacement));
    }

    bool HandleInput(UINT message, WPARAM key, LPARAM flags)
    {
        return enabled.load() && !consoleOpen.load() && message == WM_KEYDOWN &&
               MenuPlayback::Get().QueueKey(static_cast<std::uint32_t>(key),
                                             (flags & (1LL << 30)) != 0);
    }

    std::uint32_t MainMessage(void* menu, UIMessagePrefix& message)
    {
        if (message.type >= 1 && message.type <= 4) {
            spdlog::info("MainMenu UI message {} (tick {})", message.type, GetTickCount64());
            if (message.type <= 2) { mainShownTick.store(GetTickCount64()); firstMainDisplay.store(0); }
        }
        try {
            if (enabled.load()) {
                if (message.type == 1 || message.type == 2) {
                    mainMenuVisible.store(true);
                    loading.store(false);
                    renderFault.store(false);
                    MenuPlayback::Get().Enter();
                } else if (message.type == 3 || message.type == 4) {
                    mainMenuVisible.store(false);
                    MenuPlayback::Get().Leave();
                }
            }
        } catch (const std::exception& error) {
            renderFault.store(true);
            spdlog::error("Could not start Skyrim menu session: {}", error.what());
        }
        return mainMessage(menu, message);
    }

    std::uint32_t LoadingMessage(void* menu, UIMessagePrefix& message)
    {
        if (message.type >= 1 && message.type <= 4)
            spdlog::info("LoadingMenu UI message {} (tick {})", message.type, GetTickCount64());
        if (enabled.load()) {
            if (bootPhase.load()) {
                // Startup loading screen: keep one session running from here into the main menu.
                if (message.type == 1 || message.type == 2) MenuPlayback::Get().Enter();
            } else if (message.type == 1 || message.type == 2) {
                loading.store(true);
                MenuPlayback::Get().Leave();
            } else if (message.type == 3 || message.type == 4) loading.store(false);
        }
        return loadingMessage(menu, message);
    }

    std::uint32_t ConsoleMessage(void* menu, UIMessagePrefix& message)
    {
        if (message.type == 1 || message.type == 2) consoleOpen.store(true);
        else if (message.type == 3 || message.type == 4) consoleOpen.store(false);
        return consoleMessage(menu, message);
    }

    // Draws the current video frame behind whichever menu is calling us.
    void PresentBackground(bool startupLoadingScreen = false)
    {
        std::scoped_lock lock(drawMutex);
        if (!enabled.load() || renderFault.load()) return;
        if (!startupLoadingScreen && (!mainMenuVisible.load() || loading.load())) return;
        try {
            auto& playback = MenuPlayback::Get();
            if (!playback.Active()) playback.Enter();
            if (!inputInstalled) inputInstalled = InputRouter::Install(HandleInput, L"Skyrim Special Edition");
            if (gameRenderer->device && gameRenderer->context) {
                PlaybackGate::SetBorderlessMode(gameRenderer->borderless);
                if (!renderer.Initialize(gameRenderer->device, gameRenderer->context))
                    throw std::runtime_error("D3D11 renderer initialization failed");
                std::uint32_t width{}, height{};
                if (renderer.TargetSize(width, height)) {
                    const auto presentation = playback.Update(width, height);
                    if (!renderer.Draw(presentation.frame, presentation.help, width, height))
                        throw std::runtime_error("D3D11 video upload failed");
                }
            }
        } catch (const std::exception& error) {
            spdlog::error("Skyrim presentation stopped: {}", error.what());
            renderFault.store(true);
            MenuPlayback::Get().Leave();
        }
    }

    void LoadingDisplay(void* menu)
    {
        loadingDisplay(menu);
        // Draw after the loading menu so the video covers its emblem and spinner. Once the
        // loading screen hides, Skyrim holds the last frame until the main menu draws, so
        // that hold is video rather than the emblem.
        if (bootPhase.load() && !firstMainDisplay.load()) PresentBackground(true);
    }

    void MainDisplay(void* menu)
    {
        if (!firstMainDisplay.exchange(GetTickCount64())) {
            bootPhase.store(false);
            spdlog::info("MainMenu PostDisplay first call ({} ms after show)",
                         GetTickCount64() - mainShownTick.load());
        }
        PresentBackground();
        // The game's Scaleform menu draws after our background, preserving UI.
        mainDisplay(menu);
    }

    void RendererEnd(void* instance)
    {
        endRender(instance);
        if (!enabled.load() || !MenuPlayback::Get().Active()) renderer.Clear();
    }

    template <std::size_t Index> bool QueryMusic()
    {
        if (enabled.load() && MenuPlayback::Get().SuppressMenuMusic()) return true;
        return musicQueries[Index]();
    }

    void HookMusic()
    {
        if (!Config::MuteVanillaMenuMusic()) return;
        auto* trampoline = static_cast<SKSE::Trampoline*>(extender->QueryInterface(SKSE::kTrampoline));
        if (!trampoline || trampoline->interfaceVersion < 1 || !trampoline->AllocateFromBranchPool)
            throw std::runtime_error("SKSE branch trampoline interface is unavailable");
        auto* memory = static_cast<std::byte*>(trampoline->AllocateFromBranchPool(pluginHandle, 32));
        if (!memory) throw std::runtime_error("SKSE could not allocate music hook trampolines");
        const std::array sites{
            std::pair{ ids.musicBoot, ids.musicBootCall },
            std::pair{ ids.musicReturn, ids.musicReturnCall }
        };
        const std::array<MusicQuery, 2> replacements{ QueryMusic<0>, QueryMusic<1> };
        for (std::size_t i = 0; i < sites.size(); ++i) {
            auto* site = static_cast<std::byte*>(Address(sites[i].first, 5, sites[i].second));
            if (*site != std::byte{0xE8}) throw std::runtime_error("Unexpected main-menu music call instruction");
            std::int32_t relative{};
            std::memcpy(&relative, site + 1, 4);
            musicQueries[i] = reinterpret_cast<MusicQuery>(site + 5 + relative);
            if (!Executable(reinterpret_cast<void*>(musicQueries[i])))
                throw std::runtime_error("Music query target is not executable");
            auto* stub = memory + i * 16;
            std::array<std::byte, 14> jump{ std::byte{0xFF}, std::byte{0x25} };
            std::memcpy(jump.data() + 6, &replacements[i], 8);
            if (!Write(stub, jump.data(), jump.size())) throw std::runtime_error("Could not initialize music trampoline");
            const auto displacement = reinterpret_cast<std::intptr_t>(stub) -
                                      reinterpret_cast<std::intptr_t>(site + 5);
            if (displacement < INT32_MIN || displacement > INT32_MAX)
                throw std::runtime_error("SKSE branch trampoline is out of range");
            std::array<std::byte, 5> call{ std::byte{0xE8} };
            relative = static_cast<std::int32_t>(displacement);
            std::memcpy(call.data() + 1, &relative, 4);
            RecordPatch(site, call.data(), call.size());
        }
    }

    void Install()
    {
        if (GetModuleHandleW(L"po3_MainMenuVideo.dll") || GetModuleHandleW(L"MainMenuVideo.dll")) {
            spdlog::error("Another Skyrim main-menu video player is loaded. MMVP remains disabled; enable only one player.");
            return;
        }
        void* endTarget{};
        bool created = false;
        try {
            gameRenderer = static_cast<RendererPrefix*>(Address(ids.renderer, sizeof(RendererPrefix)));
            endTarget = Address(ids.rendererEnd);
            if (!Executable(endTarget)) throw std::runtime_error("Renderer::End is not executable");
            const auto init = MH_Initialize();
            if (init != MH_OK && init != MH_ERROR_ALREADY_INITIALIZED)
                throw std::runtime_error("MinHook initialization failed");
            if (MH_CreateHook(endTarget, reinterpret_cast<void*>(RendererEnd), reinterpret_cast<void**>(&endRender)) != MH_OK)
                throw std::runtime_error("Renderer::End hook creation failed");
            created = true;
            HookVirtual(ids.mainMenu, 4, MainMessage, mainMessage);
            HookVirtual(ids.mainMenu, 6, MainDisplay, mainDisplay);
            HookVirtual(ids.loadingMenu, 4, LoadingMessage, loadingMessage);
            HookVirtual(ids.loadingMenu, 6, LoadingDisplay, loadingDisplay);
            HookVirtual(ids.console, 4, ConsoleMessage, consoleMessage);
            HookMusic();
            MenuPlayback::Get().Initialize();
            if (MH_EnableHook(endTarget) != MH_OK) throw std::runtime_error("Renderer::End hook could not be enabled");
            enabled.store(true);
            spdlog::info("Skyrim menu, input, music, and D3D11 hooks installed; no Bink carrier is used");
        } catch (const std::exception& error) {
            enabled.store(false);
            spdlog::critical("Skyrim hook installation failed: {}", error.what());
            if (created) {
                (void)MH_DisableHook(endTarget);
                (void)MH_RemoveHook(endTarget);
            }
            for (auto i = patches.rbegin(); i != patches.rend(); ++i) {
                if (!Write(i->location, i->original.data(), i->original.size()))
                    spdlog::critical("Could not roll back a Skyrim hook; DLL retained to keep callbacks valid");
            }
            patches.clear();
        }
    }

    void OnMessage(SKSE::Message* message)
    {
        if (!message) return;
        if (message->type == SKSE::kPostLoad) Install();
        else if (message->type == SKSE::kPreLoadGame || message->type == SKSE::kNewGame) {
            loading.store(true);
            MenuPlayback::Get().Leave();
        }
    }

    consteval SKSE::VersionData Metadata()
    {
        SKSE::VersionData data{};
        data.pluginVersion = (MMVP_VERSION_MAJOR << 24U) | (MMVP_VERSION_MINOR << 16U) | (MMVP_VERSION_PATCH << 4U);
        constexpr char name[] = "MainMenuVideoPlayer";
        constexpr char author[] = "SulfurNitride";
        std::copy_n(name, sizeof(name), data.pluginName);
        std::copy_n(author, sizeof(author), data.author);
        std::copy(kRuntimes.begin(), kRuntimes.end(), data.compatibleVersions);
        return data;
    }
}

extern "C" __declspec(dllexport) constinit Skyrim::SKSE::VersionData SKSEPlugin_Version = Metadata();

extern "C" __declspec(dllexport) bool SKSEPlugin_Query(
    const Skyrim::SKSE::Interface* skse, Skyrim::SKSE::PluginInfo* info)
{
    if (!skse || !info) return false;
    *info = { 1, "MainMenuVideoPlayer", SKSEPlugin_Version.pluginVersion };
    return !skse->isEditor && (Skyrim::Supports(skse->runtimeVersion) ||
                               Skyrim::IsModernLine(skse->runtimeVersion));
}

extern "C" __declspec(dllexport) bool SKSEPlugin_Load(const Skyrim::SKSE::Interface* skse)
{
    Log::Initialize(reinterpret_cast<HMODULE>(&__ImageBase));
    if (!skse || skse->isEditor || !skse->QueryInterface || !skse->GetPluginHandle) {
        spdlog::critical("Unsupported SKSE interface");
        return false;
    }
    try {
        extender = skse;
        pluginHandle = skse->GetPluginHandle();
        Config::Load(reinterpret_cast<HMODULE>(&__ImageBase));
        if (!Skyrim::Supports(skse->runtimeVersion)) {
            const auto unlisted = Skyrim::Unpack(skse->runtimeVersion);
            if (!Config::AllowUnlistedRuntimes() || !Skyrim::IsModernLine(skse->runtimeVersion)) {
                spdlog::critical("Skyrim {}.{}.{}.{} is not a supported runtime", unlisted[0], unlisted[1],
                                 unlisted[2], unlisted[3]);
                return false;
            }
            spdlog::warn("Skyrim {}.{}.{}.{} is newer than the tested versions; attempting it with the AE "
                         "layout. Every hook site is verified first and rolled back on any mismatch.",
                         unlisted[0], unlisted[1], unlisted[2], unlisted[3]);
        }
        const auto version = Skyrim::Unpack(skse->runtimeVersion);
        spdlog::info("MMVP {} loading for Skyrim {}.{}.{}.{}", MMVP_VERSION,
                     version[0], version[1], version[2], version[3]);
        const auto filename = std::format(L"{}-{}-{}-{}-{}.bin",
            skse->runtimeVersion == Skyrim::Version(5, 97) ? L"version" : L"versionlib",
            version[0], version[1], version[2], version[3]);
        ids = Skyrim::IDs(skse->runtimeVersion);
        const std::array required{ ids.mainMenu, ids.loadingMenu, ids.console,
                                  ids.renderer, ids.rendererEnd, ids.musicBoot, ids.musicReturn };
        const auto path = std::filesystem::path(L"Data/SKSE/Plugins") / filename;
        spdlog::info("Loading Address Library: {}", MainMenuMedia::Utf8Path(path));
        addresses.Load(path, version, required);
        imageBase = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
        const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(imageBase);
        if (dos->e_magic != IMAGE_DOS_SIGNATURE) throw std::runtime_error("Invalid game PE header");
        const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(imageBase + dos->e_lfanew);
        if (nt->Signature != IMAGE_NT_SIGNATURE || nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC)
            throw std::runtime_error("Skyrim executable is not PE64");
        imageSize = nt->OptionalHeader.SizeOfImage;
        auto* messaging = static_cast<Skyrim::SKSE::Messaging*>(skse->QueryInterface(Skyrim::SKSE::kMessaging));
        if (!messaging || messaging->interfaceVersion < 2 || !messaging->RegisterListener ||
            !messaging->RegisterListener(pluginHandle, "SKSE", OnMessage))
            throw std::runtime_error("SKSE lifecycle listener registration failed");
        return true;
    } catch (const std::exception& error) {
        spdlog::critical("Skyrim plugin load failed: {}", error.what());
        return false;
    }
}
