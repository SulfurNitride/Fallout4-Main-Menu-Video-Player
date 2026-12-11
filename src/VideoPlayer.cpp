#include "PCH.h"

#include "AudioDecoder.h"
#include "AudioOutput.h"
#include "Config.h"
#include "FfmpegSupport.h"
#include "FrameScaler.h"
#include "HardwareDecoder.h"
#include "MainMenuMedia.h"
#include "PlaybackGate.h"
#include "VideoPlayer.h"
#include "VideoScaling.h"

#include <deque>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/imgutils.h>
#include <libavutil/pixdesc.h>
}

namespace
{
    using Clock = std::chrono::steady_clock;
    using FfmpegSupport::AvError;
    using FfmpegSupport::FindVideoStream;
    using FfmpegSupport::Utf8Path;

    // How long the first video frame waits for its embedded audio to begin so
    // the two start together. Silent files resolve this almost immediately.
    constexpr auto kAudioStartTimeout = std::chrono::milliseconds(600);
    // A frame later than this many frame durations is dropped without being
    // scaled, which lets a slow decode catch up with the audio clock.
    constexpr int kMaximumConsecutiveDroppedFrames{ 6 };
    constexpr int kMaximumConsecutiveScaleFailures{ 30 };
    // Audio queued beyond this when a loop restarts is cut rather than played
    // out, so a soundtrack longer than its video cannot drift.
    constexpr double kLoopFlushThresholdSeconds{ 0.040 };

    [[nodiscard]] Clock::duration ToClockDuration(const double seconds) noexcept
    {
        return std::chrono::duration_cast<Clock::duration>(
            std::chrono::duration<double>(seconds));
    }
} // namespace

struct VideoPlayer::PlaybackTimeline
{
    enum AudioState : int { kNone = 0, kPending = 1, kPlaying = 2 };

    // Incremented by the video thread every time it rewinds to loop.
    std::atomic<std::uint64_t> loopGeneration{ 0 };
    // Presentation time of the frame most recently shown.
    std::atomic<double> positionSeconds{ 0.0 };
    std::atomic<int> audioState{ kNone };
    // steady_clock tick at which embedded audio first became audible.
    std::atomic<std::int64_t> audioStartTicks{ 0 };
};

VideoPlayer& VideoPlayer::GetSingleton()
{
    static VideoPlayer instance;
    return instance;
}

VideoPlayer::VideoPlayer()
    : audioRandom_(std::random_device{}()),
      worker_([this](std::stop_token stopToken) { Worker(stopToken); }),
      overrideAudioWorker_(
          [this](std::stop_token stopToken) { OverrideAudioWorker(stopToken); })
{
    volume_.store(Config::MainMenuVolume(), std::memory_order_release);
    // A populated MainMenuAudio folder opts into the dedicated soundtrack.
    // If it is empty, selection safely falls back to the video's audio.
    originalAudioPreferred_.store(false, std::memory_order_release);
    originalAudioAudible_.store(false, std::memory_order_release);
}

VideoPlayer::~VideoPlayer()
{
    worker_.request_stop();
    overrideAudioWorker_.request_stop();
    wakeCondition_.notify_all();
    overrideAudioCondition_.notify_all();
    worker_.join();
    overrideAudioWorker_.join();
}

void VideoPlayer::Start(const std::uint32_t width,
                        const std::uint32_t height,
                        const VideoLayout::OutputRect contentRect,
                        std::filesystem::path selectedVideo)
{
    {
        std::scoped_lock lock(wakeMutex_);
        const std::uint64_t nextSession =
            session_.fetch_add(1, std::memory_order_acq_rel) + 1;
        selectedVideo_ = VideoRequest{ std::move(selectedVideo), width, height,
                                       contentRect, nextSession };
        {
            std::scoped_lock failureLock(failureMutex_);
            failure_.reset();
        }
        videoActive_.store(true, std::memory_order_release);
        state_.store(State::Starting, std::memory_order_release);
    }
    wakeCondition_.notify_all();
}

void VideoPlayer::Stop()
{
    {
        std::scoped_lock lock(wakeMutex_);
        selectedVideo_.reset();
        {
            std::scoped_lock failureLock(failureMutex_);
            failure_.reset();
        }
        videoActive_.store(false, std::memory_order_release);
        session_.fetch_add(1, std::memory_order_release);
        state_.store(State::Idle, std::memory_order_release);
    }
    wakeCondition_.notify_all();
}

void VideoPlayer::SetFailure(const std::uint64_t session,
                             const std::filesystem::path& path,
                             std::string reason)
{
    // A failure belongs to the session that produced it; ignore late reports
    // from a video that has already been replaced.
    if (session_.load(std::memory_order_acquire) != session) {
        return;
    }
    std::scoped_lock lock(failureMutex_);
    if (!failure_) {
        failure_ = Failure{ path, std::move(reason) };
    }
}

std::optional<VideoPlayer::Failure> VideoPlayer::GetFailure() const
{
    std::scoped_lock lock(failureMutex_);
    return failure_;
}

void VideoPlayer::StartOverrideAudio(const std::filesystem::path& path)
{
    {
        std::scoped_lock lock(overrideAudioMutex_);
        overrideAudioPath_ = path;
        overrideAudioActive_.store(true, std::memory_order_release);
        overrideAudioSession_.fetch_add(1, std::memory_order_release);
    }
    overrideAudioCondition_.notify_all();
}

void VideoPlayer::StopOverrideAudio()
{
    {
        std::scoped_lock lock(overrideAudioMutex_);
        overrideAudioPath_.reset();
        overrideAudioActive_.store(false, std::memory_order_release);
        overrideAudioSession_.fetch_add(1, std::memory_order_release);
    }
    overrideAudioCondition_.notify_all();
}

std::optional<std::filesystem::path> VideoPlayer::ChooseRandomDecodable(
    std::vector<std::filesystem::path> sources)
{
    {
        std::scoped_lock lock(audioSelectionMutex_);
        std::ranges::shuffle(sources, audioRandom_);
        // Never repeat the previous soundtrack back to back.
        if (sources.size() > 1 && sources.front() == previousAudio_) {
            std::swap(sources.front(), sources[1]);
        }
    }
    for (const auto& source : sources) {
        if (!HasDecodableAudioTrack(source)) {
            spdlog::warn("Ignoring audio source with no usable audio track: {}",
                         Utf8Path(source));
            continue;
        }
        std::scoped_lock lock(audioSelectionMutex_);
        previousAudio_ = source;
        return source;
    }
    return std::nullopt;
}

