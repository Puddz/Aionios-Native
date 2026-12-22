// SPDX-License-Identifier: GPL-3.0-or-later
#include "play_hud_edit.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>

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
enum { kField, kBattle, kAll, kFilters };

struct Editor {
    bool open = false;
    bool zh = false;
    int sel = 0;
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
};
Editor E;

const char* tr(const char* zh, const char* en) { return E.zh ? zh : en; }
bool shift() { return ImGui::IsKeyDown(ImGuiKey_LeftShift) || ImGui::IsKeyDown(ImGuiKey_RightShift); }   // io.KeyShift needs events the overlay does not send
bool shown(int i) {
    const hud::Part& p = hud::part(i);
    return E.filter == kAll || (E.filter == kField ? p.field : p.battle);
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

void put(int i, const hud::Place& p) {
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

void resize(int i, float scale) {
    hud::Place p = hud::place(i);
    p.scale = std::clamp(std::round(scale * 100.0f) / 100.0f, hud::kMinScale, hud::kMaxScale);
    put(i, hud::keep_in_view(i, p));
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
        for (int i = 0; i < hud::count(); ++i) {
            if (!shown(i)) continue;
            const hud::Box b = hud::box(i);
            const ImVec2 g = grip_of(i, b);
            const bool here = std::fabs(mx - g.x) * m.sx <= grip && std::fabs(my - g.y) * m.sy <= grip;
            const bool in = mx >= b.x && my >= b.y && mx <= b.x + b.w && my <= b.y + b.h;
            const float a = (i == E.sel && here) ? 0.0f : b.w * b.h;   // the selected part's corner comes first
            if ((in || here) && a < area) { area = a; over = i; on_grip = here; }
        }
        if (over >= 0) {
            if (io.MouseWheel != 0.0f) {
                E.sel = over;
                resize(over, hud::place(over).scale + 0.05f * io.MouseWheel);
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
                E.drag = on_grip ? Drag::Size : Drag::Move;
                E.from = hud::place(over);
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
    if (ImGui::IsKeyPressed(ImGuiKey_Tab, false)) select_next(shift() ? -1 : 1);
    if (ImGui::IsKeyPressed(ImGuiKey_GamepadR1, false)) select_next(1);
    if (ImGui::IsKeyPressed(ImGuiKey_GamepadL1, false)) select_next(-1);
    if (pressed(ImGuiKey_H, ImGuiKey_GamepadFaceDown)) {
        hud::Place p = hud::place(E.sel);
        p.hidden = !p.hidden;
        put(E.sel, p);
    }
    if (pressed(ImGuiKey_R, ImGuiKey_GamepadFaceUp)) put(E.sel, {});
    if (pressed(ImGuiKey_F, ImGuiKey_GamepadFaceLeft)) set_filter((E.filter + 1) % kFilters);
    return pressed(ImGuiKey_Escape, ImGuiKey_GamepadFaceRight) || pressed(ImGuiKey_Enter, ImGuiKey_KeypadEnter);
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
            char name[96];
            std::snprintf(name, sizeof name, hidden ? tr("%s（隐藏）", "%s (hidden)") : "%s", tr(hud::part(i).zh, hud::part(i).en));
            // The name inside the frame's top edge, or under it when the frame is off the top of the window.
            const ImVec2 at(std::clamp(a.x + 0.4f * fs, 2.0f, std::max(2.0f, ImGui::GetIO().DisplaySize.x - font->CalcTextSizeA(fs, INFINITY, 0.0f, name).x - 2.0f)),
                            std::max(a.y + 0.2f * fs, 2.0f));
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

// The window with the numbers. True when the player is done.
bool panel() {
    const ImVec2 disp = ImGui::GetIO().DisplaySize;
    const float em = ImGui::GetFontSize();
    bool done = false;
    ImGui::SetNextWindowPos(ImVec2(0.5f * disp.x, 0.5f * disp.y), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(22.0f * em, 0.0f), ImGuiCond_Always);
    char title[64];
    std::snprintf(title, sizeof title, "%s###hud_edit", tr("编辑 HUD", "Edit HUD"));
    constexpr ImGuiWindowFlags kFlags = ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoNav |
                                        ImGuiWindowFlags_AlwaysAutoResize;
    if (ImGui::Begin(title, nullptr, kFlags)) {
        const char* const filters[kFilters] = {tr("探索", "Field"), tr("战斗", "Battle"), tr("全部", "All")};
        for (int f = 0; f < kFilters; ++f) {
            if (f) ImGui::SameLine();
            if (ImGui::RadioButton(filters[f], E.filter == f)) set_filter(f);
        }
        ImGui::Separator();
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
        bool moved = ImGui::DragInt(tr("左右", "Left / right"), &x, 1.0f, -4000, 4000);
        moved |= ImGui::DragInt(tr("上下", "Up / down"), &y, 1.0f, -4000, 4000);
        if (moved) {
            p.x = static_cast<float>(x);
            p.y = static_cast<float>(y);
            put(E.sel, hud::keep_in_view(E.sel, p));
        }
        if (ImGui::SliderInt(tr("大小", "Size"), &size, static_cast<int>(hud::kMinScale * 100.0f), static_cast<int>(hud::kMaxScale * 100.0f), "%d%%", ImGuiSliderFlags_AlwaysClamp))
            resize(E.sel, static_cast<float>(size) / 100.0f);
        ImGui::PopItemWidth();
        bool show = !p.hidden;
        if (ImGui::Checkbox(tr("显示", "Show it"), &show)) {
            p = hud::place(E.sel);
            p.hidden = !show;
            put(E.sel, p);
        }
        ImGui::SameLine();
        if (ImGui::Button(tr("重置此项", "Reset this part"))) put(E.sel, {});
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
            ImGui::TextUnformatted(tr("鼠标：滚轮调整大小；按住 Shift 拖动时不吸附。", "Mouse: the wheel sizes too. Hold Shift while dragging to stop it snapping."));
            ImGui::TextUnformatted(tr("键盘：方向键移动（Shift 更快），+ / - 大小，Tab 下一个，H 隐藏，R 重置，F 筛选，Esc 完成。",
                                      "Keyboard: arrows move (Shift: faster), + and - size, Tab next, H hide, R reset, F filter, Esc done."));
            ImGui::TextUnformatted(tr("手柄：左摇杆或方向键移动，ZL / ZR 大小，L / R 切换，A 隐藏，X 重置，Y 筛选，B 完成。",
                                      "Controller: left stick or d-pad moves, ZL and ZR size, L and R pick, A hide, X reset, Y filter, B done."));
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

void hud_edit_open(gfx::Overlay& ov) {
    if (E.open || !hud_edit_available()) return;
    const int sel = E.sel;
    E = Editor{};
    E.open = true;
    E.sel = std::clamp(sel, 0, hud::count() - 1);
    set_filter(hud::battle() ? kBattle : kField);   // the frames of what is on the screen now; the others are one click away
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

void hud_edit_draw(gfx::Overlay& ov, bool zh) {
    E.zh = zh;
    hud::edit_frame();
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
        frames(m, grip);
    }
    ImGui::End();
    ImGui::PopStyleVar(2);
    done |= panel();
    if (E.drag == Drag::None && E.held == 0.0f && !ImGui::IsAnyItemActive()) save();
    if (done) hud_edit_close(ov);
}

}  // namespace nxrt::play
