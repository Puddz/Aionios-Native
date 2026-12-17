// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <windows.h>
#include <chrono>
#include <vector>
#include <nxrt/tex_patch.h>
#include <nxrt/log.h>

namespace xc3::title {

// English edition ribbon. Match just the lettering strip, leaving the logo,
// end ornaments and any differently branded or localised texture alone.
// Block alignment through mip 3 keeps the text legible at smaller sizes.
inline constexpr nxrt::gfx::Bc7Match strip{1912, 376, 288, 256, 1344, 96, 0x6a6d7830dba3c048ull};

inline std::vector<uint8_t> lettering() {
    // Rasterise the system font at high resolution, then fit its ink bounds
    // (including the italic overhang) into the centre of the red gradient.
    constexpr int width = 6144, height = 512;
    BITMAPINFO info{};
    info.bmiHeader = {sizeof(BITMAPINFOHEADER), width, -height, 1, 32, BI_RGB};
    HDC dc = CreateCompatibleDC(nullptr);
    if (!dc) return {};
    void* bits = nullptr;
    HBITMAP bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    HFONT font = CreateFontW(-384, 0, 0, 0, FW_BLACK, TRUE, FALSE, FALSE, DEFAULT_CHARSET,
                             OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY,
                             DEFAULT_PITCH, L"Arial Black");
    std::vector<uint8_t> result;
    if (bitmap && font && SelectObject(dc, bitmap) && SelectObject(dc, font)) {
        PatBlt(dc, 0, 0, width, height, BLACKNESS);
        SetTextColor(dc, RGB(255,255,255));
        SetBkColor(dc, RGB(0,0,0));
        constexpr wchar_t label[] = L"Aionios Native Edition";
        const bool ok = TextOutW(dc, 64, 0, label, ARRAYSIZE(label) - 1);
        GdiFlush();
        auto ink = [bits](int x, int y) { return static_cast<const uint8_t*>(bits)[4 * (y * width + x)]; };
        int left = width, right = 0, top = height, bottom = 0;
        for (int y = 0; ok && y < height; ++y) {
            for (int x = 0; x < width; ++x) {
                if (!ink(x, y)) continue;
                if (x < left) left = x;
                if (x >= right) right = x + 1;
                if (y < top) top = y;
                if (y >= bottom) bottom = y + 1;
            }
        }
        if (right > left && bottom > top && right < width && bottom < height) {
            result.resize(strip.w * strip.h * 4);
            for (int y = 0; y < int(strip.h); ++y) {
                for (int x = 0; x < int(strip.w); ++x) {
                    int sum = 0;
                    if (x >= 32 && x < 1304 && y >= 6 && y < 86) {
                        for (int j = 0; j < 4; ++j)
                            for (int i = 0; i < 4; ++i)
                                sum += ink(left + ((x - 32) * 4 + i) * (right - left) / (1272 * 4),
                                           top + ((y - 6) * 4 + j) * (bottom - top) / (80 * 4));
                    }
                    const int alpha = (sum + 8) / 16;
                    const int red = 242 - (y + 1) / 2;
                    auto* pixel = result.data() + 4 * (y * strip.w + x);
                    pixel[0] = uint8_t(red + (255 - red) * alpha / 255);
                    pixel[1] = pixel[2] = uint8_t(alpha);
                    pixel[3] = 255;
                }
            }
        }
    }
    DeleteDC(dc);
    if (bitmap) DeleteObject(bitmap);
    if (font) DeleteObject(font);
    return result;
}

inline void tick() {
    using namespace std::chrono;
    static steady_clock::time_point next;
    const auto now = steady_clock::now();
    if (now < next) return;
    next = now + milliseconds(200);
    static const auto pixels = lettering();
    static std::vector<uint32_t> checked;
    if (!pixels.empty() && nxrt::gfx::texture_patch_bc7_matching(strip, pixels.data(), &checked))
        NXLOG_I("xc3.title", "Applied Aionios Native Edition banner");
}
}  // namespace xc3::title