std::optional<std::filesystem::path> VideoPlayer::PickDedicatedAudio()
{
    const auto directory = Config::MainMenuAudioDirectory();
    auto sources = MainMenuMedia::ScanAudioSources(
        directory, Config::RecursiveMediaScan());
    if (sources.empty()) {
        spdlog::warn(
            "No supported dedicated main-menu audio sources were found "
            "in {}",
            Utf8Path(directory));
        return std::nullopt;
    }

    if (auto selected = ChooseRandomDecodable(std::move(sources))) {
        spdlog::info("Selected dedicated main-menu audio: {}",
                     Utf8Path(*selected));
        return selected;
    }
    spdlog::warn(
        "No decodable dedicated main-menu audio sources were found in {}",
        Utf8Path(directory));
    return std::nullopt;
}

std::optional<std::filesystem::path>
VideoPlayer::PickDedicatedAudioForVideo(const std::filesystem::path& video,
                                        const bool allowRandomFallback)
{
    const auto directory = Config::MainMenuAudioDirectory();
    auto sources = MainMenuMedia::ScanAudioSources(
        directory, Config::RecursiveMediaScan());
    if (sources.empty()) {
        if (allowRandomFallback) {
            spdlog::warn(
                "No supported dedicated main-menu audio sources were found "
                "in {}",
                Utf8Path(directory));
        }
        return std::nullopt;
    }

    const std::wstring videoStem = video.stem().wstring();
    for (const auto& source : sources) {
        if (!MainMenuMedia::EqualsInsensitive(videoStem,
                                              source.stem().wstring())) {
            continue;
        }
        if (!HasDecodableAudioTrack(source)) {
            spdlog::warn("Ignoring same-name audio source with no usable audio "
                         "track: {}",
                         Utf8Path(source));
            continue;
        }
        {
            std::scoped_lock lock(audioSelectionMutex_);
            previousAudio_ = source;
        }
        spdlog::info("Selected same-name main-menu audio for {}: {}",
                     Utf8Path(video.filename()), Utf8Path(source));
        return source;
    }

    if (!allowRandomFallback) {
        return std::nullopt;
    }
    if (auto selected = ChooseRandomDecodable(std::move(sources))) {
        spdlog::info("Selected random main-menu audio for silent video {}: {}",
                     Utf8Path(video.filename()), Utf8Path(*selected));
        return selected;
    }
    spdlog::warn("No decodable dedicated soundtrack was available for {}",
                 Utf8Path(video.filename()));
    return std::nullopt;
}

bool VideoPlayer::HasDecodableAudioTrack(
    const std::filesystem::path& path) const
{
    struct ProbeResult
    {
        std::filesystem::file_time_type modified;
        std::uintmax_t size{ 0 };
        bool decodable{ false };
    };
    static std::mutex cacheMutex;
    static std::unordered_map<std::string, ProbeResult> cache;

    const std::string nativePath = Utf8Path(path);
    std::error_code fileError;
    const auto modified = std::filesystem::last_write_time(path, fileError);
    const bool hasModifiedTime = !fileError;
    fileError.clear();
    const auto size = std::filesystem::file_size(path, fileError);
    const bool metadataValid = hasModifiedTime && !fileError;
    if (metadataValid) {
        std::scoped_lock lock(cacheMutex);
        const auto found = cache.find(nativePath);
        if (found != cache.end() && found->second.modified == modified &&
            found->second.size == size) {
            return found->second.decodable;
        }
    }

    const bool decodable = AudioDecoder::CanDecode(path);
    if (metadataValid) {
        std::scoped_lock lock(cacheMutex);
        cache[nativePath] = { modified, size, decodable };
    }
    return decodable;
}

void VideoPlayer::SetOriginalAudioPreferred(const bool enabled) noexcept
{
    originalAudioPreferred_.store(enabled, std::memory_order_release);
}

bool VideoPlayer::OriginalAudioPreferred() const noexcept
{
    return originalAudioPreferred_.load(std::memory_order_acquire);
}

void VideoPlayer::SetOriginalAudioAudible(const bool enabled) noexcept
{
    originalAudioAudible_.store(enabled, std::memory_order_release);
}

bool VideoPlayer::OriginalAudioAudible() const noexcept
{
    return originalAudioAudible_.load(std::memory_order_acquire);
}

void VideoPlayer::AdjustVolume(const float delta)
{
    float current = volume_.load(std::memory_order_acquire);
    while (!volume_.compare_exchange_weak(
        current, std::clamp(current + delta, 0.0F, 2.0F),
        std::memory_order_acq_rel)) {
    }
    spdlog::info("Main-menu audio volume set to {:.0f}% (gain {:.2f})",
                 Volume() * 100.0F, Gain());
}

float VideoPlayer::Volume() const noexcept
{
    return volume_.load(std::memory_order_acquire);
}

float VideoPlayer::Gain() const noexcept
{
    return GainForVolume(Volume());
}

void VideoPlayer::ReleaseAudioEngine()
{
    AudioOutput::ReleaseSharedEngine();
}

std::shared_ptr<const VideoFrame> VideoPlayer::GetLatestFrame() const
{
    auto frame = latestFrame_.load(std::memory_order_acquire);
    if (!frame || frame->session != session_.load(std::memory_order_acquire)) return nullptr;

    pickup_.requests.fetch_add(1, std::memory_order_relaxed);
    if (pickup_.lastSerial.exchange(frame->serial, std::memory_order_relaxed) != frame->serial) {
        pickup_.newFrames.fetch_add(1, std::memory_order_relaxed);
        const std::int64_t now = Clock::now().time_since_epoch().count();
        const std::int64_t previous =
            pickup_.lastNewFrameTicks.exchange(now, std::memory_order_relaxed);
        if (previous != 0) {
            const std::int64_t gap = now - previous;
            std::int64_t longest = pickup_.longestGapTicks.load(std::memory_order_relaxed);
            while (gap > longest &&
                   !pickup_.longestGapTicks.compare_exchange_weak(
                       longest, gap, std::memory_order_relaxed)) {
            }
        }
    }
    return frame;
}

VideoPlayer::State VideoPlayer::GetState() const noexcept
{
    return state_.load(std::memory_order_acquire);
}

