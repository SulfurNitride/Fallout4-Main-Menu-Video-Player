#include "PCH.h"

#include "MenuPlayback.h"
#include "Config.h"
#include "MainMenuMedia.h"
#include "PlaybackGate.h"
#include "VideoPlayer.h"

namespace
{
    enum Command : unsigned { Next = 1, Stop = 2, Louder = 4, Quieter = 8,
                              NextAudio = 16, ToggleAudio = 32 };

    std::wstring Widen(const std::string_view text)
    {
        if (text.empty()) return {};
        const int length = MultiByteToWideChar(CP_UTF8, 0, text.data(),
                                               static_cast<int>(text.size()), nullptr, 0);
        if (length <= 0) return {};
        std::wstring result(static_cast<std::size_t>(length), L'\0');
        MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
                            result.data(), length);
        return result;
    }

    std::wstring KeyName(std::uint32_t key)
    {
        if (!key) return L"disabled";
        switch (key) {
        case VK_TAB: return L"Tab";
        case VK_BACK: return L"Backspace";
        case VK_PRIOR: return L"Page Up";
        case VK_NEXT: return L"Page Down";
        default:
            if (key >= 'A' && key <= 'Z') return std::wstring(1, wchar_t(key));
            return std::format(L"key {}", key);
        }
    }
}

MenuPlayback& MenuPlayback::Get()
{
    static MenuPlayback playback;
    return playback;
}

void MenuPlayback::Initialize()
{
    std::scoped_lock lock(mutex_);
    candidates_ = MainMenuMedia::ScanVideos(Config::MainMenuDirectory(),
                                            Config::RecursiveMediaScan(), false);
    suppressMusic_.store(Config::MuteVanillaMenuMusic() && Config::PlayVideoAudio() &&
                         !candidates_.empty());
    spdlog::info("Found {} ordinary main-menu videos", candidates_.size());
}

void MenuPlayback::Enter()
{
    std::scoped_lock lock(mutex_);
    if (active_.load()) return;
    candidates_ = MainMenuMedia::ScanVideos(Config::MainMenuDirectory(),
                                            Config::RecursiveMediaScan(), false, true);
    failed_.clear();
    notice_.clear();
    current_.clear();
    stopped_ = false;
    paused_ = false;
    PlaybackGate::SetUserPaused(false);
    commands_.store(0);
    width_ = height_ = 0;
    suppressMusic_.store(Config::MuteVanillaMenuMusic() && Config::PlayVideoAudio() &&
                         !candidates_.empty());
    lastFrame_.reset();
    expectVideo_.store(!candidates_.empty());
    active_.store(true);
    spdlog::info("Entered main-menu playback session");
}

void MenuPlayback::Leave()
{
    std::scoped_lock lock(mutex_);
    if (!active_.exchange(false)) return;
    paused_ = false;
    expectVideo_.store(false);
    PlaybackGate::SetUserPaused(false);
    auto& player = VideoPlayer::GetSingleton();
    player.Stop();
    player.StopOverrideAudio();
    VideoPlayer::ReleaseAudioEngine();
    commands_.store(0);
    suppressMusic_.store(false);
    pendingSoundtrack_ = false;
    soundtrack_.reset();
    current_.clear();
    lastFrame_.reset();
    helpUntil_ = 0;
    spdlog::info("Left main menu; released media session");
}

bool MenuPlayback::Active() const noexcept { return active_.load(); }
bool MenuPlayback::SuppressMenuMusic() const noexcept { return suppressMusic_.load(); }
bool MenuPlayback::ExpectsVideo() const noexcept { return expectVideo_.load(); }

bool MenuPlayback::QueueKey(std::uint32_t key, bool repeated)
{
    if (!Active() || !key) return false;
    unsigned command{};
    if (key == Config::MainMenuNextKey()) command = Next;
    else if (key == Config::MainMenuStopKey()) command = Stop;
    else if (key == Config::MainMenuVolumeUpKey()) command = Louder;
    else if (key == Config::MainMenuVolumeDownKey()) command = Quieter;
    else if (key == Config::MainMenuNextAudioKey()) command = NextAudio;
    else if (key == Config::MainMenuToggleOriginalAudioKey()) command = ToggleAudio;
    if (!command) return false;
    if (!repeated || command == Louder || command == Quieter)
        commands_.fetch_or(command);
    return true;
}

void MenuPlayback::ShowHelp(std::uint32_t milliseconds)
{
    helpUntil_ = Config::MainMenuHelpMilliseconds() ? GetTickCount64() + milliseconds : 0;
}

