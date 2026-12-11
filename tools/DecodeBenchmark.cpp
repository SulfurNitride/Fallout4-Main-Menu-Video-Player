// Measures how fast this build decodes a video, copies GPU frames back (hardware
// decoding only) and scales it to BGRA, each separately, so a slow video can be
// blamed on the right stage.
//
// usage: mmvp_decode_benchmark <video> [frames=300] [threads=4, 0=all] [hw=none]
// hw: none, d3d11va, d3d12va, dxva2, vulkan (whatever this FFmpeg build has).
#include <chrono>
#include <cstdio>
#include <cstdint>
#include <cwchar>
#include <string>
#include <vector>

#include "SmokePath.h"
#include "FrameScaler.h"
#include "VideoScaling.h"

#include <psapi.h>

extern "C"
{
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/hwcontext.h>
#include <libavutil/imgutils.h>
#include <libavutil/pixdesc.h>
}

namespace
{
    AVPixelFormat hardwareFormat = AV_PIX_FMT_NONE;

    AVPixelFormat PickFormat(AVCodecContext*, const AVPixelFormat* offered)
    {
        for (const AVPixelFormat* format = offered; *format != AV_PIX_FMT_NONE; ++format) {
            if (*format == hardwareFormat) return *format;
        }
        std::puts("note: the decoder did not offer the hardware format; using software");
        // The last offered format is the software one.
        const AVPixelFormat* format = offered;
        while (format[1] != AV_PIX_FMT_NONE) ++format;
        return *format;
    }

    std::string Narrow(const wchar_t* text)
    {
        std::string result;
        for (; *text; ++text) result.push_back(static_cast<char>(*text));
        return result;
    }
}

