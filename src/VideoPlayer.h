#pragma once

#include "VideoFrame.h"
#include "VideoLayout.h"

class VideoPlayer
{
  public:
    static VideoPlayer& GetSingleton();

    enum class State { Idle, Starting, Playing, Failed };
    [[nodiscard]] State GetState() const noexcept;

    // Why the current video cannot be played; set together with State::Failed.
    struct Failure
    {
        std::filesystem::path path;
        std::string reason;
    };
    [[nodiscard]] std::optional<Failure> GetFailure() const;

    void Start(std::uint32_t width,
        std::uint32_t height,
        VideoLayout::OutputRect contentRect,
        std::filesystem::path selectedVideo);
    void Stop();
    void StartOverrideAudio(const std::filesystem::path& path);
    void StopOverrideAudio();
    [[nodiscard]] std::optional<std::filesystem::path> PickDedicatedAudio();
    [[nodiscard]] std::optional<std::filesystem::path>
    PickDedicatedAudioForVideo(const std::filesystem::path& video,
        bool allowRandomFallback);
    [[nodiscard]] bool HasDecodableAudioTrack(
        const std::filesystem::path& path) const;
    void SetOriginalAudioPreferred(bool enabled) noexcept;
    [[nodiscard]] bool OriginalAudioPreferred() const noexcept;
    void SetOriginalAudioAudible(bool enabled) noexcept;
    [[nodiscard]] bool OriginalAudioAudible() const noexcept;
    void AdjustVolume(float delta);
    // Position of the volume control: 1.0 is the source level, up to 2.0.
    [[nodiscard]] float Volume() const noexcept;
    // Linear amplitude to apply for a volume position. Quadratic below the
    // source level so that each key press sounds like a similar step.
    [[nodiscard]] static constexpr float GainForVolume(float volume) noexcept
    {
        volume = volume < 0.0F ? 0.0F : volume > 2.0F ? 2.0F : volume;
        return volume <= 1.0F ? volume * volume : volume;
    }
    [[nodiscard]] float Gain() const noexcept;
    [[nodiscard]] std::shared_ptr<const VideoFrame> GetLatestFrame() const;
    // Call when the main menu closes so the shared audio engine is released.
    static void ReleaseAudioEngine();

  private:
    struct VideoRequest
    {
        std::filesystem::path path;
        std::uint32_t outputWidth{ 0 };
        std::uint32_t outputHeight{ 0 };
        VideoLayout::OutputRect contentRect;
        std::uint64_t session{ 0 };
    };
    // Clock shared by one session's video and embedded-audio threads.
    struct PlaybackTimeline;

    VideoPlayer();
    ~VideoPlayer();
    VideoPlayer(const VideoPlayer&) = delete;
    VideoPlayer& operator=(const VideoPlayer&) = delete;

    void Worker(std::stop_token stopToken);
    bool DecodeSession(const VideoRequest& request,
        std::uint64_t session,
        std::stop_token stopToken);
    // Plays the video's own audio, locked to the video clock and loops.
    void EmbeddedAudioWorker(const std::filesystem::path& path,
        std::uint64_t session,
        const std::shared_ptr<PlaybackTimeline>& timeline,
        std::stop_token stopToken);
    // Plays a dedicated or sidecar soundtrack that loops on its own.
    [[nodiscard]] bool OverrideAudioSession(const std::filesystem::path& path,
        std::uint64_t session,
        std::stop_token stopToken);
    void OverrideAudioWorker(std::stop_token stopToken);
    [[nodiscard]] bool SessionActive(std::uint64_t session) const;
    [[nodiscard]] bool OverrideAudioSessionActive(std::uint64_t session) const;
    void SetFailure(std::uint64_t session,
        const std::filesystem::path& path,
        std::string reason);
    [[nodiscard]] std::optional<std::filesystem::path> ChooseRandomDecodable(
        std::vector<std::filesystem::path> sources);

    mutable std::mutex wakeMutex_;
    std::condition_variable_any wakeCondition_;
    std::optional<VideoRequest> selectedVideo_;
    mutable std::mutex failureMutex_;
    std::optional<Failure> failure_;
    mutable std::mutex overrideAudioMutex_;
    std::condition_variable_any overrideAudioCondition_;
    std::optional<std::filesystem::path> overrideAudioPath_;
    std::mutex audioSelectionMutex_;
    std::filesystem::path previousAudio_;
    std::mt19937_64 audioRandom_;
    std::atomic<std::uint64_t> session_{ 0 };
    std::atomic<std::uint64_t> overrideAudioSession_{ 0 };
    std::atomic<bool> videoActive_{ false };
    std::atomic<bool> overrideAudioActive_{ false };
    std::atomic<bool> originalAudioPreferred_{ true };
    std::atomic<bool> originalAudioAudible_{ true };
    std::atomic<float> volume_{ 1.0F };
    std::atomic<State> state_{ State::Idle };
    std::atomic<std::shared_ptr<const VideoFrame>> latestFrame_;
    // How the game picks frames up, for the playback report. GetLatestFrame
    // updates it; the decode thread reads and resets it.
    struct Pickup
    {
        std::atomic<std::uint64_t> lastSerial{ 0 };
        std::atomic<std::int64_t> lastNewFrameTicks{ 0 };
        std::atomic<std::uint32_t> requests{ 0 };
        std::atomic<std::uint32_t> newFrames{ 0 };
        std::atomic<std::int64_t> longestGapTicks{ 0 };
    };
    mutable Pickup pickup_;
    std::array<std::shared_ptr<VideoFrame>, 3> framePool_;
    std::uint64_t nextFrameSerial_{ 1 };
    // Threads must be constructed after, and joined before, the state they use.
    std::jthread worker_;
    std::jthread overrideAudioWorker_;
};
