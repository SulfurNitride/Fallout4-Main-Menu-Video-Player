#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <vector>

#include "FrameScaler.h"
#include "VideoScaling.h"

extern "C" {
#include <libavutil/frame.h>
#include <libavutil/imgutils.h>
#include <libavutil/pixfmt.h>
}

namespace
{
    constexpr std::uint8_t kUnwritten{ 0xA5 };

    std::uint64_t Hash(const std::vector<std::uint8_t>& bytes)
    {
        std::uint64_t value = 1469598103934665603ULL;
        for (const std::uint8_t byte : bytes) {
            value ^= byte;
            value *= 1099511628211ULL;
        }
        return value;
    }

    void FillYuv420(AVFrame& frame)
    {
        for (int y = 0; y < frame.height; ++y) {
            for (int x = 0; x < frame.width; ++x) {
                frame.data[0][y * frame.linesize[0] + x] =
                    static_cast<std::uint8_t>(16 + (x * 219 / frame.width));
            }
        }
        for (int y = 0; y < frame.height / 2; ++y) {
            for (int x = 0; x < frame.width / 2; ++x) {
                frame.data[1][y * frame.linesize[1] + x] =
                    static_cast<std::uint8_t>(96 + (y % 64));
                frame.data[2][y * frame.linesize[2] + x] =
                    static_cast<std::uint8_t>(160 - (x % 64));
            }
        }
    }

    bool RunScale(const ScalingAlgorithm algorithm, std::uint64_t& hash)
    {
        constexpr int inputWidth = 320;
        constexpr int inputHeight = 180;
        constexpr int outputWidth = 640;
        constexpr int outputHeight = 360;

        const int inputBytes = av_image_get_buffer_size(
            AV_PIX_FMT_YUV420P, inputWidth, inputHeight, 1);
        const int outputBytes = av_image_get_buffer_size(
            AV_PIX_FMT_BGRA, outputWidth, outputHeight, 1);
        if (inputBytes <= 0 || outputBytes <= 0) {
            return false;
        }

        std::vector<std::uint8_t> input(
            static_cast<std::size_t>(inputBytes));
        std::vector<std::uint8_t> output(
            static_cast<std::size_t>(outputBytes), kUnwritten);
        AVFrame source{};
        source.format = AV_PIX_FMT_YUV420P;
        source.width = inputWidth;
        source.height = inputHeight;
        AVFrame destination{};
        destination.format = AV_PIX_FMT_BGRA;
        destination.width = outputWidth;
        destination.height = outputHeight;
        if (av_image_fill_arrays(source.data, source.linesize, input.data(),
                                 AV_PIX_FMT_YUV420P, inputWidth, inputHeight,
                                 1) < 0 ||
            av_image_fill_arrays(destination.data, destination.linesize,
                                 output.data(), AV_PIX_FMT_BGRA, outputWidth,
                                 outputHeight, 1) < 0) {
            return false;
        }
        FillYuv420(source);
        VideoScaling::EnsureColorMetadata(&source);
        VideoScaling::EnsureColorMetadata(&destination);

        VideoScaling::FrameScaler scaler;
        if (!scaler.Scale(&source, &destination, algorithm)) {
            std::printf("%s failed: %s\n", ScalingAlgorithmName(algorithm).data(),
                        scaler.LastError().c_str());
            return false;
        }
        if (scaler.ActiveAlgorithm() != algorithm ||
            scaler.FellBackToBicubic() || scaler.UsedDirectCopy() ||
            std::ranges::all_of(output, [](const std::uint8_t value) {
                return value == kUnwritten;
            })) {
            std::printf("%s did not execute its requested backend\n",
                        ScalingAlgorithmName(algorithm).data());
            return false;
        }
        hash = Hash(output);
        scaler.Reset();
        return true;
    }

