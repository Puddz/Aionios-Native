// SPDX-License-Identifier: GPL-3.0-or-later
#include "play_hud_edit.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <string_view>

#include "imgui.h"
#include "nxrt/config.h"
#include "nxrt/hud_parts.h"
#include "nxrt/log.h"
#include "nxrt/overlay.h"

namespace nxrt::play {
namespace {

constexpr ImU32 kGold = IM_COL32(240, 198, 92, 255), kFrame = IM_COL32(72, 220, 194, 220), kGrey = IM_COL32(150, 160, 172, 200);
constexpr ImGuiConfigFlags kNav = ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_NavEnableGamepad;
constexpr const char* kSection = "xc3";

enum class Drag { None, Move, Size };
enum { kField, kBattle, kChain, kMenu, kSystem, kAll, kFilters };

struct Editor {
    bool open = false;
    bool zh = false;
    int sel = 0;
    std::string sel_id;                 // its name: the pieces of a menu page can change their numbers while the editor is open
    int filter = kAll;
    Drag drag = Drag::None;
    hud::Place from;                    // the dragged part's place when the drag began
    float mx = 0, my = 0;               // the pointer then, in HUD units
    float cx = 0, cy = 0, ax = 0, ay = 0;   // Size: the grabbed corner and the point that stays put
    bool unsaved = false;
    float held = 0;                     // seconds a direction has been held
    float guide_x = NAN, guide_y = NAN; // where the drag has snapped to
    std::string start;                  // the layout when the editor was opened, for "Undo changes"
    std::string error;
    std::string pad_help;
};
Editor E;

const char* tr(const char* zh, const char* en) { return E.zh ? zh : en; }
bool ctrl() { return ImGui::IsKeyDown(ImGuiKey_LeftCtrl) || ImGui::IsKeyDown(ImGuiKey_RightCtrl); }
bool shift() { return ImGui::IsKeyDown(ImGuiKey_LeftShift) || ImGui::IsKeyDown(ImGuiKey_RightShift); }   // io.KeyShift needs events the overlay does not send
bool shown(int i) {
    const hud::Part& p = hud::part(i);
    return E.filter == kAll || (E.filter == kField ? p.field : E.filter == kBattle ? p.battle : E.filter == kChain ? p.chain : E.filter == kMenu ? p.menu : p.system);
}

// HUD units to pixels of the window and back.
struct Map {
    float ox = 0, oy = 0, sx = 1, sy = 1;
    ImVec2 px(float x, float y) const { return {ox + x * sx, oy + y * sy}; }
    float hx(float x) const { return (x - ox) / sx; }
    float hy(float y) const { return (y - oy) / sy; }
};
Map map_now() {
    const ImVec2 disp = ImGui::GetIO().DisplaySize;
    const hud::Box pic = hud::picture(), v = hud::view();
    Map m;
    m.sx = pic.w * disp.x / v.w;
    m.sy = pic.h * disp.y / v.h;
    m.ox = pic.x * disp.x - v.x * m.sx;
    m.oy = pic.y * disp.y - v.y * m.sy;
    return m;
}

void put(int i, hud::Place p) {
    if (hud::part(i).pinned) p.x = p.y = 0.0f;
    if (p == hud::place(i)) return;
    hud::set_place(i, p);
    E.unsaved = true;
}

void save() {
    if (!E.unsaved) return;
    E.unsaved = false;
    std::string err;
    E.error.clear();
    if (!config_write(kSection, "hud_layout", hud::save(), &err) || !config_write(kSection, "hud_custom", "true", &err)) E.error = err;
}

void select_next(int step) {
    const int n = hud::count();
    for (int k = 1; k <= n; ++k) {
        const int i = ((E.sel + step * k) % n + n) % n;
        if (shown(i)) { E.sel = i; return; }
    }
}
void set_filter(int f) {
    E.filter = f;
    if (!shown(E.sel)) select_next(1);
}
bool any_selected() { return E.sel < hud::count() && shown(E.sel); }   // the menu filter can be empty
void keep_selection() {   // after edit_frame(): the pieces of the menu page may be new
    if (E.sel_id != hud::part(E.sel).id) {
        int found = -1;
        for (int i = 0; i < hud::count() && found < 0; ++i)
            if (E.sel_id == hud::part(i).id) found = i;
        E.drag = Drag::None;
        E.sel = std::max(found, 0);
    }
    if (!shown(E.sel)) select_next(1);
}

void resize(int i, float scale) {
    hud::Place p = hud::place(i);
    p.scale = std::clamp(std::round(scale * 100.0f) / 100.0f, hud::kMinScale, hud::kMaxScale);
    put(i, hud::keep_in_view(i, p));
}

void fade(int i, float opacity) {
    hud::Place p = hud::place(i);
    p.opacity = std::clamp(std::round(opacity * 100.0f) / 100.0f, 0.0f, 1.0f);
    put(i, p);
}

// The corner that sizes a part: the one furthest from its anchor.
ImVec2 grip_of(int i, const hud::Box& b) {
    const hud::Part& p = hud::part(i);
    const bool left = p.ax - p.x > p.x + p.w - p.ax, top = p.ay - p.y > p.y + p.h - p.ay;
    return {left ? b.x : b.x + b.w, top ? b.y : b.y + b.h};
}

// Edges and middles close to those of the screen, the HUD and the other parts are drawn to them. One axis: how far to move
// [at, at + len], and in *line where it then touches.
float snap(int self, bool horizontal, float at, float len, float reach, float* line) {
    const hud::Box v = hud::view();
    const float size = horizontal ? hud::kWidth : hud::kHeight, lo = horizontal ? v.x : v.y, hi = lo + (horizontal ? v.w : v.h);
    float best = reach, move = 0.0f;
    *line = NAN;
    const auto look = [&](float mine, float to) {
        if (std::fabs(to - mine) >= best) return;
        best = std::fabs(to - mine);
        move = to - mine;
        *line = to;
    };
    for (float edge : {lo, 0.0f, size, hi}) {
        look(at, edge);
        look(at + len, edge);
    }
    look(at + 0.5f * len, 0.5f * size);
    for (int i = 0; i < hud::count(); ++i) {
        if (i == self || !shown(i) || hud::place(i).hidden) continue;
        const hud::Box b = hud::box(i);
        const float a = horizontal ? b.x : b.y, z = a + (horizontal ? b.w : b.h);
        for (float edge : {a, z}) {
            look(at, edge);
            look(at + len, edge);
        }
        look(at + 0.5f * len, 0.5f * (a + z));
    }
    return move;
}

void mouse(const Map& m, bool on_canvas, float grip) {
    const ImGuiIO& io = ImGui::GetIO();
    const float mx = m.hx(io.MousePos.x), my = m.hy(io.MousePos.y);
    if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) E.drag = Drag::None;
    if (on_canvas) {
        int over = -1;                  // the smallest part under the pointer: small ones lie on top of large ones
        bool on_grip = false;
        float area = INFINITY;
        // How far a part's corner is from the pointer in pixels, INFINITY when it is out of reach. Panels of a menu stand edge to edge: of two
        // corners in reach the nearer one counts, and the selected part's before any other.
        const auto corner = [&](int i, const hud::Box& b) {
            const ImVec2 g = grip_of(i, b);
            const float dx = std::fabs(mx - g.x) * m.sx, dy = std::fabs(my - g.y) * m.sy;
            return dx > grip || dy > grip ? INFINITY : i == E.sel ? -1.0f : dx + dy;
        };
        int nearest = -1;
        float best = INFINITY;
        for (int i = 0; i < hud::count(); ++i)
            if (const float d = shown(i) ? corner(i, hud::box(i)) : INFINITY; d < best) { best = d; nearest = i; }
        for (int i = 0; i < hud::count(); ++i) {
            if (!shown(i)) continue;
            const hud::Box b = hud::box(i);
            const bool here = i == nearest;
            if (!here && corner(i, b) < INFINITY) continue;
            const bool in = mx >= b.x && my >= b.y && mx <= b.x + b.w && my <= b.y + b.h;
            const float a = (i == E.sel && here) ? 0.0f : b.w * b.h;
            if ((in || here) && a < area) { area = a; over = i; on_grip = here; }
        }
        if (over >= 0) {
            if (io.MouseWheel != 0.0f) {
                E.sel = over;
                if (ctrl()) fade(over, hud::place(over).opacity + 0.05f * io.MouseWheel);
                else resize(over, hud::place(over).scale + 0.05f * io.MouseWheel);
            }
            if (ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
                E.sel = over;
                hud::Place p = hud::place(over);
                p.hidden = !p.hidden;
                put(over, p);
            }
            if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
                const hud::Part& part = hud::part(over);
                const hud::Root r = hud::root(over);
                const ImVec2 g = grip_of(over, hud::box(over));
                E.sel = over;
                E.drag = on_grip ? Drag::Size : part.pinned ? Drag::None : Drag::Move;
                E.from = part.roams ? hud::keep_in_view(over, hud::place(over)) : hud::place(over);
                E.mx = mx;
                E.my = my;
                E.cx = g.x;
                E.cy = g.y;
                E.ax = r.x + r.scale * part.ax;
                E.ay = r.y + r.scale * part.ay;
            }
        }
    }
    E.guide_x = E.guide_y = NAN;
    if (E.drag == Drag::Move && (mx != E.mx || my != E.my || hud::place(E.sel) != E.from)) {
        hud::Place p = E.from;
        p.x += mx - E.mx;
        p.y += my - E.my;
        if (!shift()) {
            const hud::Box b = hud::box_at(E.sel, p);
            p.x += snap(E.sel, true, b.x, b.w, 0.6f * grip / m.sx, &E.guide_x);
            p.y += snap(E.sel, false, b.y, b.h, 0.6f * grip / m.sy, &E.guide_y);
        }
        p.x = std::round(p.x);
        p.y = std::round(p.y);
        put(E.sel, hud::keep_in_view(E.sel, p));
    } else if (E.drag == Drag::Size) {
        const float gx = E.cx - E.ax, gy = E.cy - E.ay, len = gx * gx + gy * gy;
        if (len > 1.0f) {
            float s = E.from.scale * ((E.cx + mx - E.mx - E.ax) * gx + (E.cy + my - E.my - E.ay) * gy) / len;
            if (std::fabs(s - 1.0f) < 0.02f) s = 1.0f;
            resize(E.sel, s);
        }
    }
}

