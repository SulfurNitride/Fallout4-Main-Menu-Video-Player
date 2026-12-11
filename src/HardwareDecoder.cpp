#include "PCH.h"

#include "HardwareDecoder.h"

#include "FfmpegSupport.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/hwcontext.h>
}

std::string_view HardwareDecodingName(const HardwareDecoding mode) noexcept
{
    switch (mode) {
    case HardwareDecoding::Auto: return "Auto";
    case HardwareDecoding::Off: return "Off";
    case HardwareDecoding::D3D11VA: return "D3D11VA";
    case HardwareDecoding::D3D12VA: return "D3D12VA";
    case HardwareDecoding::DXVA2: return "DXVA2";
    }
    return "Auto";
}

namespace
{
    struct Api
    {
        HardwareDecoding mode;
        AVHWDeviceType type;
    };

    constexpr Api kApis[]{
        { HardwareDecoding::D3D11VA, AV_HWDEVICE_TYPE_D3D11VA },
        { HardwareDecoding::D3D12VA, AV_HWDEVICE_TYPE_D3D12VA },
        { HardwareDecoding::DXVA2, AV_HWDEVICE_TYPE_DXVA2 },
    };

    // An API whose device could not be created is not tried again this run.
    std::array<std::atomic<bool>, std::size(kApis)> deviceUnavailable{};

    bool RunningUnderWine() noexcept
    {
        const HMODULE ntdll = ::GetModuleHandleW(L"ntdll.dll");
        return ntdll && ::GetProcAddress(ntdll, "wine_get_version");
    }

    // The APIs to try, in order.
    std::vector<const Api*> Candidates(const HardwareDecoding mode)
    {
        const auto api = [](const HardwareDecoding wanted) {
            return &*std::ranges::find(kApis, wanted, &Api::mode);
        };
        switch (mode) {
        case HardwareDecoding::Off:
            return {};
        case HardwareDecoding::Auto:
            // Under Wine/Proton the D3D video APIs reach no decoder: DXVK and
            // vkd3d-proton do not implement video decoding.
            if (RunningUnderWine()) return {};
            return { api(HardwareDecoding::D3D11VA) };
        default:
            return { api(mode) };
        }
    }

    AVPixelFormat HardwareFormat(const AVCodec* codec, const AVHWDeviceType type)
    {
        for (int index = 0;; ++index) {
            const AVCodecHWConfig* config = avcodec_get_hw_config(codec, index);
            if (!config) return AV_PIX_FMT_NONE;
            if (config->device_type == type &&
                (config->methods & AV_CODEC_HW_CONFIG_METHOD_HW_DEVICE_CTX)) {
                return config->pix_fmt;
            }
        }
    }

    // Accept only the hardware format. Refusing the software formats makes a
    // failed hardware setup show up as a decode error, which the player answers
    // by reopening the video in software with the proper thread count.
    AVPixelFormat PickHardwareFormat(AVCodecContext* context, const AVPixelFormat* offered)
    {
        const auto* device = reinterpret_cast<const AVHWDeviceContext*>(context->hw_device_ctx->data);
        const AVPixelFormat wanted = HardwareFormat(context->codec, device->type);
        for (const AVPixelFormat* format = offered; *format != AV_PIX_FMT_NONE; ++format) {
            if (*format == wanted) return wanted;
        }
        return AV_PIX_FMT_NONE;
    }

    const AVCodec* HardwareCodec(const AVCodecParameters* parameters)
    {
        // dav1d is software only; hardware AV1 runs through FFmpeg's own decoder.
        if (parameters->codec_id == AV_CODEC_ID_AV1) return avcodec_find_decoder_by_name("av1");
        return avcodec_find_decoder(parameters->codec_id);
    }

