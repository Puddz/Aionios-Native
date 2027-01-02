// SPDX-License-Identifier: GPL-3.0-or-later
// The F1 side panel, see play_panel.h. draw() lays the page out and remembers what is where; input() reads the pad, keyboard and mouse
// against that. ImGui's own navigation stays off while it is open: its focus would need real widgets, and a row here changes its height.
#include "play_panel.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>

#include "imgui_internal.h"

namespace nxrt::play::panel {

extern const unsigned char kFontMedium[];       // cmake/gfx.cmake
extern const int kFontMediumSize;
extern const unsigned char kFontExtraBold[];
extern const int kFontExtraBoldSize;

namespace {

constexpr const char *kNameMedium = "menu-medium", *kNameBold = "menu-bold";

// ---- the layout, in units of a 720 high picture ----
constexpr float kRail = 78.0f, kEdge = 486.0f, kOwnEdge = 800.0f;     // the rail's right side, the panel's, and its with a page that draws itself
constexpr float kL = 104.0f, kR = 460.0f;                             // text
constexpr float kRowL = 88.0f, kRowR = 476.0f;                        // rows and the card
constexpr float kTop = 84.0f, kRow = 46.0f;

// ---- colours ----
constexpr ImU32 rgb(uint32_t c, int a = 255) { return IM_COL32((c >> 16) & 255, (c >> 8) & 255, c & 255, a); }
constexpr ImU32 kWhite = rgb(0xffffff), kSoft = rgb(0xb9c7cd), kDim = rgb(0x9fb0b8), kGold = rgb(0xf0b44a), kChanged = rgb(0xffc56b);
constexpr ImU32 kInk = rgb(0x18222b), kInkSoft = rgb(0x3d4a53), kInkDim = rgb(0x5b666d), kRust = rgb(0xb63f14), kFire = rgb(0xd9542f), kLine = rgb(0xc9c6ba);

struct Type {
    float size;                         // as in CSS: the em, in units
    bool bold = false;
};

enum class What : uint8_t { Block, Item, Stop, Ticks, Prev, Next, Track, Tile, Chip, ChipX, ChipAdd, Rail, Do, Bar, Yes, No };
struct Hit {
    float x0, y0, x1, y1;
    What what;
    int item = -1, n = 0;
    float a = 0.0f, b = 0.0f;           // a track's ends
    Action::Kind act = Action::Kind::Back;   // Do
};

struct Place { std::string focus; int sub = 0; float scroll = 0.0f; };

struct State {
    ImFont *medium = nullptr, *bold = nullptr;
    const ImFont* table_of = nullptr;
    std::array<bool, 0x2200> has{};

