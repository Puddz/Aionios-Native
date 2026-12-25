// SPDX-License-Identifier: GPL-3.0-or-later
// The ribbon under the title screen's logo ([xc3] title_banner): "Aionios Native Edition" (the default), the game's own "Nintendo Switch 2
// Edition", or none, which leaves the logo as it is on the first Switch: also as large as there (GitHub issue #29).
//
// The ribbon is a picture of its own, one for each language (menu/image/mnu001_cont01*.wilay, BC7, 1912x376). There are three drawings of
// it, told apart by a hash of the blocks its lettering covers, so a picture from a mod is left alone. The logo's subtitle, which the
// Japanese, Chinese and Korean versions have, is in the same picture above the ribbon and is never touched. The game's own blocks are kept
// while it runs, so another choice in the F1 menu applies at once.
#pragma once
#include <windows.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include <nxrt/config.h>
#include <nxrt/log.h>
#include <nxrt/tex_patch.h>

namespace xc3::title {

enum Banner : int { kAionios, kSwitch2, kNone, kBanners };

// The game drew its logo smaller to make room for the ribbon. On the first Switch it is 1.2 times the size, a point p of it at 1.2 * p + (x, y)
// in units of the 1920 x 1080 screen (matched against a picture of that title screen, to about a pixel).
struct LogoPlace { float scale = 1.0f, x = 0.0f, y = 0.0f; };
inline constexpr LogoPlace kFirstSwitch{1.2f, -106.0f, 16.0f};

inline Banner banner_of(const std::string &value) {
    return value == "switch2" ? kSwitch2 : value == "none" ? kNone : kAionios;
}

namespace detail {

using Levels = std::vector<nxrt::gfx::Bc7Level>;

constexpr uint32_t kWidth = 1912, kHeight = 376;
constexpr int kNvnFormatBptcUnorm = 0x4d;  // NVN_FORMAT_BPTC_UNORM (77)

struct Ribbon {
    const char *name;
    uint32_t top;                       // everything from this row down is the ribbon (whole blocks down to an eighth of the size)
    nxrt::gfx::Bc7Match strip;          // where the lettering goes: the red between the ornaments, and the game's blocks there
    int x, y, w, h;                     // the letters in it
    double red, fall;                   // its gradient: the red of the first row, and how much it loses each row
};
using Ribbons = std::array<Ribbon, 3>;
constexpr Ribbons kRibbons{{
    {"Western", 224, {kWidth, kHeight, 288, 256, 1344, 96, 0x6a6d7830dba3c048ull}, 32, 6, 1272, 80, 242.0, 0.5},
    {"Japanese and Chinese", 192, {kWidth, kHeight, 208, 240, 1504, 112, 0x010f591453d02705ull}, 48, 11, 1400, 88, 244.5, 0.463},
    {"Korean", 224, {kWidth, kHeight, 272, 256, 1376, 96, 0x4c510f653ecdced4ull}, 40, 4, 1288, 81, 241.5, 0.5},
}};

// The strip with the port's lettering, straight-alpha RGBA. Empty: no such font.
inline std::vector<uint8_t> lettering(const Ribbon &r) {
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
            const int w = static_cast<int>(r.strip.w), h = static_cast<int>(r.strip.h);
            result.resize(static_cast<size_t>(w) * h * 4);
            for (int y = 0; y < h; ++y) {
                const int red = static_cast<int>(r.red - r.fall * y);
                for (int x = 0; x < w; ++x) {
                    int sum = 0;
                    if (x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h) {
                        for (int j = 0; j < 4; ++j)
                            for (int i = 0; i < 4; ++i)
                                sum += ink(left + ((x - r.x) * 4 + i) * (right - left) / (r.w * 4),
                                           top + ((y - r.y) * 4 + j) * (bottom - top) / (r.h * 4));
                    }
                    const int alpha = (sum + 8) / 16;
                    auto* pixel = result.data() + 4 * (static_cast<size_t>(y) * w + x);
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

// FNV-1a 64 over the strip's blocks, row by row (as nxrt::gfx::Bc7Match).
inline uint64_t strip_hash(const Levels &levels, const nxrt::gfx::Bc7Match &m) {
    uint64_t hash = 0xcbf29ce484222325ull;
    if (levels.empty() || levels[0].width != m.width || levels[0].height != m.height) return 0;
    for (uint32_t y = m.y / 4; y < (m.y + m.h) / 4; ++y) {
        const uint8_t *row = &levels[0].blocks[(static_cast<size_t>(y) * (m.width / 4) + m.x / 4) * 16];
        for (size_t i = 0; i < static_cast<size_t>(m.w / 4) * 16; ++i) hash = (hash ^ row[i]) * 0x100000001b3ull;
    }
    return hash;
}

// The picture without its ribbon: transparent blocks from row `top` of level 0 down, on every level.
inline Levels without_ribbon(Levels levels, uint32_t top) {
    constexpr uint8_t clear[16] = {0x40};  // BC7 mode 6 with every endpoint and index 0
    for (size_t l = 0; l < levels.size(); ++l) {
        auto &level = levels[l];
        const size_t from = static_cast<size_t>((top >> l) / 4) * (level.width / 4) * 16;
        for (size_t at = from; at < level.blocks.size(); at += 16) std::memcpy(&level.blocks[at], clear, 16);
    }
    return levels;
}

class Watcher {
public:
    explicit Watcher(const Ribbons &ribbons = kRibbons) : ribbons_(ribbons) {}

    // Looks for the picture among the textures of its size. A texture is looked at once, after the game has drawn with it. Before that it is
    // only known by its lettering (`coming`): the glow the logo comes in with is drawn first, and has to stand where the logo will.
    void look() {
        static const nxrt::gfx::TexShape shape{kNvnFormatBptcUnorm, kWidth, kHeight};
        bool coming = false;
        for (const auto &t : nxrt::gfx::texture_hash_prefixes(&shape, 1, 16, &seen_)) {
            if (!t.uploaded) {
                if (t.id != coming_ || !coming_known_) {
                    Levels now;
                    coming_ = t.id;
                    coming_known_ = nxrt::gfx::texture_read_bc7_levels(t.id, &now, true) &&
                        std::any_of(ribbons_.begin(), ribbons_.end(), [&](const Ribbon &r) { return strip_hash(now, r.strip) == r.strip.hash; });
                }
                coming |= coming_known_;
                continue;
            }
            decided_ = true;
            seen_.insert(std::upper_bound(seen_.begin(), seen_.end(), t.key()), t.key());
            Levels now;
            if (!nxrt::gfx::texture_read_bc7_levels(t.id, &now, true)) continue;
            for (size_t r = 0; r < ribbons_.size(); ++r) {
                auto &own = pictures_[r];
                if (own[kSwitch2].empty() && strip_hash(now, ribbons_[r].strip) == ribbons_[r].strip.hash) own[kSwitch2] = now;
                if (holds(r, now) == kBanners) continue;
                textures_.push_back({t.id, r});
                break;
            }
        }
        if (!coming) coming_known_ = false;
    }

    void update(Banner want) {
        want_ = want;
        for (auto &t : textures_)
            if (t.applied != want && !put(t, want)) t.lost = true;
        std::erase_if(textures_, [](const Tracked &t) { return t.lost; });
    }

    // The ribbon was taken away by the port, or will be as soon as the game has drawn the logo: not so for a logo from a mod.
    bool bare() const {
        return (want_ == kNone && coming_known_) || std::any_of(textures_.begin(), textures_.end(), [](const Tracked &t) { return t.applied == kNone; });
    }

    // On a title screen that has just come up: true until it is known whose logo that is.
    bool waiting(bool title_up) {
        if (!title_up) decided_ = false;
        return title_up && !decided_ && !coming_known_;
    }

private:
    struct Tracked {
        uint32_t id = 0;
        size_t ribbon = 0;
        Banner applied = kBanners;      // not known yet
        bool lost = false;
    };

    // Which of the ribbon's pictures that is; kBanners: none of them.
    Banner holds(size_t ribbon, const Levels &now) const {
        for (int b = 0; b < kBanners; ++b) {
            const Levels &own = pictures_[ribbon][b];
            if (!own.empty() && !now.empty() && own[0].blocks == now[0].blocks) return static_cast<Banner>(b);
        }
        return kBanners;
    }

    bool put(Tracked &t, Banner want) {
        const Ribbon &ribbon = ribbons_[t.ribbon];
        auto &own = pictures_[t.ribbon];
        Levels now;
        // The game may have put something else into that storage since the last look.
        if (!nxrt::gfx::texture_read_bc7_levels(t.id, &now, true)) return false;
        const Banner has = holds(t.ribbon, now);
        if (has == kBanners) return false;
        t.applied = want;
        if (has == want) return true;
        if (want == kNone && own[want].empty()) own[want] = without_ribbon(own[kSwitch2], ribbon.top);
        if (!own[want].empty()) {
            if (!nxrt::gfx::texture_write_bc7_levels(t.id, own[want])) return false;
        } else {
            if (has != kSwitch2 && !nxrt::gfx::texture_write_bc7_levels(t.id, own[kSwitch2])) return false;
            const auto pixels = lettering(ribbon);
            if (pixels.empty()) return true;    // no such font: the game's own
            if (nxrt::gfx::texture_patch_bc7_matching(ribbon.strip, pixels.data(), nullptr) <= 0 ||
                !nxrt::gfx::texture_read_bc7_levels(t.id, &own[want], true)) return false;
        }
        static constexpr const char *kNames[] = {"Aionios Native Edition", "the game's own", "none"};
        NXLOG_I("xc3.title", "title banner: %s (%s picture)", kNames[want], ribbon.name);
        return true;
    }

    Ribbons ribbons_;
    std::array<std::array<Levels, kBanners>, std::tuple_size_v<Ribbons>> pictures_;   // by ribbon and choice, made when they are first needed (the game shows one language while it runs)
    std::vector<Tracked> textures_;
    std::vector<uint64_t> seen_;
    Banner want_ = kAionios;
    uint32_t coming_ = 0;           // the texture not drawn with yet that was looked at last, and whether it holds the game's own logo
    bool coming_known_ = false;
    bool decided_ = false;          // a logo has been drawn since the title screen came up
};

}  // namespace detail

// Run on the game's frame gate; `title_up`: the title screen's layout is there. True while the logo stands there without a ribbon.
inline bool tick(bool title_up) {
    using namespace std::chrono;
    static steady_clock::time_point next;
    static bool bare = false;
    static detail::Watcher watcher;
    const auto now = steady_clock::now();
    // Every frame until the logo is known: 200 ms late, its glow had already begun at the game's own place.
    if (!watcher.waiting(title_up) && now < next) return bare;
    next = now + milliseconds(200);
    watcher.look();
    watcher.update(banner_of(nxrt::config_get_str("xc3", "title_banner", "aionios")));
    return bare = watcher.bare();
}
}  // namespace xc3::title