    bool OpenHardware(const AVCodecParameters* parameters, const Api& api,
        HardwareDecoder::Decoder& decoder)
    {
        const std::size_t apiIndex = static_cast<std::size_t>(&api - kApis);
        const char* name = av_hwdevice_get_type_name(api.type);
        const AVCodec* codec = HardwareCodec(parameters);
        if (!codec || HardwareFormat(codec, api.type) == AV_PIX_FMT_NONE) {
            spdlog::info("{} cannot decode {} video", name, avcodec_get_name(parameters->codec_id));
            return false;
        }
        if (deviceUnavailable[apiIndex].load(std::memory_order_relaxed)) return false;

        AVBufferRef* device = nullptr;
        int result = av_hwdevice_ctx_create(&device, api.type, nullptr, nullptr, 0);
        if (result < 0) {
            deviceUnavailable[apiIndex].store(true, std::memory_order_relaxed);
            spdlog::info("{} is unavailable ({}); not trying it again this session", name,
                FfmpegSupport::AvError(result));
            return false;
        }

        AVCodecContext* context = avcodec_alloc_context3(codec);
        if (!context) {
            av_buffer_unref(&device);
            return false;
        }
        result = avcodec_parameters_to_context(context, parameters);
        if (result >= 0) {
            context->hw_device_ctx = device;  // The context takes the reference.
            device = nullptr;
            context->get_format = PickHardwareFormat;
            // The GPU decodes one frame at a time; frame threads would only
            // hold more GPU surfaces.
            context->thread_count = 1;
            context->strict_std_compliance = FF_COMPLIANCE_EXPERIMENTAL;
            result = avcodec_open2(context, codec, nullptr);
        }
        av_buffer_unref(&device);
        if (result < 0) {
            spdlog::info("{} could not open the {} decoder ({})", name, codec->name,
                FfmpegSupport::AvError(result));
            avcodec_free_context(&context);
            return false;
        }
        decoder.context = context;
        decoder.codec = codec;
        decoder.api = name;
        return true;
    }
}

namespace HardwareDecoder
{
    bool OpenSoftware(const AVCodecParameters* parameters, const int softwareThreads,
        Decoder& decoder, std::string& error)
    {
        const AVCodec* codec = FfmpegSupport::FindDecoder(parameters);
        if (!codec) {
            error = std::format("no decoder for the '{}' video codec is available",
                avcodec_get_name(parameters->codec_id));
            return false;
        }
        AVCodecContext* context = avcodec_alloc_context3(codec);
        if (!context) {
            error = "FFmpeg could not allocate a video decoder";
            return false;
        }
        int result = avcodec_parameters_to_context(context, parameters);
        if (result >= 0) {
            context->thread_count = softwareThreads;
            context->strict_std_compliance = FF_COMPLIANCE_EXPERIMENTAL;
            result = avcodec_open2(context, codec, nullptr);
        }
        // Some codecs expose their dimensions only after decoding a packet;
        // the player validates the decoded frames instead of this context.
        if (result < 0) {
            error = std::format("the '{}' decoder could not start ({})", codec->name,
                FfmpegSupport::AvError(result));
            avcodec_free_context(&context);
            return false;
        }
        decoder.context = context;
        decoder.codec = codec;
        decoder.api.clear();
        return true;
    }

    bool Open(const AVCodecParameters* parameters, const HardwareDecoding mode,
        const int softwareThreads, Decoder& decoder, std::string& error)
    {
        for (const Api* api : Candidates(mode)) {
            if (OpenHardware(parameters, *api, decoder)) return true;
        }
        return OpenSoftware(parameters, softwareThreads, decoder, error);
    }

    void Close(Decoder& decoder) noexcept
    {
        avcodec_free_context(&decoder.context);
        decoder.codec = nullptr;
        decoder.api.clear();
    }

    bool Download(const AVFrame* gpu, AVFrame* system, std::string& error)
    {
        av_frame_unref(system);
        int result = av_hwframe_transfer_data(system, gpu, 0);
        if (result >= 0) result = av_frame_copy_props(system, gpu);
        if (result < 0) {
            error = FfmpegSupport::AvError(result);
            av_frame_unref(system);
            return false;
        }
        return true;
    }
}