    float u = 1.0f, H = 720.0f;         // pixels per unit, the picture's height in units
    float size = 1.0f, ground = kGround;    // the size in use: a new one waits while a slider is held, so that it stays under the mouse
    bool fresh_size = true;             // just opened: nothing to wait for
    bool on_card = false;               // drawing on the light card, which is never see-through
    ImDrawList* dl = nullptr;
    std::vector<Hit> hits;
    std::vector<Item> items;            // of the last draw
    std::vector<float> top, high;
    int page = -1;
    int rail_on = 0;
    std::vector<int> rail;
    bool sub_page = false, own = false, typing = false, waits = false, can_restart = false, zh = false;
    std::map<int, Place> places;        // where the player was on each page
    std::string focus;
    int sub = 0;                        // the tile, or the key of a Keys item
    float scroll = 0.0f, scroll_to = 0.0f, content = 0.0f, view = 500.0f;
    bool follow = false;                // bring the focus into view
    float anchor = -1.0f;               // a clicked row: its place on the screen, kept while the rows above it change their height
    std::string drag;                   // the slider that is held
    float drag_a = 0.0f, drag_b = 1.0f, drag_t = -1.0f;
    bool bar = false;
    float bar_off = 0.0f;
    bool pad = false;                   // the last thing used: a pad, else keyboard and mouse
    ImVec2 mouse{-1.0f, -1.0f};
    bool quit_armed = false;
    float held[4]{};                    // seconds each direction is held: down, up, right, left
    double held_since = 0.0;            // left or right on a slider
    std::string dialog;                 // the one that was drawn
    bool dialog_yes = false;
    double opened = -1.0;
    MenuGlyphs glyphs;
    float edge = kEdge;
    int drawn_frame = -1;
    const ImGuiContext* ctx = nullptr;
} g;

// ---- text ----

void find_fonts() {
    g.medium = g.bold = nullptr;
    for (ImFont* f : ImGui::GetIO().Fonts->Fonts) {
        if (!f || f->Sources.Size == 0) continue;
        if (!std::strcmp(f->GetDebugName(), kNameMedium)) g.medium = f;
        else if (!std::strcmp(f->GetDebugName(), kNameBold)) g.bold = f;
    }
    if (!g.bold) g.bold = g.medium;
    if (g.medium && g.table_of != g.medium) {
        for (size_t c = 0; c < g.has.size(); ++c) g.has[c] = g.medium->IsGlyphInFont(static_cast<ImWchar>(c));
        g.has['\n'] = true;
        g.table_of = g.medium;
    }
}

bool covered_by_font(const char* b, const char* e) {
    while (b < e) {
        unsigned int c = 0;
        const int n = ImTextCharFromUtf8(&c, b, e);
        if (n <= 0) break;
        if (c >= g.has.size() || !g.has[c]) return false;
        b += n;
    }
    return true;
}

struct Face { ImFont* font; float px; bool faux; };
// Alegreya Sans where it has every character, else the overlay's font (Chinese, Japanese, a device's name), which has no bold.
Face face(Type t, const char* b, const char* e) {
    if (ImFont* f = t.bold ? g.bold : g.medium; f && covered_by_font(b, e)) return {f, t.size * 1.2f * g.u, false};
    return {ImGui::GetFont(), t.size * 1.06f * g.u, t.bold};
}

const char* end_of(const std::string& s) { return s.c_str() + s.size(); }

float width(Type t, const std::string& s) {
    if (s.empty()) return 0.0f;
    const Face f = face(t, s.c_str(), end_of(s));
    return f.font->CalcTextSizeA(f.px, FLT_MAX, 0.0f, s.c_str(), end_of(s)).x / g.u;
}

float ascent(const Face& f) {
    ImFontBaked* b = f.font->GetFontBaked(f.px);
    return b->Size > 0.0f ? b->Ascent * f.px / b->Size : f.px * 0.75f;
}

// ---- the ground, which can be made see-through ----

int ground_alpha(int a) {               // a: how solid this part is at kGround
    const float f = static_cast<float>(a);
    return static_cast<int>(std::lround(g.ground <= kGround ? f * g.ground / kGround : f + (255.0f - f) * (g.ground - kGround) / (1.0f - kGround)));
}

// The dark edge round light text and lines, which keeps them readable when the game shows through; 0: none is needed.
float edge_need() { return std::clamp((0.85f - g.ground) / 0.35f, 0.0f, 1.0f); }
ImU32 edge_colour(ImU32 c) {
    const float need = edge_need();
    if (need <= 0.0f || g.on_card || g.dl->VtxBuffer.Size > 50000) return 0;       // a draw list ends at 65536 points
    const ImVec4 v = ImGui::ColorConvertU32ToFloat4(c);
    if (0.3f * v.x + 0.59f * v.y + 0.11f * v.z < 0.5f) return 0;                    // dark text stands on something light
    return rgb(0x060b10, static_cast<int>(215.0f * need * std::min(1.0f, v.w * 1.5f)));
}

// A colour that has such an edge: the quiet greys are nearly white then, or they would be lost in the picture behind them.
ImU32 over_game(ImU32 c) {
    const ImVec4 v = ImGui::ColorConvertU32ToFloat4(c);
    if (std::max({v.x, v.y, v.z}) - std::min({v.x, v.y, v.z}) > 0.2f) return c;
    const float k = 0.75f * edge_need();
    return ImGui::ColorConvertFloat4ToU32(ImVec4(v.x + (1.0f - v.x) * k, v.y + (1.0f - v.y) * k, v.z + (1.0f - v.z) * k, v.w));
}

void glyphs(const Face& f, ImVec2 p, ImU32 col, const char* b, const char* e, float wrap = 0.0f) {
    if (const ImU32 dark = edge_colour(col)) {
        const float o = std::max(1.0f, 0.9f * g.u);
        for (const ImVec2 d : {ImVec2(-o, -o), ImVec2(o, -o), ImVec2(-o, o), ImVec2(o, o)}) g.dl->AddText(f.font, f.px, ImVec2(p.x + d.x, p.y + d.y), dark, b, e, wrap);
        col = over_game(col);
    }
    g.dl->AddText(f.font, f.px, p, col, b, e, wrap);
}

// One line on a baseline. align: 0 from x to the right, 1 ends at x, 0.5 around it.
void text(Type t, float x, float base, ImU32 col, const std::string& s, float align = 0.0f) {
    if (s.empty()) return;
    const Face f = face(t, s.c_str(), end_of(s));
    if (align > 0.0f) x -= align * f.font->CalcTextSizeA(f.px, FLT_MAX, 0.0f, s.c_str(), end_of(s)).x / g.u;
    const ImVec2 p(std::floor(x * g.u), std::floor(base * g.u - ascent(f)));
    glyphs(f, p, col, s.c_str(), end_of(s));
    if (f.faux) g.dl->AddText(f.font, f.px, ImVec2(p.x + std::max(1.0f, 0.4f * g.u), p.y), col, s.c_str(), end_of(s));
}

// Chinese and Japanese are written without spaces, so ImGui ends a line only at the odd space or comma. Here a line may end beside any of
// their characters, but not in front of a closing mark or behind an opening one. Text without such characters is left to ImGui.
std::string break_cjk(const Face& f, const std::string& s, float w) {
    const auto wide = [](unsigned int c) { return (c >= 0x2E80 && c < 0xD7B0) || (c >= 0xF900 && c < 0xFB00) || (c >= 0xFF00 && c < 0xFFF0); };
    const auto closing = [](unsigned int c) {
        for (const unsigned int m : {0x3001u, 0x3002u, 0xFF0Cu, 0xFF0Eu, 0xFF1Au, 0xFF1Bu, 0xFF01u, 0xFF1Fu, 0x300Du, 0x300Fu, 0x3011u, 0xFF09u, 0x201Du, 0x2019u, 0x2026u, 0x25u, 0x29u, 0x2Cu, 0x2Eu, 0x3Au, 0x3Bu})
            if (c == m) return true;
        return false;
    };
    const auto opening = [](unsigned int c) { return c == 0x300C || c == 0x300E || c == 0x3010 || c == 0xFF08 || c == 0x201C || c == 0x2018 || c == '('; };
    ImFontBaked* const b = f.font->GetFontBaked(f.px);
    if (b->Size <= 0.0f) return s;
    const float k = f.px / b->Size;
    std::string out;
    size_t line = 0, brk = 0;            // where this line began and where it may end, in `out`
    float x = 0.0f, at_brk = 0.0f;       // the width so far, and up to the place it may end
    unsigned int last = 0;
    bool any = false;
    for (const char *p = s.c_str(), *e = end_of(s); p < e;) {
        unsigned int c = 0;
        const int n = ImTextCharFromUtf8(&c, p, e);
        if (n <= 0) break;
        any = any || wide(c);
        if (last && last != '\n' && c != ' ' && !closing(c) && !opening(last) && (last == ' ' || wide(c) || wide(last))) brk = out.size(), at_brk = x;
        const float adv = b->GetCharAdvance(static_cast<ImWchar>(c)) * k;
        if (c == '\n') {
            line = brk = out.size() + 1;
            x = 0.0f;
        } else if (x + adv > w && brk > line && c != ' ') {
            size_t cut = brk;
            while (cut > line && out[cut - 1] == ' ') --cut;
            out.replace(cut, brk - cut, "\n");
            line = brk = cut + 1;
            x += adv - at_brk;
        } else {
            x += adv;
        }
        out.append(p, static_cast<size_t>(n));
        last = c;
        p += n;
    }
    return any ? out : s;
}

// A paragraph; its height.
float para(Type t, float x, float y, float w, ImU32 col, const std::string& s, bool paint) {
    if (s.empty()) return 0.0f;
    const Face f = face(t, s.c_str(), end_of(s));
    const std::string lines = break_cjk(f, s, w * g.u);
    if (paint) glyphs(f, ImVec2(std::floor(x * g.u), std::floor(y * g.u)), col, lines.c_str(), end_of(lines), w * g.u + 1.0f);
    return f.font->CalcTextSizeA(f.px, FLT_MAX, w * g.u + 1.0f, lines.c_str(), end_of(lines)).y / g.u;
}

std::string shorten(Type t, const std::string& s, float w) {
    if (width(t, s) <= w) return s;
    std::string r = s;
    while (!r.empty()) {
        do r.pop_back(); while (!r.empty() && (static_cast<unsigned char>(r.back()) & 0xc0) == 0x80);
        if (!r.empty() && (static_cast<unsigned char>(r.back()) & 0xc0) == 0xc0) r.pop_back();
        while (!r.empty() && r.back() == ' ') r.pop_back();
        if (width(t, r + "...") <= w) return r + "...";
    }
    return s;
}

const char* tr(const char* zh, const char* en) { return g.zh ? zh : en; }

// ---- shapes ----

ImVec2 at(float x, float y) { return ImVec2(x * g.u, y * g.u); }
void box(float x0, float y0, float x1, float y1, ImU32 c, float r = 0.0f) { g.dl->AddRectFilled(at(x0, y0), at(x1, y1), c, r * g.u); }
void frame(float x0, float y0, float x1, float y1, ImU32 c, float r, float w) { g.dl->AddRect(at(x0, y0), at(x1, y1), c, r * g.u, 0, w * g.u); }
void disc(float x, float y, float r, ImU32 c) { g.dl->AddCircleFilled(at(x, y), r * g.u, c); }
void ring(float x, float y, float r, ImU32 c, float w) { g.dl->AddCircle(at(x, y), r * g.u, c, 0, w * g.u); }

void stroke(ImU32 c, float w, bool closed) {
    ImDrawList& d = *g.dl;
    if (d._Path.Size < 2) { d.PathClear(); return; }
    const ImVec2 a = d._Path.front(), b = d._Path.back();
    d.PathStroke(c, w * g.u, closed ? ImDrawFlags_Closed : ImDrawFlags_None);
    if (closed || w * g.u < 1.5f) return;
    d.AddCircleFilled(a, w * g.u * 0.5f, c);   // round ends; after the line, because a circle uses the path itself
    d.AddCircleFilled(b, w * g.u * 0.5f, c);
}

// An icon of 24 x 24: parts with | between them. "O x y r" a circle, "R x y w h" a rectangle, "A x y r a b" an arc (degrees, clockwise from
// the right), anything else an SVG path of M, L, H, V, C and Z in both cases.
void icon(const char* d, float x, float y, float size, ImU32 col, float w = 1.7f) {
    const float k = size / 24.0f;
    if (const ImU32 dark = edge_colour(col)) {
        icon(d, x, y, size, dark, w + 2.4f / k);
        col = over_game(col);
    }
    w *= k;
    const auto P = [&](float px, float py) { return at(x + px * k, y + py * k); };
    while (*d) {
        const char kind = *d;
        const auto num = [&]() {
            while (*d == ' ' || *d == ',') ++d;
            char* e = nullptr;
            const float v = std::strtof(d, &e);
            d = e && e > d ? e : d + (*d ? 1 : 0);
            return v;
        };
        if (kind == 'O' || kind == 'R' || kind == 'A') {
            ++d;
            const float a = num(), b = num(), c = num();
            if (kind == 'O') g.dl->AddCircle(P(a, b), c * k * g.u, col, 0, w * g.u);
            else if (kind == 'R') g.dl->AddRect(P(a, b), P(a + c, b + num()), col, 1.5f * k * g.u, 0, w * g.u);
            else {
                const float from = num() * IM_PI / 180.0f, to = num() * IM_PI / 180.0f;
                g.dl->PathArcTo(P(a, b), c * k * g.u, from, to, 28);
                stroke(col, w, false);
            }
        } else {
            float cx = 0.0f, cy = 0.0f, sx = 0.0f, sy = 0.0f;
            char cmd = 0;
            const auto more = [&]() {
                while (*d == ' ' || *d == ',') ++d;
                return *d && *d != '|' && !((*d >= 'A' && *d <= 'Z') || (*d >= 'a' && *d <= 'z'));
            };
            const auto finish = [&](bool closed) {
                if (g.dl->_Path.Size > 1) stroke(col, w, closed);
                g.dl->PathClear();
            };
            while (*d && *d != '|') {
                if (!more()) {
                    if (!*d || *d == '|') break;
                    cmd = *d++;
                    if (cmd == 'z' || cmd == 'Z') { finish(true); cx = sx; cy = sy; continue; }
                    if (!more()) continue;
                }
                const bool rel = cmd >= 'a';
                const float ox = rel ? cx : 0.0f, oy = rel ? cy : 0.0f;
                switch (cmd & ~0x20) {
                    case 'M': finish(false); cx = ox + num(); cy = oy + num(); sx = cx; sy = cy; g.dl->PathLineTo(P(cx, cy)); cmd = rel ? 'l' : 'L'; break;
                    case 'L': cx = ox + num(); cy = oy + num(); g.dl->PathLineTo(P(cx, cy)); break;
                    case 'H': cx = ox + num(); g.dl->PathLineTo(P(cx, cy)); break;
                    case 'V': cy = oy + num(); g.dl->PathLineTo(P(cx, cy)); break;
                    case 'C': {
                        const float x1 = ox + num(), y1 = oy + num(), x2 = ox + num(), y2 = oy + num(), x3 = ox + num(), y3 = oy + num();
                        if (g.dl->_Path.Size == 0) g.dl->PathLineTo(P(cx, cy));
                        g.dl->PathBezierCubicCurveTo(P(x1, y1), P(x2, y2), P(x3, y3), 12);
                        cx = x3; cy = y3;
                        break;
                    }
                    default: num(); break;
                }
            }
            finish(false);
        }
        while (*d && *d != '|') ++d;
        while (*d == '|' || *d == ' ') ++d;
    }
}

void again(float x, float y, ImU32 c) {     // a turning arrow: waits for a restart
    g.dl->PathArcTo(at(x, y), 5.6f * g.u, -0.9f, 4.4f, 20);
    g.dl->PathStroke(c, 1.9f * g.u);
    const float a = -0.9f, px = x + 5.6f * std::cos(a), py = y + 5.6f * std::sin(a);
    g.dl->AddTriangleFilled(at(px - 4.2f, py - 1.6f), at(px + 2.4f, py - 3.6f), at(px + 1.2f, py + 3.4f), c);
}

void chevron(float x, float y, float dir, float r, ImU32 c, float w) {
    if (const ImU32 dark = edge_colour(c)) {
        chevron(x, y, dir, r, dark, w + 2.0f);
        c = over_game(c);
    }
    g.dl->PathLineTo(at(x - dir * r * 0.5f, y - r));
    g.dl->PathLineTo(at(x + dir * r * 0.5f, y));
    g.dl->PathLineTo(at(x - dir * r * 0.5f, y + r));
    stroke(c, w, false);
}

void hit(float x0, float y0, float x1, float y1, What w, int item = -1, int n = 0, float a = 0.0f, float b = 0.0f) {
    g.hits.push_back({x0, y0, x1, y1, w, item, n, a, b});
}
void hit_do(float x0, float y0, float x1, float y1, Action::Kind k) {
    g.hits.push_back({x0, y0, x1, y1, What::Do});
    g.hits.back().act = k;
}

const Hit* hit_at(float x, float y) {
    for (size_t i = g.hits.size(); i-- > 0;) {
        const Hit& h = g.hits[i];
        if (x >= h.x0 && x < h.x1 && y >= h.y0 && y < h.y1) return &h;
    }
    return nullptr;
}
bool over(float x0, float y0, float x1, float y1) {
    return !g.pad && g.dialog.empty() && g.mouse.x >= x0 && g.mouse.x < x1 && g.mouse.y >= y0 && g.mouse.y < y1;
}

// ---- the pad's buttons, by what they do in the menu ----
enum class Key : uint8_t { A, B, X, Y, Plus, L, R };

PadGlyph glyph_of(Key k) {
    switch (k) {
        case Key::A: return g.glyphs.confirm;
        case Key::B: return g.glyphs.back;
        case Key::X: return g.glyphs.restart;
        case Key::Y: return g.glyphs.reset;
        case Key::L: return g.glyphs.prev_tab;
        case Key::R: return g.glyphs.next_tab;
        case Key::Plus: return g.glyphs.quit;
    }
    return PadGlyph::None;
}

// Draws the button with its left side at x around the line y; how wide it is. The controller symbols are already resolved by
// play::menu_glyphs from the pad's remap, label layout, confirm_a and the prompt style, so this only draws what it is given.
float button(Key k, float x, float y, bool on_dark, bool paint) {
    const ImU32 bg = on_dark ? kWhite : rgb(0xffffff, 0x26), fg = on_dark ? rgb(0x141a22) : kWhite;
    const auto cap = [&](const char* s) {
        const Type t{12.5f, true};
        const float w = std::max(20.0f, width(t, s) + 11.0f);
        if (paint) {
            box(x, y - 10.0f, x + w, y + 10.0f, bg, 5.0f);
            text(t, x + w * 0.5f, y + 4.2f, fg, s, 0.5f);
        }
        return w;
    };
    if (!g.pad) {
        switch (k) {
            case Key::A: return cap("Enter");
            case Key::B: return cap("Esc");
            case Key::X: return cap("R");
            case Key::Y: return cap("Del");
            case Key::Plus: return cap("Q");
            case Key::L: return cap("PgUp");
            case Key::R: return cap("PgDn");
        }
    }
    const PadGlyph glyph = glyph_of(k);
    switch (glyph) {
        case PadGlyph::L: return cap("L");
        case PadGlyph::R: return cap("R");
        case PadGlyph::LB: return cap("LB");
        case PadGlyph::RB: return cap("RB");
        case PadGlyph::L1: return cap("L1");
        case PadGlyph::R1: return cap("R1");
        default: break;
    }
    if (!paint) return 20.0f;
    const float cx = x + 10.0f;
    disc(cx, y, 10.0f, bg);
    const float r = 4.6f;
    switch (glyph) {
        case PadGlyph::A: text({13.0f, true}, cx, y + 4.4f, fg, "A", 0.5f); break;
        case PadGlyph::B: text({13.0f, true}, cx, y + 4.4f, fg, "B", 0.5f); break;
        case PadGlyph::X: text({13.0f, true}, cx, y + 4.4f, fg, "X", 0.5f); break;
        case PadGlyph::Y: text({13.0f, true}, cx, y + 4.4f, fg, "Y", 0.5f); break;
        case PadGlyph::Cross:
            g.dl->AddLine(at(cx - r + 0.8f, y - r + 0.8f), at(cx + r - 0.8f, y + r - 0.8f), fg, 1.7f * g.u);
            g.dl->AddLine(at(cx - r + 0.8f, y + r - 0.8f), at(cx + r - 0.8f, y - r + 0.8f), fg, 1.7f * g.u);
            break;
        case PadGlyph::Circle: ring(cx, y, r, fg, 1.7f); break;
        case PadGlyph::Square: frame(cx - r + 0.6f, y - r + 0.6f, cx + r - 0.6f, y + r - 0.6f, fg, 0.0f, 1.7f); break;
        case PadGlyph::Triangle:
            g.dl->AddTriangle(at(cx, y - r - 0.6f), at(cx + r + 0.4f, y + r - 1.2f), at(cx - r - 0.4f, y + r - 1.2f), fg, 1.7f * g.u);
            break;
        case PadGlyph::Plus:
            box(cx - 5.0f, y - 1.1f, cx + 5.0f, y + 1.1f, fg);
            box(cx - 1.1f, y - 5.0f, cx + 1.1f, y + 5.0f, fg);
            break;
        case PadGlyph::Menu:
            for (int i = -1; i <= 1; ++i) box(cx - 4.5f, y + 3.2f * static_cast<float>(i) - 0.8f, cx + 4.5f, y + 3.2f * static_cast<float>(i) + 0.8f, fg);
            break;
        default: text({13.0f, true}, cx, y + 4.4f, fg, "?", 0.5f); break;
    }
    return 20.0f;
}

// ---- the items ----

bool can_focus(const Item& i) { return i.kind == Item::Kind::Row || i.kind == Item::Kind::Tiles || i.kind == Item::Kind::Keys || i.kind == Item::Kind::Search; }

int focus_index() {
    for (size_t i = 0; i < g.items.size(); ++i)
        if (can_focus(g.items[i]) && g.items[i].id == g.focus) return static_cast<int>(i);
    return -1;
}

// The names under the dots of a choice: one line, two, or their first part ("DLAA (100%)" as DLAA); empty when they do not fit.
std::vector<std::array<std::string, 2>> stop_labels(const Row& r) {
    const size_t n = r.stops.size();
    std::vector<std::array<std::string, 2>> out;
    if (n < 3 || n > 6) return out;
    const float w = (kR - kL) / static_cast<float>(n) - 5.0f;
    const Type t{15.0f, true};
    for (const std::string& s : r.stops) {
        if (width(t, s) <= w) { out.push_back({s, ""}); continue; }
        std::array<std::string, 2> best;
        float best_w = w;
        for (size_t i = s.find(' '); i != std::string::npos; i = s.find(' ', i + 1)) {
            const std::string a = s.substr(0, i), b = s.substr(i + 1);
            if (const float m = std::max(width(t, a), width(t, b)); m <= best_w) { best_w = m; best = {a, b}; }
        }
        if (best[0].empty()) {
            size_t p = s.find(" (");
            if (p == std::string::npos) p = s.find("（");
            if (p != std::string::npos && p > 0) {
                const std::string a = s.substr(0, p);
                bool one = width(t, a) <= w;
                for (const std::string& o : r.stops) one &= &o == &s || o.compare(0, a.size(), a) != 0;
                if (one) best = {a, ""};
            }
        }
        if (best[0].empty()) return {};
        out.push_back(best);
    }
    return out;
}

void card(float y0, float y1) {
    constexpr float cut = 14.0f;
    ImDrawList& d = *g.dl;
    g.on_card = true;                   // until the next item
    for (int i = 0; i < 4; ++i) {       // a soft shadow
        const float o = 2.0f + 3.0f * static_cast<float>(i);
        box(kRowL - o * 0.5f, y0 + 3.0f, kRowR + o * 0.5f, y1 + o, rgb(0x000000, 20), 6.0f);
    }
    const int v0 = d.VtxBuffer.Size;
    d.PathLineTo(at(kRowL, y0));
    d.PathLineTo(at(kRowR, y0));
    d.PathLineTo(at(kRowR, y1 - cut));
    d.PathLineTo(at(kRowR - cut, y1));
    d.PathLineTo(at(kRowL, y1));
    d.PathFillConvex(kWhite);
    ImGui::ShadeVertsLinearColorGradientKeepAlpha(&d, v0, d.VtxBuffer.Size, at(kRowL, y0), at(kRowR, y1), rgb(0xf3f1ea), rgb(0xfffdf6));
}

void knob(float x, float y) {
    disc(x, y, 9.5f, kFire);
    disc(x, y, 5.5f, kWhite);
}

float row(const Item& it, int i, bool on, float y, bool paint) {
    const Row& r = it.row;
    const Type t{19.0f}, tb{19.0f, true};
    if (!on) {
        if (!paint) return kRow;
        if (over(kRowL, y, kRowR, y + kRow)) box(kRowL, y, kRowR, y + kRow, rgb(0xffffff, 14));
        const float base = y + kRow * 0.5f + 6.2f;
        float x = kR;
        if (r.button) { chevron(x - 3.0f, y + kRow * 0.5f, 1.0f, 4.5f, r.disabled ? rgb(0xb9c7cd, 90) : kSoft, 1.8f); x -= 14.0f; }
        if (r.waiting) { again(x - 7.0f, y + kRow * 0.5f, kChanged); x -= 20.0f; }
        const float lw = width(t, r.label);
        const Type vt = r.changed ? tb : t;
        text(t, kL, base, r.disabled ? rgb(0xffffff, 120) : kWhite, shorten(t, r.label, x - kL - 24.0f));
        text(vt, x, base, r.disabled ? rgb(0xb9c7cd, 110) : r.changed ? kChanged : kSoft, shorten(vt, r.value, std::max(40.0f, x - kL - lw - 16.0f)), 1.0f);
        hit(kRowL, y, kRowR, y + kRow, What::Item, i);
        return kRow;
    }
    if (paint) card(y + 3.0f, y + row(it, i, true, y, false) - 3.0f);
    const Type head{21.0f, true};
    float cy = y + 3.0f + 31.0f;
    if (paint) {
        hit(kRowL, y, kRowR, y + row(it, i, true, y, false), What::Item, i);
        text(head, kL, cy, r.disabled ? kInkDim : kInk, shorten(head, r.label, kR - kL));
    }
    const float vw = width(head, r.value);
    const bool apart = width(head, r.label) + vw + 14.0f > kR - kL;
    if (apart && !r.value.empty()) cy += 25.0f;
    if (paint) text(head, kR, cy, r.disabled ? kInkDim : kRust, shorten(head, r.value, kR - kL), 1.0f);
    cy += 8.0f;
    if (!r.disabled) {
        const int n = static_cast<int>(r.stops.size());
        if (n == 2) {                   // two halves
            const float y0 = cy + 7.0f, y1 = y0 + 31.0f, mid = (kL + kR) * 0.5f;
            if (paint) {
                box(kL, y0, kR, y1, rgb(0xe4e0d4), 4.0f);
                for (int k = 0; k < 2; ++k) {
                    const float a = k ? mid : kL, b = k ? kR : mid;
                    const bool sel = k == r.idx;
                    if (sel) box(a + 2.0f, y0 + 2.0f, b - 2.0f, y1 - 2.0f, kFire, 3.0f);
                    else if (over(a, y0, b, y1)) box(a + 2.0f, y0 + 2.0f, b - 2.0f, y1 - 2.0f, rgb(0xffffff, 130), 3.0f);
                    const Type st{16.5f, sel};
                    text(st, (a + b) * 0.5f, y0 + 21.0f, sel ? kWhite : kInkSoft, shorten(st, r.stops[static_cast<size_t>(k)], mid - kL - 12.0f), 0.5f);
                    hit(a, y0, b, y1, What::Stop, i, k);
                }
            }
            cy = y1 + 2.0f;
        } else if (const auto names = stop_labels(r); !names.empty()) {     // dots with their names
            const float ly = cy + 16.0f, w = (kR - kL) / static_cast<float>(n);
            bool two = false;
            for (const auto& s : names) two |= !s[1].empty();
            const float bottom = ly + 27.0f + (two ? 16.0f : 0.0f);
            if (paint) {
                const auto mid = [&](int k) { return kL + (static_cast<float>(k) + 0.5f) * w; };
                box(mid(0), ly - 1.5f, mid(n - 1), ly + 1.5f, kLine);
                if (r.scale && r.idx > 0) box(mid(0), ly - 1.5f, mid(r.idx), ly + 1.5f, kFire);
                for (int k = 0; k < n; ++k) {
                    const float x = mid(k);
                    const bool sel = k == r.idx, full = r.scale && k < r.idx, hot = over(x - w * 0.5f, cy, x + w * 0.5f, bottom);
                    if (sel) knob(x, ly);
                    else {
                        disc(x, ly, hot ? 7.5f : 6.5f, full || hot ? kFire : kLine);
                        if (!full) disc(x, ly, hot ? 4.5f : 3.5f, rgb(0xfffdf6));
                    }
                    const Type st{15.0f, sel};
                    for (int l = 0; l < 2; ++l)
                        text(st, x, ly + 26.0f + 16.0f * static_cast<float>(l), sel ? kInk : kInkDim, names[static_cast<size_t>(k)][static_cast<size_t>(l)], 0.5f);
                    hit(x - w * 0.5f, cy, x + w * 0.5f, bottom, What::Stop, i, k);
                }
            }
            cy = bottom + 3.0f;
        } else if (n > 2) {             // many: one step at a time, or a click on the line
            const float ly = cy + 17.0f, a = kL + 32.0f, b = kR - 32.0f;
            if (paint) {
                for (int k = 0; k < 2; ++k) {
                    const float x = k ? kR - 11.0f : kL + 11.0f;
                    const bool hot = over(x - 14.0f, ly - 14.0f, x + 14.0f, ly + 14.0f);
                    disc(x, ly, 11.0f, hot ? kFire : rgb(0xe4e0d4));
                    chevron(x, ly, k ? 1.0f : -1.0f, 4.5f, hot ? kWhite : kInkSoft, 2.0f);
                }
                box(a, ly - 1.5f, b, ly + 1.5f, kLine);
                const auto mid = [&](int k) { return a + (b - a) * static_cast<float>(k) / static_cast<float>(n - 1); };
                if (r.scale && r.idx > 0) box(a, ly - 1.5f, mid(r.idx), ly + 1.5f, kFire);
                if (n <= 40)
                    for (int k = 0; k < n; ++k) disc(mid(k), ly, 3.6f, r.scale && k < r.idx ? kFire : rgb(0xb4b0a3));
                if (r.idx >= 0) knob(mid(r.idx), ly);
                hit(a - 8.0f, ly - 13.0f, b + 8.0f, ly + 13.0f, What::Ticks, i, n, a, b);
                hit(kL - 6.0f, ly - 15.0f, kL + 24.0f, ly + 15.0f, What::Prev, i);
                hit(kR - 24.0f, ly - 15.0f, kR + 6.0f, ly + 15.0f, What::Next, i);
            }
            cy = ly + 15.0f;
        } else if (r.slider) {
            const float ly = cy + 17.0f, a = kL + 10.0f, b = kR - 10.0f, x = a + (b - a) * std::clamp(g.drag == r.id && g.drag_t >= 0.0f ? g.drag_t : r.pos, 0.0f, 1.0f);
            if (paint) {
                box(a, ly - 1.5f, b, ly + 1.5f, kLine);
                if (r.def_pos >= 0.0f) { const float dx = a + (b - a) * std::clamp(r.def_pos, 0.0f, 1.0f); box(dx - 1.0f, ly - 7.0f, dx + 1.0f, ly + 7.0f, rgb(0xb4b0a3)); }
                box(a, ly - 1.5f, x, ly + 1.5f, kFire);
                knob(x, ly);
                hit(kL - 6.0f, ly - 14.0f, kR + 6.0f, ly + 14.0f, What::Track, i, 0, a, b);
            }
            cy = ly + 15.0f;
        }
    }
    std::string help = r.help;
    if (r.restart) help += (help.empty() ? "" : g.zh ? "" : " ") + std::string(tr("重启后生效。", "Needs a restart."));
    if (!help.empty()) cy += 5.0f + para({16.5f}, kL, cy + 5.0f, kR - kL, kInkSoft, help, paint);
    if (!r.note.empty()) cy += 5.0f + para({15.5f}, kL, cy + 5.0f, kR - kL, rgb(0x8a4416), r.note, paint);
    return cy + 12.0f + 3.0f - y;
}

float tiles(const Item& it, int i, bool on, float y, bool paint) {
    constexpr float gap = 6.0f, high = 60.0f;
    const float w = (kRowR - kRowL - 2.0f * gap) / 3.0f;
    const int n = static_cast<int>(it.tiles.size());
    if (paint) {
        float size = 18.0f;
        for (const Tile& t : it.tiles)
            while (size > 13.0f && width({size, true}, t.title) > w - 22.0f) size -= 0.5f;
        for (int k = 0; k < n; ++k) {
            const Tile& t = it.tiles[static_cast<size_t>(k)];
            const float x0 = kRowL + static_cast<float>(k % 3) * (w + gap), y0 = y + 2.0f + static_cast<float>(k / 3) * (high + gap), x1 = x0 + w, y1 = y0 + high;
            const bool foc = on && g.sub == k;
            if (foc) {
                g.dl->AddRectFilledMultiColor(at(x0, y0), at(x1, y1), rgb(0xf3f1ea), rgb(0xfffdf6), rgb(0xfffdf6), rgb(0xf3f1ea));
            } else {
                box(x0, y0, x1, y1, over(x0, y0, x1, y1) ? rgb(0xffffff, 36) : rgb(0xffffff, 20));
            }
            if (t.on) {
                if (!foc) g.dl->AddRectFilledMultiColor(at(x0, y0), at(x1, y1), rgb(0xe2552a, 110), rgb(0xe2552a, 60), rgb(0xe2552a, 60), rgb(0xe2552a, 110));
                g.dl->AddRectFilledMultiColor(at(x0, y0), at(x0 + 4.0f, y1), rgb(0xffc56b), rgb(0xffc56b), rgb(0xe2552a), rgb(0xe2552a));
            }
            text({size, true}, x0 + 12.0f, y0 + 26.0f, foc ? kInk : kWhite, t.title);
            text({14.5f}, x0 + 12.0f, y0 + 45.0f, foc ? kRust : t.on ? rgb(0xffe3c4) : kSoft, shorten({14.5f}, t.sub, w - 18.0f));
            hit(x0, y0, x1, y1, What::Tile, i, k);
        }
    }
    float h = 2.0f + static_cast<float>((n + 2) / 3) * (high + gap);
    if (on && g.sub < n) h += 4.0f + para({16.5f}, kL, y + h + 4.0f, kR - kL, kSoft, it.tiles[static_cast<size_t>(g.sub)].help, paint) + 4.0f;
    return h + 4.0f;
}

float keys(const Item& it, int i, bool on, float y, bool paint) {
    const Type t{19.0f};
    if (!on) {
        if (!paint) return kRow;
        if (over(kRowL, y, kRowR, y + kRow)) box(kRowL, y, kRowR, y + kRow, rgb(0xffffff, 14));
        std::string v;
        for (const std::string& k : it.keys) v += (v.empty() ? "" : " / ") + k;
        if (v.empty()) v = tr("未设置", "Not set");
        const float base = y + kRow * 0.5f + 6.2f, lw = width(t, it.row.label);
        text(t, kL, base, kWhite, it.row.label);
        text(t, kR, base, it.keys.empty() ? rgb(0xb9c7cd, 120) : kSoft, shorten(t, v, std::max(60.0f, kR - kL - lw - 16.0f)), 1.0f);
        hit(kRowL, y, kRowR, y + kRow, What::Item, i);
        return kRow;
    }
    if (paint) {
        const float h = keys(it, i, true, y, false);
        card(y + 3.0f, y + h - 3.0f);
        hit(kRowL, y, kRowR, y + h, What::Item, i);
        text({21.0f, true}, kL, y + 34.0f, kInk, shorten({21.0f, true}, it.row.label, kR - kL));
    }
    float x = kL, cy = y + 48.0f;
    const int n = static_cast<int>(it.keys.size());
    for (int k = 0; k <= n; ++k) {
        const bool add = k == n, wait = it.listening == k, sel = g.sub == k;
        const std::string s = wait ? tr("请按键……", "Press a key...") : add ? "+" : it.keys[static_cast<size_t>(k)];
        const Type kt{16.5f, true};
        const float cw = width(kt, s) + (add || wait ? 26.0f : 42.0f);
        if (x > kL && x + cw > kR) { x = kL; cy += 36.0f; }
        if (paint) {
            const bool hot = over(x, cy, x + cw, cy + 30.0f);
            box(x, cy, x + cw, cy + 30.0f, wait ? kFire : sel ? kInk : hot ? rgb(0xd6d1c2) : rgb(0xe4e0d4), 5.0f);
            text(kt, x + 13.0f, cy + 21.0f, wait || sel ? kWhite : kInk, s);
            hit(x, cy, x + cw, cy + 30.0f, add ? What::ChipAdd : What::Chip, i, k);
            if (!add && !wait) {
                const float px = x + cw - 15.0f, py = cy + 15.0f;
                const bool hx = over(px - 11.0f, cy, x + cw, cy + 30.0f);
                const ImU32 c = hx ? kFire : sel ? rgb(0xffffff, 170) : kInkDim;
                g.dl->AddLine(at(px - 3.5f, py - 3.5f), at(px + 3.5f, py + 3.5f), c, 1.8f * g.u);
                g.dl->AddLine(at(px - 3.5f, py + 3.5f), at(px + 3.5f, py - 3.5f), c, 1.8f * g.u);
                hit(px - 11.0f, cy, x + cw, cy + 30.0f, What::ChipX, i, k);
            }
        }
        x += cw + 7.0f;
    }
    cy += 34.0f;
    if (!it.row.help.empty()) cy += 4.0f + para({16.5f}, kL, cy + 4.0f, kR - kL, kInkSoft, it.row.help, paint);
    return cy + 12.0f - y;
}

float search(const Item& it, int i, bool on, float y, bool paint) {
    if (paint) {
        const float y0 = y + 2.0f, y1 = y0 + 42.0f;
        box(kRowL, y0, kRowR, y1, on ? rgb(0xfffdf6) : rgb(0xffffff, 24));
        const ImU32 c = on ? kInk : kWhite;
        icon("O 10 10 6.5|M15 15L21 21", kL - 2.0f, y0 + 11.0f, 20.0f, on ? kRust : kSoft, 2.2f);
        const Type t{19.0f};
        const float base = y0 + 27.5f, x = kL + 28.0f;
        if (it.text.empty()) text(t, x + 3.0f, base, on ? kInkDim : kSoft, it.right);
        else text(t, x, base, c, it.text);
        if (on && std::fmod(ImGui::GetTime(), 1.0) < 0.6) {
            const float cx = x + (it.text.empty() ? 0.0f : width(t, it.text) + 1.5f);
            box(cx, y0 + 11.0f, cx + 1.6f, y1 - 11.0f, kRust);
        }
        hit(kRowL, y0, kRowR, y1, What::Item, i);
    }
    return 54.0f;
}

float sticks(const Item& it, float y, bool paint) {
    const float r = 50.0f;
    float h = 0.0f;
    if (!it.sticks.empty()) {
        for (size_t k = 0; paint && k < it.sticks.size(); ++k) {
            const Stick& s = it.sticks[k];
            const float cx = kL + (kR - kL) * (k ? 0.74f : 0.26f), cy = y + 8.0f + r;
            disc(cx, cy, r, rgb(0xffffff, 16));
            ring(cx, cy, r, rgb(0xffffff, 70), 1.5f);
            const float ox = cx + s.cx * r, oy = cy - s.cy * r;
            box(ox - 6.0f, oy - 0.6f, ox + 6.0f, oy + 0.6f, kGold);
            box(ox - 0.6f, oy - 6.0f, ox + 0.6f, oy + 6.0f, kGold);
            disc(cx + std::clamp(s.x, -1.0f, 1.0f) * r, cy - std::clamp(s.y, -1.0f, 1.0f) * r, 6.0f, kFire);
            char v[48];
            std::snprintf(v, sizeof v, "%s   %.2f, %.2f", s.name.c_str(), static_cast<double>(s.x), static_cast<double>(s.y));
            text({15.5f}, cx, cy + r + 21.0f, kSoft, v, 0.5f);
        }
        h += 2.0f * r + 38.0f;
    }
    float x = kL, cy = y + h + 4.0f;
    for (const auto& [name, down] : it.lights) {
        const Type t{14.5f, down};
        const float w = std::max(30.0f, width({14.5f, true}, name) + 14.0f);
        if (x > kL && x + w > kR) { x = kL; cy += 29.0f; }
        if (paint) {
            box(x, cy, x + w, cy + 24.0f, down ? kFire : rgb(0xffffff, 20), 4.0f);
            text(t, x + w * 0.5f, cy + 17.0f, down ? kWhite : kDim, name, 0.5f);
        }
        x += w + 5.0f;
    }
    return cy + (it.lights.empty() ? 0.0f : 34.0f) - y;
}

float item(const Item& it, int i, bool on, float y, bool paint) {
    switch (it.kind) {
        case Item::Kind::Heading: {
            const float h = i == 0 ? 30.0f : 42.0f;
            if (paint) {
                text({16.0f, true}, kL, y + h - 10.0f, kGold, it.text);
                text({15.5f}, kR, y + h - 10.0f, kDim, it.right, 1.0f);
            }
            return h;
        }
        case Item::Kind::Text: return 7.0f + para({16.5f}, kL, y + 7.0f, kR - kL, kSoft, it.text, paint) + 9.0f;
        case Item::Kind::Row: return row(it, i, on, y, paint);
        case Item::Kind::Tiles: return tiles(it, i, on, y, paint);
        case Item::Kind::Keys: return keys(it, i, on, y, paint);
        case Item::Kind::Search: return search(it, i, on, y, paint);
        case Item::Kind::Sticks: return sticks(it, y, paint);
    }
    return 0.0f;
}

// ---- moving about ----

void focus_on(int i, int sub, bool follow) {
    g.focus = g.items[static_cast<size_t>(i)].id;
    g.sub = sub;
    g.follow = follow;
}

void move(int dir, bool wrap) {
    const int n = static_cast<int>(g.items.size()), from = focus_index();
    if (from >= 0 && g.items[static_cast<size_t>(from)].kind == Item::Kind::Tiles) {
        const int s = g.sub + 3 * dir, k = static_cast<int>(g.items[static_cast<size_t>(from)].tiles.size());
        if (s >= 0 && s < k) { g.sub = s; g.follow = true; return; }
    }
    int i = from < 0 ? (dir > 0 ? -1 : n) : from;
    for (int step = 0; step < n; ++step) {
        i += dir;
        if (i < 0 || i >= n) {
            if (!wrap) return;
            i = i < 0 ? n - 1 : 0;
        }
        const Item& it = g.items[static_cast<size_t>(i)];
        if (!can_focus(it)) continue;
        int sub = 0;
        if (it.kind == Item::Kind::Tiles && dir < 0) sub = std::max(0, (static_cast<int>(it.tiles.size()) - 1) / 3 * 3);
        focus_on(i, sub, true);
        return;
    }
}

bool fresh(ImGuiKey k) { return ImGui::IsKeyPressed(k, false); }

// How many steps a direction asks for: one when it goes down, more while it is held. ImGui's own repeat counts a slow frame of the game as
// time the key was held, and a short press then moved two steps.
int amount(ImGuiKey a, ImGuiKey b, float delay, float rate, float& held) {
    if (fresh(a) || fresh(b)) { held = 0.0f; return 1; }
    if (!ImGui::IsKeyDown(a) && !ImGui::IsKeyDown(b)) { held = 0.0f; return 0; }
    const auto steps = [&](float t) { return t < delay ? 0 : 1 + static_cast<int>((t - delay) / rate); };
    const int before = steps(held);
    held += std::min(ImGui::GetIO().DeltaTime, 0.05f);
    return steps(held) - before;
}

void note_device() {
    const ImGuiIO& io = ImGui::GetIO();
    if (io.MouseDelta.x != 0.0f || io.MouseDelta.y != 0.0f || ImGui::IsMouseClicked(0) || io.MouseWheel != 0.0f) g.pad = false;
    for (int k = ImGuiKey_NamedKey_BEGIN; k < ImGuiKey_NamedKey_END; ++k) {
        const ImGuiKey key = static_cast<ImGuiKey>(k);
        if (key >= ImGuiKey_MouseLeft && key <= ImGuiKey_MouseWheelY) continue;
        if (key >= ImGuiKey_ReservedForModCtrl && key <= ImGuiKey_ReservedForModSuper) continue;
        if (fresh(key)) g.pad = key >= ImGuiKey_GamepadStart && key <= ImGuiKey_GamepadRStickDown;
    }
}

// The button that quits also belongs to the chord that opens and closes the menu: it counts when it comes up again and the other one was
// not touched meanwhile.
bool quit_pressed() {
    if (fresh(ImGuiKey_GamepadStart)) g.quit_armed = !ImGui::IsKeyDown(ImGuiKey_GamepadBack);
    if (ImGui::IsKeyDown(ImGuiKey_GamepadBack)) g.quit_armed = false;
    const bool up = g.quit_armed && ImGui::IsKeyReleased(ImGuiKey_GamepadStart);
    if (up) g.quit_armed = false;
    return up || (!g.typing && fresh(ImGuiKey_Q) && !ImGui::GetIO().KeyCtrl);
}

void draw_dialog(const Dialog& d) {
    if (g.dialog != d.id) {
        g.dialog = d.id;
        g.dialog_yes = !d.danger;
    }
    g.hits.clear();
    hit(-1.0f, -1.0f, 1.0e5f, 1.0e5f, What::Block);
    box(0.0f, 0.0f, g.edge, g.H, rgb(0x060b10, 170));
    const Type head{23.0f, true}, body{17.0f}, bt{18.0f, true};
    const float hh = para(head, kL, 0.0f, kR - kL, kInk, d.title, false), bh = para(body, kL, 0.0f, kR - kL, kInk, d.text, false);
    const float h = 20.0f + hh + (d.text.empty() ? 0.0f : 9.0f + bh) + 20.0f + 38.0f + 20.0f;
    const float y = std::floor((g.H - h) * 0.42f);
    card(y, y + h);
    float cy = y + 20.0f;
    cy += para(head, kL, cy, kR - kL, kInk, d.title, true);
    if (!d.text.empty()) cy += 9.0f + para(body, kL, cy + 9.0f, kR - kL, kInkSoft, d.text, true);
    cy += 20.0f;
    const float w = (kR - kL - 10.0f) * 0.5f;
    for (int k = 0; k < 2; ++k) {
        const float x0 = kL + static_cast<float>(k) * (w + 10.0f), x1 = x0 + w - (k ? 8.0f : 0.0f);
        const bool sel = (k == 0) == g.dialog_yes, hot = !g.pad && g.mouse.x >= x0 && g.mouse.x < x1 && g.mouse.y >= cy && g.mouse.y < cy + 38.0f;
        box(x0, cy, x1, cy + 38.0f, sel ? kFire : hot ? rgb(0xd6d1c2) : rgb(0xe4e0d4), 4.0f);
        text(bt, (x0 + x1) * 0.5f, cy + 25.0f, sel ? kWhite : kInk, shorten(bt, k ? d.no : d.yes, x1 - x0 - 12.0f), 0.5f);
        hit(x0, cy, x1, cy + 38.0f, k ? What::No : What::Yes);
    }
}

}  // namespace

void add_fonts(ImFontAtlas* atlas) {
    const auto add = [&](const unsigned char* data, int size, const char* name) {
        ImFontConfig c;
        c.FontDataOwnedByAtlas = false;
        std::snprintf(c.Name, sizeof c.Name, "%s", name);
        atlas->AddFontFromMemoryTTF(const_cast<unsigned char*>(data), size, 0.0f, &c);
    };
    add(kFontMedium, kFontMediumSize, kNameMedium);
    add(kFontExtraBold, kFontExtraBoldSize, kNameBold);
}

void opened(bool by_pad) {
    g.pad = by_pad;
    g.hits.clear();
    g.items.clear();
    g.drag.clear();
    g.bar = false;
    g.dialog.clear();
    g.quit_armed = false;
    g.opened = ImGui::GetTime();
    g.follow = true;
    g.fresh_size = true;
}

void focus(const std::string& id) {
    g.focus = id;
    g.sub = 0;
    g.follow = true;
}
std::string focused() { return g.focus; }
const std::vector<Item>& shown() { return g.items; }
float unit() { return g.u; }
float unit_for(ImVec2 display, float size, bool zh) {
    const float smallest = zh ? 0.95f : 0.75f;      // text of 12 to 14 pixels; Chinese characters need more of them
    const float fits = display.x / 820.0f, one = std::max(0.25f, std::min(display.y / 720.0f, fits)), u = one * std::clamp(size, kSizeMin, kSizeMax);
    return size < 1.0f ? std::max(u, std::min(one, smallest)) : std::min(u, std::max(one, fits));
}
float scale() { return g.u / unit_for(ImGui::GetIO().DisplaySize, 1.0f); }
Spot track(const std::string& id) {
    for (const Hit& h : g.hits)
        if (h.what == What::Track && g.items[static_cast<size_t>(h.item)].id == id) return {h.a * g.u, (h.y0 + h.y1) * 0.5f * g.u, (h.b - h.a) * g.u, (h.y1 - h.y0) * g.u};
    return {};
}
bool inside() {
    const ImVec2 d = ImGui::GetIO().DisplaySize;
    for (const Hit& h : g.hits)
        if (h.what != What::Block && h.y1 > h.y0 && (h.x0 < -0.5f || h.y0 < -0.5f || h.x1 * g.u > d.x + 0.5f || h.y1 * g.u > d.y + 0.5f)) return false;
    return true;
}
ImVec4 body() {
    const float bottom = g.H - (g.waits ? 112.0f : 66.0f);
    return ImVec4(kRowL * g.u, kTop * g.u, (g.edge - kRowL - 14.0f) * g.u, (bottom - kTop) * g.u);
}
float covered() { return g.ctx == ImGui::GetCurrentContext() && g.drawn_frame >= ImGui::GetFrameCount() - 1 ? g.edge * g.u : 0.0f; }

std::vector<Action> input(const Dialog* dlg, bool listening, bool own_busy) {
    using K = Action::Kind;
    std::vector<Action> out;
    const ImGuiIO& io = ImGui::GetIO();
    note_device();
    g.mouse = ImVec2(io.MousePos.x / g.u, io.MousePos.y / g.u);
    const auto act = [&](K k, const std::string& id = {}, int n = 0) -> Action& { out.push_back({k, id, n, 0.0f, false}); return out.back(); };
    const Hit* h = ImGui::IsMousePosValid() ? hit_at(g.mouse.x, g.mouse.y) : nullptr;
    if (h && h->what != What::Block && !(h->what == What::Item && !can_focus(g.items[static_cast<size_t>(h->item)]))) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    const bool click = ImGui::IsMouseClicked(0) && h;
    const bool quit = quit_pressed();

    if (dlg) {
        if (g.dialog != dlg->id) return out;        // not on the screen yet
        for (ImGuiKey k : {ImGuiKey_LeftArrow, ImGuiKey_RightArrow, ImGuiKey_UpArrow, ImGuiKey_DownArrow, ImGuiKey_Tab, ImGuiKey_GamepadDpadLeft, ImGuiKey_GamepadDpadRight,
                           ImGuiKey_GamepadDpadUp, ImGuiKey_GamepadDpadDown})
            if (fresh(k)) g.dialog_yes = !g.dialog_yes;
        if (fresh(ImGuiKey_Escape) || fresh(ImGuiKey_GamepadFaceRight)) act(K::No, dlg->id);
        else if (fresh(ImGuiKey_Enter) || fresh(ImGuiKey_KeypadEnter) || fresh(ImGuiKey_Space) || fresh(ImGuiKey_GamepadFaceDown)) act(g.dialog_yes ? K::Yes : K::No, dlg->id);
        else if (click && (h->what == What::Yes || h->what == What::No)) act(h->what == What::Yes ? K::Yes : K::No, dlg->id);
        return out;
    }
    if (listening) return out;

    // the mouse
    if (!ImGui::IsMouseDown(0)) { g.drag.clear(); g.bar = false; }
    if (click) {
        const Item* it = h->item >= 0 && h->item < static_cast<int>(g.items.size()) ? &g.items[static_cast<size_t>(h->item)] : nullptr;
        if (it && g.focus != it->id && can_focus(*it)) {
            g.anchor = g.top[static_cast<size_t>(h->item)] - g.scroll;
            focus_on(h->item, 0, false);
        }
        switch (h->what) {
            case What::Item:
                if (it->kind != Item::Kind::Row || it->row.disabled) break;
                if (it->row.button) act(K::Click, it->id);      // any other row: the click above chose it, to read about it
                break;
            case What::Stop: if (h->n != it->row.idx) act(K::Pick, it->id, h->n); break;
            case What::Ticks: {
                const int n = std::clamp(static_cast<int>(std::lround((g.mouse.x - h->a) / (h->b - h->a) * static_cast<float>(h->n - 1))), 0, h->n - 1);
                if (n != it->row.idx) act(K::Pick, it->id, n);
                break;
            }
            case What::Prev:
            case What::Next: {
                const int n = static_cast<int>(it->row.stops.size()), d = h->what == What::Next ? 1 : -1;
                act(K::Pick, it->id, it->row.idx < 0 ? (d > 0 ? 0 : n - 1) : (it->row.idx + d + n) % n);
                break;
            }
            case What::Track: g.drag = it->id; g.drag_a = h->a; g.drag_b = h->b; g.drag_t = -1.0f; break;
            case What::Tile: g.sub = h->n; act(K::Click, it->id, h->n); break;
            case What::Chip: g.sub = h->n; act(K::KeyBind, it->id, h->n); break;
            case What::ChipX: act(K::KeyRemove, it->id, h->n); break;
            case What::ChipAdd: g.sub = h->n; act(K::KeyAdd, it->id, h->n); break;
            case What::Rail: act(K::Page, {}, h->n); break;
            case What::Do: {
                const int f = focus_index();
                const bool at_focus = f >= 0 && (h->act == K::Reset || h->act == K::KeyRemove);
                act(h->act, at_focus ? g.items[static_cast<size_t>(f)].id : std::string(), at_focus ? g.sub : 0);
                break;
            }
            case What::Bar: g.bar = true; g.bar_off = g.mouse.y - h->a; break;
            default: break;
        }
    }
    if (!g.drag.empty()) {
        const float t = std::clamp((g.mouse.x - g.drag_a) / (g.drag_b - g.drag_a), 0.0f, 1.0f);
        if (t != g.drag_t) { act(K::Slide, g.drag).t = t; g.drag_t = t; }
    }
    if (g.bar && g.content > g.view) {
        const float knob_h = std::max(30.0f, g.view * g.view / g.content);
        g.scroll_to = g.scroll = (g.mouse.y - g.bar_off - kTop) / (g.view - knob_h) * (g.content - g.view);
    }
    if (io.MouseWheel != 0.0f && g.mouse.x < g.edge && !g.own) g.scroll_to -= io.MouseWheel * 92.0f;

    // pages, back, quit, restart: everywhere
    if (!own_busy) {
        const int n = static_cast<int>(g.rail.size());
        const bool tab = fresh(ImGuiKey_Tab) && !g.own;
        const int d = (fresh(ImGuiKey_GamepadR1) || fresh(ImGuiKey_PageDown) || (tab && !io.KeyShift) ? 1 : 0) - (fresh(ImGuiKey_GamepadL1) || fresh(ImGuiKey_PageUp) || (tab && io.KeyShift) ? 1 : 0);
        if (d && n > 1) act(K::Page, {}, g.rail[static_cast<size_t>((g.rail_on + d + n) % n)]);
        if (fresh(ImGuiKey_Escape) || fresh(ImGuiKey_GamepadFaceRight)) act(g.sub_page ? K::Back : K::Close);
        if (quit) act(K::Quit);
        if (g.can_restart && g.waits && (fresh(ImGuiKey_GamepadFaceUp) || (!g.typing && fresh(ImGuiKey_R)))) act(K::Restart);
    }
    if (g.own || !out.empty()) return out;

    // the focus
    const int ud = amount(ImGuiKey_DownArrow, ImGuiKey_GamepadDpadDown, 0.32f, 0.075f, g.held[0]) - amount(ImGuiKey_UpArrow, ImGuiKey_GamepadDpadUp, 0.32f, 0.075f, g.held[1]);
    if (ud) {
        const bool new_press = fresh(ImGuiKey_DownArrow) || fresh(ImGuiKey_GamepadDpadDown) || fresh(ImGuiKey_UpArrow) || fresh(ImGuiKey_GamepadDpadUp);
        move(ud > 0 ? 1 : -1, new_press);
        return out;
    }
    if (fresh(ImGuiKey_Home) || fresh(ImGuiKey_End)) {
        g.focus.clear();
        move(fresh(ImGuiKey_Home) ? 1 : -1, false);
        return out;
    }
    const int i = focus_index();
    if (i < 0) return out;
    const Item& it = g.items[static_cast<size_t>(i)];
    const bool press = fresh(ImGuiKey_Enter) || fresh(ImGuiKey_KeypadEnter) || fresh(ImGuiKey_GamepadFaceDown) || (fresh(ImGuiKey_Space) && !g.typing);
    const bool reset = fresh(ImGuiKey_GamepadFaceLeft) || fresh(ImGuiKey_Delete);
    const bool lr_new = fresh(ImGuiKey_LeftArrow) || fresh(ImGuiKey_RightArrow) || fresh(ImGuiKey_GamepadDpadLeft) || fresh(ImGuiKey_GamepadDpadRight);
    const float rate = it.kind == Item::Kind::Row && it.row.slider ? 0.05f : 0.14f;
    const int lr = amount(ImGuiKey_RightArrow, ImGuiKey_GamepadDpadRight, 0.32f, rate, g.held[2]) - amount(ImGuiKey_LeftArrow, ImGuiKey_GamepadDpadLeft, 0.32f, rate, g.held[3]);
    const int dir = lr > 0 ? 1 : lr < 0 ? -1 : 0;
    if (lr_new) g.held_since = ImGui::GetTime();
    switch (it.kind) {
        case Item::Kind::Tiles: {
            const int n = static_cast<int>(it.tiles.size());
            if (dir) g.sub = std::clamp(g.sub + dir, 0, n - 1);
            if (press && g.sub < n) act(K::Click, it.id, g.sub);
            break;
        }
        case Item::Kind::Keys: {
            const int n = static_cast<int>(it.keys.size());
            if (dir) g.sub = std::clamp(g.sub + dir, 0, n);
            if (press) act(g.sub < n ? K::KeyBind : K::KeyAdd, it.id, g.sub);
            else if (reset && g.sub < n) act(K::KeyRemove, it.id, g.sub);
            break;
        }
        case Item::Kind::Row: {
            const Row& r = it.row;
            if (r.disabled) break;
            const int n = static_cast<int>(r.stops.size());
            if (reset && r.changed) { act(K::Reset, it.id); break; }
            if (r.button) { if (press) act(K::Click, it.id); break; }
            if (r.slider) { if (dir) act(K::Step, it.id, dir).fast = ImGui::GetTime() - g.held_since > 1.2; break; }
            if (n < 2) break;
            int to = r.idx;
            if (press) to = (r.idx + 1) % n;
            else if (dir && r.idx < 0) to = dir > 0 ? 0 : n - 1;
            else if (dir) to = n > 6 && lr_new ? (r.idx + dir + n) % n : std::clamp(r.idx + dir, 0, n - 1);
            if (to != r.idx) act(K::Pick, it.id, to);
            break;
        }
        default: break;
    }
    return out;
}

void draw(const View& v, const Dialog* dlg) {
    const ImGuiIO& io = ImGui::GetIO();
    find_fonts();
    if (g.fresh_size || (g.drag.empty() && !g.bar && !v.sliding)) g.size = v.size;
    const float was_u = g.u;
    g.u = unit_for(io.DisplaySize, g.size, v.zh);
    g.H = io.DisplaySize.y / g.u;
    g.ground = v.own ? std::max(v.ground, kGround) : std::clamp(v.ground, kGroundMin, 1.0f);     // a page that draws itself has no edge round its text
    if (const int f = focus_index(); g.u != was_u && !g.fresh_size && g.page == v.page && f >= 0 && static_cast<size_t>(f) < g.top.size()) {
        // what is under the mouse stays there, or the middle of the row that is being used
        const float y0 = kTop + g.top[static_cast<size_t>(f)] - g.scroll, y1 = y0 + g.high[static_cast<size_t>(f)], my = io.MousePos.y / was_u;
        const float y = !g.pad && my >= y0 && my < y1 ? my : (y0 + y1) * 0.5f;
        if (y > kTop && y < kTop + g.view) g.anchor = std::max(0.0f, y * was_u / g.u - (y - y0) - kTop);
    }
    g.fresh_size = false;
    g.on_card = false;
    g.zh = v.zh;
    g.glyphs = v.glyphs;
    g.edge = v.own ? kOwnEdge : kEdge;
    g.ctx = ImGui::GetCurrentContext();
    g.drawn_frame = ImGui::GetFrameCount();
    g.mouse = ImVec2(io.MousePos.x / g.u, io.MousePos.y / g.u);

    // which row has the focus
    if (g.page != v.page) {
        if (g.page >= 0) g.places[g.page] = {g.focus, g.sub, g.scroll};
        const Place p = g.places[v.page];
        g.page = v.page;
        g.focus = p.focus;
        g.sub = p.sub;
        g.scroll = g.scroll_to = p.scroll;
        g.follow = true;
        g.anchor = -1.0f;
        g.drag.clear();
        g.top.clear();
    }
    const int was = focus_index();
    g.items = v.items;
    g.own = v.own;
    g.sub_page = v.sub;
    g.typing = v.typing;
    g.waits = !v.restart.empty() || !v.status.empty();
    g.can_restart = v.can_restart && !v.restart.empty();
    g.rail_on = v.rail_on;
    g.rail.clear();
    for (const Rail& r : v.rail) g.rail.push_back(r.page);
    int on = focus_index();
    if (on < 0 && !g.items.empty()) {       // it is gone: the one now in its place, else the nearest one above
        const int n = static_cast<int>(g.items.size()), from = std::clamp(was, 0, n - 1);
        for (int k = from; k < n && on < 0; ++k) if (can_focus(g.items[static_cast<size_t>(k)])) on = k;
        for (int k = from; k >= 0 && on < 0; --k) if (can_focus(g.items[static_cast<size_t>(k)])) on = k;
        if (on >= 0) focus_on(on, 0, true);
        if (on >= 0 && g.items[static_cast<size_t>(on)].kind == Item::Kind::Tiles) {
            const auto& t = g.items[static_cast<size_t>(on)].tiles;
            for (size_t k = 0; k < t.size(); ++k) if (t[k].on) g.sub = static_cast<int>(k);
        }
    }
    if (on >= 0) {
        const Item& it = g.items[static_cast<size_t>(on)];
        if (it.kind == Item::Kind::Tiles) g.sub = std::clamp(g.sub, 0, std::max(0, static_cast<int>(it.tiles.size()) - 1));
        if (it.kind == Item::Kind::Keys) g.sub = std::clamp(g.sub, 0, static_cast<int>(it.keys.size()));
    }

    ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
    ImGui::SetNextWindowSize(io.DisplaySize);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::Begin("##f1_panel", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoNav |
                                            ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoFocusOnAppearing);
    g.dl = ImGui::GetWindowDrawList();
    const int v0 = g.dl->VtxBuffer.Size;
    g.hits.clear();
    if (g.dialog.size() && (!dlg || dlg->id != g.dialog)) g.dialog.clear();

    // the panel and the rail
    hit(0.0f, 0.0f, g.edge, g.H, What::Block);
    const float fade = kRail + (g.edge - kRail) * 0.82f;
    const ImU32 base = rgb(0x101b25, ground_alpha(0xf0)), thin = rgb(0x101b25, ground_alpha(0xdc));
    box(kRail, 0.0f, fade, g.H, base);
    g.dl->AddRectFilledMultiColor(at(fade, 0.0f), at(g.edge, g.H), base, thin, thin, base);
    box(0.0f, 0.0f, kRail, g.H, rgb(0x0b131b, ground_alpha(0xf4)));
    const int rn = static_cast<int>(v.rail.size());
    const float rh = rn ? std::min(67.0f, (g.H - 20.0f) / static_cast<float>(rn)) : 0.0f;
    const float pic = rh < 52.0f ? 20.0f : 24.0f, mid = rh < 52.0f ? 1.5f : 0.0f;      // closer together in a large panel, whose picture is lower
    for (int k = 0; k < rn; ++k) {
        const Rail& r = v.rail[static_cast<size_t>(k)];
        const float y = 10.0f + static_cast<float>(k) * rh;
        const bool cur = k == v.rail_on, hot = over(0.0f, y, kRail, y + rh);
        if (hot && !cur) box(0.0f, y, kRail, y + rh, rgb(0xffffff, 16));
        if (cur) g.dl->AddRectFilledMultiColor(at(0.0f, y + 7.0f), at(4.0f, y + rh - 7.0f), rgb(0xffc56b), rgb(0xffc56b), rgb(0xe2552a), rgb(0xe2552a));
        icon(r.icon, (kRail - pic) * 0.5f, y + rh * 0.5f + 2.0f - pic + mid, pic, cur ? rgb(0xffb35c) : hot ? kWhite : kDim);
        const Type t{13.5f};
        text(t, kRail * 0.5f, y + rh * 0.5f + 18.0f - 2.0f * mid, cur || hot ? kWhite : kDim, shorten(t, r.label, kRail - 6.0f), 0.5f);
        hit(0.0f, y, kRail, y + rh, What::Rail, -1, r.page);
    }

    // the title, and what changes the page, the language and the menu
    const float head_r = g.edge - (kEdge - kR);
    float x = head_r;
    {
        x -= button(Key::R, 0.0f, 0.0f, false, false);
        button(Key::R, x, 42.0f, false, true);
        x -= 6.0f + button(Key::L, 0.0f, 0.0f, false, false);
        button(Key::L, x, 42.0f, false, true);
        x -= 8.0f;
        const auto word = [&](const std::string& s, Action::Kind a) {
            if (s.empty()) return;
            const Type t{15.0f};
            const float w = width(t, s) + 14.0f;
            x -= w + 4.0f;
            const bool hot = over(x, 30.0f, x + w, 54.0f);
            if (hot) box(x, 30.0f, x + w, 54.0f, rgb(0xffffff, 28), 4.0f);
            text(t, x + w * 0.5f, 47.0f, hot ? kWhite : kDim, s, 0.5f);
            hit_do(x, 28.0f, x + w, 56.0f, a);
        };
        word(v.lang, Action::Kind::Language);
        word(v.other, Action::Kind::Other);
    }
    float tx = kL;
    if (v.sub) {
        const bool hot = over(kRowL, 24.0f, kL + 18.0f, 62.0f);
        chevron(kL + 4.0f, 43.0f, -1.0f, 8.0f, hot ? kWhite : kGold, 2.6f);
        hit_do(kRowL, 22.0f, kL + 18.0f, 64.0f, Action::Kind::Back);
        tx += 20.0f;
    }
    float ts = 32.0f;
    while (ts > 18.0f && width({ts, true}, v.title) > x - tx - 10.0f) ts -= 1.0f;
    text({ts, true}, tx, 53.0f, kWhite, v.title);
    box(kL, 70.0f, kL + 370.0f + (g.edge - kEdge), 72.0f, kGold);
    g.dl->AddRectFilledMultiColor(at(kL + 370.0f + (g.edge - kEdge), 70.0f), at(kL + 560.0f + (g.edge - kEdge), 72.0f), kGold, rgb(0xf0b44a, 0), rgb(0xf0b44a, 0), kGold);

    // the rows
    const float bottom = g.H - (g.waits ? 112.0f : 66.0f);
    g.view = bottom - kTop;
    if (!v.own) {
        const int n = static_cast<int>(g.items.size());
        g.top.assign(static_cast<size_t>(n), 0.0f);
        g.high.assign(static_cast<size_t>(n), 0.0f);
        float y = 0.0f;
        for (int k = 0; k < n; ++k) {
            g.top[static_cast<size_t>(k)] = y;
            g.high[static_cast<size_t>(k)] = item(g.items[static_cast<size_t>(k)], k, k == on, y, false);
            y += g.high[static_cast<size_t>(k)];
        }
        g.content = y + 6.0f;
        const float most = std::max(0.0f, g.content - g.view);
        if (on >= 0 && (g.follow || g.anchor >= 0.0f)) {
            if (g.anchor >= 0.0f) g.scroll = g.scroll_to = std::clamp(g.top[static_cast<size_t>(on)] - g.anchor, 0.0f, most);
            float y0 = g.top[static_cast<size_t>(on)], y1 = y0 + g.high[static_cast<size_t>(on)];
            if (g.follow) {             // with the heading over it, and with all of the page's end or start
                int k = on;
                while (k > 0 && !can_focus(g.items[static_cast<size_t>(k - 1)])) --k;
                if (y1 - g.top[static_cast<size_t>(k)] <= g.view) y0 = g.top[static_cast<size_t>(k)];
                k = on;
                while (k + 1 < n && !can_focus(g.items[static_cast<size_t>(k + 1)])) ++k;
                if (k + 1 == n && g.content - y0 <= g.view) y1 = g.content;
                else if (k + 1 < n && y1 + 30.0f - y0 <= g.view) y1 += 30.0f;
                if (y0 > 0.0f && k + 1 < n && y1 - (y0 - 20.0f) <= g.view) y0 -= 20.0f;
            }
            if (y1 - g.scroll_to > g.view) g.scroll_to = y1 - g.view;
            if (y0 < g.scroll_to) g.scroll_to = y0;
        }
        const bool jump = g.follow && ImGui::GetTime() - g.opened < 0.05;
        g.follow = false;
        g.anchor = -1.0f;
        g.scroll_to = std::clamp(g.scroll_to, 0.0f, most);
        g.scroll += (g.scroll_to - g.scroll) * (jump ? 1.0f : 1.0f - std::exp(-24.0f * std::min(io.DeltaTime, 0.1f)));
        if (std::fabs(g.scroll_to - g.scroll) < 0.3f) g.scroll = g.scroll_to;
        g.scroll = std::clamp(g.scroll, 0.0f, most);

        g.dl->PushClipRect(at(kRail, kTop), at(g.edge, bottom), true);
        const size_t h0 = g.hits.size();
        const float off = kTop - g.scroll;
        for (int k = 0; k < n; ++k) {
            const float iy = g.top[static_cast<size_t>(k)] + off, ih = g.high[static_cast<size_t>(k)];
            if (iy + ih < kTop - 4.0f || iy > bottom + 4.0f) continue;
            const Item& it = g.items[static_cast<size_t>(k)];
            const bool plain = it.kind == Item::Kind::Row || it.kind == Item::Kind::Keys;
            if (plain && k != on && k > 0 && k - 1 != on) {
                const Item::Kind before = g.items[static_cast<size_t>(k - 1)].kind;
                if (before == Item::Kind::Row || before == Item::Kind::Keys) box(kRowL, iy - 0.5f, kRowR, iy + 0.5f, rgb(0xffffff, 0x18));
            }
            item(it, k, k == on, iy, true);
            g.on_card = false;
        }
        g.dl->PopClipRect();
        for (size_t k = h0; k < g.hits.size(); ++k) {       // what is cut off cannot be clicked
            g.hits[k].y0 = std::max(g.hits[k].y0, kTop);
            g.hits[k].y1 = std::min(g.hits[k].y1, bottom);
        }
        if (most > 0.0f) {
            const float kh = std::max(30.0f, g.view * g.view / g.content), ky = kTop + (g.view - kh) * (g.scroll / most);
            const bool hot = g.bar || over(kRowR, kTop, kEdge, bottom);
            box(480.0f, kTop, 483.0f, bottom, rgb(0xffffff, 16), 1.5f);
            box(480.0f, ky, 483.0f, ky + kh, hot ? kWhite : rgb(0xffffff, 96), 1.5f);
            hit(kRowR, kTop, kEdge, bottom, What::Bar, -1, 0, g.mouse.y >= ky && g.mouse.y < ky + kh ? ky : g.mouse.y - kh * 0.5f);
        }
    }

    // what waits for a restart, or a quiet line in its place
    if (g.waits) {
        const float y = g.H - 104.0f;
        box(kL, y, head_r, y + 1.0f, rgb(0xffffff, 0x22));
        float right = head_r;
        if (!v.restart.empty() && v.can_restart) {
            const Type t{17.0f, true};
            const char* s = tr("重启", "Restart");
            const float w = width(t, s), bw = button(Key::X, 0.0f, 0.0f, true, false);
            const float bx = head_r - w - 7.0f - bw;
            if (over(bx - 6.0f, y + 6.0f, head_r + 6.0f, y + 34.0f)) box(bx - 6.0f, y + 6.0f, head_r + 6.0f, y + 34.0f, rgb(0xffffff, 24), 5.0f);
            button(Key::X, bx, y + 20.0f, true, true);
            text(t, head_r, y + 25.6f, kWhite, s, 1.0f);
            hit_do(bx - 6.0f, y + 4.0f, head_r + 6.0f, y + 36.0f, Action::Kind::Restart);
            right = bx - 14.0f;
        }
        const Type t{16.5f};
        text(t, kL, y + 25.6f, v.restart.empty() ? kDim : kChanged, shorten(t, v.restart.empty() ? v.status : v.restart, right - kL));
    }

    // the bottom line
    {
        const float y = g.H - 42.0f;
        float lx = kL;
        const auto entry = [&](Key k, const char* s, Action::Kind a) {
            const Type t{16.0f};
            const float bw = button(k, 0.0f, 0.0f, true, false), w = bw + 7.0f + width(t, s);
            const bool hot = over(lx - 5.0f, y - 15.0f, lx + w + 5.0f, y + 15.0f);
            if (hot) box(lx - 5.0f, y - 15.0f, lx + w + 5.0f, y + 15.0f, rgb(0xffffff, 24), 5.0f);
            button(k, lx, y, true, true);
            text(t, lx + bw + 7.0f, y + 5.4f, hot ? kWhite : rgb(0xdfe7ea), s);
            hit_do(lx - 5.0f, y - 15.0f, lx + w + 5.0f, y + 15.0f, a);
            lx += w + 21.0f;
        };
        if (on >= 0 && !v.own) {
            const Item& it = g.items[static_cast<size_t>(on)];
            if (it.kind == Item::Kind::Row && it.row.changed && !it.row.disabled) entry(Key::Y, tr("默认值", "Default"), Action::Kind::Reset);
            if (it.kind == Item::Kind::Keys && g.sub < static_cast<int>(it.keys.size())) entry(Key::Y, tr("移除", "Remove"), Action::Kind::KeyRemove);
        }
        entry(Key::B, v.sub ? tr("返回", "Back") : tr("关闭", "Close"), v.sub ? Action::Kind::Back : Action::Kind::Close);
        entry(Key::Plus, tr("退出游戏", "Quit game"), Action::Kind::Quit);
    }

    if (!v.toast.empty()) {
        const Type t{16.5f};
        const float h = para(t, kL, 0.0f, kR - kL - 6.0f, kWhite, v.toast, false) + 20.0f, y1 = bottom - 4.0f;
        box(kRowL, y1 - h, kRowR, y1, rgb(0x24384a, 250), 3.0f);
        box(kRowL, y1 - h, kRowL + 4.0f, y1, v.toast_warn ? kFire : kGold);
        g.on_card = true;
        para(t, kL, y1 - h + 10.0f, kR - kL - 6.0f, kWhite, v.toast, true);
        g.on_card = false;
    }
    if (dlg) draw_dialog(*dlg);

    // it slides in when it opens
    if (const float t = static_cast<float>(ImGui::GetTime() - g.opened) / 0.13f; g.opened >= 0.0 && t < 1.0f) {
        const float e = 1.0f - (1.0f - t) * (1.0f - t);
        for (int k = v0; k < g.dl->VtxBuffer.Size; ++k) {
            ImDrawVert& p = g.dl->VtxBuffer[k];
            p.pos.x -= (1.0f - e) * 40.0f * g.u;
            p.col = (p.col & ~IM_COL32_A_MASK) | (static_cast<ImU32>(static_cast<float>((p.col >> IM_COL32_A_SHIFT) & 0xff) * e) << IM_COL32_A_SHIFT);
        }
    }
    ImGui::End();
    ImGui::PopStyleVar(2);
    ImGui::SetNextFrameWantCaptureKeyboard(true);
    ImGui::SetNextFrameWantCaptureMouse(true);
}

}  // namespace nxrt::play::panel
