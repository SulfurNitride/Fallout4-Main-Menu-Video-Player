#include "PCH.h"

#include "AudioOutput.h"

#include <xaudio2.h>

namespace
{
    constexpr double kTargetQueuedSeconds{ 0.200 };
    constexpr double kFadeInSeconds{ 0.012 };

    class VoiceCallback final : public IXAudio2VoiceCallback
    {
    public:
        VoiceCallback() :
            bufferFinished_(CreateEventW(nullptr, FALSE, FALSE, nullptr))
        {}

        ~VoiceCallback()
        {
            if (bufferFinished_) {
                CloseHandle(bufferFinished_);
            }
        }

        HANDLE BufferFinishedEvent() const
        {
            return bufferFinished_;
        }

        bool Failed() const noexcept
        {
            return failed_.load(std::memory_order_acquire);
        }

        void ResetFailure() noexcept
        {
            failed_.store(false, std::memory_order_release);
        }

        std::uint64_t QueuedBytes() const noexcept
        {
            return queuedBytes_.load(std::memory_order_acquire);
        }

        std::vector<std::uint8_t>* Own(
            std::vector<std::uint8_t> samples)
        {
            auto buffer =
                std::make_unique<std::vector<std::uint8_t>>(
                    std::move(samples));
            auto* context = buffer.get();
            std::scoped_lock lock(buffersMutex_);
            queuedBytes_.fetch_add(buffer->size(), std::memory_order_acq_rel);
            buffers_.push_back(std::move(buffer));
            return context;
        }

        void Release(void* context) noexcept
        {
            std::scoped_lock lock(buffersMutex_);
            const auto buffer = std::ranges::find_if(
                buffers_,
                [context](const auto& candidate) {
                    return candidate.get() == context;
                });
            if (buffer != buffers_.end()) {
                queuedBytes_.fetch_sub((*buffer)->size(),
                                       std::memory_order_acq_rel);
                buffers_.erase(buffer);
            }
        }

        void Clear() noexcept
        {
            std::scoped_lock lock(buffersMutex_);
            buffers_.clear();
            queuedBytes_.store(0, std::memory_order_release);
        }

        void STDMETHODCALLTYPE OnVoiceProcessingPassStart(UINT32)
            noexcept override {}
        void STDMETHODCALLTYPE OnVoiceProcessingPassEnd()
            noexcept override {}
        void STDMETHODCALLTYPE OnStreamEnd() noexcept override {}
        void STDMETHODCALLTYPE OnBufferStart(void*) noexcept override {}

        void STDMETHODCALLTYPE OnBufferEnd(void* context) noexcept override
        {
            Release(context);
            SetEvent(bufferFinished_);
        }

        void STDMETHODCALLTYPE OnLoopEnd(void*) noexcept override {}
        void STDMETHODCALLTYPE OnVoiceError(void* context, HRESULT error)
            noexcept override
        {
            failed_.store(true, std::memory_order_release);
            Release(context);
            spdlog::error(
                "XAudio2 source voice error: {:08X}",
                static_cast<std::uint32_t>(error));
            SetEvent(bufferFinished_);
        }

    private:
        HANDLE bufferFinished_{ nullptr };
        std::atomic<bool> failed_{ false };
        std::atomic<std::uint64_t> queuedBytes_{ 0 };
        std::mutex buffersMutex_;
        std::vector<
            std::unique_ptr<std::vector<std::uint8_t>>> buffers_;
    };

    // One XAudio2 engine and mastering voice, shared by every AudioOutput.
    struct EngineHolder
    {
        IXAudio2* engine{ nullptr };
        IXAudio2MasteringVoice* mastering{ nullptr };

        ~EngineHolder()
        {
            if (mastering) {
                mastering->DestroyVoice();
            }
            if (engine) {
                engine->Release();
            }
        }
    };

    std::mutex engineMutex;
    std::shared_ptr<EngineHolder> engineKeepAlive;
    std::weak_ptr<EngineHolder> liveEngine;

    std::shared_ptr<EngineHolder> AcquireEngine()
    {
        std::scoped_lock lock(engineMutex);
        if (auto existing = liveEngine.lock()) {
            engineKeepAlive = existing;
            return existing;
        }

        auto holder = std::make_shared<EngineHolder>();
        HRESULT result = XAudio2Create(
            &holder->engine,
            0,
            XAUDIO2_DEFAULT_PROCESSOR);
        if (FAILED(result)) {
            spdlog::error(
                "XAudio2Create failed: {:08X}",
                static_cast<std::uint32_t>(result));
            return nullptr;
        }
        result = holder->engine->CreateMasteringVoice(&holder->mastering);
        if (FAILED(result)) {
            spdlog::error(
                "CreateMasteringVoice failed: {:08X}",
                static_cast<std::uint32_t>(result));
            return nullptr;
        }
        liveEngine = holder;
        engineKeepAlive = holder;
        return holder;
    }
}