bool pressed(ImGuiKey a, ImGuiKey b, bool repeat = false) { return ImGui::IsKeyPressed(a, repeat) || ImGui::IsKeyPressed(b, repeat); }

// True when the player is done.
bool keys() {
    const ImGuiIO& io = ImGui::GetIO();
    if (io.WantTextInput || E.drag != Drag::None) return false;
    const bool leave = pressed(ImGuiKey_Escape, ImGuiKey_GamepadFaceRight) || pressed(ImGuiKey_Enter, ImGuiKey_KeypadEnter);
    if (pressed(ImGuiKey_F, ImGuiKey_GamepadFaceLeft)) set_filter((E.filter + 1) % kFilters);
    if (!any_selected()) return leave;
    const auto down = [](ImGuiKey a, ImGuiKey b) { return ImGui::IsKeyDown(a) || ImGui::IsKeyDown(b); };
    const int dx = down(ImGuiKey_RightArrow, ImGuiKey_GamepadDpadRight) - down(ImGuiKey_LeftArrow, ImGuiKey_GamepadDpadLeft);
    const int dy = down(ImGuiKey_DownArrow, ImGuiKey_GamepadDpadDown) - down(ImGuiKey_UpArrow, ImGuiKey_GamepadDpadUp);
    if (dx || dy) {   // one step at first, then a glide that gets faster
        const float before = E.held;
        E.held += io.DeltaTime;
        float step = before == 0.0f ? (shift() ? 10.0f : 1.0f) : 0.0f;
        if (E.held > 0.3f) step = (shift() ? 3.0f : 1.0f) * std::min(120.0f + 500.0f * (E.held - 0.3f), 900.0f) * io.DeltaTime;
        if (step > 0.0f) {
            hud::Place p = hud::place(E.sel);
            p.x += step * static_cast<float>(dx);
            p.y += step * static_cast<float>(dy);
            put(E.sel, hud::keep_in_view(E.sel, p));
        }
    } else if (E.held != 0.0f) {
        E.held = 0.0f;
        hud::Place p = hud::place(E.sel);
        p.x = std::round(p.x);
        p.y = std::round(p.y);
        put(E.sel, p);
    }
    const float size = hud::place(E.sel).scale;
    if (pressed(ImGuiKey_Equal, ImGuiKey_KeypadAdd, true) || ImGui::IsKeyPressed(ImGuiKey_GamepadR2, true)) resize(E.sel, size + 0.01f);
    if (pressed(ImGuiKey_Minus, ImGuiKey_KeypadSubtract, true) || ImGui::IsKeyPressed(ImGuiKey_GamepadL2, true)) resize(E.sel, size - 0.01f);
    const float opacity = hud::place(E.sel).opacity;
    if (pressed(ImGuiKey_P, ImGuiKey_GamepadStart, true)) fade(E.sel, opacity + 0.05f);
    if (pressed(ImGuiKey_O, ImGuiKey_GamepadBack, true)) fade(E.sel, opacity - 0.05f);
    if (ImGui::IsKeyPressed(ImGuiKey_Tab, false)) select_next(shift() ? -1 : 1);
    if (ImGui::IsKeyPressed(ImGuiKey_GamepadR1, false)) select_next(1);
    if (ImGui::IsKeyPressed(ImGuiKey_GamepadL1, false)) select_next(-1);
    if (pressed(ImGuiKey_H, ImGuiKey_GamepadFaceDown)) {
        hud::Place p = hud::place(E.sel);
        p.hidden = !p.hidden;
        put(E.sel, p);
    }
    if (pressed(ImGuiKey_R, ImGuiKey_GamepadFaceUp)) put(E.sel, {});
    return leave;
}

