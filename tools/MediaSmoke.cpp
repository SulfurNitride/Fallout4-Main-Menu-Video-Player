#include "PCH.h"

#include "AudioDecoder.h"
#include "HelpCard.h"
#include "MainMenuMedia.h"
#include "MediaLibrary.h"
#include "VideoPlayer.h"

#include <cmath>
#include <fstream>
#include <iostream>
#include <numbers>
#include <stdexcept>

namespace
{
    void Require(const bool condition, const char* reason)
    {
        if (!condition) {
            throw std::runtime_error(reason);
        }
    }

    template <class Predicate>
    void Await(Predicate predicate, const char* reason)
    {
        const auto deadline = GetTickCount64() + 15000;
        while (!predicate()) {
            Require(GetTickCount64() < deadline, reason);
            Sleep(10);
        }
    }

    // 16-bit mono PCM WAV containing a sine wave.
    void WriteWav(const std::filesystem::path& path, const int sampleRate,
                  const double seconds)
    {
        const auto frames = static_cast<std::uint32_t>(sampleRate * seconds);
        const std::uint32_t dataBytes = frames * 2;
        std::ofstream file(path, std::ios::binary);
        const auto write32 = [&](const std::uint32_t value) {
            file.write(reinterpret_cast<const char*>(&value), 4);
        };
        const auto write16 = [&](const std::uint16_t value) {
            file.write(reinterpret_cast<const char*>(&value), 2);
        };
        file.write("RIFF", 4);
        write32(36 + dataBytes);
        file.write("WAVEfmt ", 8);
        write32(16);
        write16(1);
        write16(1);
        write32(static_cast<std::uint32_t>(sampleRate));
        write32(static_cast<std::uint32_t>(sampleRate) * 2);
        write16(2);
        write16(16);
        file.write("data", 4);
        write32(dataBytes);
        for (std::uint32_t index = 0; index < frames; ++index) {
            const auto sample = static_cast<std::int16_t>(
                12000.0 * std::sin(2.0 * std::numbers::pi * 440.0 * index /
                                   sampleRate));
            write16(static_cast<std::uint16_t>(sample));
        }
    }

    void TestAudioDecoder(const std::filesystem::path& directory,
                          const std::filesystem::path& silentVideo)
    {
        const auto wav = directory / L"tone.wav";
        WriteWav(wav, 16000, 0.5);

        Require(AudioDecoder::CanDecode(wav), "A valid WAV was not decodable");
        const auto broken = directory / L"broken.wav";
        std::ofstream(broken) << "not audio";
        Require(!AudioDecoder::CanDecode(broken), "Broken audio was decodable");
        if (!silentVideo.empty()) {
            Require(!AudioDecoder::CanDecode(silentVideo),
                    "A video without audio claimed decodable audio");
        }

        AudioDecoder decoder;
        std::string error;
        Require(decoder.Open(wav, &error), "Could not open the WAV");
        Require(decoder.SourceSampleRate() == 16000 &&
                    decoder.SourceChannels() == 1,
                "Wrong source format");

        std::vector<std::uint8_t> samples;
        double start = -1.0;
        std::size_t totalBytes = 0;
        double firstStart = -1.0;
        bool ended = false;
        for (int guard = 0; guard < 10000 && !ended; ++guard) {
            switch (decoder.Read(samples, start)) {
            case AudioDecoder::Status::Samples:
                if (firstStart < 0.0) {
                    firstStart = start;
                }
                Require(samples.size() % AudioDecoder::kBytesPerFrame == 0,
                        "Chunk is not whole stereo frames");
                totalBytes += samples.size();
                break;
            case AudioDecoder::Status::EndOfStream:
                ended = true;
                break;
            case AudioDecoder::Status::Error:
                throw std::runtime_error("Decoder reported an error");
            }
        }
        Require(ended, "Decoder never reached the end of the stream");
        const double decodedSeconds = AudioDecoder::SecondsForBytes(totalBytes);
        Require(decodedSeconds > 0.48 && decodedSeconds < 0.52,
                "Resampled length is wrong (delayed samples were lost?)");
        Require(firstStart >= 0.0 && firstStart < 0.05,
                "First chunk has a wrong timestamp");

        // Rewind for looping, then seek into the middle.
        Require(decoder.SeekTo(0.0), "Could not rewind");
        Require(decoder.Read(samples, start) == AudioDecoder::Status::Samples &&
                    start >= 0.0 && start < 0.05,
                "Rewind did not restart at the beginning");
        Require(decoder.SeekTo(0.25), "Could not seek");
        Require(decoder.Read(samples, start) == AudioDecoder::Status::Samples &&
                    start > 0.15 && start <= 0.26,
                "Seek landed in the wrong place");
        // Reading to the end again must also work after seeking.
        for (int guard = 0; guard < 10000; ++guard) {
            const auto status = decoder.Read(samples, start);
            if (status == AudioDecoder::Status::EndOfStream) {
                return;
            }
            Require(status == AudioDecoder::Status::Samples,
                    "Error after seeking");
        }
        throw std::runtime_error("No end of stream after seeking");
    }

