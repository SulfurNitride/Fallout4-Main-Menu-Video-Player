#include "PCH.h"

#include "FrameScaler.h"
#include "VideoScaling.h"

extern "C" {
#include <libavfilter/avfilter.h>
#include <libavfilter/buffersink.h>
#include <libavfilter/buffersrc.h>
#include <libavutil/error.h>
#include <libavutil/frame.h>
#include <libavutil/imgutils.h>
#include <libavutil/mem.h>
#include <libavutil/pixfmt.h>
#include <libswscale/swscale.h>
}

namespace VideoScaling
{
    namespace
    {
        // zscale resampling filter name for each user-facing algorithm.
        const char* ZscaleFilterName(const ScalingAlgorithm algorithm) noexcept
        {
            switch (algorithm) {
            case ScalingAlgorithm::Spline36:
                return "spline36";
            case ScalingAlgorithm::Bilinear:
            case ScalingAlgorithm::FastBilinear:
            case ScalingAlgorithm::Area: // zscale has no area filter
                return "bilinear";
            case ScalingAlgorithm::Point:
                return "point";
            case ScalingAlgorithm::Lanczos:
                return "lanczos";
            case ScalingAlgorithm::Bicubic:
            default:
                return "bicubic";
            }
        }

        // Spline36 is a zscale-only filter, so the swscale fallback is Bicubic.
        ScalingAlgorithm SwsAlgorithmFor(const ScalingAlgorithm requested) noexcept
        {
            return requested == ScalingAlgorithm::Spline36
                       ? ScalingAlgorithm::Bicubic
                       : requested;
        }
    } // namespace

    FrameScaler::~FrameScaler() { Reset(); }

    void FrameScaler::ResetBackend() noexcept
    {
        sws_freeContext(sws_);
        sws_ = nullptr;
        av_frame_free(&filtered_);
        avfilter_graph_free(&graph_);
        source_ = nullptr;
        sink_ = nullptr;
        configured_ = false;
    }

    void FrameScaler::Reset() noexcept
    {
        ResetBackend();
        signature_ = {};
        fellBack_ = false;
        hdrToneMapped_ = false;
        hdrUnavailable_ = false;
        directCopy_ = false;
        active_ = ScalingAlgorithm::Bicubic;
        lastError_.clear();
    }

    void FrameScaler::SetError(const std::string_view operation,
                               const int error)
    {
        std::array<char, AV_ERROR_MAX_STRING_SIZE> message{};
        if (error < 0 && av_strerror(error, message.data(), message.size()) >=
                             0) {
            lastError_ = std::format("{}: {}", operation, message.data());
        } else {
            lastError_ = std::format("{}: error {}", operation, error);
        }
    }

    bool FrameScaler::ConfigureSws(const Signature& signature,
                                   const ScalingAlgorithm algorithm)
    {
        sws_ = CreateAutoThreadedScaler(
            signature.inputWidth,
            signature.inputHeight,
            static_cast<AVPixelFormat>(signature.inputFormat),
            signature.outputWidth,
            signature.outputHeight,
            static_cast<AVPixelFormat>(signature.outputFormat),
            algorithm);
        if (!sws_) {
            lastError_ = std::format("libswscale could not create the {} scaler",
                                     ScalingAlgorithmName(algorithm));
            return false;
        }
        active_ = algorithm;
        return true;
    }