// Stand-ins for what the game puts over things in the world, about as it draws them (Xenoblade 3), in the units of the part's own box: the red
// hexagon over a quest's destination with the distance under it, the bubble over a person with the name beside it, and the balloon with what
// someone says.
void pinned_sample(const Map& m, int i) {
    const hud::Part& p = hud::part(i);
    const hud::Box b = hud::box(i);
    const float s = b.h / p.h, k = s * m.sy, opacity = hud::place(i).opacity;
    const auto at = [&](float x, float y) { return m.px(b.x + s * x, b.y + s * y); };
    const auto col = [&](int r, int g, int bl) { return IM_COL32(r, g, bl, static_cast<int>(std::lround(255.0f * opacity))); };
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const auto text = [&](float x, float y, float size, bool middle, const char* t, bool dark = false) {   // y: its middle
        ImFont* font = ImGui::GetFont();
        const ImVec2 wh = font->CalcTextSizeA(size * k, INFINITY, 0.0f, t), a = at(x, y);
        const ImVec2 o(a.x - (middle ? 0.5f * wh.x : 0.0f), a.y - 0.5f * wh.y);
        if (!dark) dl->AddText(font, size * k, ImVec2(o.x + 1.5f * k, o.y + 1.5f * k), col(30, 22, 16), t);
        dl->AddText(font, size * k, o, dark ? col(52, 40, 34) : col(255, 250, 233), t);
    };
    if (std::string_view(p.id) == "quest_marker") {
        dl->AddNgonFilled(at(63, 63), 38.0f * k, col(255, 226, 226), 6);
        dl->AddNgonFilled(at(63, 63), 33.0f * k, col(186, 40, 34), 6);
        dl->AddRectFilled(at(59, 44), at(67, 67), col(255, 250, 233));
        dl->AddRectFilled(at(59, 72), at(67, 80), col(255, 250, 233));
        text(63, 118, 27, true, "44m");
    } else if (std::string_view(p.id) == "npc_speech") {
        dl->AddRectFilled(at(0, 0), at(p.w, 100), col(236, 230, 226), 20.0f * k);
        dl->AddTriangleFilled(at(0.5f * p.w - 11, 99), at(0.5f * p.w + 11, 99), at(0.5f * p.w, p.h), col(236, 230, 226));
        text(0.5f * p.w, 50, 36, true, tr("人物说的话显示在这里。", "What people say."), true);
    } else {
        dl->AddTriangleFilled(at(62, 82), at(80, 68), at(82, 84), col(255, 208, 64));
        dl->AddCircleFilled(at(54.5f, 54.5f), 31.0f * k, col(255, 208, 64));
        dl->AddCircleFilled(at(54.5f, 54.5f), 28.0f * k, col(58, 46, 24));
        for (float x : {42.5f, 54.5f, 66.5f}) dl->AddCircleFilled(at(x, 54.5f), 4.0f * k, col(255, 226, 120));
        text(107, 58, 34, false, tr("人物名字", "Name"));
    }
}