int wmain(int argc, wchar_t** argv)
{
    // Unbuffered, so a crash in a hardware decoder still leaves the output so far.
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    av_log_set_level(AV_LOG_VERBOSE);
    if (argc < 2 || argc > 5) {
        ::fwprintf(stderr,
            L"usage: mmvp_decode_benchmark <video> [frames=300] [threads=4] [hw=none]\n");
        return 2;
    }
    const int frames = argc > 2 ? static_cast<int>(std::wcstol(argv[2], nullptr, 10)) : 300;
    const int threads = argc > 3 ? static_cast<int>(std::wcstol(argv[3], nullptr, 10)) : 4;
    const std::string hwName = argc > 4 ? Narrow(argv[4]) : "none";
    const std::string path = WidePathToUtf8(argv[1]);

    AVFormatContext* format = nullptr;
    if (path.empty() || avformat_open_input(&format, path.c_str(), nullptr, nullptr) < 0 ||
        avformat_find_stream_info(format, nullptr) < 0) {
        std::puts("open failed");
        return 3;
    }
    const int stream = av_find_best_stream(format, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
    if (stream < 0) {
        std::puts("no video stream");
        return 4;
    }
    const AVCodecParameters* parameters = format->streams[stream]->codecpar;

    AVBufferRef* device = nullptr;
    AVHWDeviceType deviceType = AV_HWDEVICE_TYPE_NONE;
    if (hwName != "none") {
        deviceType = av_hwdevice_find_type_by_name(hwName.c_str());
        if (deviceType == AV_HWDEVICE_TYPE_NONE) {
            std::printf("hw=%s is not built into this FFmpeg\n", hwName.c_str());
            return 10;
        }
        const int result = av_hwdevice_ctx_create(&device, deviceType, nullptr, nullptr, 0);
        if (result < 0) {
            char error[128]{};
            av_strerror(result, error, sizeof(error));
            std::printf("hw=%s device creation failed: %s\n", hwName.c_str(), error);
            return 11;
        }
    }

    // Hardware AV1 goes through FFmpeg's native decoder; software AV1 through dav1d.
    // (avcodec_find_decoder lists libdav1d first, so both are named.)
    const AVCodec* codec = parameters->codec_id == AV_CODEC_ID_AV1
        ? avcodec_find_decoder_by_name(device ? "av1" : "libdav1d") : nullptr;
    if (!codec) codec = avcodec_find_decoder(parameters->codec_id);
    AVCodecContext* decoder = codec ? avcodec_alloc_context3(codec) : nullptr;
    if (!decoder) {
        std::puts("no decoder");
        return 5;
    }
    if (device) {
        for (int index = 0;; ++index) {
            const AVCodecHWConfig* config = avcodec_get_hw_config(codec, index);
            if (!config) break;
            if (config->device_type == deviceType &&
                (config->methods & AV_CODEC_HW_CONFIG_METHOD_HW_DEVICE_CTX)) {
                hardwareFormat = config->pix_fmt;
                break;
            }
        }
        if (hardwareFormat == AV_PIX_FMT_NONE) {
            std::printf("the %s decoder has no %s support\n", codec->name, hwName.c_str());
            return 12;
        }
        std::printf("using %s with hardware format %s\n", codec->name,
            av_get_pix_fmt_name(hardwareFormat));
        decoder->hw_device_ctx = av_buffer_ref(device);
        decoder->get_format = PickFormat;
    }
    decoder->thread_count = threads;
    if (avcodec_parameters_to_context(decoder, parameters) < 0 ||
        avcodec_open2(decoder, codec, nullptr) < 0) {
        std::puts("decoder open failed");
        return 6;
    }

    const int width = parameters->width;
    const int height = parameters->height;
    std::vector<std::uint8_t> pixels(
        static_cast<std::size_t>(av_image_get_buffer_size(AV_PIX_FMT_BGRA, width, height, 1)));
    AVFrame output{};
    output.format = AV_PIX_FMT_BGRA;
    output.width = width;
    output.height = height;
    output.colorspace = AVCOL_SPC_RGB;
    output.color_range = AVCOL_RANGE_JPEG;
    av_image_fill_arrays(output.data, output.linesize, pixels.data(), AV_PIX_FMT_BGRA, width,
        height, 1);
    VideoScaling::FrameScaler scaler;

    using Clock = std::chrono::steady_clock;
    Clock::duration decodeTime{};
    Clock::duration transferTime{};
    Clock::duration scaleTime{};
    AVPacket* packet = av_packet_alloc();
    AVFrame* frame = av_frame_alloc();
    AVFrame* software = av_frame_alloc();
    int decoded = 0;
    int onGpu = 0;
    int scaled = 0;
    int decodeErrors = 0;
    bool draining = false;
    const char* frameFormat = "?";
    while (decoded < frames) {
        auto start = Clock::now();
        int result = avcodec_receive_frame(decoder, frame);
        while (result == AVERROR(EAGAIN) && !draining) {
            if (av_read_frame(format, packet) < 0) {
                avcodec_send_packet(decoder, nullptr);
                draining = true;
            } else {
                if (packet->stream_index == stream &&
                    avcodec_send_packet(decoder, packet) < 0) {
                    ++decodeErrors;
                }
                av_packet_unref(packet);
            }
            result = avcodec_receive_frame(decoder, frame);
        }
        decodeTime += Clock::now() - start;
        if (result < 0) {
            if (decoded == 0) {
                char error[128]{};
                av_strerror(result, error, sizeof(error));
                std::printf("no frame decoded: %s\n", error);
            }
            break;
        }
        ++decoded;

        AVFrame* source = frame;
        if (frame->hw_frames_ctx) {
            ++onGpu;
            start = Clock::now();
            if (av_hwframe_transfer_data(software, frame, 0) < 0) {
                std::puts("copying a frame back from the GPU failed");
                break;
            }
            av_frame_copy_props(software, frame);
            transferTime += Clock::now() - start;
            source = software;
        }
        frameFormat = av_get_pix_fmt_name(static_cast<AVPixelFormat>(source->format));

        start = Clock::now();
        output.color_primaries = source->color_primaries;
        output.color_trc = source->color_trc;
        VideoScaling::EnsureColorMetadata(source);
        VideoScaling::EnsureColorMetadata(&output);
        if (scaler.Scale(source, &output, ScalingAlgorithm::Bicubic)) ++scaled;
        scaleTime += Clock::now() - start;
        av_frame_unref(software);
        av_frame_unref(frame);
    }

    const auto fps = [](int count, Clock::duration d) {
        const double seconds = std::chrono::duration<double>(d).count();
        return seconds > 0 ? count / seconds : 0.0;
    };
    PROCESS_MEMORY_COUNTERS memory{};
    memory.cb = sizeof(memory);
    ::K32GetProcessMemoryInfo(::GetCurrentProcess(), &memory, sizeof(memory));
    const AVRational rate = format->streams[stream]->avg_frame_rate;
    std::printf("codec=%s hw=%s %dx%d frame_format=%s threads=%d video_fps=%.3f bits=%zu "
                "peak_memory=%zu MiB\n",
        codec->name, hwName.c_str(), width, height, frameFormat, decoder->thread_count,
        rate.den ? av_q2d(rate) : 0.0, sizeof(void*) * 8,
        static_cast<std::size_t>(memory.PeakWorkingSetSize >> 20));
    std::printf("decoded=%d on_gpu=%d errors=%d decode=%.1f fps transfer=%.1f fps "
                "scale(Bicubic)=%.1f fps combined=%.1f fps\n",
        decoded, onGpu, decodeErrors, fps(decoded, decodeTime), fps(onGpu, transferTime),
        fps(scaled, scaleTime), fps(decoded, decodeTime + transferTime + scaleTime));

    scaler.Reset();
    av_frame_free(&software);
    av_frame_free(&frame);
    av_packet_free(&packet);
    avcodec_free_context(&decoder);
    av_buffer_unref(&device);
    avformat_close_input(&format);
    return decoded > 0 ? 0 : 7;
}
