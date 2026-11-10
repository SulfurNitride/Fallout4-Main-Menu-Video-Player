#pragma once

#include <string_view>

enum class ScalingAlgorithm
{
    Bicubic,
    Spline36,
    // The remaining algorithms use libswscale only.
    Bilinear,     // Lighter than Bicubic, slightly softer.
    FastBilinear, // Lightest of the smooth filters, for weak CPUs.
    Point,        // Nearest neighbour: blocky, keeps pixel art crisp.
    Area,         // Best cheap choice when shrinking a video.
    Lanczos,      // Sharper than Bicubic, heavier, no extra memory.
};

[[nodiscard]] constexpr std::string_view ScalingAlgorithmName(
    const ScalingAlgorithm algorithm) noexcept
{
    switch (algorithm) {
    case ScalingAlgorithm::Spline36:
        return "Spline36";
    case ScalingAlgorithm::Bilinear:
        return "Bilinear";
    case ScalingAlgorithm::FastBilinear:
        return "FastBilinear";
    case ScalingAlgorithm::Point:
        return "Point";
    case ScalingAlgorithm::Area:
        return "Area";
    case ScalingAlgorithm::Lanczos:
        return "Lanczos";
    case ScalingAlgorithm::Bicubic:
    default:
        return "Bicubic";
    }
}