// Two lines of speech in the subtitles' frame, about as the game draws them there (Xenoblade 3: 46 units tall, 53 apart, 26 over the
// frame's lower edge). There is seldom a real one on the screen while the editor is open.
void sample(const Map& m, int i) {
    const hud::Part& p = hud::part(i);
    const hud::Place place = hud::place(i);
    const char* const lines[2] = {tr("字幕显示在这里，", "Subtitles are shown here,"), tr("最多两行。", "in up to two lines.")};
    const hud::Box b = hud::box(i);
    const float s = b.h / p.h, size = 46.0f * s * m.sy, edge = std::max(1.0f, 0.05f * size);
    const auto alpha = [&](float a) { return static_cast<int>(std::lround(a * place.opacity)); };
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImFont* font = ImGui::GetFont();
    for (int l = 0; l < 2; ++l) {
        const ImVec2 mid = m.px(b.x + 0.5f * b.w, b.y + b.h - s * (l ? 26.0f : 79.0f)), wh = font->CalcTextSizeA(size, INFINITY, 0.0f, lines[l]);
        const ImVec2 at(mid.x - 0.5f * wh.x, mid.y - 0.5f * wh.y);
        for (int k = 0; k < 8; ++k) {
            const float a = 0.785398f * static_cast<float>(k);
            dl->AddText(font, size, ImVec2(at.x + edge * std::cos(a), at.y + edge * std::sin(a)), IM_COL32(40, 28, 20, alpha(90.0f)), lines[l]);
        }
        dl->AddText(font, size, at, IM_COL32(255, 250, 233, alpha(255.0f)), lines[l]);
    }
}

