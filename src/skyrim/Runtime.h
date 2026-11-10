#pragma once

#include <array>
#include <cstdint>

namespace Skyrim
{
    constexpr std::uint32_t Version(std::uint32_t minor, std::uint32_t patch)
    {
        return (1U << 24U) | (minor << 16U) | (patch << 4U);
    }

    // Explicitly targeted SKSE runtimes. Never silently accept a future update.
    inline constexpr std::array kRuntimes{
        Version(5, 97),
        Version(6, 317), Version(6, 318), Version(6, 323),
        Version(6, 342), Version(6, 353), Version(6, 629),
        Version(6, 640), Version(6, 659), Version(6, 1130),
        Version(6, 1170), Version(6, 1179),
        Version(7, 99), Version(7, 104)
    };

    constexpr bool Supports(std::uint32_t version)
    {
        for (auto candidate : kRuntimes) {
            if (candidate == version) return true;
        }
        return false;
    }

    // Unlisted releases of the AE line (1.6.629 and later, including 1.7+) use the same
    // Address Library IDs and hook layout, so they may be attempted. Every hook site is
    // still verified before patching and rolled back on any mismatch. Never 1.5.x or VR.
    constexpr bool IsModernLine(std::uint32_t version)
    {
        const auto minor = (version >> 16U) & 255U;
        const auto patch = (version >> 4U) & 4095U;
        return (version >> 24U) == 1U && ((minor == 6U && patch >= 629U) || minor >= 7U);
    }

    constexpr std::array<std::uint32_t, 4> Unpack(std::uint32_t version)
    {
        return { version >> 24U, (version >> 16U) & 255U,
                 (version >> 4U) & 4095U, version & 15U };
    }

    struct AddressIDs
    {
        std::uint64_t mainMenu;
        std::uint64_t loadingMenu;
        std::uint64_t console;
        std::uint64_t renderer;
        std::uint64_t rendererEnd;
        std::uint64_t musicBoot;
        std::uint64_t musicReturn;
        std::uint32_t musicBootCall;
        std::uint32_t musicReturnCall;
    };

    constexpr AddressIDs IDs(std::uint32_t version)
    {
        if (version == Version(5, 97)) {
            return { 269432, 269157, 268119, 524907, 75461, 51238, 51259,
                     0x19, 0xFD };
        }
        return { 215698, 215573, 215002, 411393, 77246, 52110, 52137,
                 version >= Version(6, 629) && version <= Version(6, 640)
                     ? 0x22U : 0x2AU,
                 0x2DD };
    }
}