void MenuPlayback::Select(std::uint32_t width, std::uint32_t height, bool keepSelection)
{
    paused_ = false;
    PlaybackGate::SetUserPaused(false);
    auto& player = VideoPlayer::GetSingleton();
    player.Stop();
    player.StopOverrideAudio();
    pendingSoundtrack_ = false;
    if (!keepSelection) {
        auto available = candidates_;
        std::erase_if(available, [&](const auto& path) {
            return std::ranges::find(failed_, path) != failed_.end();
        });
        std::ranges::shuffle(available, random_);
        if (available.size() > 1 && available.front() == current_)
            std::swap(available.front(), available[1]);
        current_ = available.empty() ? std::filesystem::path{} : available.front();
    }
    width_ = width;
    height_ = height;
    if (current_.empty()) {
        stopped_ = true;
        expectVideo_.store(false);
        suppressMusic_.store(false);
        spdlog::warn("No playable main-menu video remains; keeping vanilla background");
        return;
    }
    stopped_ = false;
    embeddedAudio_ = player.HasDecodableAudioTrack(current_);
    // PlayVideoAudio=0: the video is silent and Skyrim's own menu music plays.
    const bool videoAudio = Config::PlayVideoAudio();
    soundtrack_.reset();
    if (videoAudio) {
        soundtrack_ = player.PickDedicatedAudioForVideo(current_, !embeddedAudio_);
        if (!soundtrack_) {
            const auto sidecar = MainMenuMedia::FindXwmSidecar(current_);
            if (sidecar && player.HasDecodableAudioTrack(*sidecar)) soundtrack_ = sidecar;
        }
    }
    player.SetOriginalAudioPreferred(videoAudio && !soundtrack_);
    player.SetOriginalAudioAudible(videoAudio && !soundtrack_ && embeddedAudio_);
    pendingSoundtrack_ = soundtrack_.has_value();
    player.Start(width, height, { 0, 0, width, height }, current_);
    suppressMusic_.store(videoAudio && Config::MuteVanillaMenuMusic());
    ShowHelp(Config::MainMenuHelpMilliseconds());
}

MenuPlayback::Presentation MenuPlayback::Update(std::uint32_t width, std::uint32_t height)
{
    std::scoped_lock lock(mutex_);
    if (!active_.load() || !width || !height) return {};
    auto& player = VideoPlayer::GetSingleton();
    const auto commands = commands_.exchange(0);
    if ((commands & Stop) && !stopped_ && !current_.empty()) {
        paused_ = !paused_;
        PlaybackGate::SetUserPaused(paused_);
        ShowHelp(2000);
    }
    if (commands & Next) {
        notice_.clear();
        Select(width, height, false);
    }
    if (!stopped_ && (current_.empty() || width_ != width || height_ != height))
        Select(width, height, !current_.empty());
    if (!stopped_ && player.GetState() == VideoPlayer::State::Failed) {
        const auto failure = player.GetFailure();
        const std::string reason = failure ? failure->reason : "playback failed";
        spdlog::warn("Skipping unsupported main-menu video {}: {}",
                     MainMenuMedia::Utf8Path(current_), reason);
        notice_ = std::format(L"Skipped an unsupported video: {}\nReason: {}",
                              current_.filename().wstring(), Widen(reason));
        failed_.push_back(current_);
        Select(width, height, false);
        if (current_.empty()) notice_ = L"No playable video remains\n" + notice_;
        if (Config::MainMenuHelpMilliseconds())
            helpUntil_ = std::max<std::uint64_t>(
                helpUntil_, GetTickCount64() + std::max(Config::MainMenuHelpMilliseconds(), 8000U));
    }
    if (commands & (Louder | Quieter)) {
        player.AdjustVolume((commands & Louder ? 1.0F : -1.0F) * Config::MainMenuVolumeStep());
        ShowHelp(2000);
    }
    if (!stopped_ && Config::PlayVideoAudio() && (commands & NextAudio)) {
        if (const auto next = player.PickDedicatedAudio()) {
            soundtrack_ = next;
            player.SetOriginalAudioPreferred(false);
            player.SetOriginalAudioAudible(false);
            player.StartOverrideAudio(*soundtrack_);
            pendingSoundtrack_ = false;
            ShowHelp(2000);
        }
    }
    if (!stopped_ && Config::PlayVideoAudio() && (commands & ToggleAudio) && soundtrack_ && embeddedAudio_) {
        const bool original = !player.OriginalAudioPreferred();
        player.SetOriginalAudioPreferred(original);
        player.SetOriginalAudioAudible(original);
        if (original) player.StopOverrideAudio();
        else player.StartOverrideAudio(*soundtrack_);
        pendingSoundtrack_ = false;
        ShowHelp(2000);
    }
    Presentation result;
    if (!stopped_) {
        result.frame = player.GetLatestFrame();
        // A restart (Next, resize) briefly has no frame; keep showing the previous
        // one instead of flashing the vanilla menu behind it.
        if (result.frame) lastFrame_ = result.frame;
        else result.frame = lastFrame_;
    } else {
        lastFrame_.reset();
    }
    if (result.frame && pendingSoundtrack_ && soundtrack_) {
        player.StartOverrideAudio(*soundtrack_);
        pendingSoundtrack_ = false;
    }
    if (GetTickCount64() < helpUntil_) {
        result.help = (notice_.empty() ? std::wstring{} : notice_ + L"\n") +
            std::format(L"{}  |  Volume: {:.0f}%\n{}: next   {}: pause/resume   {}/{}: volume\n{}: soundtrack   {}: original audio{}",
            paused_ ? L"Paused" : current_.filename().wstring(),
            player.Volume() * 100.0F, KeyName(Config::MainMenuNextKey()),
            KeyName(Config::MainMenuStopKey()), KeyName(Config::MainMenuVolumeUpKey()),
            KeyName(Config::MainMenuVolumeDownKey()), KeyName(Config::MainMenuNextAudioKey()),
            KeyName(Config::MainMenuToggleOriginalAudioKey()),
            soundtrack_ && !player.OriginalAudioPreferred()
                ? L"\nAudio: " + soundtrack_->filename().wstring() : L"");
    }
    return result;
}
