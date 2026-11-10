#include "PCH.h"

#include "HelpCard.h"

HelpCard::Bitmap HelpCard::Render(const std::wstring& text, std::uint32_t maxWidth, int fontPixels)
{
    Bitmap bitmap;
    if (text.empty() || maxWidth < 64 || fontPixels < 8) return bitmap;
    HDC dc = CreateCompatibleDC(nullptr);
    if (!dc) return bitmap;
    HFONT font = CreateFontW(-fontPixels, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                             OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY,
                             DEFAULT_PITCH, L"Segoe UI");
    auto previousFont = font ? SelectObject(dc, font) : nullptr;
    const int padding = fontPixels / 2;
    RECT measure{ 0, 0, static_cast<LONG>(maxWidth) - 2 * padding, 0 };
    DrawTextW(dc, text.c_str(), static_cast<int>(text.size()), &measure, DT_LEFT | DT_NOPREFIX | DT_CALCRECT);
    const auto width = static_cast<std::uint32_t>(std::min<LONG>(measure.right + 2 * padding, maxWidth));
    const auto height = static_cast<std::uint32_t>(measure.bottom + 2 * padding);
    BITMAPINFO info{};
    info.bmiHeader = { sizeof(BITMAPINFOHEADER), static_cast<LONG>(width), -static_cast<LONG>(height), 1, 32, BI_RGB, 0, 0, 0, 0, 0 };
    void* bits{};
    HBITMAP dib = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (dib && bits) {
        auto previousBitmap = SelectObject(dc, dib);
        auto* pixels = static_cast<std::uint32_t*>(bits);
        std::fill_n(pixels, std::size_t(width) * height, 0xFF181818U);
        SetTextColor(dc, RGB(245, 245, 245));
        SetBkMode(dc, TRANSPARENT);
        RECT area{ padding, padding, static_cast<LONG>(width) - padding, static_cast<LONG>(height) - padding };
        DrawTextW(dc, text.c_str(), static_cast<int>(text.size()), &area, DT_LEFT | DT_NOPREFIX);
        GdiFlush();
        bitmap.pixels.assign(pixels, pixels + std::size_t(width) * height);
        for (auto& pixel : bitmap.pixels) pixel |= 0xFF000000U;  // GDI leaves alpha undefined
        bitmap.width = width;
        bitmap.height = height;
        SelectObject(dc, previousBitmap);
    }
    if (dib) DeleteObject(dib);
    if (font) { SelectObject(dc, previousFont); DeleteObject(font); }
    DeleteDC(dc);
    return bitmap;
}
