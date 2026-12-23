// SPDX-License-Identifier: GPL-3.0-or-later
// The button icons of an Xbox and a PlayStation controller, drawn in the style of Xenoblade Chronicles 3's own: a plain solid shape with
// the letters cut out. Everything here is drawn from the numbers below; there is no picture and nothing of the game's.
//
// Unit: a face button's disc is 104 units across, as in the game's largest sheet. The origin is the middle of the icon, y points down.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace xc3::prompts::art {

enum class Label : uint8_t {
    A, B, X, Y, LB, RB, LT, RT, View, Menu,
    Cross, Circle, Square, Triangle, L1, R1, L2, R2, Create, Options,
};

struct Pt { float x, y; };

// ---- shapes: signed distance to the outline, negative inside ----------------------------------------------------------------------------

inline float round_box(Pt p, float hw, float hh, float tl, float tr) {
    const float r = p.y > 0 ? 0.0f : (p.x < 0 ? tl : tr);     // the lower corners are square
    const float qx = std::fabs(p.x) - hw + r, qy = std::fabs(p.y) - hh + r;
    return std::hypot((std::max)(qx, 0.0f), (std::max)(qy, 0.0f)) + (std::min)((std::max)(qx, qy), 0.0f) - r;
}

// The outlines are the game's: a disc for a face button, + and -, and the four shapes of L, R, ZL and ZR.
inline float outline(Label l, Pt p) {
    switch (l) {
        case Label::LB: case Label::L1: return round_box(p, 53.2f, 46.4f, 32.0f, 0.0f);
        case Label::RB: case Label::R1: return round_box(p, 53.2f, 46.4f, 0.0f, 32.0f);
        case Label::LT: case Label::L2: return round_box(p, 52.5f, 52.5f, 52.0f, 23.0f);
        case Label::RT: case Label::R2: return round_box(p, 52.5f, 52.5f, 23.0f, 52.0f);
        default: return std::hypot(p.x, p.y) - 52.0f;
    }
}

// ---- strokes: is the point on one? ------------------------------------------------------------------------------------------------------

inline bool box(Pt p, float x0, float y0, float x1, float y1) { return p.x >= x0 && p.x <= x1 && p.y >= y0 && p.y <= y1; }

// A bar of half width hw round the line a-b, going on past both ends: the caller cuts it off.
inline bool line(Pt p, Pt a, Pt b, float hw) {
    const float dx = b.x - a.x, dy = b.y - a.y;
    return std::fabs((p.x - a.x) * dy - (p.y - a.y) * dx) <= hw * std::hypot(dx, dy);
}

inline bool segment(Pt p, Pt a, Pt b, float hw) {       // round ends
    const float dx = b.x - a.x, dy = b.y - a.y;
    const float t = std::clamp(((p.x - a.x) * dx + (p.y - a.y) * dy) / (dx * dx + dy * dy), 0.0f, 1.0f);
    return std::hypot(p.x - a.x - dx * t, p.y - a.y - dy * t) <= hw;
}

inline bool ring(Pt p, Pt c, float r, float hw) { return std::fabs(std::hypot(p.x - c.x, p.y - c.y) - r) <= hw; }

// Width of a character that is h high, and the character itself with its upper left corner at (x, y), strokes t thick.
inline float char_width(char c, float h) {
    switch (c) {
        case 'L': return 0.57f * h;
        case 'T': return 0.70f * h;
        case 'B': return 0.66f * h;
        case 'R': return 0.70f * h;
        case 'Y': return 0.88f * h;
        case '1': return 0.36f * h;
        case '2': return 0.60f * h;
        default: return 0.91f * h;      // A, X
    }
}