    bool RunDirectCopy()
    {
        constexpr int width = 64;
        constexpr int height = 32;
        std::vector<std::uint8_t> input(
            static_cast<std::size_t>(width) * height * 4);
        for (std::size_t index = 0; index < input.size(); ++index) {
            input[index] = static_cast<std::uint8_t>(index * 37U);
        }
        std::vector<std::uint8_t> output(input.size(), kUnwritten);
        AVFrame source{};
        source.format = AV_PIX_FMT_BGRA;
        source.width = width;
        source.height = height;
        source.data[0] = input.data();
        source.linesize[0] = width * 4;
        AVFrame destination{};
        destination.format = AV_PIX_FMT_BGRA;
        destination.width = width;
        destination.height = height;
        destination.data[0] = output.data();
        destination.linesize[0] = width * 4;

        VideoScaling::FrameScaler scaler;
        return scaler.Scale(&source, &destination,
                            ScalingAlgorithm::Spline36) &&
               scaler.UsedDirectCopy() && output == input;
    }

    bool RunZeroAlphaBgraScale()
    {
        constexpr int inputWidth = 64;
        constexpr int inputHeight = 32;
        constexpr int outputWidth = 128;
        constexpr int outputHeight = 64;
        std::vector<std::uint8_t> input(
            static_cast<std::size_t>(inputWidth) * inputHeight * 4);
        for (std::size_t offset = 0; offset < input.size(); offset += 4) {
            input[offset] = 0;
            input[offset + 1] = 0;
            input[offset + 2] = 255;
            input[offset + 3] = 0;
        }
        std::vector<std::uint8_t> output(
            static_cast<std::size_t>(outputWidth) * outputHeight * 4,
            kUnwritten);
        AVFrame source{};
        source.format = AV_PIX_FMT_BGRA;
        source.width = inputWidth;
        source.height = inputHeight;
        source.data[0] = input.data();
        source.linesize[0] = inputWidth * 4;
        AVFrame destination{};
        destination.format = AV_PIX_FMT_BGRA;
        destination.width = outputWidth;
        destination.height = outputHeight;
        destination.data[0] = output.data();
        destination.linesize[0] = outputWidth * 4;

        VideoScaling::FrameScaler scaler;
        if (!scaler.Scale(&source, &destination,
                          ScalingAlgorithm::Spline36) ||
            scaler.ActiveAlgorithm() != ScalingAlgorithm::Spline36 ||
            scaler.FellBackToBicubic()) {
            std::printf("Zero-alpha BGRA Spline36 failed: %s\n",
                        scaler.LastError().c_str());
            return false;
        }
        for (std::size_t offset = 0; offset < output.size(); offset += 4) {
            if (output[offset] > 30 || output[offset + 1] > 30 ||
                output[offset + 2] < 180 || output[offset + 3] != 255) {
                std::puts("Zero-alpha BGRA became dark or transparent");
                return false;
            }
        }
        return true;
    }
}

    // A PQ (HDR10) horizontal luma ramp in 10-bit BT.2020 YUV.
    bool RunHdrToneMap()
    {
        constexpr int inputWidth = 320;
        constexpr int inputHeight = 180;
        constexpr int outputWidth = 160;
        constexpr int outputHeight = 90;

        std::vector<std::uint8_t> input(static_cast<std::size_t>(
            av_image_get_buffer_size(AV_PIX_FMT_YUV420P10LE, inputWidth,
                                     inputHeight, 1)));
        AVFrame source{};
        source.format = AV_PIX_FMT_YUV420P10LE;
        source.width = inputWidth;
        source.height = inputHeight;
        if (av_image_fill_arrays(source.data, source.linesize, input.data(),
                                 AV_PIX_FMT_YUV420P10LE, inputWidth,
                                 inputHeight, 1) < 0) {
            return false;
        }
        for (int y = 0; y < inputHeight; ++y) {
            auto* row = reinterpret_cast<std::uint16_t*>(
                source.data[0] + y * source.linesize[0]);
            for (int x = 0; x < inputWidth; ++x) {
                row[x] = static_cast<std::uint16_t>(
                    64 + x * (844 - 64) / inputWidth);
            }
        }
        for (int plane = 1; plane <= 2; ++plane) {
            for (int y = 0; y < inputHeight / 2; ++y) {
                auto* row = reinterpret_cast<std::uint16_t*>(
                    source.data[plane] + y * source.linesize[plane]);
                for (int x = 0; x < inputWidth / 2; ++x) {
                    row[x] = 512;
                }
            }
        }
        source.color_primaries = AVCOL_PRI_BT2020;
        source.color_trc = AVCOL_TRC_SMPTE2084;
        source.colorspace = AVCOL_SPC_BT2020_NCL;
        source.color_range = AVCOL_RANGE_MPEG;

        const auto run = [&](const bool toneMap, std::vector<std::uint8_t>& out,
                             bool& toneMapped, bool& unavailable) {
            out.assign(static_cast<std::size_t>(outputWidth) * outputHeight * 4,
                       kUnwritten);
            AVFrame destination{};
            destination.format = AV_PIX_FMT_BGRA;
            destination.width = outputWidth;
            destination.height = outputHeight;
            destination.data[0] = out.data();
            destination.linesize[0] = outputWidth * 4;
            AVFrame copy = source;
            VideoScaling::FrameScaler scaler;
            const bool ok = scaler.Scale(&copy, &destination,
                                         ScalingAlgorithm::Bicubic, toneMap);
            toneMapped = scaler.ToneMappingHdr();
            unavailable = scaler.HdrToneMapUnavailable();
            if (!ok) {
                std::printf("HDR scale failed: %s\n",
                            scaler.LastError().c_str());
            }
            return ok;
        };

        std::vector<std::uint8_t> mapped;
        std::vector<std::uint8_t> unmapped;
        bool mappedFlag = false;
        bool unavailable = false;
        bool unmappedFlag = false;
        bool ignored = false;
        if (!run(true, mapped, mappedFlag, unavailable) ||
            !run(false, unmapped, unmappedFlag, ignored)) {
            return false;
        }
        if (unavailable) {
            std::puts("HDR tone mapping was unavailable in this FFmpeg build");
            return false;
        }
        if (!mappedFlag || unmappedFlag) {
            std::puts("HDR tone mapping flags are wrong");
            return false;
        }
        if (mapped == unmapped ||
            std::ranges::all_of(mapped, [](const std::uint8_t value) {
                return value == kUnwritten;
            })) {
            std::puts("HDR tone mapping did not change or fill the output");
            return false;
        }
        // The ramp must stay monotonic from dark to bright after mapping.
        const auto green = [&](const int x) {
            return mapped[(outputHeight / 2 * outputWidth + x) * 4 + 1];
        };
        if (!(green(8) < green(outputWidth / 2) &&
              green(outputWidth / 2) <= green(outputWidth - 8) &&
              mapped[3] == 255)) {
            std::puts("HDR tone mapped ramp is not monotonic or not opaque");
            return false;
        }
        return true;
    }

