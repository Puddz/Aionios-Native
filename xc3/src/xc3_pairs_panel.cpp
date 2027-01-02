// SPDX-License-Identifier: GPL-3.0-or-later
// The Interlink pairs beside the Arts while a hero leads ([xc3] hero_palette = interlink; xc3_tactics.cpp has what it does). Drawn in the manner
// of Future Redeemed's Unity Combos (GitHub issue #69): a band with a gold line that ends at a medallion, three of them along a streak of light.
// Every shape is drawn here. The faces are the ones the party's HP list shows, read from the player's own game files while the game runs;
// without them the medallion holds a ring.
#include <algorithm>
#include <atomic>
#include <cmath>
#include <filesystem>
#include <iterator>
#include <numbers>
#include <optional>
#include <string>
#include <thread>

#include "combat/portraits.hpp"
#include "nxrt/abi.h"
#include "nxrt/config.h"
#include "nxrt/hooks.h"
#include "nxrt/hud_parts.h"
#include "nxrt/log.h"
#include "nxrt/overlay.h"
#include "nxrt/play.h"
#include "xc3_tactics.h"

namespace {
namespace hud = nxrt::hud;
using combat::xc3::Portraits;
constexpr float kTau = 2.0f * std::numbers::pi_v<float>;

// The party's HP list asks for each member's picture here: W20 the member (1 Noah to 6 Sena), W0 the picture that fits the story and the outfit.
constexpr uint64_t kPartyPortrait = 0x92c6d4;
std::atomic<uint32_t> g_cell[6]{~0u, ~0u, ~0u, ~0u, ~0u, ~0u};

std::atomic<bool> g_loading{false}, g_loaded{false};
std::optional<Portraits> g_faces;   // the loader's until g_loaded, then the presenting thread's
uint64_t g_texture = 0;

void load_faces() {
    if (g_loading.exchange(true)) return;
    try {
        const std::string dir = nxrt::config_get_str("aoc", "dir", "game/dlc");
        if (dir.empty()) return;
        const auto root = std::filesystem::absolute(std::filesystem::path(std::u8string(dir.begin(), dir.end()))) / "010074f013263009" / "romfs";
        std::thread([root] {
            g_faces = Portraits::load(root);
            if (!g_faces) NXLOG_W("xc3", "Interlink pairs: no portraits found, drawn without them");
            g_loaded.store(true, std::memory_order_release);
        }).detach();
    } catch (...) {}
}

bool faces_ready() {
    if (!g_loaded.load(std::memory_order_acquire) || !g_faces) return false;
    if (!g_texture) {
        g_texture = nxrt::play::create_hud_texture_bc7(Portraits::width, Portraits::height, g_faces->bc7.data(), g_faces->bc7.size());
        std::vector<uint8_t>().swap(g_faces->bc7);
        if (!g_texture) g_faces.reset();
    }
    return g_texture != 0;
}

struct Painter {
    const nxrt::gfx::HudCanvas& c;
    float x, y, s, opacity;   // where the panel's corner is, and how large one unit of a 1080-high HUD

    uint32_t ink(uint32_t rgba, float k = 1.0f) const { return (rgba & ~255u) | uint32_t((rgba & 255) * opacity * k); }
    float X(float u) const { return x + u * s; }
    float Y(float v) const { return y + v * s; }

    void streak() const {   // wide and faint to narrow and bright; comes in from the upper left, goes out at the lower right
        constexpr float ax = 130, ay = -16, bx = 440, by = 183, ex = 575, ey = 269;
        constexpr struct { float w; uint32_t in, out; } layers[] = {
            {24, 0xff5a1600, 0xff5a1630}, {15, 0xff6a1c00, 0xff6a1c50}, {8, 0xff8a2c00, 0xff8a2ca0}, {3.5f, 0xffd08000, 0xffd080e8}};
        for (const auto& l : layers) {
            const float a[] = {X(ax), Y(ay), X(bx + 0.54f * l.w), Y(by - 0.84f * l.w), X(bx - 0.54f * l.w), Y(by + 0.84f * l.w)};
            const float b[] = {X(bx - 0.54f * l.w), Y(by + 0.84f * l.w), X(bx + 0.54f * l.w), Y(by - 0.84f * l.w), X(ex), Y(ey)};
            c.convex_poly_hgrad(a, 3, X(ax), X(bx), ink(l.in), ink(l.out));
            c.convex_poly_hgrad(b, 3, X(bx), X(ex), ink(l.out), ink(l.in));
        }
    }