    bool FrameScaler::CreateGraphInput(const Signature& signature)
    {
        const AVFilter* buffer = avfilter_get_by_name("buffer");
        if (!buffer) {
            lastError_ = "FFmpeg was built without the required filter graph";
            return false;
        }

        graph_ = avfilter_graph_alloc();
        if (!graph_) {
            lastError_ = "FFmpeg could not allocate the filter graph";
            return false;
        }
        graph_->thread_type = AVFILTER_THREAD_SLICE;
        graph_->nb_threads = 0;

        source_ = avfilter_graph_alloc_filter(graph_, buffer, "source");
        if (!source_) {
            lastError_ = "FFmpeg could not allocate the filter graph input";
            return false;
        }

        AVBufferSrcParameters* parameters = av_buffersrc_parameters_alloc();
        if (!parameters) {
            lastError_ = "FFmpeg could not allocate filter input parameters";
            return false;
        }
        parameters->format = signature.inputFormat;
        parameters->time_base = { 1, 1 };
        parameters->width = signature.inputWidth;
        parameters->height = signature.inputHeight;
        parameters->sample_aspect_ratio = { 1, 1 };
        parameters->color_space =
            static_cast<AVColorSpace>(signature.inputColorSpace);
        parameters->color_range =
            static_cast<AVColorRange>(signature.inputColorRange);
        int result = av_buffersrc_parameters_set(source_, parameters);
        av_free(parameters);
        if (result >= 0) {
            result = avfilter_init_str(source_, nullptr);
        }
        if (result < 0) {
            SetError("FFmpeg could not initialize the filter graph input",
                     result);
            return false;
        }
        return true;
    }

    bool FrameScaler::AddFilter(AVFilterContext*& context,
                                const char* const filterName,
                                const char* const instanceName,
                                const std::string& options)
    {
        const AVFilter* filter = avfilter_get_by_name(filterName);
        if (!filter) {
            lastError_ = std::format(
                "FFmpeg was built without the '{}' filter", filterName);
            return false;
        }
        const int result = avfilter_graph_create_filter(
            &context, filter, instanceName,
            options.empty() ? nullptr : options.c_str(), nullptr, graph_);
        if (result < 0) {
            SetError(std::format("FFmpeg could not initialize '{}'", filterName),
                     result);
            return false;
        }
        return true;
    }

    // Appends the BGRA output and sink to `chain`, links everything and
    // configures the graph.
    bool FrameScaler::FinishGraph(
        const std::initializer_list<AVFilterContext*> chain)
    {
        AVFilterContext* outputFormat = nullptr;
        if (!AddFilter(outputFormat, "format", "bgra", "pix_fmts=bgra") ||
            !AddFilter(sink_, "buffersink", "sink", {})) {
            return false;
        }

        int result = 0;
        AVFilterContext* previous = nullptr;
        for (AVFilterContext* link : chain) {
            if (previous && result >= 0) {
                result = avfilter_link(previous, 0, link, 0);
            }
            previous = link;
        }
        if (result >= 0) {
            result = avfilter_link(previous, 0, outputFormat, 0);
        }
        if (result >= 0) {
            result = avfilter_link(outputFormat, 0, sink_, 0);
        }
        if (result >= 0) {
            result = avfilter_graph_config(graph_, nullptr);
        }
        if (result < 0) {
            SetError("FFmpeg could not configure the filter graph", result);
            return false;
        }

        filtered_ = av_frame_alloc();
        if (!filtered_) {
            lastError_ = "FFmpeg could not allocate the filter output frame";
            return false;
        }
        return true;
    }

    bool FrameScaler::ConfigureSpline36(const Signature& signature)
    {
        if (signature.outputFormat != AV_PIX_FMT_BGRA) {
            lastError_ = "zscale output must be BGRA";
            return false;
        }
        if (!CreateGraphInput(signature)) {
            return false;
        }

        // The Bink 32-bit surface has no meaningful alpha channel. Keeping
        // its zero alpha through zscale premultiplies the RGB channels to
        // black, so scale opaque planar RGB and restore alpha at BGRA output.
        AVFilterContext* planarRgb = nullptr;
        AVFilterContext* scaler = nullptr;
        if (!AddFilter(planarRgb, "format", "planar-rgb", "pix_fmts=gbrp") ||
            !AddFilter(scaler, "zscale", "spline36",
                       std::format("w={}:h={}:filter=spline36:dither=none",
                                   signature.outputWidth,
                                   signature.outputHeight)) ||
            !FinishGraph({ source_, planarRgb, scaler })) {
            return false;
        }
        active_ = ScalingAlgorithm::Spline36;
        return true;
    }