    void TestBinkHeaders(const std::filesystem::path& directory,
                         const std::filesystem::path& carrier)
    {
        std::array<std::uint8_t, 40> header{};
        header[0] = 'K';
        header[1] = 'B';
        header[2] = '2';
        header[3] = 'i';
        const auto put32 = [&](const std::size_t offset,
                               const std::uint32_t value) {
            for (std::size_t byte = 0; byte < 4; ++byte) {
                header[offset + byte] =
                    static_cast<std::uint8_t>(value >> (8 * byte));
            }
        };
        put32(20, 3840);
        put32(24, 2160);
        auto parsed = MainMenuMedia::ParseBinkHeader(header);
        Require(parsed && parsed->width == 3840 && parsed->height == 2160,
                "KB2 header was not parsed");
        header[0] = 'B';
        header[1] = 'I';
        header[2] = 'K';
        Require(MainMenuMedia::ParseBinkHeader(header).has_value(),
                "BIK header was not parsed");
        header[0] = 'X';
        Require(!MainMenuMedia::ParseBinkHeader(header),
                "Unknown magic was accepted");
        header[0] = 'B';
        put32(24, 0);
        Require(!MainMenuMedia::ParseBinkHeader(header),
                "Zero height was accepted");
        put32(24, 99999);
        Require(!MainMenuMedia::ParseBinkHeader(header),
                "Absurd height was accepted");
        Require(!MainMenuMedia::ParseBinkHeader(
                    std::span<const std::uint8_t>(header.data(), 10)),
                "A truncated header was accepted");

        // The cache must follow a file that changes on disk.
        const auto file = directory / L"probe.bk2";
        put32(24, 1080);
        put32(20, 1920);
        header[0] = 'K';
        header[1] = 'B';
        header[2] = '2';
        {
            std::ofstream out(file, std::ios::binary);
            out.write(reinterpret_cast<const char*>(header.data()),
                      header.size());
        }
        auto info = MainMenuMedia::ReadBinkHeader(file);
        Require(info && info->width == 1920 && info->height == 1080,
                "ReadBinkHeader returned wrong dimensions");
        put32(20, 2560);
        {
            std::ofstream out(file, std::ios::binary);
            out.write(reinterpret_cast<const char*>(header.data()),
                      header.size());
            out << "padding so the size differs";
        }
        info = MainMenuMedia::ReadBinkHeader(file);
        Require(info && info->width == 2560,
                "ReadBinkHeader served a stale cache entry");
        Require(!MainMenuMedia::ReadBinkHeader(directory / L"missing.bk2"),
                "A missing file produced a header");

        if (!carrier.empty()) {
            const auto real = MainMenuMedia::ReadBinkHeader(carrier);
            Require(real && real->width == 3840 && real->height == 2160,
                    "The packaged carrier is not the expected 3840x2160");
        }
    }