void frames(const Map& m, float grip) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImFont* font = ImGui::GetFont();
    const float fs = ImGui::GetFontSize(), line = std::max(1.0f, fs / 18.0f);
    for (int pass = 0; pass < 2; ++pass)   // the selected one last, on top
        for (int i = 0; i < hud::count(); ++i) {
            const bool sel = i == E.sel;
            if (!shown(i) || sel != (pass == 1)) continue;
            const hud::Box b = hud::box(i);
            const bool hidden = hud::place(i).hidden;
            const ImVec2 a = m.px(b.x, b.y), z = m.px(b.x + b.w, b.y + b.h);
            const ImU32 col = sel ? kGold : hidden ? kGrey : kFrame;
            dl->AddRectFilled(a, z, hidden ? IM_COL32(30, 34, 40, 150) : sel ? IM_COL32(240, 198, 92, 40) : IM_COL32(40, 120, 150, 45), 3.0f * line);
            dl->AddRect(a, z, col, 3.0f * line, 0, sel ? 2.5f * line : 1.5f * line);
            if (hud::part(i).pinned && !hidden) pinned_sample(m, i);
            else if (hud::sample() == i) sample(m, i);
            char name[96];
            std::snprintf(name, sizeof name, hidden ? tr("%s（隐藏）", "%s (hidden)") : "%s", tr(hud::part(i).zh, hud::part(i).en));
            // The name inside the frame's top edge, or under it when the frame is off the top of the window. A menu's piece is full of text up to
            // its edges, and a marker is small, so their names go above the frame, or below it at the top of the window.
            const float width = font->CalcTextSizeA(fs, INFINITY, 0.0f, name).x;
            const bool outside = hud::part(i).menu || hud::part(i).pinned, above = outside && a.y > 1.3f * fs;
            const bool below = outside && !above && z.y + 1.4f * fs < ImGui::GetIO().DisplaySize.y;
            const ImVec2 at(std::clamp(a.x + 0.4f * fs, 2.0f, std::max(2.0f, ImGui::GetIO().DisplaySize.x - width - 2.0f)),
                            std::max(above ? a.y - 1.15f * fs : below ? z.y + 0.15f * fs : a.y + 0.2f * fs, 2.0f));
            if (outside)
                dl->AddRectFilled(ImVec2(at.x - 0.3f * fs, at.y - 0.05f * fs), ImVec2(at.x + width + 0.3f * fs, at.y + 1.15f * fs), IM_COL32(12, 18, 26, 190), 3.0f * line);
            dl->AddText(ImVec2(at.x + line, at.y + line), IM_COL32(0, 0, 0, 230), name);
            dl->AddText(at, col, name);
            const ImVec2 g = grip_of(i, b), c = m.px(g.x, g.y);
            const float r = (sel ? 0.6f : 0.35f) * grip;
            dl->AddRectFilled(ImVec2(c.x - r, c.y - r), ImVec2(c.x + r, c.y + r), col, 2.0f * line);
            if (sel) dl->AddRect(ImVec2(c.x - r, c.y - r), ImVec2(c.x + r, c.y + r), IM_COL32(20, 20, 20, 255), 2.0f * line, 0, line);
        }
    const hud::Box v = hud::view();
    if (std::isfinite(E.guide_x)) dl->AddLine(m.px(E.guide_x, v.y), m.px(E.guide_x, v.y + v.h), kGold, line);
    if (std::isfinite(E.guide_y)) dl->AddLine(m.px(v.x, E.guide_y), m.px(v.x + v.w, E.guide_y), kGold, line);
}