void VideoPlayer::Worker(std::stop_token stopToken)
{
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    std::uint64_t handledSession = 0;

    while (!stopToken.stop_requested()) {
        VideoRequest selected;
        bool videoActive = false;
        {
            std::unique_lock lock(wakeMutex_);
            wakeCondition_.wait(lock, stopToken, [&] {
                return session_.load(std::memory_order_acquire) !=
                       handledSession;
            });
            if (stopToken.stop_requested()) {
                return;
            }
            handledSession = session_.load(std::memory_order_acquire);
            videoActive = videoActive_.load(std::memory_order_acquire);
            if (selectedVideo_) {
                selected = std::move(*selectedVideo_);
            }
            selectedVideo_.reset();
        }
        latestFrame_.store({}, std::memory_order_release);
        if (!videoActive || selected.path.empty() ||
            selected.session != handledSession) {
            continue;
        }
        spdlog::info("Main-menu session {} selected video: {}", handledSession,
                     Utf8Path(selected.path));
        (void)DecodeSession(selected, selected.session, stopToken);
        {
            std::scoped_lock lock(wakeMutex_);
            if (SessionActive(selected.session)) {
                // DecodeSession normally records why it gave up. Make sure a
                // reason always exists for the failure that is reported.
                SetFailure(selected.session, selected.path,
                           "playback stopped unexpectedly");
                state_.store(State::Failed, std::memory_order_release);
            }
        }
        latestFrame_.store({}, std::memory_order_release);
        for (auto& frame : framePool_) {
            frame.reset();
        }
    }
}

bool VideoPlayer::SessionActive(const std::uint64_t session) const
{
    return videoActive_.load(std::memory_order_acquire) &&
           session_.load(std::memory_order_acquire) == session;
}

bool VideoPlayer::OverrideAudioSessionActive(const std::uint64_t session) const
{
    return overrideAudioActive_.load(std::memory_order_acquire) &&
           overrideAudioSession_.load(std::memory_order_acquire) == session;
}

void VideoPlayer::OverrideAudioWorker(std::stop_token stopToken)
{
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_NORMAL);
    std::uint64_t handledSession = 0;

    while (!stopToken.stop_requested()) {
        std::optional<std::filesystem::path> path;
        {
            std::unique_lock lock(overrideAudioMutex_);
            overrideAudioCondition_.wait(lock, stopToken, [&] {
                return overrideAudioSession_.load(std::memory_order_acquire) !=
                       handledSession;
            });
            if (stopToken.stop_requested()) return;
            handledSession = overrideAudioSession_.load(std::memory_order_acquire);
            if (overrideAudioActive_.load(std::memory_order_acquire))
                path = overrideAudioPath_;
        }
        if (!path) {
            continue;
        }

        spdlog::info("Starting main-menu override audio: {}", Utf8Path(*path));
        const bool started = OverrideAudioSession(*path, handledSession, stopToken);
        if (!started) {
            std::scoped_lock lock(overrideAudioMutex_);
            if (OverrideAudioSessionActive(handledSession)) {
                overrideAudioActive_.store(false, std::memory_order_release);
                SetOriginalAudioPreferred(true);
                SetOriginalAudioAudible(true);
                spdlog::warn("Override audio failed; restored the selected video's "
                             "audio");
            }
        }
    }
}