    // One half of the medallion: a row of the picture for each row of pixels, as wide as the circle is there.
    void half_face(const Portraits::Rect& uv, float cx, float cy, float r, bool right, uint32_t tint) const {
        const int rows = std::clamp(int(std::ceil(2 * r)), 8, 160);
        const float h = 2 * r / rows, uw = uv.u1 - uv.u0, vh = uv.v1 - uv.v0;
        constexpr float mx = 0.52f, my = 0.55f, part = 0.80f;   // the middle of the face in its picture, and how much of the height is used
        const auto u = [&](float dx) { return uv.u0 + uw * (mx + 0.5f * part * ((right ? dx : dx + r) / r - 0.5f)); };
        const auto v = [&](int row) { return uv.v0 + vh * (my + part * (float(row) / rows - 0.5f)); };
        for (int i = 0; i < rows; ++i) {
            const float y0 = -r + i * h, mid = y0 + 0.5f * h, w = std::sqrt(std::max(0.0f, r * r - mid * mid));
            const float x0 = right ? 0.0f : -w, x1 = right ? w : 0.0f;
            c.image(g_texture, cx + x0, cy + y0, cx + x1, cy + y0 + h, u(x0), v(i), u(x1), v(i + 1), tint);
        }
    }

    // Both have been in the party's HP list: until then a pair that cannot link stays without names and faces (a hero can lead early with a cheat).
    static bool met(int pair) {
        return g_cell[2 * pair].load(std::memory_order_relaxed) != ~0u && g_cell[2 * pair + 1].load(std::memory_order_relaxed) != ~0u;
    }

    void medallion(float u, float v, int pair, bool present, bool active) const {
        const float cx = X(u), cy = Y(v), r = kRadius * s;
        const float lit = active ? 1.0f : present ? 0.62f : 0.0f;
        for (int i = 3; i > 0 && present; --i) c.circle(cx, cy, r + 1.6f * i * s, ink(active ? 0xff9a30ff : 0xff6a20ff, 0.34f * lit / i), 3.2f * s);
        c.circle_filled(cx, cy, r, ink(0x240b07f4));
        const float inner = 0.76f * r;
        std::optional<Portraits::Rect> face[2];
        if ((present || met(pair)) && faces_ready())
            for (int i = 0; i < 2; ++i) {
                const uint32_t who = uint32_t(2 * pair + i);
                face[i] = g_faces->uv(who + 1, g_cell[who].load(std::memory_order_relaxed));
                if (!face[i]) face[i] = g_faces->uv(who + 1);
            }
        if (face[0] && face[1]) {
            c.circle_filled(cx, cy, inner, ink(active ? 0xb8481cff : 0x6a2415ff));
            const uint32_t tint = ink(active ? 0xffffffff : present ? 0xe8dcd6ff : 0x6e4a42ff);
            half_face(*face[0], cx, cy, inner, false, tint);
            half_face(*face[1], cx, cy, inner, true, tint);
        } else {   // a ring that does not quite close
            c.circle_filled(cx, cy, inner, ink(active ? 0xb8381cff : present ? 0x74200fff : 0x3a140dff));
            float arc[2 * 22];
            for (int i = 0; i < 22; ++i) {
                const float a = kTau * (0.80f + 0.90f * i / 21);
                arc[2 * i] = cx + 0.5f * r * std::cos(a);
                arc[2 * i + 1] = cy + 0.5f * r * std::sin(a);
            }
            c.polyline(arc, 22, ink(0xfff2e4ff, present ? 1.0f : 0.35f), false, 4 * s);
        }
        const uint32_t gold = active ? 0xffc862ff : present ? 0xe98a3cff : 0x7a4230ff;
        c.circle(cx, cy, inner, ink(active ? 0xc25a1cff : 0x5c2212ff), 1.8f * s);
        constexpr int dots = 20;
        for (int i = 0; i < dots; ++i) {
            const float a = kTau * i / dots, q = 0.86f * r, d = 1.5f * s;
            const float px = cx + q * std::cos(a), py = cy + q * std::sin(a);
            c.rect_filled(px - d, py - d, px + d, py + d, ink(gold, 0.85f));
        }
        c.circle(cx, cy, r, ink(gold), 2.6f * s);
    }

    void button(float u, float v, int pair, bool present) const {   // up, down, left
        const float cx = X(u), cy = Y(v), dx = pair == 2 ? -s : 0.0f, dy = pair == 0 ? -s : pair == 1 ? s : 0.0f, k = present ? 1.0f : 0.5f;
        c.circle_filled(cx, cy, 16.5f * s, ink(0x240b07ff, 0.8f * k));
        c.circle_filled(cx, cy, 14.5f * s, ink(0xfff4eaff, k));
        c.triangle_filled(cx + 8 * dx, cy + 8 * dy, cx - 5 * dx + 8 * dy, cy - 5 * dy - 8 * dx, cx - 5 * dx - 8 * dy, cy - 5 * dy + 8 * dx, ink(0x7c2f14ff, k));
    }

    void text_right(float u, float v, float size, uint32_t rgba, const char* text) const {
        float w = 0, h = 0;
        c.measure_text(size * s, text, &w, &h);
        // the outline is four copies of the text over each other: each only as strong as makes them fade with the rest
        const uint32_t each = uint32_t(255 * (1.0f - std::pow(1.0f - 0.98f * opacity, 0.25f)));
        c.text_outlined(X(u) - w, Y(v) - 0.5f * h, size * s, ink(rgba), 0x2c0c0500 | each, text);
    }

