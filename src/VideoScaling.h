#pragma once

#include <cstdint>

#include "ScalingAlgorithm.h"

extern "C" {
#include <libavutil/pixfmt.h>
}

struct AVFrame;
struct SwsContext;

namespace VideoScaling
{
    void EnsureColorMetadata(AVFrame* frame) noexcept;

    // True for PQ (HDR10) and HLG transfer functions, which need tone mapping
    // before they can be shown on an ordinary display.
    [[nodiscard]] bool IsHdrTransfer(int colorTransfer) noexcept;

    // libswscale context using every useful worker thread. Spline36 is not a
    // swscale algorithm, so it is created as Bicubic.
    [[nodiscard]] SwsContext* CreateAutoThreadedScaler(
        int inputWidth, int inputHeight, AVPixelFormat inputFormat,
        int outputWidth, int outputHeight, AVPixelFormat outputFormat,
        ScalingAlgorithm algorithm);

    [[nodiscard]] SwsContext* CreateAutoThreadedBicubicScaler(
        int inputWidth, int inputHeight, AVPixelFormat inputFormat,
        int outputWidth, int outputHeight, AVPixelFormat outputFormat);

    [[nodiscard]] bool ApplyCenterCrop(AVFrame* frame,
                                       std::uint32_t outputWidth,
                                       std::uint32_t outputHeight);
} // namespace VideoScaling