// The selected part: its name with the arrows to the next ones, and its numbers.
void controls(float em) {
    const hud::Part& part = hud::part(E.sel);
    const float arrow = ImGui::GetFrameHeight(), gap = ImGui::GetStyle().ItemSpacing.x;
    if (ImGui::ArrowButton("##prev", ImGuiDir_Left)) select_next(-1);
    ImGui::SameLine();
    ImGui::PushStyleColor(ImGuiCol_Text, kGold);
    const char* name = tr(part.zh, part.en);
    const float room = ImGui::GetContentRegionAvail().x - arrow - gap;
    const float x0 = ImGui::GetCursorPosX();
    ImGui::SetCursorPosX(x0 + std::max(0.0f, 0.5f * (room - ImGui::CalcTextSize(name).x)));
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(name);
    ImGui::PopStyleColor();
    ImGui::SameLine(x0 + room + gap);
    if (ImGui::ArrowButton("##next", ImGuiDir_Right)) select_next(1);

    hud::Place p = hud::place(E.sel);
    int x = static_cast<int>(std::lround(p.x)), y = static_cast<int>(std::lround(p.y)), size = static_cast<int>(std::lround(p.scale * 100.0f));
    ImGui::PushItemWidth(-6.5f * em);
    bool moved = false;
    if (!part.pinned) {
        moved = ImGui::DragInt(tr("左右", "Left / right"), &x, 1.0f, -4000, 4000);
        moved |= ImGui::DragInt(tr("上下", "Up / down"), &y, 1.0f, -4000, 4000);
    }
    if (moved) {
        p.x = static_cast<float>(x);
        p.y = static_cast<float>(y);
        put(E.sel, hud::keep_in_view(E.sel, p));
    }
    if (ImGui::SliderInt(tr("大小", "Size"), &size, static_cast<int>(hud::kMinScale * 100.0f), static_cast<int>(hud::kMaxScale * 100.0f), "%d%%", ImGuiSliderFlags_AlwaysClamp))
        resize(E.sel, static_cast<float>(size) / 100.0f);
    int opacity = static_cast<int>(std::lround(p.opacity * 100.0f));
    if (ImGui::SliderInt(tr("不透明度", "Opacity"), &opacity, 0, 100, "%d%%", ImGuiSliderFlags_AlwaysClamp)) fade(E.sel, static_cast<float>(opacity) / 100.0f);
    ImGui::PopItemWidth();
    bool show = !p.hidden;
    if (ImGui::Checkbox(tr("显示", "Show it"), &show)) {
        p = hud::place(E.sel);
        p.hidden = !show;
        put(E.sel, p);
    }
    ImGui::SameLine();
    if (ImGui::Button(tr("重置此项", "Reset this part"))) put(E.sel, {});
    if (part.pinned)
        ImGui::TextWrapped("%s", tr("它显示在游戏世界中的目标上方，因此不能移动。方框中是示例。", "It stands over something in the world, so it can't be moved. The frame shows a sample."));
}