    void entry(int i, unsigned status, bool zh) const {
        static constexpr const char* names[] = {"Noah & Mio", "Eunie & Taion", "Lanz & Sena"};
        static constexpr const char* names_zh[] = {"诺亚 & 弥央", "优妮 & 泰恩", "兰兹 & 圣奈"};
        static constexpr const char* levels[] = {"Lv 0", "Lv 1", "Lv 2", "Lv 3"};
        const bool present = status != 0, active = status & 8;
        const float v = 29 + 76.0f * i, mu = i == 1 ? 426.0f : 476.0f, end = mu - kRadius - 3;   // the middle one stands further left
        const float k = present ? 1.0f : 0.5f;
        // the name's band, its right edge cut at a slant, and a fainter one for the second line
        const float upper[] = {X(kFade), Y(v - 37), X(end - 36), Y(v - 37), X(end), Y(v), X(kFade), Y(v)};
        const float lower[] = {X(kFade), Y(v), X(end), Y(v), X(end - 12), Y(v + 32), X(kFade), Y(v + 32)};
        const auto band = [&](const float (&body)[8], float top, float bottom, uint32_t colour) {   // clear at the left end, full from kFade on
            constexpr float part[] = {0.0f, 0.26f, 0.74f, 1.0f};   // in three steps, so that neither end of the fading shows
            const auto at = [&](int n) { return (colour & ~255u) | uint32_t((colour & 255) * part[n]); };
            for (int n = 0; n < 3; ++n) c.rect_filled_hgrad(X(kFade * n / 3), Y(top), X(kFade * (n + 1) / 3), Y(bottom), at(n), at(n + 1));
            c.convex_poly_hgrad(body, 4, X(kFade), X(end), colour, colour);
        };
        band(upper, v - 37, v, ink(active ? 0xa83a0cec : present ? 0x4c150ce0 : 0x35130dd0));
        band(lower, v, v + 32, ink(active ? 0x6e240bd0 : 0x2c0c07c0));
        const uint32_t gold = active ? 0xffd070ff : 0xe89038ff;
        for (const float w : {3.2f, 1.1f}) {   // the glow of the line, then the line
            const float line[] = {X(0), Y(v - w), X(end), Y(v - w), X(end), Y(v + w), X(0), Y(v + w)};
            c.convex_poly_hgrad(line, 4, X(0), X(end), ink(gold & ~255u), ink(gold, w > 2 ? 0.35f * k : k));
        }
        medallion(mu, v, i, present, active);
        if (present) c.circle_filled(X(end), Y(v), 6.5f * s, ink(0xff9a30ff, 0.4f));
        c.circle_filled(X(end), Y(v), 3.6f * s, ink(active ? 0xfff4c0ff : 0xffcf78ff, k));
        button(mu + kRadius + 22, v, i, present);
        const uint32_t white = active ? 0xffecb8ff : present ? 0xfff6eeff : 0xac958aff;
        text_right(end - 42, v - 19, 30, white, !present && !met(i) ? "--" : zh ? names_zh[i] : names[i]);
        const char* state = active ? (zh ? "连结中" : "Linked") : present ? (zh ? "未连结" : "Inactive") : (zh ? "不可用" : "Unavailable");
        text_right(end - 22, v + 16, 25, white, present ? levels[status & 3] : state);
        if (present) text_right(end - 96, v + 16, 23, active ? 0xffc862ff : 0xecd2c4ff, state);
    }

    static constexpr float kRadius = 34, kFade = 195;
};
}  // namespace

// From a snapshot: the presenting thread never follows a guest pointer.
void xc3_draw_pairs(const nxrt::gfx::HudCanvas& canvas, bool zh, const hud::Root& root) {
    const uint32_t pairs = xc3_hero_pairs();
    if (!pairs || root.hidden || hud::chain() || !hud::battle()) return;
    const auto pic = hud::picture(), view = hud::view();
    if (view.w <= 0 || view.h <= 0) return;
    load_faces();
    const float sx = pic.w * canvas.width / view.w, sy = pic.h * canvas.height / view.h;
    const Painter p{canvas, pic.x * canvas.width + (root.x + root.scale * 194 - view.x) * sx,
                    pic.y * canvas.height + (root.y + root.scale * 793 - view.y) * sy, sy * root.scale, root.opacity};
    p.streak();
    for (int i = 0; i < 3; ++i) p.entry(i, (pairs >> (8 * i)) & 15, zh);
}

void xc3_pairs_panel_install(uint64_t base) {
    nxrt::hook_add_inline(base + kPartyPortrait, [](Ctx* c, uint64_t, void*) {
        const uint32_t who = uint32_t(c->x[20]) - 1;
        if (who < std::size(g_cell)) g_cell[who].store(uint32_t(c->x[0]), std::memory_order_relaxed);
    });
}
