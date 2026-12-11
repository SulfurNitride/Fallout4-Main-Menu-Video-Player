#pragma once

struct AVCodec;
struct AVCodecContext;
struct AVCodecParameters;
struct AVFrame;

enum class HardwareDecoding
{
    Auto,
    Off,
    D3D11VA,
    D3D12VA,
    DXVA2,
};

[[nodiscard]] std::string_view HardwareDecodingName(HardwareDecoding mode) noexcept;

// Opens video decoders on the GPU where it can, and on the CPU otherwise.
// GPU frames are copied back to system memory, because every game takes the
// picture from there.
namespace HardwareDecoder
{
    struct Decoder
    {
        AVCodecContext* context{ nullptr };
        const AVCodec* codec{ nullptr };
        // The hardware API in use, or empty for software decoding.
        std::string api;
    };

    // Opens a decoder for the stream: the hardware APIs `mode` allows, in
    // order, then software with `softwareThreads` (0 = every logical
    // processor). Returns false, with a reason, only if no decoder could open.
    [[nodiscard]] bool Open(const AVCodecParameters* parameters, HardwareDecoding mode,
        int softwareThreads, Decoder& decoder, std::string& error);

    // Opens the software decoder only.
    [[nodiscard]] bool OpenSoftware(const AVCodecParameters* parameters, int softwareThreads,
        Decoder& decoder, std::string& error);

    void Close(Decoder& decoder) noexcept;

    // Copies a frame decoded on the GPU into `system`. Returns false on failure.
    [[nodiscard]] bool Download(const AVFrame* gpu, AVFrame* system, std::string& error);
}