// The window with the numbers. True when the player is done.
bool panel() {
    const ImVec2 disp = ImGui::GetIO().DisplaySize;
    const float em = ImGui::GetFontSize();
    bool done = false;
    ImGui::SetNextWindowPos(ImVec2(0.5f * disp.x, 0.5f * disp.y), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    const char* const filters[kFilters] = {tr("探索", "Field"), tr("战斗", "Battle"), tr("连锁攻击", "Chain Attack"), tr("菜单", "Menu"), tr("系统", "System"), tr("全部", "All")};
    const ImGuiStyle& style = ImGui::GetStyle();
    float row = 2.0f * style.WindowPadding.x - style.ItemSpacing.x;   // the filters side by side
    for (const char* f : filters) row += ImGui::GetFrameHeight() + style.ItemInnerSpacing.x + ImGui::CalcTextSize(f).x + style.ItemSpacing.x;
    ImGui::SetNextWindowSize(ImVec2(std::max(22.0f * em, row), 0.0f), ImGuiCond_Always);
    char title[64];
    std::snprintf(title, sizeof title, "%s###hud_edit", tr("编辑 HUD", "Edit HUD"));
    constexpr ImGuiWindowFlags kFlags = ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoNav |
                                        ImGuiWindowFlags_AlwaysAutoResize;
    if (ImGui::Begin(title, nullptr, kFlags)) {
        for (int f = 0; f < kFilters; ++f) {
            if (f) ImGui::SameLine();
            if (ImGui::RadioButton(filters[f], E.filter == f)) set_filter(f);
        }
        ImGui::Separator();
        if (any_selected()) controls(em);
        else ImGui::TextWrapped("%s", tr("现在没有打开菜单页面。请先在游戏中打开要更改的页面，再回到这里。",
                                         "No page of the game's menu is open. Open the one you want to change in the game first, then come back here."));
        if (E.filter == kMenu && any_selected())
            ImGui::TextWrapped("%s", tr("这里是当前打开的页面。同一部分出现在其他页面时也会一起移动。",
                                        "These are the pieces of the page that is open now. A piece that other pages use too moves there as well."));
        ImGui::Separator();
        if (ImGui::Button(tr("完成", "Done"), ImVec2(5.0f * em, 0.0f))) done = true;
        ImGui::SameLine();
        if (ImGui::Button(tr("撤销更改", "Undo changes"))) {
            hud::parse(E.start);
            E.unsaved = true;
        }
        ImGui::SameLine();
        if (ImGui::Button(tr("全部重置", "Reset all"))) {
            hud::reset();
            E.unsaved = true;
        }
        ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32(165, 182, 200, 255));
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextUnformatted(tr("拖动方框即可移动，拖动边角调整大小，右键点击隐藏。", "Drag a frame to move it, its corner to size it, right click to hide it."));
        if (ImGui::TreeNodeEx(tr("按键说明", "Keys and buttons"), ImGuiTreeNodeFlags_NoTreePushOnOpen | ImGuiTreeNodeFlags_SpanAvailWidth)) {
            ImGui::TextUnformatted(tr("鼠标：滚轮调整大小，Ctrl + 滚轮调整不透明度；按住 Shift 拖动时不吸附。",
                                      "Mouse: the wheel sizes too, with Ctrl it changes the opacity. Hold Shift while dragging to stop it snapping."));
            ImGui::TextUnformatted(tr("键盘：方向键移动（Shift 更快），+ / - 大小，O / P 不透明度，Tab 下一个，H 隐藏，R 重置，F 筛选，Esc 完成。",
                                      "Keyboard: arrows move (Shift: faster), + and - size, O and P opacity, Tab next, H hide, R reset, F filter, Esc done."));
            ImGui::TextUnformatted(E.pad_help.c_str());
        }
        ImGui::PopTextWrapPos();
        ImGui::PopStyleColor();
        if (!E.error.empty()) ImGui::TextColored(ImVec4(0.95f, 0.64f, 0.28f, 1.0f), "%s %s", tr("无法保存：", "Could not save:"), E.error.c_str());
    }
    ImGui::End();
    return done;
}

}  // namespace

bool hud_edit_available() { return hud::count() > 0; }
bool hud_edit_active() { return E.open; }

