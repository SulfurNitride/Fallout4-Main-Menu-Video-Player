#pragma once

#include "VideoFrame.h"

// Ordinary-video menu control shared by texture-based game adapters.
class MenuPlayback
{
  public:
    struct Presentation
    {
        std::shared_ptr<const VideoFrame> frame;
        std::wstring help;
    };

    static MenuPlayback& Get();
    void Initialize();
    void Enter();
    void Leave();
    [[nodiscard]] bool Active() const noexcept;
    [[nodiscard]] bool SuppressMenuMusic() const noexcept;
    // A playable video is expected (or showing): adapters may hold a blank frame instead of the
    // game's own background while the first frame decodes.
    [[nodiscard]] bool ExpectsVideo() const noexcept;
    bool QueueKey(std::uint32_t key, bool repeated);
    Presentation Update(std::uint32_t width, std::uint32_t height);

  private:
    void Select(std::uint32_t width, std::uint32_t height, bool keepSelection);
    void ShowHelp(std::uint32_t milliseconds);

    std::mutex mutex_;
    std::atomic<bool> active_{ false };
    std::atomic<bool> suppressMusic_{ false };
    std::atomic<bool> expectVideo_{ false };
    std::atomic<unsigned> commands_{ 0 };
    std::vector<std::filesystem::path> candidates_;
    std::vector<std::filesystem::path> failed_;
    std::shared_ptr<const VideoFrame> lastFrame_;
    std::filesystem::path current_;
    std::wstring notice_;  // explains a skipped unsupported video on the help card
    std::optional<std::filesystem::path> soundtrack_;
    std::mt19937 random_{ std::random_device{}() };
    std::uint32_t width_{ 0 }, height_{ 0 };
    std::uint64_t helpUntil_{ 0 };
    bool stopped_{ false };   // no video is being shown (none playable)
    bool paused_{ false };    // viewer paused; last frame stays on screen
    bool embeddedAudio_{ false };
    bool pendingSoundtrack_{ false };
};
