#pragma once

class AudioOutput
{
public:
    enum class SubmitResult
    {
        Queued,
        Aborted, // shouldAbort() asked us to stop waiting for queue space.
        Failed,
    };

    AudioOutput();
    ~AudioOutput();
    AudioOutput(const AudioOutput&) = delete;
    AudioOutput& operator=(const AudioOutput&) = delete;

    bool Initialize(
        std::uint32_t sampleRate,
        std::uint16_t channels);
    // Queues samples, first waiting until less than the target amount of audio
    // (about 200 ms) is buffered so seeks and stops stay prompt.
    SubmitResult Submit(
        std::vector<std::uint8_t> samples,
        const std::function<bool()>& shouldAbort = {});
    void Pause();
    void Resume();
    void SetVolume(float volume);
    // Seconds of audio queued but not yet played.
    [[nodiscard]] double QueuedSeconds() const;
    // Drops everything queued. The next samples fade in, which avoids a click.
    void Flush();
    // Ramps to silence over a few milliseconds, then releases the voice.
    void FadeOutAndReset();
    void Reset();

    // Drops the process-wide XAudio2 engine reference. Engines are shared by
    // every output so that changing videos does not rebuild one each time; call
    // this when the main menu closes. Outputs that are still alive keep it.
    static void ReleaseSharedEngine();

private:
    class Impl;
    std::unique_ptr<Impl> implementation_;
};