std::string hud_edit_pad_help(const MenuGlyphs& pad, bool zh) {
    const auto name = [&](PadGlyph g) -> const char* {
        switch (g) {
            case PadGlyph::A: return "A";
            case PadGlyph::B: return "B";
            case PadGlyph::X: return "X";
            case PadGlyph::Y: return "Y";
            case PadGlyph::Cross: return zh ? "叉" : "Cross";
            case PadGlyph::Circle: return zh ? "圆圈" : "Circle";
            case PadGlyph::Square: return zh ? "方块" : "Square";
            case PadGlyph::Triangle: return zh ? "三角" : "Triangle";
            case PadGlyph::LB: return "LB";
            case PadGlyph::RB: return "RB";
            case PadGlyph::L1: return "L1";
            case PadGlyph::R1: return "R1";
            case PadGlyph::L: return "L";
            case PadGlyph::R: return "R";
            default: return "?";            // no button does it
        }
    };
    // The triggers and the two middle buttons are in no legend: they are called what the face buttons' maker calls them.
    const auto is = [&](PadGlyph a, PadGlyph b) { return pad.prev_tab == a || pad.next_tab == b; };
    const bool xbox = is(PadGlyph::LB, PadGlyph::RB), ps = is(PadGlyph::L1, PadGlyph::R1);
    const std::string zl = xbox ? "LT" : ps ? "L2" : "ZL", zr = xbox ? "RT" : ps ? "R2" : "ZR";
    const std::string less = xbox ? "View" : ps ? "Create" : "-", more = xbox ? "Menu" : ps ? "Options" : "+";
    const std::string l = name(pad.prev_tab), r = name(pad.next_tab);
    const std::string hide = name(pad.confirm), reset = name(pad.restart), filter = name(pad.reset), done = name(pad.back);
    if (zh)
        return "手柄：左摇杆或方向键移动，" + zl + " / " + zr + " 大小，" + less + " / " + more + " 不透明度，" + l + " / " + r + " 切换，" + hide + " 隐藏，" +
               reset + " 重置，" + filter + " 筛选，" + done + " 完成。";
    return "Controller: left stick or d-pad moves, " + zl + " and " + zr + " size, " + less + " and " + more + " opacity, " + l + " and " + r + " pick, " + hide +
           " hide, " + reset + " reset, " + filter + " filter, " + done + " done.";
}

void hud_edit_open(gfx::Overlay& ov) {
    if (E.open || !hud_edit_available()) return;
    const int sel = E.sel;
    E = Editor{};
    E.open = true;
    E.sel = std::clamp(sel, 0, hud::count() - 1);
    E.sel_id = hud::part(E.sel).id;
    set_filter(hud::menu() ? kMenu : hud::chain() ? kChain : hud::battle() ? kBattle : kField);   // the frames of what is on the screen now; the others are one click away
    E.start = hud::format();
    hud::edit_frame();
    hud::set_enabled(true);
    ov.set_pad_all_buttons(true);
    ImGui::GetIO().ConfigFlags &= ~kNav;   // the arrows and the pad move the part, not a focus
}

void hud_edit_close(gfx::Overlay& ov) {
    if (!E.open) return;
    save();
    E.open = false;
    ov.set_pad_all_buttons(false);
    ImGui::GetIO().ConfigFlags |= kNav;
}

void hud_edit_draw(gfx::Overlay& ov, bool zh, const MenuGlyphs& pad) {
    E.pad_help = hud_edit_pad_help(pad, zh);
    E.zh = zh;
    hud::edit_frame();
    keep_selection();
    const ImVec2 disp = ImGui::GetIO().DisplaySize;
    const Map m = map_now();
    const float grip = 0.75f * ImGui::GetFontSize();
    ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
    ImGui::SetNextWindowSize(disp);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    constexpr ImGuiWindowFlags kCanvas = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoSavedSettings |
                                         ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoScrollWithMouse;
    bool done = false;
    if (ImGui::Begin("##hud_edit_canvas", nullptr, kCanvas)) {
        mouse(m, ImGui::IsWindowHovered(), grip);
        done = keys();
        hud::set_sample(any_selected() && hud::part(E.sel).system && !hud::place(E.sel).hidden ? E.sel : -1);
        frames(m, grip);
    }
    ImGui::End();
    ImGui::PopStyleVar(2);
    done |= panel();
    E.sel_id = hud::part(E.sel).id;
    if (E.drag == Drag::None && E.held == 0.0f && !ImGui::IsAnyItemActive()) save();
    if (done) hud_edit_close(ov);
}

}  // namespace nxrt::play