bool VideoPlayer::OverrideAudioSession(const std::filesystem::path& path,
                                       const std::uint64_t session,
                                       std::stop_token stopToken)
{
    const auto sessionAlive = [&] {
        return !stopToken.stop_requested() && OverrideAudioSessionActive(session);
    };

    AudioDecoder decoder;
    std::string error;
    if (!decoder.Open(path, &error)) {
        spdlog::error("Audio decoder could not use {}: {}", Utf8Path(path),
                      error);
        return false;
    }
    AudioOutput output;
    if (!output.Initialize(AudioDecoder::kSampleRate, AudioDecoder::kChannels)) {
        return false;
    }
    output.SetVolume(Gain());
    spdlog::info("Playing audio stream {} with {} decoder: {} Hz, {} channels",
                 decoder.StreamIndex(), decoder.CodecName(),
                 decoder.SourceSampleRate(), decoder.SourceChannels());

    bool playbackFailed = false;
    std::size_t producedSinceRewind = 0;
    std::vector<std::uint8_t> samples;
    while (sessionAlive() && !playbackFailed) {
        if (!PlaybackGate::MayAdvance()) {
            output.Pause();
            while (sessionAlive() && !PlaybackGate::MayAdvance()) {
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
            output.Resume();
            continue;
        }
        output.SetVolume(Gain());

        double startSeconds = -1.0;
        switch (decoder.Read(samples, startSeconds)) {
        case AudioDecoder::Status::Samples: {
            producedSinceRewind += samples.size();
            const auto result = output.Submit(std::move(samples), [&] {
                return !sessionAlive();
            });
            samples.clear();
            if (result == AudioOutput::SubmitResult::Failed) {
                spdlog::warn("XAudio2 rejected an audio buffer");
                playbackFailed = true;
            }
            break;
        }
        case AudioDecoder::Status::EndOfStream:
            // A soundtrack that decodes to nothing must not rewind forever.
            if (producedSinceRewind == 0 || !decoder.SeekTo(0.0)) {
                spdlog::warn("Audio reached EOF and could not loop");
                playbackFailed = true;
            }
            producedSinceRewind = 0;
            break;
        case AudioDecoder::Status::Error:
            spdlog::warn("Audio decoding failed");
            playbackFailed = true;
            break;
        }
    }

    spdlog::info("Stopped override audio for main-menu session {}", session);
    output.FadeOutAndReset();
    return !playbackFailed;
}

void VideoPlayer::EmbeddedAudioWorker(
    const std::filesystem::path& path,
    const std::uint64_t session,
    const std::shared_ptr<PlaybackTimeline>& timeline,
    std::stop_token stopToken)
{
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_NORMAL);

    const auto sessionAlive = [&] {
        return !stopToken.stop_requested() && SessionActive(session);
    };
    const auto setState = [&](const int state) {
        timeline->audioState.store(state, std::memory_order_release);
    };

    AudioDecoder decoder;
    AudioOutput output;
    bool decoderOpen = false;
    bool outputRunning = false;
    bool unavailable = false;
    bool atEndOfStream = false;
    bool needsReposition = false;
    double skipUntilSeconds = -1.0;
    std::uint64_t handledLoop =
        timeline->loopGeneration.load(std::memory_order_acquire);
    std::vector<std::uint8_t> samples;

    const auto giveUp = [&] {
        unavailable = true;
        if (outputRunning) {
            output.Reset();
            outputRunning = false;
        }
        setState(PlaybackTimeline::kNone);
    };

    while (sessionAlive()) {
        // The video's own audio only runs while it can be heard. Switching to
        // a dedicated soundtrack releases the decoder and output entirely, and
        // switching back resumes at the current position of the video.
        if (unavailable || !OriginalAudioAudible()) {
            if (outputRunning) {
                output.FadeOutAndReset();
                outputRunning = false;
                needsReposition = true;
            }
            if (timeline->audioState.load(std::memory_order_acquire) ==
                PlaybackTimeline::kPending) {
                setState(PlaybackTimeline::kNone);
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(15));
            continue;
        }

        if (!decoderOpen) {
            std::string error;
            if (!decoder.Open(path, &error)) {
                spdlog::info(
                    "Selected main-menu media has no decodable audio stream "
                    "({})",
                    error);
                giveUp();
                continue;
            }
            decoderOpen = true;
            spdlog::info(
                "Playing audio stream {} with {} decoder: {} Hz, {} channels",
                decoder.StreamIndex(), decoder.CodecName(),
                decoder.SourceSampleRate(), decoder.SourceChannels());
        }

        if (!outputRunning) {
            if (!output.Initialize(AudioDecoder::kSampleRate,
                                   AudioDecoder::kChannels)) {
                giveUp();
                continue;
            }
            outputRunning = true;
            atEndOfStream = false;
            if (needsReposition) {
                const double target = std::max(
                    0.0, timeline->positionSeconds.load(
                             std::memory_order_acquire));
                if (!decoder.SeekTo(target)) {
                    giveUp();
                    continue;
                }
                skipUntilSeconds = target;
                needsReposition = false;
            }
        }

        if (!PlaybackGate::MayAdvance()) {
            output.Pause();
            while (sessionAlive() && !PlaybackGate::MayAdvance()) {
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
            output.Resume();
            continue;
        }
        output.SetVolume(Gain());

        // The video rewound to loop: follow it. Audio that is nearly finished
        // plays out; anything longer is cut so the two never drift apart.
        const auto generation =
            timeline->loopGeneration.load(std::memory_order_acquire);
        if (generation != handledLoop) {
            handledLoop = generation;
            if (output.QueuedSeconds() > kLoopFlushThresholdSeconds) {
                output.Flush();
            }
            if (!decoder.SeekTo(0.0)) {
                spdlog::warn("Audio could not rewind to follow the video loop");
                giveUp();
                continue;
            }
            atEndOfStream = false;
            skipUntilSeconds = -1.0;
        }

        if (atEndOfStream) {
            // Shorter than the video: wait silently for the next loop.
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
            continue;
        }

        double startSeconds = -1.0;
        const auto status = decoder.Read(samples, startSeconds);
        if (status == AudioDecoder::Status::Error) {
            spdlog::warn("Audio decoding failed");
            giveUp();
            continue;
        }
        if (status == AudioDecoder::Status::EndOfStream) {
            atEndOfStream = true;
            continue;
        }

        if (skipUntilSeconds >= 0.0 && startSeconds >= 0.0) {
            // After a seek the decoder starts at the previous keyframe; drop
            // audio that the video has already moved past.
            const double endSeconds =
                startSeconds + AudioDecoder::SecondsForBytes(samples.size());
            if (endSeconds <= skipUntilSeconds) {
                continue;
            }
        }
        skipUntilSeconds = -1.0;

        const auto result = output.Submit(std::move(samples), [&] {
            return !sessionAlive() || !OriginalAudioAudible() ||
                   timeline->loopGeneration.load(std::memory_order_acquire) !=
                       handledLoop;
        });
        samples.clear();
        if (result == AudioOutput::SubmitResult::Failed) {
            spdlog::warn("XAudio2 rejected an audio buffer");
            giveUp();
            continue;
        }
        if (result == AudioOutput::SubmitResult::Queued &&
            timeline->audioState.load(std::memory_order_acquire) ==
                PlaybackTimeline::kPending) {
            timeline->audioStartTicks.store(
                Clock::now().time_since_epoch().count(),
                std::memory_order_release);
            setState(PlaybackTimeline::kPlaying);
        }
    }

    spdlog::info("Stopped audio for main-menu session {}", session);
    if (outputRunning) {
        output.FadeOutAndReset();
    }
}

bool VideoPlayer::DecodeSession(const VideoRequest& request,
                                const std::uint64_t session,
                                std::stop_token stopToken)
{
    const auto& path = request.path;
    const std::string nativePath = Utf8Path(path);
    AVFormatContext* format = nullptr;
    AVCodecContext* decoder = nullptr;
    AVPacket* packet = nullptr;
    AVFrame* decoded = nullptr;
    VideoScaling::FrameScaler converter;
    const auto timeline = std::make_shared<PlaybackTimeline>();
    std::jthread audioWorker;

    // Decode-ahead: a producer thread decodes into this queue so that slow
    // stretches of video (and the rewind at a loop) are absorbed instead of
    // making frames late. A null entry marks the end of a pass.
    struct DecodedQueue
    {
        std::mutex mutex;
        std::deque<AVFrame*> frames;
        std::size_t capacity{ 1 };
        bool finished{ false };  // The producer stopped; `error` says why, if it failed.
        std::string error;
        std::atomic<std::uint32_t> decodedCount{ 0 };
    } queue;
    std::jthread producer;

    const auto cleanUp = [&] {
        if (producer.joinable()) {
            producer.request_stop();
            producer.join();
        }
        for (AVFrame* queued : queue.frames) av_frame_free(&queued);
        queue.frames.clear();
        converter.Reset();
        av_frame_free(&decoded);
        av_packet_free(&packet);
        avcodec_free_context(&decoder);
        avformat_close_input(&format);
    };
    // Records why the video cannot be played so the menu can tell the user and
    // skip to another one. The reason is also written to the log file.
    const auto fail = [&](std::string reason) {
        spdlog::error("Unsupported or unplayable video {}: {}", nativePath,
                      reason);
        SetFailure(session, path, std::move(reason));
        cleanUp();
        return false;
    };
    const auto sessionAlive = [&] {
        return !stopToken.stop_requested() && SessionActive(session);
    };

    int result =
        avformat_open_input(&format, nativePath.c_str(), nullptr, nullptr);
    if (result < 0) {
        return fail(std::format("the file could not be opened ({})",
                                AvError(result)));
    }

    // MP4 and Matroska expose their track list during avformat_open_input, so
    // avoid an unnecessary packet-probing pass before opening the decoder.
    int videoStream = FindVideoStream(format);
    if (videoStream < 0 || format->streams[videoStream]->codecpar->codec_id == AV_CODEC_ID_NONE) {
        (void)avformat_find_stream_info(format, nullptr);
        videoStream = FindVideoStream(format);
    }
    if (videoStream < 0) {
        return fail("the file contains no video stream");
    }
    const AVCodecParameters* parameters = format->streams[videoStream]->codecpar;
    const int softwareThreads = static_cast<int>(Config::DecoderThreads());
    HardwareDecoder::Decoder video;
    std::string openError;
    if (!HardwareDecoder::Open(parameters, Config::VideoHardwareDecoding(), softwareThreads,
            video, openError)) {
        return fail(std::move(openError));
    }
    decoder = video.context;
    if (video.api.empty()) {
        spdlog::info("Opened {} software decoder for video stream {} ({} threads)",
            video.codec->name, videoStream,
            softwareThreads ? std::to_string(softwareThreads) : "automatic");
    } else {
        spdlog::info("Opened {} decoder for video stream {} with {} hardware decoding",
            video.codec->name, videoStream, video.api);
    }

    packet = av_packet_alloc();
    decoded = av_frame_alloc();
    if (!packet || !decoded) {
        return fail("FFmpeg could not allocate decoding resources");
    }

    AVStream* stream = format->streams[videoStream];
    const AVRational guessedRate = av_guess_frame_rate(format, stream, nullptr);
    const double framesPerSecond =
        guessedRate.num > 0 && guessedRate.den > 0 ? av_q2d(guessedRate) : 30.0;
    spdlog::info("Opened {} decoder: {}x{}, {:.3f} FPS", video.codec->name,
                 decoder->width, decoder->height, framesPerSecond);

    const std::uint32_t outputWidth = request.outputWidth;
    const std::uint32_t outputHeight = request.outputHeight;
    const VideoLayout::OutputRect contentRect = request.contentRect;
    if (outputWidth == 0 || outputHeight == 0 || outputWidth > 16384 ||
        outputHeight > 16384 ||
        static_cast<std::uint64_t>(outputWidth) * outputHeight > 67108864 ||
        contentRect.width == 0 ||
        contentRect.height == 0 ||
        static_cast<std::uint64_t>(contentRect.x) + contentRect.width >
            outputWidth ||
        static_cast<std::uint64_t>(contentRect.y) + contentRect.height >
            outputHeight) {
        return fail("the native main-menu output dimensions are unavailable");
    }

    // The video's own audio is decoded by a second thread that follows this
    // thread's clock. It only does any work while that audio is audible.
    timeline->audioState.store(OriginalAudioAudible()
                                   ? PlaybackTimeline::kPending
                                   : PlaybackTimeline::kNone,
                               std::memory_order_release);
    audioWorker = std::jthread(
        [this, path, session, timeline](std::stop_token audioStopToken) {
            EmbeddedAudioWorker(path, session, timeline, audioStopToken);
        });

    std::int64_t firstTimestamp = AV_NOPTS_VALUE;
    std::uint64_t fallbackFrame = 0;
    auto playbackStart = Clock::now();
    bool needAnchor = true;
    bool firstAnchor = true;
    bool loggedScalingInfo = false;
    bool loggedScalingFallback = false;
    bool loggedDroppedFrames = false;

    // Playback report, logged every kReportInterval while the video plays and
    // once more when it stops. "Game" figures count the frames the game took.
    constexpr auto kReportInterval = std::chrono::seconds(10);
    struct ReportWindow
    {
        Clock::time_point start{ Clock::now() };
        std::uint32_t decoded{ 0 };
        std::uint32_t shown{ 0 };
        std::uint32_t dropped{ 0 };
        Clock::duration convertTotal{};
        Clock::duration convertLongest{};
        Clock::duration lateLongest{};
        std::size_t lowestBuffered{ std::numeric_limits<std::size_t>::max() };
    };
    ReportWindow window;
    std::uint64_t totalShown = 0;
    std::uint64_t totalDropped = 0;
    std::uint64_t totalGameFrames = 0;
    double totalSeconds = 0.0;
    const auto resetPickup = [&] {
        pickup_.requests.store(0, std::memory_order_relaxed);
        pickup_.newFrames.store(0, std::memory_order_relaxed);
        pickup_.longestGapTicks.store(0, std::memory_order_relaxed);
        pickup_.lastNewFrameTicks.store(0, std::memory_order_relaxed);
    };
    resetPickup();
    const auto milliseconds = [](const Clock::duration value) {
        return std::chrono::duration<double, std::milli>(value).count();
    };
    const auto report = [&](const bool final) {
        const double seconds =
            std::chrono::duration<double>(Clock::now() - window.start).count();
        const std::uint32_t requests = pickup_.requests.exchange(0, std::memory_order_relaxed);
        const std::uint32_t gameFrames = pickup_.newFrames.exchange(0, std::memory_order_relaxed);
        const auto longestGap =
            Clock::duration(pickup_.longestGapTicks.exchange(0, std::memory_order_relaxed));
        const std::uint32_t decodedFrames = queue.decodedCount.exchange(0, std::memory_order_relaxed);
        std::size_t capacity = 0;
        {
            std::scoped_lock lock(queue.mutex);
            capacity = queue.capacity;
        }
        if (seconds >= 1.0 && (decodedFrames > 0 || window.shown > 0)) {
            totalShown += window.shown;
            totalDropped += window.dropped;
            totalGameFrames += gameFrames;
            totalSeconds += seconds;
            spdlog::info(
                "Playback over the last {:.1f} s: video {:.1f} FPS, decoded {:.1f} FPS, "
                "converted {:.1f} FPS ({} late frames dropped), conversion {:.1f} ms average / "
                "{:.1f} ms slowest, latest frame {:.1f} ms behind its time, decode-ahead buffer "
                "at least {}/{} frames; game took {:.1f} new frames/s ({:.1f} requests/s), "
                "longest wait for a new frame {:.1f} ms",
                seconds, framesPerSecond, decodedFrames / seconds, window.shown / seconds,
                window.dropped,
                window.shown ? milliseconds(window.convertTotal) / window.shown : 0.0,
                milliseconds(window.convertLongest), milliseconds(window.lateLongest),
                window.lowestBuffered == std::numeric_limits<std::size_t>::max()
                    ? 0 : window.lowestBuffered,
                capacity, gameFrames / seconds, requests / seconds, milliseconds(longestGap));
        }
        if (final && totalSeconds > 0.0) {
            spdlog::info(
                "Playback summary over {:.1f} s: video {:.1f} FPS, converted {:.1f} FPS on "
                "average, {} late frames dropped ({:.1f}%), game took {:.1f} new frames/s",
                totalSeconds, framesPerSecond, totalShown / totalSeconds, totalDropped,
                100.0 * static_cast<double>(totalDropped) /
                    static_cast<double>(std::max<std::uint64_t>(1, totalShown + totalDropped)),
                totalGameFrames / totalSeconds);
        }
        window = ReportWindow{};
    };
    const auto maybeReport = [&] {
        if (Clock::now() - window.start >= kReportInterval) report(false);
    };
    bool presentedThisLoop = false;
    int consecutiveDrops = 0;
    int consecutiveScaleFailures = 0;
    double lastFrameEndSeconds = 0.0;
    std::string endReason;

    const auto waitWhilePaused = [&] {
        if (PlaybackGate::MayAdvance()) {
            return true;
        }
        const auto pauseStart = Clock::now();
        report(false);  // Paused time is left out of the report.
        while (sessionAlive() && !PlaybackGate::MayAdvance()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        playbackStart += Clock::now() - pauseStart;
        window = ReportWindow{};
        resetPickup();
        return sessionAlive();
    };

    // The first frame of a pass is shown when it is actually produced. Without
    // this, decoder latency made the opening frames look late and they were
    // fast-forwarded. On the first pass it also waits for the embedded audio,
    // so sound and picture begin together.
    const auto anchorClock = [&](const double firstFrameSeconds) {
        auto anchor = Clock::now();
        if (firstAnchor) {
            const auto deadline = anchor + kAudioStartTimeout;
            while (sessionAlive() && Clock::now() < deadline &&
                   timeline->audioState.load(std::memory_order_acquire) ==
                       PlaybackTimeline::kPending) {
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
            }
            if (timeline->audioState.load(std::memory_order_acquire) ==
                PlaybackTimeline::kPlaying) {
                const Clock::time_point audioStart{ Clock::duration(
                    timeline->audioStartTicks.load(
                        std::memory_order_acquire)) };
                // Audio that began long ago says nothing useful about this
                // video; only trust a recent start.
                if (Clock::now() - audioStart < std::chrono::seconds(1)) {
                    anchor = audioStart;
                }
            }
        }
        playbackStart = anchor - ToClockDuration(std::max(0.0, firstFrameSeconds));
        needAnchor = false;
        firstAnchor = false;
    };

    const auto seekToStart = [&] {
        const std::int64_t seekTarget =
            stream->start_time == AV_NOPTS_VALUE ? 0 : stream->start_time;
        return av_seek_frame(format, videoStream, seekTarget, AVSEEK_FLAG_BACKWARD) >= 0;
    };

    // Sizes the queue from the first decoded frame: DecodeAheadFrames, but no
    // more than a third of the free address space (32-bit Oblivion without the
    // 4 GB patch has little) or of the free RAM (64-bit games have plenty of
    // address space, but an 8K or 4:4:4 video can be 100-200 MB a frame), and
    // at least one frame.
    const auto sizeQueue = [&](const AVFrame* first) {
        const int bytes = av_image_get_buffer_size(
            static_cast<AVPixelFormat>(first->format), first->width, first->height, 1);
        const std::uint64_t frameBytes = bytes > 0 ? static_cast<std::uint64_t>(bytes) : 1;
        const std::uint32_t requested = Config::DecodeAheadFrames();
        MEMORYSTATUSEX memory{};
        memory.dwLength = sizeof(memory);
        std::uint64_t affordable = requested;
        bool limitedByRam = false;
        std::uint64_t freeBytes = 0;
        if (::GlobalMemoryStatusEx(&memory)) {
            limitedByRam = memory.ullAvailPhys < memory.ullAvailVirtual;
            freeBytes = std::min(memory.ullAvailVirtual, memory.ullAvailPhys);
            affordable = freeBytes / 3 / frameBytes;
        }
        const std::size_t capacity =
            static_cast<std::size_t>(std::max<std::uint64_t>(1, std::min<std::uint64_t>(requested, affordable)));
        {
            std::scoped_lock lock(queue.mutex);
            queue.capacity = capacity;
        }
        const double mebibytes = static_cast<double>(capacity * frameBytes) / (1024.0 * 1024.0);
        if (capacity < requested) {
            spdlog::warn(
                "Decode-ahead buffer reduced to {} frames (~{:.0f} MiB, {:.0f} ms of video) from "
                "DecodeAheadFrames={}: only {} MiB of {} is free{}",
                capacity, mebibytes, 1000.0 * capacity / framesPerSecond, requested,
                freeBytes >> 20, limitedByRam ? "RAM" : "address space",
                !limitedByRam && sizeof(void*) == 4 ? " (apply the 4GB patch to the game)" : "");
        } else {
            spdlog::info("Decode-ahead buffer: {} frames (~{:.0f} MiB, {:.0f} ms of video)",
                capacity, mebibytes, 1000.0 * capacity / framesPerSecond);
        }
    };

    // Producer: reads and decodes ahead of the clock into `queue`.
    producer = std::jthread([&](std::stop_token producerStop) {
        const auto producing = [&] { return !producerStop.stop_requested() && sessionAlive(); };
        std::string error;
        bool decodedAnyFrame = false;
        bool decodedThisPass = false;
        bool sized = false;
        AVFrame* received = av_frame_alloc();
        if (!received) error = "FFmpeg could not allocate decoding resources";

        // Hardware decoding that fails before its first frame (the GPU lacks
        // this codec or profile, or the driver refuses) restarts in software.
        const auto fallBackToSoftware = [&](const std::string_view why) {
            spdlog::warn("{} hardware decoding failed ({}); decoding in software instead",
                video.api, why);
            avcodec_free_context(&decoder);
            video.context = nullptr;
            if (!HardwareDecoder::OpenSoftware(parameters, softwareThreads, video, error)) {
                return false;
            }
            decoder = video.context;
            if (!seekToStart()) {
                error = "the video could not be restarted for software decoding";
                return false;
            }
            spdlog::info("Opened {} software decoder ({} threads)", video.codec->name,
                softwareThreads ? std::to_string(softwareThreads) : "automatic");
            return true;
        };
        const auto hardwareUnproven = [&] { return !video.api.empty() && !decodedAnyFrame; };

        // Waits for room, then hands the frame (or end marker) to the consumer.
        const auto push = [&](AVFrame* item) {
            for (;;) {
                {
                    std::scoped_lock lock(queue.mutex);
                    if (queue.frames.size() < queue.capacity || !item) {
                        queue.frames.push_back(item);
                        return true;
                    }
                }
                if (!producing()) {
                    av_frame_free(&item);
                    return false;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
            }
        };

        while (received && producing()) {
            int readResult = av_read_frame(format, packet);
            const bool atEnd = readResult == AVERROR_EOF;
            if (readResult < 0 && !atEnd) {
                error = std::format("a video packet could not be read ({})", AvError(readResult));
                break;
            }
            if (!atEnd && packet->stream_index != videoStream) {
                av_packet_unref(packet);
                continue;
            }

            // Drain delayed frames before looping, including very short clips.
            int sendResult = avcodec_send_packet(decoder, atEnd ? nullptr : packet);
            av_packet_unref(packet);
            if (sendResult < 0 && sendResult != AVERROR_EOF && hardwareUnproven()) {
                if (!fallBackToSoftware(AvError(sendResult))) break;
                continue;
            }
            if (sendResult < 0 && !atEnd) continue;

            int receiveResult = 0;
            bool stopped = false;
            while ((receiveResult = avcodec_receive_frame(decoder, received)) == 0) {
                decodedAnyFrame = true;
                decodedThisPass = true;
                queue.decodedCount.fetch_add(1, std::memory_order_relaxed);
                AVFrame* item = av_frame_alloc();
                if (!item) {
                    error = "FFmpeg could not allocate a decoded frame";
                    stopped = true;
                    break;
                }
                if (received->hw_frames_ctx) {
                    // GPU decoders have a fixed set of surfaces; queued frames
                    // must live in system memory.
                    std::string downloadError;
                    if (!HardwareDecoder::Download(received, item, downloadError)) {
                        av_frame_free(&item);
                        error = std::format(
                            "a decoded frame could not be copied from the GPU ({})", downloadError);
                        stopped = true;
                        break;
                    }
                    av_frame_unref(received);
                } else {
                    av_frame_move_ref(item, received);
                }
                if (!sized) {
                    sizeQueue(item);
                    sized = true;
                }
                if (!push(item)) {
                    stopped = true;
                    break;
                }
            }
            if (stopped) break;
            if (receiveResult < 0 && receiveResult != AVERROR(EAGAIN) &&
                receiveResult != AVERROR_EOF && hardwareUnproven()) {
                if (!fallBackToSoftware(AvError(receiveResult))) break;
                continue;
            }
            if (atEnd) {
                if (!decodedThisPass && hardwareUnproven()) {
                    if (!fallBackToSoftware("it produced no frames")) break;
                    continue;
                }
                if (!decodedThisPass) {
                    error = "the video produced no displayable frames";
                    break;
                }
                // The consumer holds the last frame and restarts its clock at
                // this marker; meanwhile the next pass is already decoding.
                if (!push(nullptr)) break;
                if (!seekToStart()) {
                    error = "the video reached its end and could not loop";
                    break;
                }
                avcodec_flush_buffers(decoder);
                decodedThisPass = false;
            }
        }
        av_frame_free(&received);
        std::scoped_lock lock(queue.mutex);
        queue.finished = true;
        queue.error = std::move(error);
    });

    // Consumer: shows each decoded frame at its time. The buffer level is only
    // reported once it has filled; before that it is simply still filling.
    bool bufferFilled = false;
    while (sessionAlive()) {
        if (!waitWhilePaused()) {
            break;
        }

        AVFrame* item = nullptr;
        bool haveItem = false;
        bool producerFinished = false;
        {
            std::scoped_lock lock(queue.mutex);
            if (!queue.frames.empty()) {
                item = queue.frames.front();
                queue.frames.pop_front();
                haveItem = true;
                if (queue.frames.size() + 1 >= queue.capacity) bufferFilled = true;
                if (bufferFilled) {
                    window.lowestBuffered = std::min(window.lowestBuffered, queue.frames.size());
                }
            } else if (queue.finished) {
                producerFinished = true;
                endReason = queue.error;
            }
        }
        if (producerFinished) break;
        if (!haveItem) {
            // The buffer ran dry: the decoder is behind.
            if (bufferFilled) window.lowestBuffered = 0;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
            continue;
        }

        if (!item) {
            // End of a pass.
            if (!presentedThisLoop) {
                endReason = "the video produced no displayable frames";
                break;
            }
            // Hold the final frame for its duration. Without this, one-frame
            // clips spin as fast as they can decode and loops run too quickly.
            while (sessionAlive() &&
                   Clock::now() < playbackStart + ToClockDuration(lastFrameEndSeconds)) {
                if (!PlaybackGate::MayAdvance()) {
                    if (!waitWhilePaused()) {
                        break;
                    }
                } else {
                    std::this_thread::sleep_for(std::chrono::milliseconds(5));
                }
            }
            if (!sessionAlive()) break;
            firstTimestamp = AV_NOPTS_VALUE;
            fallbackFrame = 0;
            presentedThisLoop = false;
            consecutiveDrops = 0;
            lastFrameEndSeconds = 0.0;
            needAnchor = true;
            // Tell the audio thread so it restarts together with the picture.
            timeline->loopGeneration.fetch_add(1, std::memory_order_acq_rel);
            continue;
        }
        av_frame_unref(decoded);
        av_frame_move_ref(decoded, item);
        av_frame_free(&item);

        {
            const int decodedWidth = decoded->width;
            const int decodedHeight = decoded->height;

            const std::int64_t timestamp = decoded->best_effort_timestamp;
            if (firstTimestamp == AV_NOPTS_VALUE &&
                timestamp != AV_NOPTS_VALUE) {
                firstTimestamp = timestamp;
            }

            double presentationSeconds =
                static_cast<double>(fallbackFrame++) / framesPerSecond;
            if (timestamp != AV_NOPTS_VALUE &&
                firstTimestamp != AV_NOPTS_VALUE) {
                presentationSeconds =
                    static_cast<double>(timestamp - firstTimestamp) *
                    av_q2d(stream->time_base);
            }
            const double frameDuration = decoded->duration > 0
                ? decoded->duration * av_q2d(stream->time_base) : 1.0 / framesPerSecond;
            lastFrameEndSeconds = std::max(0.0, presentationSeconds) + frameDuration;

            if (needAnchor) {
                anchorClock(presentationSeconds);
                if (!sessionAlive()) {
                    break;
                }
            }

            const auto dueTime = [&] {
                return playbackStart +
                       ToClockDuration(std::max(0.0, presentationSeconds));
            };
            while (sessionAlive() && Clock::now() < dueTime()) {
                if (!PlaybackGate::MayAdvance()) {
                    if (!waitWhilePaused()) {
                        break;
                    }
                    continue;
                }
                const auto remaining = dueTime() - Clock::now();
                std::this_thread::sleep_for(std::min(
                    remaining, Clock::duration(std::chrono::milliseconds(5))));
            }
            if (!sessionAlive()) {
                break;
            }

            // Falling behind (a heavy codec, a busy CPU): skip scaling frames
            // that are already stale so the picture catches up with the audio.
            // The first frame of every pass is always shown, and so is at
            // least one frame in every few, so progress stays visible.
            if (presentedThisLoop &&
                Clock::now() > dueTime() + ToClockDuration(frameDuration) &&
                consecutiveDrops < kMaximumConsecutiveDroppedFrames) {
                ++consecutiveDrops;
                ++window.dropped;
                // A frame or two can be late while playback starts; only
                // steady dropping is worth a warning.
                if (!loggedDroppedFrames && totalSeconds > 0.0 &&
                    totalDropped + window.dropped > 30) {
                    loggedDroppedFrames = true;
                    spdlog::warn(
                        "Video decoding is falling behind its clock; late "
                        "frames are being dropped. Consider a lower-resolution "
                        "or lower-frame-rate video, or a lighter ScalingAlgorithm");
                }
                av_frame_unref(decoded);
                maybeReport();
                continue;
            }
            consecutiveDrops = 0;
            const auto convertStart = Clock::now();
            window.lateLongest = std::max(window.lateLongest,
                Clock::duration(std::max(Clock::duration::zero(), convertStart - dueTime())));

            AVFrame* source = decoded;
            // Where the picture goes: the whole content rect (cropping the
            // video to fill it), or, with VideoFit=Fit, the largest rect of
            // the video's own shape inside it, leaving black bars.
            VideoLayout::OutputRect target = contentRect;
            if (Config::FitWholeVideo()) {
                AVRational sampleAspect = source->sample_aspect_ratio;
                if (sampleAspect.num <= 0 || sampleAspect.den <= 0) {
                    sampleAspect = stream->sample_aspect_ratio;
                }
                if (sampleAspect.num <= 0 || sampleAspect.den <= 0) sampleAspect = { 1, 1 };
                std::uint64_t displayWidth =
                    static_cast<std::uint64_t>(source->width) * static_cast<std::uint64_t>(sampleAspect.num);
                std::uint64_t displayHeight =
                    static_cast<std::uint64_t>(source->height) * static_cast<std::uint64_t>(sampleAspect.den);
                while (displayWidth > 0xFFFFFFFFULL || displayHeight > 0xFFFFFFFFULL) {
                    displayWidth >>= 1;
                    displayHeight >>= 1;
                }
                const VideoLayout::OutputRect inner = VideoLayout::ComputeAspectFitRect(
                    contentRect.width, contentRect.height,
                    static_cast<std::uint32_t>(displayWidth), static_cast<std::uint32_t>(displayHeight));
                if (inner.width > 0 && inner.height > 0) {
                    target = { contentRect.x + inner.x, contentRect.y + inner.y, inner.width,
                        inner.height };
                }
            }
            if (!VideoScaling::ApplyCenterCrop(source, target.width, target.height)) {
                return fail("a decoded frame could not be cropped");
            }
            VideoScaling::EnsureColorMetadata(source);

            std::shared_ptr<VideoFrame> frame;
            for (auto& candidate : framePool_) {
                if (!candidate) {
                    try {
                        candidate = std::make_shared<VideoFrame>();
                    } catch (const std::bad_alloc&) {
                        break;
                    }
                }
                if (candidate.use_count() == 1) {
                    frame = candidate;
                    break;
                }
            }
            if (!frame) {
                av_frame_unref(decoded);
                continue;
            }
            frame->width = outputWidth;
            frame->height = outputHeight;
            frame->rowPitch = frame->width * 4;
            try {
                frame->pixels.resize(static_cast<std::size_t>(frame->rowPitch) *
                                     frame->height);
            } catch (const std::bad_alloc&) {
                av_frame_unref(decoded);
                return fail("memory for a video frame could not be allocated");
            }
            // The frame pool is rebuilt between sessions, so new storage
            // starts black; a reused frame drawn with another layout is
            // cleared so its bars do not keep old pixels.
            const std::uint64_t layout = (static_cast<std::uint64_t>(target.x) << 48) |
                (static_cast<std::uint64_t>(target.y) << 32) |
                (static_cast<std::uint64_t>(target.width) << 16) | target.height;
            if (frame->layout != layout) {
                if (frame->layout != 0) std::ranges::fill(frame->pixels, std::uint8_t{ 0 });
                frame->layout = layout;
            }
            AVFrame outputFrame{};
            outputFrame.format = AV_PIX_FMT_BGRA;
            outputFrame.width = static_cast<int>(target.width);
            outputFrame.height = static_cast<int>(target.height);
            outputFrame.data[0] =
                frame->pixels.data() +
                static_cast<std::size_t>(target.y) * frame->rowPitch +
                static_cast<std::size_t>(target.x) * 4;
            outputFrame.linesize[0] = static_cast<int>(frame->rowPitch);
            outputFrame.color_primaries = source->color_primaries;
            outputFrame.color_trc = source->color_trc;
            outputFrame.colorspace = AVCOL_SPC_RGB;
            outputFrame.color_range = AVCOL_RANGE_JPEG;
            VideoScaling::EnsureColorMetadata(&outputFrame);
            if (!converter.Scale(source, &outputFrame,
                                 Config::ScalerAlgorithm(),
                                 Config::HdrToneMapping())) {
                spdlog::warn("FFmpeg could not scale a decoded video frame: "
                             "{}",
                             converter.LastError());
                av_frame_unref(decoded);
                if (++consecutiveScaleFailures >=
                    kMaximumConsecutiveScaleFailures) {
                    return fail(std::format(
                        "decoded frames cannot be converted for display ({})",
                        converter.LastError()));
                }
                continue;
            }
            consecutiveScaleFailures = 0;
            if (converter.HdrToneMapUnavailable() && !loggedScalingFallback) {
                spdlog::warn(
                    "This video is HDR but tone mapping is unavailable, so it "
                    "is shown unconverted and may look dim: {}",
                    converter.LastError());
                loggedScalingFallback = true;
            }
            if (converter.FellBackToBicubic() && !loggedScalingFallback) {
                spdlog::warn(
                    "Spline36 was unavailable for this video; falling back "
                    "to Bicubic: {}",
                    converter.LastError());
                loggedScalingFallback = true;
            }
            if (!loggedScalingInfo) {
                const auto pixelFormat =
                    static_cast<AVPixelFormat>(source->format);
                spdlog::info(
                    "Preparing decoded frame: {}x{}, pixel format {}; {} "
                    "scaling to content rect ({}, {}) {}x{} on {}x{} carrier",
                    decodedWidth, decodedHeight,
                    av_get_pix_fmt_name(pixelFormat)
                        ? av_get_pix_fmt_name(pixelFormat)
                        : "unknown",
                    converter.UsedDirectCopy()
                        ? std::string_view("direct-copy")
                    : converter.ToneMappingHdr()
                        ? std::string_view("HDR tone-mapped (to SDR)")
                        : ScalingAlgorithmName(converter.ActiveAlgorithm()),
                    target.x, target.y, target.width,
                    target.height, outputWidth, outputHeight);
                loggedScalingInfo = true;
            }
            frame->serial = nextFrameSerial_++;
            frame->session = session;
            {
                const auto convertTime = Clock::now() - convertStart;
                window.convertTotal += convertTime;
                window.convertLongest = std::max(window.convertLongest, convertTime);
                ++window.shown;
            }
            {
                std::scoped_lock lock(wakeMutex_);
                if (SessionActive(session)) {
                    latestFrame_.store(std::move(frame), std::memory_order_release);
                    state_.store(State::Playing, std::memory_order_release);
                    presentedThisLoop = true;
                }
            }
            timeline->positionSeconds.store(std::max(0.0, presentationSeconds),
                                            std::memory_order_release);
            av_frame_unref(decoded);
            maybeReport();
        }
    }

    report(true);
    spdlog::info("Stopped decoding main-menu session {}", session);
    if (sessionAlive() && !endReason.empty()) {
        return fail(std::move(endReason));
    }
    cleanUp();
    return true;
}