inline bool character(char c, Pt p, float x, float y, float h, float t) {
    const float w = char_width(c, h), hw = t / 2;
    p.x -= x;
    p.y -= y;
    if (!box(p, 0, 0, w, h)) return false;
    const float mid = w / 2;
    // The bowl of a B or an R: two bars from the stem and the right half of a ring between them.
    auto bowl = [&](float top, float bottom, float right) {
        const float r = (bottom - top) / 2, cx = right - hw - r;
        if (p.x <= cx) return box(p, 0, top - hw, cx, top + hw) || box(p, 0, bottom - hw, cx, bottom + hw);
        return ring(p, {cx, (top + bottom) / 2}, r, hw);
    };
    switch (c) {
        case 'L': return p.x <= t || p.y >= h - t;
        case 'T': return p.y <= t || std::fabs(p.x - mid) <= hw;
        case 'B': return p.x <= t || bowl(hw, 0.47f * h, 0.92f * w) || bowl(0.47f * h, h - hw, w);
        case 'R': return p.x <= t || bowl(hw, 0.54f * h, 0.93f * w) ||
                         (p.y >= 0.54f * h && line(p, {0.45f * w, 0.54f * h}, {w - 0.62f * t, h}, hw));
        case 'A': return line(p, {mid, 0.02f * h}, {0.60f * t, h}, hw) || line(p, {mid, 0.02f * h}, {w - 0.60f * t, h}, hw) ||
                         (box(p, 0, 0.62f * h, w, 0.62f * h + 0.92f * t) && std::fabs(p.x - mid) <= mid * p.y / h);
        case 'X': return line(p, {0.72f * t, 0}, {w - 0.60f * t, h}, hw) || line(p, {w - 0.72f * t, 0}, {0.60f * t, h}, hw);
        case 'Y': return (p.y >= 0.48f * h && std::fabs(p.x - mid) <= hw) ||
                         (p.y <= 0.62f * h && line(p, {p.x < mid ? 0.60f * t : w - 0.60f * t, 0}, {mid, 0.58f * h}, hw));
        case '1': return p.x >= w - t || (p.y <= 0.34f * h && line(p, {w - 0.4f * t, 0.02f * h}, {0, 0.24f * h}, hw));
        case '2': {
            const float r = mid - hw;
            if (p.y >= h - t) return true;
            // The arc ends 40 degrees below its middle on the right; from there a straight stroke runs to the lower left corner.
            const Pt end{mid + r * 0.766f, hw + r + r * 0.643f};
            if (p.y <= hw + r || (p.x > mid && p.y <= end.y)) return ring(p, {mid, hw + r}, r, hw) && (p.x > mid || p.y <= hw + r);
            return line(p, end, {0.62f * t, h - 0.5f * t}, hw) || std::hypot(p.x - end.x, p.y - end.y) <= hw;
        }
        default: return false;
    }
}

inline bool word(const char* s, Pt p, float h, float t, float gap, float dy) {
    const float w0 = char_width(s[0], h), w1 = s[1] ? char_width(s[1], h) + gap : 0.0f;
    const float x = -(w0 + w1) / 2, y = dy - h / 2;
    return character(s[0], p, x, y, h, t) || (s[1] && character(s[1], p, x + w0 + gap, y, h, t));
}

