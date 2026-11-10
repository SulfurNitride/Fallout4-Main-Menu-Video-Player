#include "PCH.h"

#include "AudioDecoder.h"
#include "FfmpegSupport.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libavutil/mathematics.h>
#include <libswresample/swresample.h>
}

namespace
{
    // Reject frames that would need an absurd conversion buffer.
    constexpr int kMaximumOutputSamples{ AudioDecoder::kSampleRate * 10 };
} // namespace

AudioDecoder::AudioDecoder() = default;

AudioDecoder::~AudioDecoder() { Close(); }

void AudioDecoder::Close() noexcept
{
    swr_free(&resampler_);
    av_frame_free(&frame_);
    av_packet_free(&packet_);
    avcodec_free_context(&decoder_);
    avformat_close_input(&format_);
    streamIndex_ = -1;
    draining_ = false;
    resamplerFlushed_ = false;
    codecName_.clear();
}

bool AudioDecoder::IsOpen() const noexcept { return decoder_ != nullptr; }

const std::string& AudioDecoder::CodecName() const noexcept
{
    return codecName_;
}

int AudioDecoder::SourceSampleRate() const noexcept
{
    return decoder_ ? decoder_->sample_rate : 0;
}

int AudioDecoder::SourceChannels() const noexcept
{
    return decoder_ ? decoder_->ch_layout.nb_channels : 0;
}

int AudioDecoder::StreamIndex() const noexcept { return streamIndex_; }

bool AudioDecoder::OpenFirstDecodableStream()
{
    for (unsigned int index = 0; index < format_->nb_streams; ++index) {
        AVStream* stream = format_->streams[index];
        if (!stream || !stream->codecpar ||
            stream->codecpar->codec_type != AVMEDIA_TYPE_AUDIO) {
            continue;
        }

        const AVCodec* codec = avcodec_find_decoder(stream->codecpar->codec_id);
        AVCodecContext* candidate =
            codec ? avcodec_alloc_context3(codec) : nullptr;
        if (!candidate) {
            continue;
        }
        int result = avcodec_parameters_to_context(candidate, stream->codecpar);
        if (result >= 0) {
            result = avcodec_open2(candidate, codec, nullptr);
        }
        if (result >= 0 && candidate->sample_rate > 0 &&
            candidate->ch_layout.nb_channels > 0) {
            streamIndex_ = static_cast<int>(index);
            decoder_ = candidate;
            codecName_ = codec->name;
            return true;
        }
        avcodec_free_context(&candidate);
    }
    return false;
}

bool AudioDecoder::Open(const std::filesystem::path& path, std::string* error)
{
    Close();
    const auto fail = [&](std::string message) {
        if (error) {
            *error = std::move(message);
        }
        Close();
        return false;
    };

    const std::string nativePath = FfmpegSupport::Utf8Path(path);
    int result =
        avformat_open_input(&format_, nativePath.c_str(), nullptr, nullptr);
    if (result < 0) {
        return fail(
            std::format("could not open the file: {}",
                        FfmpegSupport::AvError(result)));
    }

    // MP4 and Matroska list their tracks while opening. Probe packets only
    // when that was not enough, which keeps ordinary files quick to start.
    if (!OpenFirstDecodableStream()) {
        result = avformat_find_stream_info(format_, nullptr);
        if (result < 0 || !OpenFirstDecodableStream()) {
            return fail("the file has no decodable audio stream");
        }
    }

    AVChannelLayout inputLayout{};
    int layoutResult = 0;
    if (av_channel_layout_check(&decoder_->ch_layout) &&
        decoder_->ch_layout.order != AV_CHANNEL_ORDER_UNSPEC) {
        layoutResult = av_channel_layout_copy(&inputLayout, &decoder_->ch_layout);
    } else {
        av_channel_layout_default(&inputLayout, decoder_->ch_layout.nb_channels);
    }
    AVChannelLayout outputLayout = AV_CHANNEL_LAYOUT_STEREO;
    if (layoutResult >= 0) {
        layoutResult = swr_alloc_set_opts2(
            &resampler_, &outputLayout, AV_SAMPLE_FMT_S16, kSampleRate,
            &inputLayout, decoder_->sample_fmt, decoder_->sample_rate, 0,
            nullptr);
    }
    av_channel_layout_uninit(&inputLayout);
    av_channel_layout_uninit(&outputLayout);
    if (layoutResult < 0 || !resampler_ || swr_init(resampler_) < 0) {
        return fail("FFmpeg could not initialize audio resampling");
    }

    packet_ = av_packet_alloc();
    frame_ = av_frame_alloc();
    if (!packet_ || !frame_) {
        return fail("FFmpeg could not allocate audio decoding resources");
    }
    return true;
}