    void TestUnicodePaths(const std::filesystem::path& directory)
    {
        Require(MediaLibrary::LowercaseExtension(L"x.MP4") == ".mp4",
                "Extension was not lowercased");
        const std::wstring odd = L"clip.видео";
        // path::string() can throw for this on Windows; this must not.
        const auto extension = MediaLibrary::LowercaseExtension(odd);
        Require(!extension.empty() && !MediaLibrary::IsSupported(odd) &&
                    !MainMenuMedia::IsBinkVideo(odd),
                "A non-ASCII extension was mishandled");

        const auto folder = directory / L"scan";
        std::filesystem::create_directories(folder / L"日本");
        std::ofstream(folder / L"日本" / L"a.mp4") << "x";
        std::ofstream(folder / L"видео.BK2") << "x";
        std::ofstream(folder / L"readme.тест") << "x";
        const auto videos = MainMenuMedia::ScanVideos(folder, true, true, true);
        Require(videos.size() == 2,
                "Scan did not find both videos beside an odd file");

        const auto card = HelpCard::Render(
            L"NOW PLAYING: 日本語.mp4\nREASON: test", 800, 20);
        Require(!card.pixels.empty() && card.width > 0 && card.height > 0,
                "The help card could not render a Unicode name");
    }

    void TestVolumeCurve()
    {
        Require(VideoPlayer::GainForVolume(0.0F) == 0.0F &&
                    VideoPlayer::GainForVolume(1.0F) == 1.0F &&
                    VideoPlayer::GainForVolume(2.0F) == 2.0F,
                "Volume curve endpoints are wrong");
        Require(std::fabs(VideoPlayer::GainForVolume(0.5F) - 0.25F) < 1e-6F,
                "Volume curve is not quadratic below unity");
        float previous = -1.0F;
        for (int step = 0; step <= 20; ++step) {
            const float gain = VideoPlayer::GainForVolume(step * 0.1F);
            Require(gain >= previous, "Volume curve is not monotonic");
            previous = gain;
        }
    }

    void TestFailureReasons(const std::filesystem::path& directory)
    {
        auto& player = VideoPlayer::GetSingleton();
        const auto broken = directory / L"broken.mp4";
        std::ofstream(broken) << "invalid media";
        const auto audioOnly = directory / L"audio-only.wav";
        WriteWav(audioOnly, 16000, 0.2);
        const VideoLayout::OutputRect rect{ 0, 0, 64, 36 };

        player.Start(64, 36, rect, broken);
        Await([&] { return player.GetState() == VideoPlayer::State::Failed; },
              "A broken file never reported failure");
        auto failure = player.GetFailure();
        Require(failure && failure->path == broken &&
                    failure->reason.find("could not be opened") !=
                        std::string::npos,
                "Broken file failure has no useful reason");

        player.Start(64, 36, rect, audioOnly);
        Await([&] { return player.GetState() == VideoPlayer::State::Failed; },
              "An audio-only file never reported failure");
        failure = player.GetFailure();
        Require(failure && failure->reason.find("no video stream") !=
                               std::string::npos,
                "Audio-only failure has no useful reason");

        player.Stop();
        Require(!player.GetFailure(), "Stop did not clear the failure");
    }
} // namespace

int wmain(int argc, wchar_t** argv)
{
    try {
        const std::filesystem::path silentVideo =
            argc > 1 ? std::filesystem::absolute(argv[1]) : std::filesystem::path{};
        const std::filesystem::path carrier =
            argc > 2 ? std::filesystem::absolute(argv[2]) : std::filesystem::path{};
        const auto directory = std::filesystem::temp_directory_path() /
            std::format(L"mmvp-media-smoke-{}-{}", GetCurrentProcessId(),
                        GetTickCount64());
        std::filesystem::create_directories(directory);
        struct Cleanup
        {
            std::filesystem::path directory;
            ~Cleanup()
            {
                VideoPlayer::GetSingleton().Stop();
                Sleep(200);
                std::error_code ignored;
                std::filesystem::remove_all(directory, ignored);
            }
        } cleanup{ directory };

        TestVolumeCurve();
        TestAudioDecoder(directory, silentVideo);
        TestBinkHeaders(directory, carrier);
        TestUnicodePaths(directory);
        TestFailureReasons(directory);
        std::cout << "Audio decode/seek/drain, BK2 headers, Unicode paths and "
                     "card, volume curve and failure reasons passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