int main()
{
    std::uint64_t bicubicHash = 0;
    std::uint64_t splineHash = 0;
    std::uint64_t bilinearHash = 0;
    std::uint64_t fastBilinearHash = 0;
    std::uint64_t pointHash = 0;
    std::uint64_t areaHash = 0;
    std::uint64_t lanczosHash = 0;
    if (!RunScale(ScalingAlgorithm::Bicubic, bicubicHash) ||
        !RunScale(ScalingAlgorithm::Spline36, splineHash) ||
        !RunScale(ScalingAlgorithm::Bilinear, bilinearHash) ||
        !RunScale(ScalingAlgorithm::FastBilinear, fastBilinearHash) ||
        !RunScale(ScalingAlgorithm::Point, pointHash) ||
        !RunScale(ScalingAlgorithm::Area, areaHash) ||
        !RunScale(ScalingAlgorithm::Lanczos, lanczosHash) ||
        !RunDirectCopy() || !RunZeroAlphaBgraScale() || !RunHdrToneMap() ||
        bicubicHash == splineHash || bicubicHash == bilinearHash ||
        bicubicHash == pointHash || bicubicHash == lanczosHash) {
        std::puts("frame scaler smoke test failed");
        return 1;
    }
    std::printf("ok Bicubic=%016llx Spline36=%016llx Bilinear=%016llx "
                "FastBilinear=%016llx Point=%016llx Area=%016llx "
                "Lanczos=%016llx direct-copy=yes zero-alpha-BGRA=yes "
                "hdr-tonemap=yes\n",
                static_cast<unsigned long long>(bicubicHash),
                static_cast<unsigned long long>(splineHash),
                static_cast<unsigned long long>(bilinearHash),
                static_cast<unsigned long long>(fastBilinearHash),
                static_cast<unsigned long long>(pointHash),
                static_cast<unsigned long long>(areaHash),
                static_cast<unsigned long long>(lanczosHash));
    return 0;
}
