#include "PCH.h"
#include "MenuPlayback.h"
#include "PlaybackGate.h"
#include "VideoPlayer.h"

#include <fstream>
#include <iostream>
#include <stdexcept>

namespace
{
    void Require(bool condition, const char* reason)
    {
        if (!condition) throw std::runtime_error(reason);
    }
    template <class Predicate> void Await(Predicate predicate, const char* reason)
    {
        const auto deadline = GetTickCount64() + 15000;
        while (!predicate()) {
            Require(GetTickCount64() < deadline, reason);
            Sleep(10);
        }
    }
}

int wmain(int argc, wchar_t** argv)
{
    try {
        Require(argc == 2 || argc == 3,
            "usage: mmvp_menu_smoke <video fixture> [play-seconds at 3840x2160]");
        const auto fixture = std::filesystem::absolute(argv[1]);
        const auto previous = std::filesystem::current_path();
        const auto directory = std::filesystem::temp_directory_path() /
            std::format(L"mmvp-menu-smoke-{}-{}", GetCurrentProcessId(), GetTickCount64());
        std::filesystem::create_directories(directory / L"Data/MainMenuVideos/subfolder");
        struct Cleanup {
            std::filesystem::path previous, directory;
            ~Cleanup() {
                MenuPlayback::Get().Leave();
                Sleep(200); // Allow asynchronous decoders to close their files.
                std::error_code ec;
                std::filesystem::current_path(previous, ec);
                std::filesystem::remove_all(directory, ec);
            }
        } cleanup{previous, directory};
        std::filesystem::current_path(directory);
        // Keep the real decoder running in this windowless test process.
        PlaybackGate::SetBorderlessMode(true);
        auto& menu = MenuPlayback::Get();
        auto& player = VideoPlayer::GetSingleton();
        menu.Initialize();
        Require(!menu.SuppressMenuMusic(), "Empty folder muted vanilla music");
        menu.Enter();
        Require(!menu.Update(64, 36).frame, "Empty folder produced a video");
        menu.Leave();
        Require(!menu.QueueKey(VK_TAB, false), "Input remained active outside menu");

        const auto invalid = directory / L"Data/MainMenuVideos/broken.mp4";
        std::ofstream(invalid) << "invalid media";
        menu.Enter();
        Await([&] { (void)menu.Update(64, 36); return !menu.SuppressMenuMusic(); },
              "Broken media never fell back to vanilla");
        menu.Leave();
        std::filesystem::remove(invalid);
        const auto video = directory / L"Data/MainMenuVideos/subfolder/\u65e5\u672c.mp4";
        std::filesystem::copy_file(fixture, video);
        menu.Enter();
        std::shared_ptr<const VideoFrame> frame;
        Await([&] { frame = menu.Update(64, 36).frame; return bool(frame); }, "First frame did not arrive");
        Require(frame->width == 64 && frame->height == 36, "Wrong output dimensions");
        Require(menu.SuppressMenuMusic(), "Video did not suppress vanilla music");
        const auto firstSession = frame->session;
        const auto firstSerial = frame->serial;
        Await([&] { frame = menu.Update(64, 36).frame; return frame && frame->serial >= firstSerial + 8; },
              "Playback did not continue through EOF and loop");
        Require(menu.QueueKey(VK_BACK, false), "Pause command rejected");
        frame = menu.Update(64, 36).frame;
        Require(frame && frame->session == firstSession, "Pause dropped the on-screen frame");
        Require(menu.SuppressMenuMusic(), "Pause released music suppression");
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        const auto pausedSerial = menu.Update(64, 36).frame->serial;
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        Require(menu.Update(64, 36).frame->serial <= pausedSerial + 1, "Video advanced while paused");
        Require(menu.QueueKey(VK_BACK, false), "Resume command rejected");
        (void)menu.Update(64, 36);
        Await([&] { frame = menu.Update(64, 36).frame; return frame && frame->serial > pausedSerial + 2; },
              "Video did not resume after pause");
        Require(frame->session == firstSession, "Resume restarted the session");
        Require(menu.QueueKey(VK_BACK, false), "Second pause command rejected");
        (void)menu.Update(64, 36);
        Require(menu.QueueKey(VK_TAB, false), "Restart command rejected");
        Require(bool(menu.Update(64, 36).frame), "Restart flashed the background instead of holding the last frame");
        Await([&] { frame = menu.Update(64, 36).frame; return frame && frame->session != firstSession; }, "Restart failed");
        Require(frame->session != firstSession, "Restart reused an old session frame");
        const auto restarted = frame->session;
        Await([&] { frame = menu.Update(80, 48).frame; return frame && frame->width == 80 && frame->session != restarted; }, "Resize failed");
        Require(frame->width == 80 && frame->height == 48 && frame->session != restarted,
                "Resize returned stale dimensions or session");
        const auto volume = player.Volume();
        menu.QueueKey(VK_NEXT, false);
        (void)menu.Update(80, 48);
        Require(player.Volume() < volume, "Volume command failed");
        for (unsigned i = 0; i < 20; ++i) {
            menu.Leave();
            menu.Enter();
            (void)menu.Update(64, 36);
        }
        Await([&] { return bool(menu.Update(64, 36).frame); }, "Rapid menu transitions stalled decoder");
        menu.Leave();
        Require(!player.GetLatestFrame() && !menu.Active() && !menu.SuppressMenuMusic(),
                "Leave retained playback state");
        std::cout << "Empty/broken media, recursive Unicode paths, decode, stop/restart, resize, volume and rapid transitions passed\n";
        if (argc == 3) {
            // Play like a game would: one frame request per 60 Hz tick, so the
            // playback report in the log can be checked outside a game.
            const auto seconds = std::wcstoul(argv[2], nullptr, 10);
            menu.Enter();
            const auto end = GetTickCount64() + seconds * 1000ULL;
            while (GetTickCount64() < end) {
                (void)menu.Update(3840, 2160);
                std::this_thread::sleep_for(std::chrono::microseconds(16667));
            }
            menu.Leave();
            std::cout << "Played for " << seconds << " s\n";
        }
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
