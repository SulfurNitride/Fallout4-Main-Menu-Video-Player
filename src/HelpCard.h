#pragma once

// Renders the controls card as opaque BGRA pixels, for adapters that cannot draw with their own
// GPU renderer and instead composite into the frame handed to the engine.
namespace HelpCard
{
    struct Bitmap
    {
        std::vector<std::uint32_t> pixels;  // 0xFFRRGGBB, row-major, width x height
        std::uint32_t width{ 0 };
        std::uint32_t height{ 0 };
    };

    // Dark panel with light text. fontPixels is the text height; maxWidth bounds the panel.
    Bitmap Render(const std::wstring& text, std::uint32_t maxWidth, int fontPixels);
}
