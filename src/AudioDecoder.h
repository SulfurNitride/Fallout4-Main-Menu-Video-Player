#pragma once

struct AVCodecContext;
struct AVFormatContext;
struct AVFrame;
struct AVPacket;
struct SwrContext;

// Decodes the first usable audio stream of any FFmpeg-readable file into
// interleaved signed 16-bit stereo at 48 kHz. It is the single place that
// opens audio for probing, embedded video audio and dedicated soundtracks.
class AudioDecoder
{
  public:
    static constexpr int kSampleRate{ 48000 };
    static constexpr int kChannels{ 2 };
    static constexpr std::size_t kBytesPerFrame{ kChannels * sizeof(std::int16_t) };

    enum class Status
    {
        Samples,     // `samples` holds a new chunk.
        EndOfStream, // Everything, including delayed codec/resampler output, was read.
        Error,       // The stream cannot be decoded any further.
    };

    AudioDecoder();
    ~AudioDecoder();
    AudioDecoder(const AudioDecoder&) = delete;
    AudioDecoder& operator=(const AudioDecoder&) = delete;

    // Opens `path`. On failure `error` (when provided) explains why.
    [[nodiscard]] bool Open(const std::filesystem::path& path,
                            std::string* error = nullptr);
    void Close() noexcept;
    [[nodiscard]] bool IsOpen() const noexcept;

    // Decodes the next chunk. `startSeconds` is the zero-based timestamp of its
    // first sample, or a negative value when the container did not provide one.
    [[nodiscard]] Status Read(std::vector<std::uint8_t>& samples,
                              double& startSeconds);

    // Repositions to `seconds` from the start (0 rewinds for looping). The next
    // chunk may begin slightly earlier than requested.
    [[nodiscard]] bool SeekTo(double seconds);

    // True when `path` has an audio stream that can actually be decoded.
    [[nodiscard]] static bool CanDecode(const std::filesystem::path& path);

    [[nodiscard]] const std::string& CodecName() const noexcept;
    [[nodiscard]] int SourceSampleRate() const noexcept;
    [[nodiscard]] int SourceChannels() const noexcept;
    [[nodiscard]] int StreamIndex() const noexcept;

    [[nodiscard]] static constexpr double SecondsForBytes(
        const std::size_t bytes) noexcept
    {
        return static_cast<double>(bytes / kBytesPerFrame) / kSampleRate;
    }

  private:
    [[nodiscard]] bool OpenFirstDecodableStream();
    [[nodiscard]] bool ConvertDecodedFrame(std::vector<std::uint8_t>& samples,
                                           double& startSeconds);
    [[nodiscard]] bool FlushResampler(std::vector<std::uint8_t>& samples);

    AVFormatContext* format_{ nullptr };
    AVCodecContext* decoder_{ nullptr };
    AVPacket* packet_{ nullptr };
    AVFrame* frame_{ nullptr };
    SwrContext* resampler_{ nullptr };
    int streamIndex_{ -1 };
    bool draining_{ false };
    bool resamplerFlushed_{ false };
    std::string codecName_;
};