inline bool glyph(Label l, Pt p) {
    switch (l) {
        case Label::A: return word("A", p, 56, 9.5f, 0, 0);
        case Label::B: return word("B", p, 56, 9.5f, 0, 0);
        case Label::X: return word("X", p, 56, 9.5f, 0, 0);
        case Label::Y: return word("Y", p, 56, 9.5f, 0, 0);
        case Label::LB: return word("LB", p, 48, 8.6f, 7, 0);
        case Label::RB: return word("RB", p, 48, 8.6f, 6, 0);
        case Label::LT: return word("LT", p, 48, 8.6f, 1, 3);
        case Label::RT: return word("RT", p, 48, 8.6f, 2, 3);
        case Label::L1: return word("L1", p, 48, 8.6f, 5, 0);
        case Label::R1: return word("R1", p, 48, 8.6f, 5, 0);
        case Label::L2: return word("L2", p, 48, 8.6f, 5, 3);
        case Label::R2: return word("R2", p, 48, 8.6f, 5, 3);
        case Label::Menu: case Label::Options: {
            const float w = l == Label::Menu ? 26.0f : 23.0f, d = l == Label::Menu ? 17.0f : 14.0f, hh = l == Label::Menu ? 4.4f : 3.8f;
            return std::fabs(p.x) <= w && (std::fabs(p.y) <= hh || std::fabs(std::fabs(p.y) - d) <= hh);
        }
        case Label::View: {
            // Two overlapping windows, the front one lower and to the right.
            const bool front = box(p, -11, -7, 27, 21), front_in = box(p, -4, 0, 20, 14);
            const bool back = box(p, -27, -21, 11, 7) && !box(p, -20, -14, 4, 0) && !box(p, -16, -12, 32, 26);
            return (front && !front_in) || back;
        }
        case Label::Create:
            return segment(p, {0, -24}, {0, -4}, 4.4f) || segment(p, {-23, -15}, {-13, 2}, 4.4f) || segment(p, {23, -15}, {13, 2}, 4.4f) ||
                   (std::fabs(p.x) <= 17 && std::fabs(p.y - 18) <= 4.4f);
        case Label::Cross: return segment(p, {-21, -21}, {21, 21}, 5.4f) || segment(p, {-21, 21}, {21, -21}, 5.4f);
        case Label::Circle: return ring(p, {0, 0}, 23.0f, 5.4f);
        case Label::Square: return box(p, -25, -25, 25, 25) && !box(p, -14.6f, -14.6f, 14.6f, 14.6f);
        case Label::Triangle:
            return segment(p, {0, -25}, {25, 18}, 5.2f) || segment(p, {25, 18}, {-25, 18}, 5.2f) || segment(p, {-25, 18}, {0, -25}, 5.2f);
    }
    return false;
}

// How a picture of the game draws its icons.
struct Look {
    std::array<uint8_t, 3> solid;       // the shape's colour; the letters are holes in it
    std::array<uint8_t, 3> glow_color;  // the light round the shape and in the letters
    float rim = 0;                      // how strong that light is at the shape's rim (0: none), and
    float inside = 0;                   // in the letters
    float reach = 1, fall = 1;          // outside: rim * exp(-(distance / reach) ^ fall)
};

// One icon as w x h straight-alpha RGBA: its middle at (cx, cy), `scale` pixels to a unit.
inline std::vector<uint8_t> draw(Label l, const Look& look, uint32_t w, uint32_t h, float cx, float cy, float scale) {
    std::vector<uint8_t> out(static_cast<size_t>(w) * h * 4);
    const int n = scale < 0.6f ? 8 : 4;         // samples a side
    for (uint32_t y = 0; y < h; ++y) {
        for (uint32_t x = 0; x < w; ++x) {
            uint8_t* o = &out[(static_cast<size_t>(y) * w + x) * 4];
            const Pt mid{(static_cast<float>(x) + 0.5f - cx) / scale, (static_cast<float>(y) + 0.5f - cy) / scale};
            const float d = outline(l, mid);
            float cover = 0;
            if (d < 1.0f / scale) {
                int hits = 0;
                for (int k = 0; k < n * n; ++k) {
                    const Pt p{mid.x + ((static_cast<float>(k % n) + 0.5f) / n - 0.5f) / scale,
                               mid.y + ((static_cast<float>(k / n) + 0.5f) / n - 0.5f) / scale};
                    hits += outline(l, p) <= 0 && !glyph(l, p);
                }
                cover = static_cast<float>(hits) / static_cast<float>(n * n);
            }
            float a = cover;
            std::array<float, 3> c{float(look.solid[0]), float(look.solid[1]), float(look.solid[2])};
            if (look.rim > 0) {
                const float light = d <= 0 ? look.inside : look.rim * std::exp(-std::pow(d / look.reach, look.fall));
                a = cover + light * (1 - cover);
                if (a > 0)
                    for (int i = 0; i < 3; ++i) c[i] = (c[i] * cover + float(look.glow_color[i]) * light * (1 - cover)) / a;
            }
            for (int i = 0; i < 3; ++i) o[i] = static_cast<uint8_t>(std::clamp(c[i] + 0.5f, 0.0f, 255.0f));
            o[3] = static_cast<uint8_t>(a * 255.0f + 0.5f);
        }
    }
    return out;
}

}  // namespace xc3::prompts::art