    // Tone maps PQ/HLG video to SDR in linear light, the standard FFmpeg
    // recipe: to linear float, BT.2020 to BT.709 primaries, Hable tone map,
    // then back to the BT.709 transfer curve as 8-bit RGB.
    bool FrameScaler::ConfigureHdr(const Signature& signature)
    {
        if (signature.outputFormat != AV_PIX_FMT_BGRA) {
            lastError_ = "HDR tone mapping output must be BGRA";
            return false;
        }
        if (!CreateGraphInput(signature)) {
            return false;
        }

        AVFilterContext* toLinear = nullptr;
        AVFilterContext* linearFloat = nullptr;
        AVFilterContext* primaries = nullptr;
        AVFilterContext* primariesFloat = nullptr;
        AVFilterContext* toneMap = nullptr;
        AVFilterContext* toDisplay = nullptr;
        AVFilterContext* displayRgb = nullptr;
        if (!AddFilter(toLinear, "zscale", "hdr-linear",
                       std::format("w={}:h={}:filter={}:t=linear:npl=100:"
                                   "dither=none",
                                   signature.outputWidth,
                                   signature.outputHeight,
                                   ZscaleFilterName(signature.requested))) ||
            !AddFilter(linearFloat, "format", "hdr-float",
                       "pix_fmts=gbrpf32le") ||
            !AddFilter(primaries, "zscale", "hdr-primaries", "p=bt709") ||
            !AddFilter(primariesFloat, "format", "hdr-float-2",
                       "pix_fmts=gbrpf32le") ||
            !AddFilter(toneMap, "tonemap", "hdr-tonemap",
                       "tonemap=hable:desat=0") ||
            !AddFilter(toDisplay, "zscale", "hdr-display",
                       "t=bt709:dither=none") ||
            !AddFilter(displayRgb, "format", "hdr-rgb", "pix_fmts=gbrp") ||
            !FinishGraph({ source_, toLinear, linearFloat, primaries,
                           primariesFloat, toneMap, toDisplay, displayRgb })) {
            return false;
        }
        active_ = signature.requested;
        return true;
    }

    bool FrameScaler::Configure(const Signature& signature)
    {
        ResetBackend();
        signature_ = signature;
        fellBack_ = false;
        hdrToneMapped_ = false;
        hdrUnavailable_ = false;
        directCopy_ = false;
        lastError_.clear();

        if (signature.toneMapHdr && VideoScaling::IsHdrTransfer(
                                        signature.inputTransfer)) {
            if (ConfigureHdr(signature)) {
                configured_ = true;
                hdrToneMapped_ = true;
                return true;
            }
            const std::string hdrError = lastError_;
            ResetBackend();
            lastError_ = hdrError;
            hdrUnavailable_ = true;
        }

        if (signature.requested == ScalingAlgorithm::Spline36) {
            if (ConfigureSpline36(signature)) {
                configured_ = true;
                return true;
            }
            const std::string splineError = lastError_;
            ResetBackend();
            lastError_ = splineError;
            fellBack_ = true;
        }
        if (!ConfigureSws(signature, SwsAlgorithmFor(signature.requested))) {
            ResetBackend();
            return false;
        }
        configured_ = true;
        return true;
    }

    bool FrameScaler::ScaleSws(AVFrame* source, AVFrame* destination)
    {
        const int result = sws_scale_frame(sws_, destination, source);
        if (result < 0) {
            SetError("Scaling failed", result);
            return false;
        }
        return true;
    }

