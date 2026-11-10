#pragma once

#include "Runtime.h"
#include <cstddef>

// ABI declarations only. See SKSE64's PluginAPI.h; no game SDK is linked.
namespace Skyrim::SKSE
{
    using PluginHandle = std::uint32_t;
    struct Interface
    {
        std::uint32_t skseVersion;
        std::uint32_t runtimeVersion;
        std::uint32_t editorVersion;
        std::uint32_t isEditor;
        void* (*QueryInterface)(std::uint32_t);
        PluginHandle (*GetPluginHandle)();
        std::uint32_t (*GetReleaseIndex)();
        const void* (*GetPluginInfo)(const char*);
    };
    struct PluginInfo
    {
        std::uint32_t infoVersion;
        const char* name;
        std::uint32_t version;
    };
    struct Message
    {
        const char* sender;
        std::uint32_t type;
        std::uint32_t dataLen;
        void* data;
    };
    struct Messaging
    {
        std::uint32_t interfaceVersion;
        bool (*RegisterListener)(PluginHandle, const char*, void (*)(Message*));
        bool (*Dispatch)(PluginHandle, std::uint32_t, void*, std::uint32_t,
                         const char*);
        void* (*GetEventDispatcher)(std::uint32_t);
    };
    struct Trampoline
    {
        std::uint32_t interfaceVersion;
        void* (*AllocateFromBranchPool)(PluginHandle, std::size_t);
        void* (*AllocateFromLocalPool)(PluginHandle, std::size_t);
    };
    inline constexpr std::uint32_t kMessaging = 5;
    inline constexpr std::uint32_t kTrampoline = 7;
    inline constexpr std::uint32_t kPostLoad = 0;
    inline constexpr std::uint32_t kPreLoadGame = 2;
    inline constexpr std::uint32_t kNewGame = 7;

    struct VersionData
    {
        std::uint32_t dataVersion{ 1 };
        std::uint32_t pluginVersion{};
        char pluginName[256]{};
        char author[256]{};
        char supportEmail[252]{};
        // Extended flag 1: this plugin understands Address Library format V5.
        std::uint32_t versionIndependenceEx{ 1U << 1U };
        // Address Library + post-629 compatible structure usage. Only stable
        // IMenu/UIMessage/Renderer prefixes are used, on both sides of 629.
        std::uint32_t versionIndependence{ 1U | (1U << 2U) };
        std::uint32_t compatibleVersions[16]{};
        std::uint32_t xseMinimum{};
    };
    static_assert(offsetof(VersionData, versionIndependenceEx) == 0x304);
    static_assert(offsetof(VersionData, compatibleVersions) == 0x30C);
    static_assert(sizeof(VersionData) == 0x350);
    static_assert(offsetof(Message, data) == 0x10);
}