bool AudioDecoder::ConvertDecodedFrame(std::vector<std::uint8_t>& samples,
                                       double& startSeconds)
{
    const auto release = [&] { av_frame_unref(frame_); };

    const std::int64_t delayedSamples =
        swr_get_delay(resampler_, decoder_->sample_rate);
    const int capacity = static_cast<int>(
        av_rescale_rnd(delayedSamples + frame_->nb_samples, kSampleRate,
                       decoder_->sample_rate, AV_ROUND_UP));
    if (capacity <= 0) {
        release();
        return false;
    }
    if (capacity > kMaximumOutputSamples) {
        spdlog::error("Rejected an implausibly large decoded audio frame "
                      "({} samples)",
                      capacity);
        release();
        return false;
    }

    try {
        samples.resize(static_cast<std::size_t>(capacity) * kBytesPerFrame);
    } catch (const std::bad_alloc&) {
        spdlog::error("Could not allocate a decoded main-menu audio buffer");
        samples.clear();
        release();
        return false;
    }

    std::uint8_t* planes[]{ samples.data() };
    const int converted = swr_convert(
        resampler_, planes, capacity,
        const_cast<const std::uint8_t**>(frame_->extended_data),
        frame_->nb_samples);

    startSeconds = -1.0;
    const std::int64_t timestamp = frame_->pts != AV_NOPTS_VALUE
                                       ? frame_->pts
                                       : frame_->best_effort_timestamp;
    if (timestamp != AV_NOPTS_VALUE) {
        const AVStream* stream = format_->streams[streamIndex_];
        const std::int64_t origin =
            stream->start_time == AV_NOPTS_VALUE ? 0 : stream->start_time;
        startSeconds =
            static_cast<double>(timestamp - origin) * av_q2d(stream->time_base);
    }
    release();

    if (converted <= 0) {
        samples.clear();
        return false;
    }
    samples.resize(static_cast<std::size_t>(converted) * kBytesPerFrame);
    return true;
}

bool AudioDecoder::FlushResampler(std::vector<std::uint8_t>& samples)
{
    const std::int64_t delayed = swr_get_delay(resampler_, kSampleRate);
    if (delayed <= 0 || delayed > kMaximumOutputSamples) {
        return false;
    }
    try {
        samples.resize(static_cast<std::size_t>(delayed) * kBytesPerFrame);
    } catch (const std::bad_alloc&) {
        samples.clear();
        return false;
    }
    std::uint8_t* planes[]{ samples.data() };
    const int converted = swr_convert(resampler_, planes,
                                      static_cast<int>(delayed), nullptr, 0);
    if (converted <= 0) {
        samples.clear();
        return false;
    }
    samples.resize(static_cast<std::size_t>(converted) * kBytesPerFrame);
    return true;
}

AudioDecoder::Status AudioDecoder::Read(std::vector<std::uint8_t>& samples,
                                        double& startSeconds)
{
    samples.clear();
    startSeconds = -1.0;
    if (!decoder_ || !format_) {
        return Status::Error;
    }

    for (;;) {
        const int received = avcodec_receive_frame(decoder_, frame_);
        if (received >= 0) {
            if (ConvertDecodedFrame(samples, startSeconds)) {
                return Status::Samples;
            }
            continue;
        }
        if (received == AVERROR_EOF) {
            // The codec is fully drained; hand over the resampler's tail once.
            if (!resamplerFlushed_) {
                resamplerFlushed_ = true;
                if (FlushResampler(samples)) {
                    return Status::Samples;
                }
            }
            return Status::EndOfStream;
        }
        if (received != AVERROR(EAGAIN)) {
            return Status::Error;
        }
        if (draining_) {
            return Status::EndOfStream;
        }

        const int read = av_read_frame(format_, packet_);
        if (read < 0) {
            // End of file (or an unreadable tail): flush delayed frames.
            draining_ = true;
            (void)avcodec_send_packet(decoder_, nullptr);
            continue;
        }
        if (packet_->stream_index != streamIndex_) {
            av_packet_unref(packet_);
            continue;
        }
        // A corrupt packet is skipped; the stream keeps playing.
        (void)avcodec_send_packet(decoder_, packet_);
        av_packet_unref(packet_);
    }
}

bool AudioDecoder::SeekTo(const double seconds)
{
    if (!format_ || !decoder_ || streamIndex_ < 0) {
        return false;
    }
    const AVStream* stream = format_->streams[streamIndex_];
    const std::int64_t origin =
        stream->start_time == AV_NOPTS_VALUE ? 0 : stream->start_time;
    std::int64_t target = origin;
    if (seconds > 0.0) {
        target += av_rescale_q(static_cast<std::int64_t>(seconds * 1000000.0),
                               AV_TIME_BASE_Q, stream->time_base);
    }
    if (av_seek_frame(format_, streamIndex_, target, AVSEEK_FLAG_BACKWARD) < 0) {
        return false;
    }
    avcodec_flush_buffers(decoder_);
    swr_close(resampler_);
    if (swr_init(resampler_) < 0) {
        return false;
    }
    draining_ = false;
    resamplerFlushed_ = false;
    return true;
}

bool AudioDecoder::CanDecode(const std::filesystem::path& path)
{
    AudioDecoder decoder;
    return decoder.Open(path);
}