class AudioOutput::Impl
{
public:
    ~Impl()
    {
        Reset();
        engine_.reset();
        if (comInitialized_) {
            CoUninitialize();
            comInitialized_ = false;
        }
    }

    bool Initialize(
        const std::uint32_t sampleRate,
        const std::uint16_t channels)
    {
        Reset();
        if (!comInitialized_) {
            const HRESULT comResult = CoInitializeEx(
                nullptr,
                COINIT_MULTITHREADED);
            if (FAILED(comResult) &&
                comResult != RPC_E_CHANGED_MODE) {
                spdlog::error(
                    "CoInitializeEx for XAudio2 failed: {:08X}",
                    static_cast<std::uint32_t>(comResult));
                return false;
            }
            comInitialized_ = SUCCEEDED(comResult);
        }
        if (!engine_) {
            engine_ = AcquireEngine();
            if (!engine_) {
                return false;
            }
        }

        WAVEFORMATEX format{};
        format.wFormatTag = WAVE_FORMAT_PCM;
        format.nChannels = channels;
        format.nSamplesPerSec = sampleRate;
        format.wBitsPerSample = 16;
        format.nBlockAlign = static_cast<WORD>(
            channels * format.wBitsPerSample / 8);
        format.nAvgBytesPerSec =
            sampleRate * format.nBlockAlign;

        const HRESULT result = engine_->engine->CreateSourceVoice(
            &sourceVoice_,
            &format,
            0,
            XAUDIO2_DEFAULT_FREQ_RATIO,
            &callback_);
        if (FAILED(result)) {
            spdlog::error(
                "CreateSourceVoice failed: {:08X}",
                static_cast<std::uint32_t>(result));
            Reset();
            return false;
        }
        sampleRate_ = sampleRate;
        bytesPerFrame_ = format.nBlockAlign;

        // The first buffer is faded in by Submit() so playback never clicks.
        sourceVoice_->SetVolume(volume_);
        const HRESULT started = sourceVoice_->Start();
        if (FAILED(started)) {
            spdlog::error(
                "Starting the XAudio2 source voice failed: {:08X}",
                static_cast<std::uint32_t>(started));
            Reset();
            return false;
        }
        spdlog::info(
            "Started XAudio2 output: {} Hz, {} channels, signed 16-bit",
            sampleRate,
            channels);
        paused_.store(false, std::memory_order_release);
        fadeInPending_.store(true, std::memory_order_release);
        return true;
    }

    SubmitResult Submit(
        std::vector<std::uint8_t> samples,
        const std::function<bool()>& shouldAbort)
    {
        if (!sourceVoice_ || samples.empty() || callback_.Failed()) {
            return SubmitResult::Failed;
        }

        const auto targetBytes = static_cast<std::uint64_t>(
            kTargetQueuedSeconds * sampleRate_ * bytesPerFrame_);
        while (callback_.QueuedBytes() >= targetBytes) {
            WaitForSingleObject(callback_.BufferFinishedEvent(), 20);
            if (!sourceVoice_ || callback_.Failed()) {
                return SubmitResult::Failed;
            }
            if (shouldAbort && shouldAbort()) {
                return SubmitResult::Aborted;
            }
        }

        if (fadeInPending_.exchange(false, std::memory_order_acq_rel)) {
            ApplyFadeIn(samples);
        }

        std::vector<std::uint8_t>* ownedSamples = nullptr;
        try {
            ownedSamples = callback_.Own(std::move(samples));
        } catch (const std::bad_alloc&) {
            spdlog::error("Could not retain an XAudio2 sample buffer");
            return SubmitResult::Failed;
        }
        XAUDIO2_BUFFER buffer{};
        buffer.AudioBytes =
            static_cast<UINT32>(ownedSamples->size());
        buffer.pAudioData = ownedSamples->data();
        buffer.pContext = ownedSamples;
        const HRESULT result = sourceVoice_->SubmitSourceBuffer(&buffer);
        if (FAILED(result)) {
            callback_.Release(ownedSamples);
            spdlog::error(
                "SubmitSourceBuffer failed: {:08X}",
                static_cast<std::uint32_t>(result));
            return SubmitResult::Failed;
        }
        return SubmitResult::Queued;
    }

    void Pause()
    {
        if (sourceVoice_ &&
            !paused_.load(std::memory_order_acquire)) {
            const HRESULT result = sourceVoice_->Stop();
            if (SUCCEEDED(result)) {
                paused_.store(true, std::memory_order_release);
            } else {
                spdlog::warn(
                    "Pausing XAudio2 failed: {:08X}",
                    static_cast<std::uint32_t>(result));
            }
        }
    }

    void Resume()
    {
        if (sourceVoice_ &&
            paused_.load(std::memory_order_acquire)) {
            const HRESULT result = sourceVoice_->Start();
            if (SUCCEEDED(result)) {
                paused_.store(false, std::memory_order_release);
            } else {
                spdlog::warn(
                    "Resuming XAudio2 failed: {:08X}",
                    static_cast<std::uint32_t>(result));
            }
        }
    }