    bool FrameScaler::ScaleGraph(AVFrame* source, AVFrame* destination)
    {
        int result = av_buffersrc_add_frame_flags(
            source_, source, AV_BUFFERSRC_FLAG_KEEP_REF);
        if (result < 0) {
            SetError("The filter graph rejected the input frame", result);
            return false;
        }

        av_frame_unref(filtered_);
        result = av_buffersink_get_frame(sink_, filtered_);
        if (result < 0) {
            SetError("The filter graph produced no output frame", result);
            return false;
        }
        if (filtered_->format != destination->format ||
            filtered_->width != destination->width ||
            filtered_->height != destination->height) {
            lastError_ = "The filter graph produced an unexpected output layout";
            return false;
        }

        av_image_copy2(destination->data, destination->linesize,
                       filtered_->data, filtered_->linesize,
                       static_cast<AVPixelFormat>(destination->format),
                       destination->width, destination->height);
        return true;
    }

    bool FrameScaler::Scale(AVFrame* source,
                            AVFrame* destination,
                            const ScalingAlgorithm requested,
                            const bool toneMapHdr)
    {
        if (!source || !destination || source->width <= 0 ||
            source->height <= 0 || destination->width <= 0 ||
            destination->height <= 0 || source->format == AV_PIX_FMT_NONE ||
            destination->format == AV_PIX_FMT_NONE) {
            lastError_ = "Invalid scaler frame layout";
            return false;
        }

        EnsureColorMetadata(source);
        EnsureColorMetadata(destination);
        const Signature signature{
            .inputWidth = source->width,
            .inputHeight = source->height,
            .inputFormat = source->format,
            .inputPrimaries = source->color_primaries,
            .inputTransfer = source->color_trc,
            .inputColorSpace = source->colorspace,
            .inputColorRange = source->color_range,
            .outputWidth = destination->width,
            .outputHeight = destination->height,
            .outputFormat = destination->format,
            .requested = requested,
            .toneMapHdr = toneMapHdr,
        };
        if (source->width == destination->width &&
            source->height == destination->height &&
            source->format == AV_PIX_FMT_BGRA &&
            destination->format == AV_PIX_FMT_BGRA) {
            if (!configured_ || !(signature_ == signature) || !directCopy_) {
                ResetBackend();
                signature_ = signature;
                configured_ = true;
                directCopy_ = true;
                fellBack_ = false;
                hdrToneMapped_ = false;
                hdrUnavailable_ = false;
                active_ = requested;
                lastError_.clear();
            }
            av_image_copy2(destination->data, destination->linesize,
                           source->data, source->linesize, AV_PIX_FMT_BGRA,
                           destination->width, destination->height);
            return true;
        }
        if (!configured_ || !(signature_ == signature)) {
            if (!Configure(signature)) {
                return false;
            }
        }

        if (!graph_) {
            return ScaleSws(source, destination);
        }
        if (ScaleGraph(source, destination)) {
            return true;
        }

        // The graph failed on a frame; keep playing with swscale instead.
        const std::string graphError = lastError_;
        const bool wasHdr = hdrToneMapped_;
        ResetBackend();
        lastError_ = graphError;
        signature_ = signature;
        hdrToneMapped_ = false;
        if (wasHdr) {
            hdrUnavailable_ = true;
        } else {
            fellBack_ = true;
        }
        if (!ConfigureSws(signature, SwsAlgorithmFor(requested))) {
            ResetBackend();
            return false;
        }
        configured_ = true;
        return ScaleSws(source, destination);
    }

    ScalingAlgorithm FrameScaler::ActiveAlgorithm() const noexcept
    {
        return active_;
    }

    bool FrameScaler::UsedDirectCopy() const noexcept { return directCopy_; }

    bool FrameScaler::FellBackToBicubic() const noexcept
    {
        return fellBack_;
    }

    bool FrameScaler::ToneMappingHdr() const noexcept
    {
        return hdrToneMapped_;
    }

    bool FrameScaler::HdrToneMapUnavailable() const noexcept
    {
        return hdrUnavailable_;
    }

    const std::string& FrameScaler::LastError() const noexcept
    {
        return lastError_;
    }
} // namespace VideoScaling
