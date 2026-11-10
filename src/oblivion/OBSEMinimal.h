#pragma once

#include <cstdint>

// ABI declarations only. See xOBSE's PluginAPI.h; no game SDK is linked.
namespace OBSE
{
    using PluginHandle = std::uint32_t;

    struct Interface
    {
        std::uint32_t obseVersion;
        std::uint32_t oblivionVersion;
        std::uint32_t editorVersion;
        std::uint32_t isEditor;
        bool (*RegisterCommand)(void* info);
        void (*SetOpcodeBase)(std::uint32_t opcode);
        void* (*QueryInterface)(std::uint32_t id);
        PluginHandle (*GetPluginHandle)();
    };

    struct PluginInfo
    {
        std::uint32_t infoVersion;
        const char* name;
        std::uint32_t version;
    };

    constexpr std::uint32_t kInfoVersion = 1;
    // Oblivion 1.2.0416 as OBSE encodes it: major << 24 | minor << 16 | build (0x010201A0).
    constexpr std::uint32_t kOblivion1_2_416 = (1U << 24U) | (2U << 16U) | 416U;
}