    void SetVolume(const float volume)
    {
        volume_ = std::clamp(volume, 0.0F, 4.0F);
        if (sourceVoice_) {
            const HRESULT result = sourceVoice_->SetVolume(volume_);
            if (FAILED(result)) {
                spdlog::warn(
                    "Setting XAudio2 volume failed: {:08X}",
                    static_cast<std::uint32_t>(result));
            }
        }
    }

    double QueuedSeconds() const
    {
        if (!sampleRate_ || !bytesPerFrame_) {
            return 0.0;
        }
        return static_cast<double>(callback_.QueuedBytes()) /
               (static_cast<double>(sampleRate_) * bytesPerFrame_);
    }

    void Flush()
    {
        if (!sourceVoice_) {
            return;
        }
        const bool wasPaused = paused_.load(std::memory_order_acquire);
        // Only a stopped voice gives up the buffer it is currently playing.
        sourceVoice_->Stop();
        sourceVoice_->FlushSourceBuffers();
        // The flushed buffers are returned through OnBufferEnd. Wait briefly so
        // the queue accounting is accurate before new audio is queued.
        for (int attempt = 0;
             attempt < 25 && callback_.QueuedBytes() != 0; ++attempt) {
            WaitForSingleObject(callback_.BufferFinishedEvent(), 2);
        }
        fadeInPending_.store(true, std::memory_order_release);
        if (!wasPaused) {
            sourceVoice_->Start();
        }
    }

    void FadeOutAndReset()
    {
        if (sourceVoice_ && !paused_.load(std::memory_order_acquire)) {
            constexpr int kSteps{ 4 };
            for (int step = 1; step <= kSteps; ++step) {
                sourceVoice_->SetVolume(
                    volume_ * (1.0F - static_cast<float>(step) / kSteps));
                Sleep(2);
            }
        }
        Reset();
    }

    void Reset()
    {
        if (sourceVoice_) {
            sourceVoice_->Stop();
            sourceVoice_->FlushSourceBuffers();
            sourceVoice_->DestroyVoice();
            sourceVoice_ = nullptr;
        }
        callback_.Clear();
        callback_.ResetFailure();
        paused_.store(false, std::memory_order_release);
    }

private:
    void ApplyFadeIn(std::vector<std::uint8_t>& samples) const
    {
        const auto frames = samples.size() / bytesPerFrame_;
        const auto fadeFrames = std::min<std::size_t>(
            frames, static_cast<std::size_t>(kFadeInSeconds * sampleRate_));
        if (fadeFrames == 0 || bytesPerFrame_ % sizeof(std::int16_t) != 0) {
            return;
        }
        const std::size_t channels = bytesPerFrame_ / sizeof(std::int16_t);
        auto* pcm = reinterpret_cast<std::int16_t*>(samples.data());
        for (std::size_t frame = 0; frame < fadeFrames; ++frame) {
            const float gain =
                static_cast<float>(frame + 1) / static_cast<float>(fadeFrames);
            for (std::size_t channel = 0; channel < channels; ++channel) {
                auto& sample = pcm[frame * channels + channel];
                sample = static_cast<std::int16_t>(
                    static_cast<float>(sample) * gain);
            }
        }
    }

    std::shared_ptr<EngineHolder> engine_;
    IXAudio2SourceVoice* sourceVoice_{ nullptr };
    VoiceCallback callback_;
    bool comInitialized_{ false };
    std::atomic<bool> paused_{ false };
    std::atomic<bool> fadeInPending_{ false };
    std::uint32_t sampleRate_{ 0 };
    std::uint32_t bytesPerFrame_{ 0 };
    float volume_{ 1.0F };
};

AudioOutput::AudioOutput() :
    implementation_(std::make_unique<Impl>())
{}

AudioOutput::~AudioOutput() = default;

bool AudioOutput::Initialize(
    const std::uint32_t sampleRate,
    const std::uint16_t channels)
{
    return implementation_->Initialize(sampleRate, channels);
}

AudioOutput::SubmitResult AudioOutput::Submit(
    std::vector<std::uint8_t> samples,
    const std::function<bool()>& shouldAbort)
{
    return implementation_->Submit(std::move(samples), shouldAbort);
}

void AudioOutput::Pause()
{
    implementation_->Pause();
}

void AudioOutput::Resume()
{
    implementation_->Resume();
}

void AudioOutput::SetVolume(const float volume)
{
    implementation_->SetVolume(volume);
}

double AudioOutput::QueuedSeconds() const
{
    return implementation_->QueuedSeconds();
}

void AudioOutput::Flush()
{
    implementation_->Flush();
}

void AudioOutput::FadeOutAndReset()
{
    implementation_->FadeOutAndReset();
}

void AudioOutput::Reset()
{
    implementation_->Reset();
}

void AudioOutput::ReleaseSharedEngine()
{
    std::scoped_lock lock(engineMutex);
    engineKeepAlive.reset();
}
