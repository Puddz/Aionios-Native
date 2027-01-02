// SPDX-License-Identifier: GPL-3.0-or-later
// Play mode settings menu: two-pane card-row UI (left option cards, right live description & status),
// bilingual Simplified Chinese / English, with XC2 Aegis Deep Ocean + Emerald / Gold styling.
//
// Two-pane card-row interaction & layout adapted from totk-pc-recomp (runtime/ui/option_rows.cpp & menu.cpp,
// MIT License, https://github.com/valentderah/totk-pc-recomp) and SavageWindRecomp (MIT License).
#include "play_ui.h"
#include "play_report.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cfloat>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "imgui.h"
#include "imgui_internal.h"
#include "nxrt/audio_sink.h"
#include "nxrt/cheats.h"
#include "nxrt/config.h"
#include "nxrt/extras.h"
#include "extras/framegen.h"
#include "extras/hdr_pattern.h"
#include "extras/temporal.h"
#include "nxrt/frame_limiter.h"
#include "nxrt/hd_rumble.h"
#include "nxrt/input_source.h"
#include "nxrt/lowlat.h"
#include "nxrt/nvn_backend.h"
#include "nvn/nvn_mirror_cap.h"
#include "nxrt/overlay.h"
#include "nxrt/graphics_presets.h"
#include "nxrt/play.h"
#include "nxrt/platform.h"
#include "../../services/amiibo.h"
#include "play_game.h"
#include "play_hints.h"
#include "play_hud_edit.h"
#include "play_panel.h"
#include "play_presets.h"
#include "prompts.h"

namespace nxrt::play {

namespace {

namespace hid = nxrt::hid;

// ---- XC2 Aegis palette --------------------------------------------------------------------------------------------------------------
const ImVec4 kGold(0.94f, 0.78f, 0.36f, 1.0f);
const ImVec4 kEmerald(0.28f, 0.86f, 0.76f, 1.0f);
const ImVec4 kOrange(0.95f, 0.64f, 0.28f, 1.0f);
const ImVec4 kDimText(0.60f, 0.68f, 0.76f, 1.0f);
const ImVec4 kPressed(0.18f, 0.56f, 0.46f, 1.0f);
const ImVec4 kReleased(0.14f, 0.20f, 0.28f, 1.0f);

const ImU32 kColGold = IM_COL32(240, 198, 92, 255);
const ImU32 kColGoldLine = IM_COL32(240, 198, 92, 115);
const ImU32 kColEmerald = IM_COL32(72, 220, 194, 255);
const ImU32 kColOrange = IM_COL32(242, 168, 78, 255);
const ImU32 kColWhite = IM_COL32(242, 246, 250, 255);
const ImU32 kColDim = IM_COL32(150, 170, 190, 255);
const ImU32 kColGrey = IM_COL32(105, 120, 136, 255);

// ---- Language state -----------------------------------------------------------------------------------------------------------------
bool g_zh = false;
bool g_edit_hud = false;   // the "Edit HUD" card was picked: the editor opens on the next frame
const char* tr(const char* zh, const char* en) { return g_zh ? zh : en; }
// A Linux system need not have a Chinese font (overlay.cpp): there the menu does not offer Chinese, which would be a row of question marks.
bool can_draw_chinese() { return ImGui::GetFont()->IsGlyphInFont(0x4E2D); }

// ---- Static option tables -----------------------------------------------------------------------------------------------------------
constexpr int kWindowModeCount = 3;
constexpr const char* kWindowModeKeys[kWindowModeCount] = {"windowed", "borderless", "exclusive"};
constexpr const char* kWindowModeZh[kWindowModeCount] = {"窗口模式", "无边框全屏", "独占全屏"};
constexpr const char* kWindowModeEn[kWindowModeCount] = {"Windowed", "Borderless", "Exclusive"};

constexpr int kSizePresets[][2] = {
    {0, 0},       {1280, 720},  {1600, 900},  {1920, 1080}, {2560, 1440}, {3840, 2160},
    {1920, 1200}, {2560, 1600}, {2560, 1080}, {3440, 1440}, {3840, 1600}, {1280, 800},
};
constexpr const char* kSizeLabelsZh[] = {
    "自动 (显示器 / 上限 1440p)", "1280 x 720 (16:9)",  "1600 x 900 (16:9)",  "1920 x 1080 (16:9)",
    "2560 x 1440 (16:9)",         "3840 x 2160 (16:9)",  "1920 x 1200 (16:10)", "2560 x 1600 (16:10)",
    "2560 x 1080 (21:9)",         "3440 x 1440 (21:9)",  "3840 x 1600 (24:10)", "1280 x 800 (16:10)",
};
constexpr const char* kSizeLabelsEn[] = {
    "Auto (Display / max 1440p)", "1280 x 720 (16:9)",  "1600 x 900 (16:9)",  "1920 x 1080 (16:9)",
    "2560 x 1440 (16:9)",         "3840 x 2160 (16:9)",  "1920 x 1200 (16:10)", "2560 x 1600 (16:10)",
    "2560 x 1080 (21:9)",         "3440 x 1440 (21:9)",  "3840 x 1600 (24:10)", "1280 x 800 (16:10)",
};
constexpr int kSizePresetCount = static_cast<int>(sizeof kSizePresets / sizeof kSizePresets[0]);

// What XC3 runs at: its own 60 (auto), half of it, and the lifted rates; 0 is unlocked, which the game holds at 240.
constexpr int kFpsChoices[] = {-1, 30, 60, 120, 144, 165, 180, 200, 240, 0};
constexpr int kFpsChoiceCount = static_cast<int>(sizeof kFpsChoices / sizeof kFpsChoices[0]);

constexpr const char* kAnisoZh[] = {"关闭 (与主机相同)", "2x", "4x", "8x", "16x"};
constexpr const char* kAnisoEn[] = {"Off (like the console)", "2x", "4x", "8x", "16x"};
constexpr int kAnisoValues[] = {0, 2, 4, 8, 16};
constexpr int kAnisoCount = static_cast<int>(sizeof kAnisoValues / sizeof kAnisoValues[0]);

constexpr const char* kAstcValues[] = {"fast", "high", "uncompressed"};
constexpr const char* kAstcZh[] = {"快速 (BC7)", "高质量 (后台重编码)", "无压缩 (RGBA8)"};
constexpr const char* kAstcEn[] = {"Fast (BC7)", "High (background)", "Uncompressed (RGBA8)"};
constexpr int kAstcCount = static_cast<int>(sizeof kAstcValues / sizeof kAstcValues[0]);

constexpr const char* kCornerZh[] = {"左上角", "右上角", "左下角", "右下角"};
constexpr const char* kCornerEn[] = {"Top left", "Top right", "Bottom left", "Bottom right"};
constexpr int kCornerCount = 4;

constexpr const char* kFpsDetailZh[] = {
    "仅显示帧率",
    "帧率 + 帧时间",
    "简洁统计 (含 1% Low / 最慢帧)",
    "详细性能监控面板 (全参数 + 曲线图)",
};
constexpr const char* kFpsDetailEn[] = {
    "FPS only",
    "FPS & frame time",
    "Compact (1% low & worst)",
    "Detailed Performance HUD (+ Graph)",
};
constexpr int kFpsDetailCount = 4;

constexpr const char* kHdrModeZh[] = {"关闭", "自动 (跟随 Windows)", "开启", "Switch 2 原生 HDR"};
constexpr const char* kHdrModeEn[] = {"Off", "Auto (follows Windows)", "On", "Native HDR"};

constexpr const char* kHdrPatternZh[] = {"关闭", "峰值亮度", "亮度阶梯", "黑位"};
constexpr const char* kHdrPatternEn[] = {"Off", "Peak brightness", "Brightness staircase", "Black level"};
constexpr extras::HdrPattern kHdrPatternKinds[] = {extras::HdrPattern::None, extras::HdrPattern::Peak, extras::HdrPattern::Staircase,
                                                   extras::HdrPattern::Black};

constexpr const char* kHdrFmtZh[] = {"自动", "HDR10", "scRGB"};
constexpr const char* kHdrStyleZh[] = {"准确", "鲜艳"};
constexpr const char* kHdrStyleEn[] = {"Accurate", "Vivid"};
constexpr const char* kHdrFmtEn[] = {"Auto", "HDR10", "scRGB"};

constexpr const char* kLatencyZh[] = {"关闭", "自动 (Reflex / Anti-Lag 2)", "开启", "开启 + 增强 (Reflex)"};
constexpr const char* kLatencyEn[] = {"Off", "Auto (Reflex / Anti-Lag 2)", "On", "On + boost (Reflex)"};

// The upscaler's mode (kRenderQuality in play_types.h, same order): the share of the output the 3D scene renders at, named the way the
// chosen upscaler names it - DLSS's top step is DLAA, FSR's and TAAU's is native AA, and without an upscaler the steps are plain shares.
constexpr const char* kModeDlssZh[] = {"DLAA (100%)", "超级质量 (77%)", "质量 (67%)", "平衡 (58%)", "性能 (50%)", "超级性能 (33%)", "主机原版 (动态 720p)"};
constexpr const char* kModeDlssEn[] = {"DLAA (100%)", "Ultra quality (77%)", "Quality (67%)", "Balanced (58%)", "Performance (50%)", "Ultra performance (33%)",
                                       "Like the console (dynamic 720p)"};
constexpr const char* kModeTemporalZh[] = {"原生抗锯齿 (100%)", "超级质量 (77%)", "质量 (67%)", "平衡 (58%)", "性能 (50%)", "超级性能 (33%)", "主机原版 (动态 720p)"};
constexpr const char* kModeTemporalEn[] = {"Native (100%)", "Ultra quality (77%)", "Quality (67%)", "Balanced (58%)", "Performance (50%)", "Ultra performance (33%)",
                                           "Like the console (dynamic 720p)"};
constexpr const char* kModeOffZh[] = {"原生 (100%)", "77%", "67%", "58%", "50%", "33%", "主机原版 (动态 720p)"};
constexpr const char* kModeOffEn[] = {"Native (100%)", "77%", "67%", "58%", "50%", "33%", "Like the console (dynamic 720p)"};
constexpr int kGameResCount = static_cast<int>(sizeof kModeDlssZh / sizeof kModeDlssZh[0]);
static_assert(kGameResCount == kRenderQualityCount, "one label per render quality");

// The upscalers XC3 can use, the launcher's list. All of them get the game's own depth, motion vectors and jitter, the ones it hands to the
// console's DLSS. One FSR choice: FSR 4 on cards the provider offers it for, FSR 3.1 automatically elsewhere.
constexpr const char* kGame3dUpKeys[] = {"taau", "dlss", "fsr", "bilinear"};
constexpr const char* kGame3dUpZh[] = {"时序 (内置)", "NVIDIA DLSS (RTX 显卡)", "AMD FSR (优先 4，不支持时 3)", "双线性"};
constexpr const char* kGame3dUpEn[] = {"Temporal (built in)", "NVIDIA DLSS (RTX cards)", "AMD FSR (4, else 3)", "Bilinear"};
constexpr int kGame3dUpCount = static_cast<int>(sizeof kGame3dUpKeys / sizeof kGame3dUpKeys[0]);

// DLSS models, the launcher's list. L and M are meant for the Performance modes.
constexpr const char* kDlssPresetKeys[] = {"default", "K", "J", "L", "M"};
constexpr const char* kDlssPresetZh[] = {"NVIDIA 默认", "K (Transformer)", "J", "L (性能模式)", "M (性能模式)"};
constexpr const char* kDlssPresetEn[] = {"NVIDIA's choice", "K (transformer)", "J", "L (Performance modes)", "M (Performance modes)"};
constexpr int kDlssPresetCount = static_cast<int>(sizeof kDlssPresetKeys / sizeof kDlssPresetKeys[0]);

int dlss_preset_index(const std::string& k) {
    for (int i = 0; i < kDlssPresetCount; ++i)
        if (k == kDlssPresetKeys[i]) return i;
    return 0;
}

constexpr const char* kSpatialUpZh[] = {"关闭", "FSR 1 (空间锐化)", "NIS (空间锐化)"};
constexpr const char* kSpatialUpEn[] = {"Off", "FSR 1 (spatial)", "NIS (spatial)"};
constexpr extras::UpscaleMode kSpatialUpModes[] = {
    extras::UpscaleMode::Off,
    extras::UpscaleMode::Fsr1,
    extras::UpscaleMode::Nis,
};
constexpr int kSpatialUpCount = static_cast<int>(sizeof kSpatialUpModes / sizeof kSpatialUpModes[0]);

struct SwitchButton {
    const char* name;
    hid::NpadButtonBit bit;
};
constexpr SwitchButton kSwitchButtons[] = {
    {"A", hid::kBtnA},         {"B", hid::kBtnB},         {"X", hid::kBtnX},         {"Y", hid::kBtnY},
    {"L", hid::kBtnL},         {"R", hid::kBtnR},         {"ZL", hid::kBtnZL},       {"ZR", hid::kBtnZR},
    {"PLUS", hid::kBtnPlus},   {"MINUS", hid::kBtnMinus}, {"UP", hid::kBtnUp},       {"DOWN", hid::kBtnDown},
    {"LEFT", hid::kBtnLeft},   {"RIGHT", hid::kBtnRight}, {"LSTICK", hid::kBtnStickL}, {"RSTICK", hid::kBtnStickR},
};
constexpr int kSwitchButtonCount = static_cast<int>(sizeof kSwitchButtons / sizeof kSwitchButtons[0]);

// ---- Working state ------------------------------------------------------------------------------------------------------------------
struct Page {
    bool loaded = false;
    bool dirty = false;
    Settings edit;
    Ctx ctx = Ctx::Play;
    int rebind = -1;
    bool link_pitch = true;
    bool out_tab_open = false;
    char out_text[kActCount][128] = {};
    std::string out_err[kActCount];
    bool fps_capture = false;
    std::string notice;
    bool notice_warn = false;
    std::vector<std::string> monitors;
    double monitors_at = -1e9;
    std::vector<std::string> audio_devices;
    bool audio_loaded = false;
    int active_tab = 0;   // 0 Display, 1 Graphics, 2 Audio, 3 Controls, 4 Gameplay, 5 Overlay, 6 Iris, 7 Cheats
};

void mark(Page& p) { p.dirty = true; }
const char* cstr(const char* s) { return s ? s : ""; }
const char* act_label(Act a) {
    if (a == Act::None) return tr("无 (禁用)", "none");
    // The game may give a readable name for a slot; act_info(a).name is the settings-file key ("btn_a") and stays that way.
    if (const GameVocabulary* v = game_vocabulary()) {
        for (unsigned i = 0; i < v->label_count; ++i)
            if (v->labels[i].act == a && v->labels[i].label) return v->labels[i].label;
    }
    return act_info(a).name;
}

// "Mouse3" and "WheelUp" read badly next to key names in the generated reference card.
std::string pretty_input(const InputId& id) {
    if (id.kind == InKind::Mouse) {
        switch (id.code) {
            case 1: return tr("鼠标左键", "Mouse left");
            case 2: return tr("鼠标中键", "Mouse middle");
            case 3: return tr("鼠标右键", "Mouse right");
            default: return tr("鼠标侧键", "Mouse side");
        }
    }
    if (id.kind == InKind::Wheel) return id.code > 0 ? tr("滚轮上", "Wheel up") : tr("滚轮下", "Wheel down");
    if (id.kind == InKind::Pad)
        for (const PadInput& pad : kPadInputs)
            if (pad.code == id.code) return pad.label;
    return input_name(id);
}
float px(float v) { return v * ImGui::GetFontSize() / 18.0f; }

void stop_rebind(UiHost& host, Page& p) {
    if (p.rebind >= 0 && host.capturing()) host.cancel_capture();
    p.rebind = -1;
}

std::vector<int> conflicts_of(const Page& p, int row) {
    std::vector<int> out;
    const Binding& a = p.edit.bindings[static_cast<std::size_t>(row)];
    if (a.in.kind == InKind::None) return out;
    for (std::size_t i = 0; i < p.edit.bindings.size(); ++i) {
        const Binding& b = p.edit.bindings[i];
        if (static_cast<int>(i) != row && b.ctx == a.ctx && b.in == a.in && b.trig == a.trig) out.push_back(static_cast<int>(i));
    }
    return out;
}

void set_notice(Page& p, const std::string& text, bool warn) {
    p.notice = text;
    p.notice_warn = warn;
}

void refresh_out_text(Page& p) {
    for (int a = 1; a < kActCount; ++a) {
        const std::string text = output_text(p.edit.out[a]);
        std::snprintf(p.out_text[a], sizeof p.out_text[a], "%s", text.c_str());
        p.out_err[a].clear();
    }
}

void sanitize(Settings& s) {
    std::vector<Binding>& v = s.bindings;
    v.erase(std::remove_if(v.begin(), v.end(), [](const Binding& b) { return b.in.kind == InKind::None; }), v.end());
    for (Binding& b : v) b.ms = std::clamp(b.ms, 0, 5000);
    s.display.width = s.display.width <= 0 ? 0 : std::clamp(s.display.width, 320, 16384);
    s.display.height = s.display.height <= 0 ? 0 : std::clamp(s.display.height, 320, 16384);
    s.display.render_width = s.display.render_width <= 0 ? 0 : std::clamp(s.display.render_width, 320, 16384);
    s.display.render_height = s.display.render_height <= 0 ? 0 : std::clamp(s.display.render_height, 320, 16384);
    extras::HdrSettings& h = s.extras.hdr;
    h.peak_nits = h.peak_nits <= 0 ? 0 : std::clamp(h.peak_nits, 200.0, 10000.0);
    h.paper_white_nits = h.paper_white_nits <= 0 ? 0 : std::clamp(h.paper_white_nits, 80.0, 500.0);
    h.highlight_boost = std::clamp(h.highlight_boost, 0.0, 2.0);
    h.ui_white_nits = h.ui_white_nits <= 0 ? 0 : std::clamp(h.ui_white_nits, 80.0, 500.0);
    s.extras.upscale.sharpness = std::clamp(s.extras.upscale.sharpness, 0.0, 1.0);
    s.extras.picture = extras::picture_clamped(s.extras.picture);
    s.audio.volume = std::clamp(s.audio.volume, 0.0, 1.0);
    s.display.monitor = std::clamp(s.display.monitor, 0, 32);
    s.game3d.res_preset = std::clamp(s.game3d.res_preset, 0, kGameResCount - 1);
    s.game3d.sharpness = std::clamp(s.game3d.sharpness, 0.0, 1.0);
    if (s.audio.device.empty()) s.audio.device = "default";
}

Page& settings_page() {
    static Page page;
    return page;
}

void apply_now(UiHost& host, Page& p) {
    stop_rebind(host, p);
    p.edit.fps = host.settings().fps;
    sanitize(p.edit);
    host.apply(p.edit);
    p.dirty = false;
    set_notice(p, tr("设置已应用并保存", "Settings applied and saved"), false);
}

void revert_to_saved(UiHost& host, Page& p) {
    stop_rebind(host, p);
    p.edit = host.settings();
    p.edit.fps = host.settings().fps;
    extras::set_picture_live(p.edit.extras.picture);
    refresh_out_text(p);
    p.dirty = false;
    set_notice(p, tr("已放弃未保存的修改", "Changes discarded"), false);
}

void load_factory(UiHost& host, Page& p) {
    stop_rebind(host, p);
    p.edit = host.factory();
    p.edit.fps = host.settings().fps;
    extras::set_picture_live(p.edit.extras.picture);
    refresh_out_text(p);
    mark(p);
    set_notice(p, tr("已载入默认配置，点击「应用并保存」生效", "Factory defaults loaded; click Apply & Save"), false);
}

void set_fps_live(UiHost& host, const FpsSettings& f) {
    Settings cur = host.settings();
    cur.fps = f;
    host.apply(cur);
}

void poll_capture(UiHost& host, Page& p) {
    InputId id;
    if (host.capture_result(&id)) {
        const std::string name = pretty_input(id);
        const bool reserved = host.reserved_key(id);
        if (p.fps_capture) {
            if (reserved) {
                set_notice(p, name + tr(" 为系统保留键，请按其他键（Esc 取消）", " is reserved; press another key or Esc"), true);
                host.begin_capture();
                return;
            }
            p.fps_capture = false;
            if (id.kind == InKind::Key) {
                Settings cur = host.settings();
                cur.fps.key = id;
                host.apply(cur);
                set_notice(p, std::string(tr("帧率快捷键已改为 ", "FPS hotkey set to ")) + name, false);
            }
        } else if (p.rebind >= 0 && p.rebind < static_cast<int>(p.edit.bindings.size())) {
            const Settings cur = host.settings();
            if (reserved || (id.kind == InKind::Key && id == cur.fps.key)) {
                set_notice(p, name + tr(" 为系统保留键，请按其他键（Esc 取消）", " is reserved; press another key or Esc"), true);
                host.begin_capture();
                return;
            }
            const std::size_t row = static_cast<std::size_t>(p.rebind);
            const Ctx ctx = p.edit.bindings[row].ctx;
            p.edit.bindings[row].in = id;
            mark(p);
            // One input drives one action: whatever else was on this input is unbound rather than left to fight it.
            std::string unbound;
            for (int i = static_cast<int>(p.edit.bindings.size()) - 1; i >= 0; --i) {
                if (i == p.rebind) continue;
                const Binding& o = p.edit.bindings[static_cast<std::size_t>(i)];
                if (!(o.in == id) || o.ctx != ctx) continue;
                if (!unbound.empty()) unbound += " / ";
                unbound += act_label(o.act);
                p.edit.bindings.erase(p.edit.bindings.begin() + i);
            }
            if (unbound.empty()) {
                set_notice(p, std::string(tr("已绑定 ", "Bound ")) + name, false);
            } else {
                set_notice(p, std::string(tr("已绑定 ", "Bound ")) + name + tr("，并解绑了 ", "; unbound ") + unbound, false);
            }
        }
        p.rebind = -1;
    } else if ((p.rebind >= 0 || p.fps_capture) && !host.capturing()) {
        // A row added for "bind another key" carries no input yet: drop it when the capture is cancelled.
        if (p.rebind >= 0) {
            p.edit.bindings.erase(std::remove_if(p.edit.bindings.begin(), p.edit.bindings.end(),
                                                 [](const Binding& b) { return b.in.kind == InKind::None; }),
                                  p.edit.bindings.end());
        }
        p.rebind = -1;
        p.fps_capture = false;
        set_notice(p, tr("已取消按键捕获", "Capture cancelled"), false);
    }
}

void refresh_monitors(Page& p) {
    const double now = ImGui::GetTime();
    if (p.monitors_at >= 0.0 && now - p.monitors_at < 2.0) return;
    p.monitors_at = now;
    p.monitors.clear();
    const int n = platform::display_count();
    for (int i = 1; i <= n; ++i) {
        char buf[192];
        if (platform::display_name(i, buf, sizeof buf)) p.monitors.emplace_back(buf);
    }
}

void load_audio_devices(Page& p) {
    p.audio_devices.clear();
    for (const audio::OutputDevice& d : audio::list_output_devices())
        if (!d.name.empty()) p.audio_devices.push_back(d.name);
    p.audio_loaded = true;
}

int window_mode_index(const std::string& mode) {
    for (int i = 0; i < kWindowModeCount; ++i)
        if (mode == kWindowModeKeys[i]) return i;
    return 0;
}

void fps_label_text(int fps, char* buf, std::size_t n) {
    if (fps < 0) std::snprintf(buf, n, "%s", "60 fps");
    else if (fps == 0) std::snprintf(buf, n, "%s", tr("不限制 (最高 240)", "Unlocked (up to 240)"));
    else std::snprintf(buf, n, "%d fps", fps);
}

// ---- Two-pane card-row engine (adapted from totk-pc-recomp option_rows.cpp, MIT) ----------------------------------------------------
struct DescInfo {
    std::string title;
    std::string body;
    bool restart = false;
    bool live = false;
    bool valid = false;
};

struct PaneState {
    DescInfo hover;
    DescInfo focus;
    DescInfo first;
    DescInfo shown;
    float bottom_reserve = 0.0f;
    bool held = false;
    bool focus_first = false;
    bool focus_last = false;
    bool focus_header = false;
    bool focus_footer = false;
    bool rows_focused = false;
    bool header_focused = false;
    bool footer_focused = false;
    ImGuiID rows_step_owner = 0;
    ImGuiID first_card_id = 0;
    ImGuiID last_card_id = 0;
    ImGuiID prev_first_card_id = 0;
    ImGuiID prev_last_card_id = 0;
    ImGuiID header_focus_id = 0;
    ImGuiID footer_focus_id = 0;
};

PaneState g_pane;

// ---- The side panel's rows ----------------------------------------------------------------------------------------------------------
// The panel (play_panel.cpp) offers the same settings as the window. While it collects them, the tabs below draw nothing: each card is
// noted as a row, and what the player did with a row in the panel comes back to its card as the step code draw_card_raw returns.
struct CardInfo {                       // what a card's helper knows and draw_card_raw does not
    std::vector<std::string> names;     // a choice
    int idx = -1;
    bool slider = false;
    double val = 0.0, lo = 0.0, hi = 1.0, step = 1.0;
    int min_nonzero = 0;                // a slider whose 0 means "automatic" starts here above it
};
struct Got {
    panel::Row row;
    CardInfo info;
    int tab = 0;
};
struct Collect {
    bool on = false;
    bool defaults = false;              // settings as they come: read from a fresh Settings and the keys' default values
    int tab = 0;
    std::string group;
    std::vector<Got> rows;
    std::vector<std::pair<std::string, std::string>> notes;   // a line that belongs to a row
    std::string act;                    // the row the player used
    int code = 0;
    bool fast = false;
    double set_to = 0.0;                // kSetTo
};
Collect g_col;
CardInfo g_card;                        // for the next draw_card_raw
constexpr int kSetTo = 3;               // step codes only the panel gives: a slider's value, and kPick + n for the choice n
constexpr int kPick = 1000;

int collect_card(const char* id, const char* label, const char* value, const char* desc, bool restart, bool live, bool disabled) {
    Got g;
    g.info = std::exchange(g_card, CardInfo{});
    g.tab = g_col.tab;
    g.row.id = id;
    g.row.label = label;
    g.row.value = value ? value : "";
    g.row.help = desc ? desc : "";
    g.row.group = g_col.group;
    g.row.restart = restart;
    g.row.live = live;
    g.row.disabled = disabled;
    g.row.stops = g.info.names;
    g.row.idx = g.info.idx;
    g.row.slider = g.info.slider;
    if (g.info.slider && g.info.hi > g.info.lo) g.row.pos = static_cast<float>((std::max(g.info.val, g.info.lo) - g.info.lo) / (g.info.hi - g.info.lo));
    g.row.button = g.info.names.empty() && !g.info.slider;
    g_col.rows.push_back(std::move(g));
    if (disabled || g_col.act != id) return 0;
    g_pane.held = g_col.fast;
    return g_col.code;
}

template <class T>
bool set_to(T& v, T n) {                // true: it was another one
    const bool moved = v != n;
    v = n;
    return moved;
}

// A line under a card: true when the panel took it.
bool noted(const char* id, const std::string& text) {
    if (g_col.on) g_col.notes.emplace_back(id, text);
    return g_col.on;
}

// nxrt.ini, or the key's default while the defaults are collected
std::string ini_str(const char* section, const char* key, const char* def) { return g_col.on && g_col.defaults ? std::string(def) : config_get_str(section, key, def); }
double ini_num(const char* section, const char* key, double def) {
    const double v = g_col.on && g_col.defaults ? def : config_get_double(section, key, def);
    return std::isfinite(v) ? v : def;      // "nan" typed by hand
}
bool ini_flag(const char* section, const char* key, bool def) { return g_col.on && g_col.defaults ? def : config_get_bool(section, key, def); }

constexpr ImGuiKey kCardStepKeys[] = {
    ImGuiKey_LeftArrow, ImGuiKey_RightArrow,
    ImGuiKey_GamepadDpadLeft, ImGuiKey_GamepadDpadRight,
    ImGuiKey_GamepadLStickLeft, ImGuiKey_GamepadLStickRight,
};

bool any_dir_pressed(bool up) {
    return up ? (ImGui::IsKeyPressed(ImGuiKey_UpArrow, false) ||
                 ImGui::IsKeyPressed(ImGuiKey_GamepadDpadUp, false) ||
                 ImGui::IsKeyPressed(ImGuiKey_GamepadLStickUp, false))
              : (ImGui::IsKeyPressed(ImGuiKey_DownArrow, false) ||
                 ImGui::IsKeyPressed(ImGuiKey_GamepadDpadDown, false) ||
                 ImGui::IsKeyPressed(ImGuiKey_GamepadLStickDown, false));
}

void focus_widget(ImGuiID id, ImGuiWindow* win) {
    if (!id || !win) return;
    ImGui::FocusWindow(win);
    ImGui::SetFocusID(id, win);
    if (ImGuiContext* ctx = ImGui::GetCurrentContext()) {
        ctx->NavCursorVisible = true;
        ctx->NavInitRequest = false;
        ctx->NavInitResult.ID = 0;
    }
}

void lock_rows_step_keys(ImGuiID owner_id) {
    if (owner_id == 0) return;
    for (ImGuiKey k : kCardStepKeys) {
        ImGui::SetKeyOwner(k, owner_id, ImGuiInputFlags_LockThisFrame);
    }
}

void record_desc(const char* title, const char* body, bool restart, bool live, bool hov, bool foc) {
    DescInfo d;
    d.title = title ? title : "";
    d.body = body ? body : "";
    d.restart = restart;
    d.live = live;
    d.valid = true;
    if (hov) g_pane.hover = d;
    if (foc) g_pane.focus = d;
    if (!g_pane.first.valid) g_pane.first = d;
}

void pane_begin(const char* id, float bottom_reserve) {
    if (g_col.on) return;
    g_pane.bottom_reserve = bottom_reserve;
    g_pane.hover.valid = false;
    g_pane.focus.valid = false;
    g_pane.first.valid = false;
    g_pane.rows_focused = false;
    g_pane.prev_first_card_id = g_pane.first_card_id;
    g_pane.prev_last_card_id = g_pane.last_card_id;
    g_pane.first_card_id = 0;
    g_pane.last_card_id = 0;
    ImVec2 avail = ImGui::GetContentRegionAvail();
    avail.y = std::max(px(120.0f), avail.y - bottom_reserve);
    ImGui::PushID(id);
    g_pane.rows_step_owner = ImGui::GetID("##rows_step_owner");
    // Isolate ##rows_pane as its own nav child window with a fixed scrollbar width so D-pad Up/Down/Left/Right
    // stays inside the option cards and frame-0 scrollbar spawn never invalidates NavRectRel (#50).
    ImGui::BeginChild("##rows_pane", ImVec2(avail.x * 0.59f, avail.y), 0, ImGuiWindowFlags_AlwaysVerticalScrollbar);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(ImGui::GetStyle().ItemSpacing.x, px(7.0f)));
}

void pane_end(const LiveStatus& live) {
    if (g_col.on) return;
    if (g_pane.focus_last && g_pane.last_card_id) {
        focus_widget(g_pane.last_card_id, ImGui::GetCurrentWindow());
        ImGui::SetScrollHereY(1.0f);
        g_pane.focus_last = false;
        g_pane.rows_focused = true;
    } else if (g_pane.focus_last) {
        g_pane.focus_last = false;
    }
    ImGui::PopStyleVar();
    ImGui::EndChild();

    if (g_pane.hover.valid) g_pane.shown = g_pane.hover;
    else if (g_pane.focus.valid) g_pane.shown = g_pane.focus;
    else if (!g_pane.shown.valid && g_pane.first.valid) g_pane.shown = g_pane.first;

    ImGui::SameLine(0.0f, 0.0f);
    const ImVec2 p = ImGui::GetCursorScreenPos();
    ImVec2 avail = ImGui::GetContentRegionAvail();
    avail.y = std::max(px(120.0f), avail.y - g_pane.bottom_reserve);
    const float gap = px(22.0f);
    ImGui::GetWindowDrawList()->AddLine(ImVec2(p.x + gap * 0.5f, p.y + px(4.0f)),
                                        ImVec2(p.x + gap * 0.5f, p.y + avail.y - px(4.0f)), kColGoldLine, 1.0f);

    ImGui::SetCursorScreenPos(ImVec2(p.x + gap, p.y));
    ImGui::BeginChild("##desc_pane", ImVec2(0.0f, avail.y), 0, ImGuiWindowFlags_NoNav);

    // Top: Option explanation card
    // A controller cannot scroll the explanation. Keep it readable on
    // short displays and let the live status list scroll independently.
    const float gap_h = px(6.0f) + ImGui::GetStyle().ItemSpacing.y * 2.0f;
    const float desc_h = std::max(px(100.0f), std::min(avail.y - gap_h - px(64.0f),
        std::max(px(168.0f), avail.y - gap_h - px(184.0f))));
    {
        const ImVec2 cp = ImGui::GetCursorScreenPos();
        const float cw = ImGui::GetContentRegionAvail().x;
        ImDrawList* dl = ImGui::GetWindowDrawList();
        dl->AddRectFilled(cp, ImVec2(cp.x + cw, cp.y + desc_h), IM_COL32(8, 16, 28, 150), px(10.0f));
        dl->AddRect(cp, ImVec2(cp.x + cw, cp.y + desc_h), IM_COL32(60, 125, 145, 95), px(10.0f), 0, 1.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(px(14.0f), px(12.0f)));
        ImGui::BeginChild("##desc_inner", ImVec2(cw, desc_h), ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_NoNav);
        ImGui::PopStyleVar();
        if (g_pane.shown.valid) {
            ImGui::PushStyleColor(ImGuiCol_Text, kGold);
            ImGui::TextWrapped("%s", g_pane.shown.title.c_str());
            ImGui::PopStyleColor();
            if (g_pane.shown.restart) {
                ImGui::PushStyleColor(ImGuiCol_Text, kOrange);
                ImGui::TextUnformatted(tr("● 需重启游戏后生效", "● Applies after restart"));
                ImGui::PopStyleColor();
            } else if (g_pane.shown.live) {
                ImGui::PushStyleColor(ImGuiCol_Text, kEmerald);
                ImGui::TextUnformatted(tr("● 修改后实时生效", "● Applies live"));
                ImGui::PopStyleColor();
            }
            if (desc_h >= px(200.0f)) ImGui::Spacing();
            ImGui::Separator();
            if (desc_h >= px(200.0f)) ImGui::Spacing();
            ImGui::PushTextWrapPos(0.0f);
            ImGui::TextUnformatted(g_pane.shown.body.c_str());
            ImGui::PopTextWrapPos();
        }
        ImGui::EndChild();
    }

    ImGui::Dummy(ImVec2(0.0f, px(6.0f)));

    // Bottom: Live status card
    {
        const ImVec2 cp = ImGui::GetCursorScreenPos();
        const float cw = ImGui::GetContentRegionAvail().x;
        const float ch = std::max(px(64.0f), ImGui::GetContentRegionAvail().y);
        ImDrawList* dl = ImGui::GetWindowDrawList();
        dl->AddRectFilled(cp, ImVec2(cp.x + cw, cp.y + ch), IM_COL32(8, 16, 28, 165), px(10.0f));
        dl->AddRect(cp, ImVec2(cp.x + cw, cp.y + ch), IM_COL32(72, 220, 194, 80), px(10.0f), 0, 1.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(px(14.0f), px(10.0f)));
        ImGui::BeginChild("##status_inner", ImVec2(cw, ch), ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_NoNav);
        ImGui::PopStyleVar();

        ImGui::PushStyleColor(ImGuiCol_Text, kEmerald);
        ImGui::TextUnformatted(tr("实时运行状态", "Live Status"));
        ImGui::PopStyleColor();
        ImGui::Separator();
        ImGui::Text("%s: %d x %d  (%.1f fps)", tr("画面", "Output"), live.width, live.height, live.fps);
        ImGui::Text("%s: %.1f Hz  |  %s", tr("显示器", "Display"), live.refresh_hz, cstr(live.present_mode));
        const extras::HdrState hs = extras::hdr_state();
        ImGui::Text("HDR: %s  (%s)", hs.scene_hdr ? tr("开", "On") : tr("关", "Off"), extras::output_kind_name(hs.output));
        const nvn::DlssLiveInfo dli = nvn::dlss_live_info();
        const char* up_txt = !dli.active_name.empty() ? dli.active_name.c_str()
                           : (!dli.upscaler.empty() ? dli.upscaler.c_str() : "-");
        ImGui::Text("%s: %s", tr("3D 超分", "3D Upscaler"), up_txt);
        const nvn::VramLiveInfo vli = nvn::vram_live_info();
        if (vli.vram_total_mb > 0) {
            if (vli.budget_live) {
                ImGui::Text("VRAM: %llu / %llu MiB  (%s %llu / %llu MiB%s)",
                            static_cast<unsigned long long>(vli.vram_used_mb),
                            static_cast<unsigned long long>(vli.vram_total_mb),
                            tr("拷贝池", "Copies"),
                            static_cast<unsigned long long>(vli.pool_copy_mb),
                            static_cast<unsigned long long>(vli.pool_cap_mb),
                            vli.capture_on ? ", capture" : "");
            } else {
                ImGui::Text("VRAM: %llu MiB  (%s %llu / %llu MiB%s)",
                            static_cast<unsigned long long>(vli.vram_total_mb),
                            tr("拷贝池", "Copies"),
                            static_cast<unsigned long long>(vli.pool_copy_mb),
                            static_cast<unsigned long long>(vli.pool_cap_mb),
                            vli.capture_on ? ", capture" : "");
            }
        }
        const int backlog = gfx::shader_backlog();
        if (backlog > 0) ImGui::TextColored(kOrange, "%s: %d", tr("后台着色器编译剩余", "Shaders left"), backlog);
        else ImGui::TextColored(kDimText, "%s", tr("着色器缓存已就绪", "Shader cache ready"));
        if (live.pads > 0) ImGui::TextColored(kDimText, "%s: %s", tr("手柄", "Pad"), live.pad_name.c_str());
        else ImGui::TextColored(kDimText, "%s", tr("手柄: 未连接 (键鼠模式)", "Pad: None (KB/Mouse)"));

        ImGui::EndChild();
    }

    ImGui::EndChild();
    ImGui::PopID();
}

void card_group(const char* zh, const char* en) {
    if (g_col.on) {
        g_col.group = tr(zh, en);
        return;
    }
    ImGui::Spacing();
    const char* title = tr(zh, en);
    ImGui::PushStyleColor(ImGuiCol_Text, kGold);
    ImGui::TextUnformatted(title);
    ImGui::PopStyleColor();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float w = ImGui::GetContentRegionAvail().x;
    ImGui::GetWindowDrawList()->AddLine(ImVec2(p.x, p.y - px(2.0f)), ImVec2(p.x + w, p.y - px(2.0f)),
                                        IM_COL32(240, 198, 92, 90), 1.0f);
    ImGui::Dummy(ImVec2(0.0f, px(2.0f)));
}

// Core interactive option card. Returns: -1 step down, +1 step up, 2 clicked/A, 0 none; for the side panel also kSetTo and kPick + n.
int draw_card_raw(const char* id, const char* label, const char* value, const char* desc,
                  bool arrows, bool restart, bool live, bool accent_val, bool disabled, float progress = -1.0f) {
    if (g_col.on) return collect_card(id, label, value, desc, restart, live, disabled);
    const float fs = ImGui::GetFontSize();
    const float w = ImGui::GetContentRegionAvail().x;
    const float h = (restart || live) ? fs * 2.45f : fs * 2.15f;
    const ImVec2 p = ImGui::GetCursorScreenPos();

    ImGui::PushID(id);
    const bool clicked = ImGui::InvisibleButton("##card", ImVec2(w, h), ImGuiButtonFlags_EnableNav);
    const ImGuiID item_id = ImGui::GetItemID();
    const bool hov = ImGui::IsItemHovered();
    bool foc = ImGui::IsItemFocused();
    ImGui::PopID();

    if (!disabled) {
        if (!g_pane.first_card_id) g_pane.first_card_id = item_id;
        g_pane.last_card_id = item_id;
    }

    if (g_pane.focus_first && !disabled) {
        focus_widget(item_id, ImGui::GetCurrentWindow());
        ImGui::SetScrollHereY(0.0f);
        g_pane.focus_first = false;
        foc = true;
    } else if (clicked && !disabled) {
        ImGui::SetFocusID(item_id, ImGui::GetCurrentWindow());
        foc = true;
    }

    int step = (clicked && !disabled) ? 2 : 0;
    g_pane.held = false;
    if (foc) {
        g_pane.rows_focused = true;
        const ImGuiID owner_id = g_pane.rows_step_owner ? g_pane.rows_step_owner : item_id;
        lock_rows_step_keys(owner_id);
        if (!disabled) {
            for (ImGuiKey k : kCardStepKeys) {
                if (ImGui::GetKeyData(k)->DownDuration > 0.7f) g_pane.held = true;
            }
            if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow, ImGuiInputFlags_Repeat, owner_id) ||
                ImGui::IsKeyPressed(ImGuiKey_GamepadDpadLeft, ImGuiInputFlags_Repeat, owner_id) ||
                ImGui::IsKeyPressed(ImGuiKey_GamepadLStickLeft, ImGuiInputFlags_Repeat, owner_id))
                step = -1;
            if (ImGui::IsKeyPressed(ImGuiKey_RightArrow, ImGuiInputFlags_Repeat, owner_id) ||
                ImGui::IsKeyPressed(ImGuiKey_GamepadDpadRight, ImGuiInputFlags_Repeat, owner_id) ||
                ImGui::IsKeyPressed(ImGuiKey_GamepadLStickRight, ImGuiInputFlags_Repeat, owner_id))
                step = 1;
            if (step == -1 || step == 1) ImGui::NavMoveRequestCancel();
        }
        if (step == 0 && !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopup)) {
            if (item_id == g_pane.prev_first_card_id && any_dir_pressed(true)) {
                g_pane.focus_header = true;
                ImGui::NavMoveRequestCancel();
            } else if (item_id == g_pane.prev_last_card_id && any_dir_pressed(false)) {
                g_pane.focus_footer = true;
                ImGui::NavMoveRequestCancel();
            }
        }
    }

    record_desc(label, desc, restart, live, hov, foc);

    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImFont* font = ImGui::GetFont();
    const float r = px(9.0f);
    const float pad = px(15.0f);
    const bool hi = hov || foc;

    const ImU32 bg = disabled ? IM_COL32(10, 16, 26, 95)
                              : hi ? IM_COL32(28, 78, 92, 130) : IM_COL32(10, 20, 34, 155);
    const ImU32 brd = disabled ? IM_COL32(80, 95, 110, 45)
                               : hi ? kColGold : IM_COL32(72, 145, 168, 70);
    dl->AddRectFilled(p, ImVec2(p.x + w, p.y + h), bg, r);
    dl->AddRect(p, ImVec2(p.x + w, p.y + h), brd, r, 0, hi ? 1.8f : 1.0f);

    // Optional progress bar along bottom inside card (for sliders)
    if (progress >= 0.0f) {
        const float t = std::clamp(progress, 0.0f, 1.0f);
        const float by = p.y + h - px(4.5f);
        const float bx0 = p.x + pad;
        const float bx1 = p.x + w - pad;
        dl->AddRectFilled(ImVec2(bx0, by), ImVec2(bx1, by + px(2.5f)), IM_COL32(255, 255, 255, 28), px(2.0f));
        if (t > 0.001f)
            dl->AddRectFilled(ImVec2(bx0, by), ImVec2(bx0 + (bx1 - bx0) * t, by + px(2.5f)),
                              hi ? kColGold : kColEmerald, px(2.0f));
    }

    const float ty = p.y + ((restart || live) ? fs * 0.28f : (h - fs) * 0.5f);
    const float ny = p.y + fs * 1.42f;
    float right = p.x + w - pad;

    if (arrows && value && value[0]) {
        const float aw = fs * 0.36f;
        const float agap = fs * 0.45f;
        const float cy = ty + fs * 0.50f;
        const float val_w = ImGui::CalcTextSize(value).x;
        const float rx = right - aw;
        const float lx = rx - agap - val_w - agap - aw;
        const ImU32 ac = disabled ? kColGrey : hi ? kColGold : IM_COL32(150, 185, 200, 220);
        dl->AddTriangleFilled(ImVec2(lx, cy), ImVec2(lx + aw, cy - aw * 0.8f), ImVec2(lx + aw, cy + aw * 0.8f), ac);
        dl->AddTriangleFilled(ImVec2(rx + aw, cy), ImVec2(rx, cy - aw * 0.8f), ImVec2(rx, cy + aw * 0.8f), ac);
        if (clicked && !disabled) {
            const float mx = ImGui::GetIO().MousePos.x;
            if (mx >= lx - agap * 1.5f && mx <= lx + aw + agap) step = -1;
            else if (mx >= rx - agap && mx <= rx + aw + agap * 1.5f) step = 1;
        }
        right = rx - agap;
    }

    if (value && value[0]) {
        const float vw = ImGui::CalcTextSize(value).x;
        const ImU32 vc = disabled ? kColGrey : accent_val ? kColEmerald : kColWhite;
        dl->AddText(ImVec2(right - vw, ty), vc, value);
    }

    if (restart || live) {
        const float small = fs * 0.72f;
        const char* tag = restart ? tr("重启生效", "Restart") : tr("实时生效", "Live");
        const float tw = font->CalcTextSizeA(small, FLT_MAX, 0.0f, tag).x;
        dl->AddText(font, small, ImVec2(p.x + w - pad - tw, ny), restart ? kColOrange : kColDim, tag);
    }

    // Label on the left
    const ImU32 lc = disabled ? kColGrey : kColWhite;
    dl->AddText(ImVec2(p.x + pad, ty), lc, label);
    return step;
}

bool card_toggle(const char* id, const char* lzh, const char* len, const char* dzh, const char* den,
                 bool* val, bool restart = false, bool live = false) {
    const char* vtext = *val ? tr("开启", "On") : tr("关闭", "Off");
    if (g_col.on) g_card = {{tr("关闭", "Off"), tr("开启", "On")}, *val ? 1 : 0};
    const int s = draw_card_raw(id, tr(lzh, len), vtext, tr(dzh, den), true, restart, live, *val, false);
    if (s >= kPick) return set_to(*val, s == kPick + 1);
    if (s != 0) {
        *val = !(*val);
        return true;
    }
    return false;
}

bool card_choice(const char* id, const char* lzh, const char* len, const char* dzh, const char* den,
                 int* idx, const char* const* zh_names, const char* const* en_names, int count,
                 bool restart = false, bool live = false) {
    if (count <= 0) return false;
    *idx = std::clamp(*idx, 0, count - 1);
    const char* cur = g_zh ? zh_names[*idx] : en_names[*idx];
    if (g_col.on) {
        const char* const* names = g_zh ? zh_names : en_names;
        g_card = {{names, names + count}, *idx};
    }
    const int s = draw_card_raw(id, tr(lzh, len), cur, tr(dzh, den), true, restart, live, false, false);
    if (s >= kPick) return set_to(*idx, std::min(s - kPick, count - 1));
    if (s == -1) {
        *idx = (*idx + count - 1) % count;
        return true;
    }
    if (s == 1 || s == 2) {
        *idx = (*idx + 1) % count;
        return true;
    }
    return false;
}

bool card_choice_vec(const char* id, const char* lzh, const char* len, const char* dzh, const char* den,
                     int* idx, const std::vector<std::string>& items, bool restart = false) {
    const int count = static_cast<int>(items.size());
    if (count <= 0) return false;
    *idx = std::clamp(*idx, 0, count - 1);
    std::string disp = items[static_cast<std::size_t>(*idx)];
    if (g_col.on) g_card = {items, *idx};
    else if (disp.size() > 26) disp = disp.substr(0, 23) + "...";
    const int s = draw_card_raw(id, tr(lzh, len), disp.c_str(), tr(dzh, den), count > 1, restart, false, false, false);
    if (s >= kPick) return set_to(*idx, std::min(s - kPick, count - 1));
    if (count > 1 && s == -1) {
        *idx = (*idx + count - 1) % count;
        return true;
    }
    if (count > 1 && (s == 1 || s == 2)) {
        *idx = (*idx + 1) % count;
        return true;
    }
    return false;
}

bool card_slider_f(const char* id, const char* lzh, const char* len, const char* dzh, const char* den,
                   double* val, double lo, double hi, double step, const char* fmt,
                   bool restart = false, bool live = false, const char* tag = nullptr) {
    char buf[128];
    std::snprintf(buf, sizeof buf, fmt, *val);
    if (tag && *tag) std::snprintf(buf + std::strlen(buf), sizeof buf - std::strlen(buf), "  (%s)", tag);
    const float prog = (hi > lo) ? static_cast<float>((*val - lo) / (hi - lo)) : 0.0f;
    if (g_col.on) g_card = {{}, -1, true, *val, lo, hi, step};
    const int s = draw_card_raw(id, tr(lzh, len), buf, tr(dzh, den), true, restart, live, false, false, prog);
    if (s == kSetTo) {
        const double nv = std::clamp(g_col.set_to, lo, hi);
        return std::fabs(std::exchange(*val, nv) - nv) > 1e-7;
    }
    if (s == -1 || s == 1 || s == 2) {
        const double mult = g_pane.held ? 5.0 : 1.0;
        const double delta = (s == -1 ? -1.0 : 1.0) * step * mult;
        double nv = *val + delta;
        if (s == 2 && nv > hi + 1e-6) nv = lo;
        nv = std::clamp(nv, lo, hi);
        if (std::fabs(nv - *val) > 1e-7) {
            *val = nv;
            return true;
        }
    }
    return false;
}

bool card_slider_i(const char* id, const char* lzh, const char* len, const char* dzh, const char* den,
                   int* val, int lo, int hi, int step, const char* fmt,
                   bool restart = false, bool live = false, const char* special_zero = nullptr, int min_nonzero = 0,
                   const char* tag = nullptr) {
    char buf[128];
    if (special_zero && *val <= 0) std::snprintf(buf, sizeof buf, "%s", special_zero);
    else std::snprintf(buf, sizeof buf, fmt, *val);
    if (tag && *tag) std::snprintf(buf + std::strlen(buf), sizeof buf - std::strlen(buf), "  (%s)", tag);
    const float prog = (hi > lo) ? static_cast<float>(std::max(0, *val - lo)) / static_cast<float>(hi - lo) : 0.0f;
    if (g_col.on) g_card = {{}, -1, true, static_cast<double>(*val), static_cast<double>(lo), static_cast<double>(hi), static_cast<double>(step), special_zero ? min_nonzero : 0};
    const int s = draw_card_raw(id, tr(lzh, len), buf, tr(dzh, den), true, restart, live, false, false, prog);
    if (s == kSetTo) {
        const int nv = std::clamp(static_cast<int>(std::lround(g_col.set_to)), lo, hi);
        return set_to(*val, nv);
    }
    if (s == -1 || s == 1 || s == 2) {
        const int mult = g_pane.held ? 5 : 1;
        int nv = *val + (s == -1 ? -1 : 1) * step * mult;
        if (special_zero && min_nonzero > 0) {
            if (*val <= 0 && (s == 1 || s == 2)) nv = min_nonzero;
            else if (*val > 0 && nv < min_nonzero) nv = 0;
        }
        if (s == 2 && nv > hi) nv = lo;
        nv = std::clamp(nv, lo, hi);
        if (nv != *val) {
            *val = nv;
            return true;
        }
    }
    return false;
}

const char* hint_tag(const SliderHint& h) { return tr(h.tag_zh, h.tag_en); }

int g_hdr_pattern = 0;   // the HDR test pattern chosen on the Graphics page, an index into kHdrPatternKinds (not saved)
extras::HdrPattern chosen_pattern() { return kHdrPatternKinds[std::clamp(g_hdr_pattern, 0, 3)]; }

bool card_button(const char* id, const char* lzh, const char* len, const char* dzh, const char* den,
                 const char* right_text = "", bool disabled = false) {
    const int s = draw_card_raw(id, tr(lzh, len), right_text, tr(dzh, den), false, false, true, true, disabled);
    return s == 2 && !disabled;
}

// A choice kept in nxrt.ini (the launcher writes the same key): read from the configuration, written the moment it changes. A value
// that is not in the list (set by hand) is shown as it is and left alone until another one is picked.
bool card_ini_choice(Page& p, const char* id, const char* lzh, const char* len, const char* dzh, const char* den,
                     const char* section, const char* key, const char* def, const char* const* values,
                     const char* const* zh_names, const char* const* en_names, int count, bool restart = true) {
    std::string cur = ini_str(section, key, def);
    const auto first = cur.find_first_not_of(" \t\r\n");
    cur = first == std::string::npos ? std::string(def) : cur.substr(first, cur.find_last_not_of(" \t\r\n") - first + 1);
    auto same = [](const std::string& a, const char* b) {
        if (a.size() != std::strlen(b)) return false;
        for (std::size_t i = 0; i < a.size(); ++i)
            if (std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i]))) return false;
        return true;
    };
    int idx = -1;
    for (int i = 0; i < count; ++i)
        if (same(cur, values[i])) idx = i;
    const int n = idx < 0 ? count + 1 : count;
    if (idx < 0) idx = count;
    const char* shown = idx < count ? (g_zh ? zh_names[idx] : en_names[idx]) : cur.c_str();
    if (g_col.on) {
        const char* const* names = g_zh ? zh_names : en_names;
        g_card = {{names, names + count}, idx};
        if (idx == count) g_card.names.push_back(cur);
    }
    const int st = draw_card_raw(id, tr(lzh, len), shown, tr(dzh, den), true, restart, !restart, false, false);
    if (st == 0) return false;
    const int next = st >= kPick ? st - kPick : st == -1 ? (idx + n - 1) % n : (idx + 1) % n;
    if (next == idx || next >= count) return false;
    std::string err;
    if (!config_write(section, key, values[next], &err)) {
        set_notice(p, std::string(tr("无法写入 ", "Could not save ")) + key + ": " + err, true);
        return false;
    }
    graphics_preset_note_config_value("main", section, key, values[next]);
    set_notice(p, std::string(tr(lzh, len)) + ": " + (g_zh ? zh_names[next] : en_names[next]) +
                      (restart ? tr("（已保存，下次启动生效）", " (saved, applies at the next start)") : tr("（已保存）", " (saved)")), false);
    return true;
}

// A share kept in nxrt.ini as a number (0.85) and shown in percent, read and written like card_ini_choice; it applies in the running game.
bool card_ini_percent(Page& p, const char* id, const char* lzh, const char* len, const char* dzh, const char* den,
                      const char* section, const char* key, double def, int lo, int hi, int step) {
    int pct = static_cast<int>(std::lround(std::clamp(ini_num(section, key, def), lo / 100.0, hi / 100.0) * 100.0));
    if (!card_slider_i(id, lzh, len, dzh, den, &pct, lo, hi, step, "%d%%", false, true)) return false;
    char value[16];
    std::snprintf(value, sizeof value, "%g", pct / 100.0);
    std::string err;
    if (!config_write(section, key, value, &err)) {
        set_notice(p, std::string(tr("无法写入 ", "Could not save ")) + key + ": " + err, true);
        return false;
    }
    graphics_preset_note_config_value("main", section, key, value);
    return true;
}

// ---- Tab 0: Display -----------------------------------------------------------------------------------------------------------------
void tab_display(const LiveStatus& live, Page& p, float bottom_h) {
    DisplaySettings& d = p.edit.display;
    extras::LatencySettings& l = p.edit.extras.latency;

    pane_begin("tab_display", bottom_h);

    card_group("窗口与输出", "Window & Output");
    {   // the output resolution: what the game renders its final picture at (and initial window size); the upscaler
        // modes on the Graphics page are shares of it. Not the window when smaller: a 4K output in a smaller window scales down.
        static constexpr const char* kOutKeys[] = {"1280x720", "1920x1080", "2560x1440", "3840x2160"};
        static constexpr const char* kOutZh[] = {"1280 x 720", "1920 x 1080", "2560 x 1440", "3840 x 2160"};
        static constexpr const char* kOutEn[] = {"1280 x 720", "1920 x 1080", "2560 x 1440", "3840 x 2160"};
        std::vector<std::string> keys(kOutKeys, kOutKeys + (sizeof kOutKeys / sizeof kOutKeys[0]));
        std::vector<std::string> labels;
        labels.reserve(keys.size() + 1);
        for (size_t i = 0; i < keys.size(); ++i) labels.emplace_back(g_zh ? kOutZh[i] : kOutEn[i]);
        int oi = -1;
        for (size_t i = 0; i < keys.size(); ++i) {
            if (p.edit.game3d.out_res == keys[i]) { oi = static_cast<int>(i); break; }
        }
        if (oi < 0) {
            oi = static_cast<int>(keys.size());
            keys.push_back(p.edit.game3d.out_res);
            labels.push_back(p.edit.game3d.out_res.empty() ? std::string(tr("自动 (跟随显示器)", "Auto (the display)")) : p.edit.game3d.out_res);
        }
        if (card_choice_vec("out_res", "分辨率", "Resolution",
                            "游戏在放大到窗口之前渲染画面的尺寸；「画质」页的渲染质量按它的百分比渲染 3D 场景。超宽屏在下面的「超宽屏」里设置。重启后生效。",
                            "The size the game renders its picture at before upscaling to the window; Render quality on the Graphics page is a share of it. Ultrawide is the setting below. Takes effect after a restart.",
                            &oi, labels, true)) {
            p.edit.game3d.out_res = keys[static_cast<size_t>(oi)];
            mark(p);
        }
    }

    {   // [xc3] aspect, hud and fov: read by the game's own hooks at start-up (xc3_boot); draw distances: read again while the game runs. The same keys the launcher writes
        static constexpr const char* kAspect[] = {"16:9", "21:9", "32:9", "16:10"};
        static constexpr const char* kAspectZh[] = {"关闭 (16:9)", "21:9", "32:9", "16:10"};
        static constexpr const char* kAspectEn[] = {"Off (16:9)", "21:9", "32:9", "16:10"};
        card_ini_choice(p, "uw_mode", "画面比例", "Display aspect",
                        "请选择与显示器相符的比例。重启后生效。",
                        "Choose the shape of your display. The camera and HUD adjust to match. Takes effect after a restart.",
                        "xc3", "aspect", "16:9", kAspect, kAspectZh, kAspectEn, 4);
        static constexpr const char* kHud[] = {"fit", "stretch"};
        static constexpr const char* kHudZh[] = {"居中 (保持 16:9)", "拉伸"};
        static constexpr const char* kHudEn[] = {"Centred (16:9 shape)", "Stretched"};
        card_ini_choice(p, "uw_hud", "HUD 比例", "HUD aspect",
                        "居中：HUD 与菜单保持 16:9 的形状；拉伸：铺满整个宽度。重启后生效。",
                        "Centred keeps the HUD and menus in their 16:9 shape in the middle; Stretched fills the display. Takes effect after a restart.",
                        "xc3", "hud", "fit", kHud, kHudZh, kHudEn, 2);
        static constexpr const char* kPal[] = {"hud", "corner"};
        static constexpr const char* kPalZh[] = {"跟随 HUD", "屏幕两角"};
        static constexpr const char* kPalEn[] = {"With the HUD", "Screen corners"};
        card_ini_choice(p, "arts_palette", "战技面板位置", "Arts palette position",
                        "适用于 21:9 与 32:9 且 HUD 居中时。「屏幕两角」将战斗中的战技移到右侧、战术移到左侧，其余 HUD 仍居中。重启后生效。",
                        "For 21:9 and 32:9 displays with a centred HUD. Screen corners moves the Arts in battle out to the right and Tactics out to the left; the rest of the HUD stays in the middle. Takes effect after a restart.",
                        "xc3", "arts_palette", "hud", kPal, kPalZh, kPalEn, 2);
        if (hud_edit_available()) {
            if (card_button("hud_edit", "编辑 HUD", "Edit HUD",
                            "自由摆放 HUD：在游戏画面上拖动每个部分，调整大小与不透明度，或将其隐藏。要更改游戏菜单，请先打开对应的页面。支持鼠标、键盘与手柄。立即生效。",
                            "Arrange the HUD yourself: drag each part around on top of the game, make it larger, smaller or see-through, or hide it. For the game's menus, open the page you want to change first. With the mouse, the keyboard or a controller. Applies at once.",
                            tr("打开", "Open")))
                g_edit_hud = true;
            static constexpr const char* kOffOn[] = {"false", "true"};
            static constexpr const char* kOffOnZh[] = {"关闭", "开启"};
            static constexpr const char* kOffOnEn[] = {"Off", "On"};
            card_ini_choice(p, "hud_custom", "自定义 HUD 布局", "Custom HUD layout",
                            "使用在「编辑 HUD」中做好的布局。关闭时恢复游戏原本的布局，自己的布局会保留。立即生效。",
                            "Uses the layout made in Edit HUD. Off puts the game's own layout back and keeps yours for later. Applies at once.",
                            "xc3", "hud_custom", "false", kOffOn, kOffOnZh, kOffOnEn, 2, false);
        }
        card_ini_percent(p, "combat_ui_scale", "战斗界面大小", "Combat UI size",
                         "战斗界面的大小：右侧的战技面板、左侧面板、队伍的 HP 条与敌人的 HP 条，各自向 HUD 的边角缩小。100% 为游戏原本的大小。立即生效。",
                         "The size of the battle display: the Arts on the right, the panel on the left, the party's HP bars and the enemy's HP bar. Each shrinks towards its own corner or edge of the HUD. 100% is the game's own size. Applies at once.",
                         "xc3", "combat_ui_scale", 1.0, 10, 100, 5);
        card_ini_percent(p, "combat_ui_left", "战斗界面左侧位置", "Combat UI, left side",
                         "将战斗界面左侧部分左右移动，以 HUD 宽度的百分比计：大于 0 靠近中间，小于 0 靠近屏幕边缘（不会超出屏幕）。0% 为原本位置。立即生效。",
                         "Moves the left part of the combat UI, in percent of the HUD's width: above 0 towards the middle, below 0 towards the edge of the screen and never past it. 0% is its normal place. Applies at once.",
                         "xc3", "combat_ui_left", 0.0, -50, 50, 1);
        card_ini_percent(p, "combat_ui_right", "战斗界面右侧位置", "Combat UI, right side",
                         "将战斗界面右侧部分左右移动，以 HUD 宽度的百分比计：大于 0 靠近中间，小于 0 靠近屏幕边缘（不会超出屏幕）。0% 为原本位置。立即生效。",
                         "Moves the right part of the combat UI, in percent of the HUD's width: above 0 towards the middle, below 0 towards the edge of the screen and never past it. 0% is its normal place. Applies at once.",
                         "xc3", "combat_ui_right", 0.0, -50, 50, 1);
        card_ini_percent(p, "field_ui_left", "探索界面左侧位置", "Field UI, left side",
                         "将队伍的 HP 条左右移动（战斗中同样有效），以 HUD 宽度的百分比计：大于 0 靠近中间，小于 0 靠近屏幕边缘（不会超出屏幕）。0% 为原本位置。立即生效。",
                         "Moves the party's HP bars, in percent of the HUD's width: above 0 towards the middle, below 0 towards the edge of the screen and never past it. They move in battle too. 0% is their normal place. Applies at once.",
                         "xc3", "field_ui_left", 0.0, -50, 50, 1);
        card_ini_percent(p, "field_ui_right", "探索界面右侧位置", "Field UI, right side",
                         "将小地图、地点与时间、旁边的槽、敌人计数以及目标左右移动，以 HUD 宽度的百分比计：大于 0 靠近中间，小于 0 靠近屏幕边缘（不会超出屏幕）。0% 为原本位置。立即生效。",
                         "Moves the minimap, the place and time, the gauge beside it, the enemy counter and the objective, in percent of the HUD's width: above 0 towards the middle, below 0 towards the edge of the screen and never past it. 0% is their normal place. Applies at once.",
                         "xc3", "field_ui_right", 0.0, -50, 50, 1);
        static constexpr const char* kFov[] = {"0", "5", "10", "15", "20"};
        static constexpr const char* kFovZh[] = {"默认", "+5 度", "+10 度", "+15 度", "+20 度"};
        static constexpr const char* kFovEn[] = {"Default", "+5 degrees", "+10 degrees", "+15 degrees", "+20 degrees"};
        card_ini_choice(p, "fov", "视野", "Field of view",
                        "让 3D 镜头看得更广；过场动画也会变广。默认为游戏原本的视野。重启后生效。",
                        "Shows more of the world around the party. Cutscenes get wider too. Default is the game's own view. Takes effect after a restart.",
                        "xc3", "fov", "0", kFov, kFovZh, kFovEn, 5);
        static constexpr const char* kGrass[] = {"1", "1.5", "2", "3", "4"};
        static constexpr const char* kGrassZh[] = {"默认", "1.5 倍", "2 倍", "3 倍", "4 倍"};
        static constexpr const char* kGrassEn[] = {"Default", "1.5x", "2x", "3x", "4x"};
        static constexpr const char* kGrassFar[] = {"1", "1.5", "2", "3", "4", "6", "8"};
        static constexpr const char* kGrassFarZh[] = {"默认", "1.5 倍", "2 倍", "3 倍", "4 倍", "6 倍", "8 倍"};
        static constexpr const char* kGrassFarEn[] = {"Default", "1.5x", "2x", "3x", "4x", "6x", "8x"};
        card_ini_choice(p, "grass", "草丛显示距离", "Grass draw distance",
                        "让原野上较稀疏的草丛和小型植物在更远处就出现（游戏原本为 20 至 25 米）；浓密的草地由下面的选项控制。数值越高越占用 CPU；6 倍和 8 倍较慢，适合性能很强的电脑。修改后实时生效。",
                        "Plants the sparser tufts and small plants of the field further from the camera (the game's own reach is 20 to 25 m); the thick carpet of grass has its own setting below. Higher values cost some CPU time; 6x and 8x are slow and meant for a fast PC. Applies live.",
                        "xc3", "grass_distance", "1", kGrassFar, kGrassFarZh, kGrassFarEn, 7, false);
        static constexpr const char* kDense[] = {"1", "1.25", "1.5", "2"};
        static constexpr const char* kDenseZh[] = {"默认", "1.25 倍", "1.5 倍", "2 倍"};
        static constexpr const char* kDenseEn[] = {"Default", "1.25x", "1.5x", "2x"};
        static constexpr const char* kFar[] = {"1", "1.25", "1.5", "2", "3", "4"};
        static constexpr const char* kFarZh[] = {"默认", "1.25 倍", "1.5 倍", "2 倍", "3 倍", "4 倍"};
        static constexpr const char* kFarEn[] = {"Default", "1.25x", "1.5x", "2x", "3x", "4x"};
        card_ini_choice(p, "grass_dense", "浓密草地显示距离", "Dense grass distance",
                        "浓密的草地离镜头多远仍会出现（游戏原本为 50 米）。游戏每帧都会重算每一株草。3 倍和 4 倍较慢，需要性能很强的处理器和显卡：在草地很多的地方，测试中 4 倍最多降低约 20% 的帧率。修改后实时生效，远处的草会在几秒内补齐。",
                        "How far from the camera the thick carpet of grass is planted (50 m in the game). The game redoes every plant each frame. 3x and 4x are slow and need a strong processor and graphics card: in testing 4x cost up to about 20 percent of the frame rate where there is a lot of grass. Applies live; the far grass fills in over a few seconds.",
                        "xc3", "grass_dense_distance", "1", kFar, kFarZh, kFarEn, 6, false);
        card_ini_choice(p, "field_model_distance", "原野模型显示距离", "Field model draw distance",
                        "让原野上的部分模型（如伊扎纳平原的机甲）在更远处出现。数值越高越耗性能，3 倍和 4 倍适合性能很强的电脑。不会改变所有敌人或地形的显示距离。修改后实时生效。",
                        "Shows field models such as the machines on Yzana Plains from farther away. Higher values can cost performance; 3x and 4x are meant for a fast PC. Does not affect all enemies or terrain. Applies live.",
                        "xc3", "field_model_distance", "1", kFar, kFarZh, kFarEn, 6, false);
        static constexpr const char* kSmoothFar[] = {"false", "true"};
        static constexpr const char* kSmoothFarZh[] = {"关", "开"};
        static constexpr const char* kSmoothFarEn[] = {"Off", "On"};
        card_ini_choice(p, "far_animation", "远处角色动作流畅", "Smooth distant characters",
                        "让远处的敌人和居民的动作与近处一样流畅。为了节省性能，游戏每秒只给它们 6 至 10 个姿势（近处为 30 个），所以看起来一顿一顿的。只改变画面。测试中远处角色不多时没有测到帧率下降；人群较多时，较慢的处理器可能会略受影响。修改后实时生效。",
                        "Enemies and townspeople further away move as smoothly as those close to you. To save work the game gives them only 6 to 10 poses a second instead of 30, which makes them look choppy. Only what you see changes. In testing it cost no measurable speed with a few of them in view; a crowd can cost a little on a slow processor. Applies live.",
                        "xc3", "far_animation", "false", kSmoothFar, kSmoothFarZh, kSmoothFarEn, 2, false);
        card_ini_choice(p, "scenery_distance", "场景显示距离", "Scenery draw distance",
                        "让岩石、树木、悬崖和建筑在更远处出现，并更早换成精细模型，高速移动时眼前突然出现的景物会更少。测试中 2 倍最多降低约 11% 的帧率。3 倍和 4 倍较慢，需要性能很强的显卡和更多显存：测试中 4 倍最多降低约 15%，并多占用约 300 MB。数值较高时，远处洞穴内部可能比周围的雾气显得更暗。修改后实时生效。",
                        "Shows rocks, trees, cliffs and buildings from further away and changes them to their detailed models sooner, so less of the scenery appears in front of you when travelling fast. In testing 2x cost up to about 11 percent of the frame rate. 3x and 4x are slow and need a strong graphics card with memory to spare: in testing 4x cost up to about 15 percent and 300 MB. With higher values the inside of a distant cave can show darker than the haze around it. Applies live.",
                        "xc3", "scenery_distance", "1", kFar, kFarZh, kFarEn, 6, false);
        card_ini_choice(p, "shadow_distance", "阴影距离", "Shadow distance",
                        "让阳光投下的阴影在更远处仍保持清晰；游戏原本约 150 米外的阴影会变成模糊的一团。差别较细微，在阳光充足的开阔地面最明显。测试中 2 倍最多降低约 3% 的帧率。修改后实时生效。",
                        "Keeps the sun's shadows sharp further from the camera; in the game they turn into soft smudges past about 150 m. The difference is subtle and shows best on sunny open ground. In testing 2x cost up to about 3 percent of the frame rate. Applies live.",
                        "xc3", "shadow_distance", "1", kDense, kDenseZh, kDenseEn, 4, false);
        static constexpr const char* kShadowQ[] = {"1", "2", "4"};
        static constexpr const char* kShadowQZh[] = {"默认", "高（2 倍）", "极高（4 倍）"};
        static constexpr const char* kShadowQEn[] = {"Default", "High (2x)", "Ultra (4x)"};
        card_ini_choice(p, "shadow_quality", "阴影质量", "Shadow quality",
                        "阴影绘制的精细程度，包括角色、场景、灯光和篝火的阴影。数值越高，模糊的边缘越清晰，在 1440p 及以上分辨率下最明显。阴影的范围由“阴影距离”决定。“极高”会多占用约 1 GB 显存，若同时调高“阴影距离”，最多再增加 3 GB（显存不足 16 GB 的显卡会提前封顶）。实时生效。",
                        "How finely shadows are drawn: those of characters, scenery, lamps and fires. Higher settings turn the soft, blurry outlines into clean ones, most visible at 1440p and above. How far shadows reach is Shadow distance. Ultra takes about 1 GB more video memory, and up to 3 GB on top together with a longer Shadow distance (cards under 16 GB stop before that). Applies live.",
                        "xc3", "shadow_quality", "1", kShadowQ, kShadowQZh, kShadowQEn, 3, false);
        card_ini_choice(p, "pickup", "拾取物显示距离", "Pickup draw distance",
                        "原野上的采集物和掉落物在远处只是一个光点，靠近后（游戏原本为 30 米内）才显示为物品。此项让物品在更远处就显示。修改后实时生效。",
                        "Collectables and dropped items on the field are a mote of light from afar and turn into the item itself up close (within 30 m in the game). This shows the item itself from further away. Applies live.",
                        "xc3", "pickup_distance", "1", kGrass, kGrassZh, kGrassEn, 5, false);
    }

    int wmode = window_mode_index(d.window_mode);
    if (card_choice("wmode", "窗口模式", "Window mode",
                    "无边框全屏可瞬间切换且支持 F11 / Alt+Enter 快捷切换；独占全屏会直接接管显示器。",
                    "Borderless fullscreen switches instantly (F11 / Alt+Enter). Exclusive takes over the display.",
                    &wmode, kWindowModeZh, kWindowModeEn, kWindowModeCount)) {
        d.window_mode = kWindowModeKeys[wmode];
        mark(p);
    }

    refresh_monitors(p);
    {
        std::vector<std::string> mons;
        mons.emplace_back(tr("自动 (当前窗口所在显示器)", "Auto (current display)"));
        for (const std::string& m : p.monitors) mons.push_back(m);
        int mon = std::clamp(d.monitor, 0, static_cast<int>(mons.size()) - 1);
        if (card_choice_vec("mon", "目标显示器", "Monitor",
                            "选择窗口和全屏模式显示的物理显示器。",
                            "Choose which physical monitor to display the game on.",
                            &mon, mons)) {
            d.monitor = mon;
            mark(p);
        }
    }

    int preset = 0;   // default: Auto (Display / max 1440p)
    for (int i = 0; i < kSizePresetCount; ++i)
        if (kSizePresets[i][0] == d.width && kSizePresets[i][1] == d.height) preset = i;
    if (card_choice("wsize", "窗口大小 (仅窗口模式)", "Window size (windowed mode only)",
                    "窗口模式下窗口在桌面上的大小（重启后会记住）；自动模式跟随显示器分辨率（上限 1440p）。全屏时不起作用；不改变游戏的输出分辨率，只改变画面显示的大小。",
                    "How large the window is on the desktop in windowed mode (remembered on restart); Auto follows display (capped at 1440p). No effect in fullscreen; it does not change the game's output resolution, only how large the picture is shown.",
                    &preset, kSizeLabelsZh, kSizeLabelsEn, kSizePresetCount)) {
        d.width = kSizePresets[preset][0];
        d.height = kSizePresets[preset][1];
        mark(p);
    }

    if (live.width > 0 && (live.width != d.width || live.height != d.height)) {
        char cur_sz[48];
        std::snprintf(cur_sz, sizeof cur_sz, "%d x %d", live.width, live.height);
        if (card_button("use_cur_sz", "使用当前窗口尺寸", "Use current window size",
                        "把当前实际窗口宽高直接填入上面的窗口尺寸设置。",
                        "Copy the current window dimensions into the setting above.", cur_sz)) {
            d.width = live.width;
            d.height = live.height;
            mark(p);
        }
    }

    if (card_toggle("keep_ar", "保持画面比例", "Keep aspect ratio",
                    "按当前输出比例居中显示（超宽屏或 16:10 下保持实际画面比例，16:9 模式下保留黑边），避免窗口缩放导致拉伸变形。点击应用后实时生效。",
                    "Letterbox / pillarbox to preserve the active output aspect ratio instead of stretching. Applies live.", &d.keep_aspect)) {
        mark(p);
    }

    card_group("帧率与同步", "Frame Rate & Sync");
    {   // [gfx] present_mode in nxrt.ini (the launcher's V-sync); without the key the older [display] vsync decides, so it is kept in step
        static constexpr const char* kPm[] = {"fifo", "mailbox", "immediate"};
        static constexpr const char* kPmZh[] = {"开启", "快速 (mailbox)", "关闭"};
        static constexpr const char* kPmEn[] = {"On", "Fast (mailbox)", "Off"};
        const char* def = !d.vsync ? "immediate" : d.fps_cap == 0 ? "mailbox" : "fifo";
        if (card_ini_choice(p, "vsync", "垂直同步", "V-sync",
                            "开启：画面不撕裂。快速：同样不撕裂，在高刷新率显示器上延迟更低。关闭：延迟最低，但可能撕裂。点「应用」后立即生效。",
                            "On shows whole frames with no tearing. Fast also avoids tearing, with less delay on high-refresh screens. Off has the least delay but can tear. Applies when you press Apply.",
                            "gfx", "present_mode", def, kPm, kPmZh, kPmEn, 3, false)) {
            d.vsync = config_get_str("gfx", "present_mode", def) != "immediate";
            mark(p);
        }
    }

    {
        std::vector<int> fvals(kFpsChoices, kFpsChoices + kFpsChoiceCount);
        int fidx = -1;
        for (int i = 0; i < kFpsChoiceCount; ++i)
            if (kFpsChoices[i] == d.fps_cap || (kFpsChoices[i] < 0 && d.fps_cap < 0)) fidx = i;
        if (fidx < 0) {   // a rate set by hand or by the VRR button below: shown, not replaced
            fidx = static_cast<int>(fvals.size());
            fvals.push_back(d.fps_cap);
        }
        std::vector<std::string> flabels;
        flabels.reserve(fvals.size());
        for (int v : fvals) {
            char b[48];
            fps_label_text(v, b, sizeof b);
            flabels.emplace_back(b);
        }
        if (card_choice_vec("fps_cap", "帧率", "Frame rate",
                            "XC3 Switch 2 版以 60 fps 运行。120 及以上会解除游戏自己的 60 fps 锁（世界仍按真实时间流动）；144 以上需要很快的电脑，在繁忙的地方达不到上限；不限制最高到 240。30 更省电。高于 60 的选项下次启动生效。",
                            "XC3 on Switch 2 runs at 60 fps. 120 and up lift the game's own 60 fps lock for high-refresh monitors (the world still moves in real time). Above 144 needs a very fast PC, and busy places stay below the limit. Unlocked draws as fast as the PC can, up to 240. 30 saves power. Above 60 takes effect on the next start.",
                            &fidx, flabels)) {
            d.fps_cap = fvals[static_cast<std::size_t>(fidx)];
            mark(p);
        }
    }

    if (live.refresh_hz > 0.0f) {
        char vrr[48];
        const int cap = static_cast<int>(std::floor(nxrt::suggest_vrr_cap(live.refresh_hz)));
        std::snprintf(vrr, sizeof vrr, "%d fps", cap);
        if (card_button("vrr_cap", "一键设为 VRR 最佳上限", "Set VRR-friendly cap",
                        "根据当前显示器刷新率自动设为略低于刷新率的帧数上限，配合 FreeSync / G-Sync 减少输入延迟。",
                        "Automatically sets the cap slightly below display refresh rate for FreeSync / G-Sync.", vrr)) {
            d.fps_cap = cap;
            mark(p);
        }
    }

    card_group("低延迟", "Low Latency");
    int lmode = static_cast<int>(l.mode);
    if (card_choice("lat_mode", "低延迟", "Low latency",
                    "启用 AMD Anti-Lag 2 或 NVIDIA Reflex 降低从手柄/键鼠输入到屏幕显示的延迟。",
                    "Reduces input-to-display latency via AMD Anti-Lag 2 or NVIDIA Reflex.",
                    &lmode, kLatencyZh, kLatencyEn, 4, true)) {
        l.mode = static_cast<extras::LatencyMode>(lmode);
        mark(p);
    }
    if (card_slider_i("lat_ahead", "预渲染帧数上限", "Frames ahead",
                      "低延迟开启时允许提前排队的帧数。-1 为不限制，1 兼顾流畅与延迟，0 延迟最低但可能略降帧率。",
                      "Maximum frames queued ahead when low latency is active (-1 = unlimited).",
                      &l.frames_ahead, -1, 3, 1, "%d", true, false, tr("不限制", "No limit"))) {
        mark(p);
    }

    pane_end(live);
}

// ---- Graphics presets --------------------------------------------------------------------------------------------------------------
// [xc3] graphics_preset: picking a preset materializes its nxrt.ini and controls.ini values right away; changing any
// preset-owned value individually switches the marker back to Custom (the card_ini_choice / apply paths do that).
bool apply_graphics_preset(UiHost& host, Page& p, const char* id) {
    const GraphicsPreset* preset = graphics_preset_find(id);
    if (!preset) return false;
    const std::string previous = graphics_preset_current();
    preset_apply(*preset, previous, &p.edit);
    p.edit.game3d = hydrate_game3d_from_config();
    graphics_preset_write_marker(preset->id);
    graphics_preset_write_applied(preset->id);
    sanitize(p.edit);
    host.apply(p.edit);
    p.dirty = false;
    set_notice(p, std::string(tr("图形预设：", "Graphics preset: ")) + preset->label +
                      tr("（已应用并保存；部分选项下次启动生效）", " (applied and saved; some options take effect at the next start)"), false);
    return true;
}

bool card_graphics_preset(UiHost& host, Page& p) {
    std::vector<std::string> ids{"custom"};
    std::vector<std::string> labels{tr("自定义", "Custom")};
    for (size_t i = 0; i < graphics_preset_count(); ++i) {
        const GraphicsPreset* preset = graphics_preset_at(i);
        ids.emplace_back(preset->id);
        labels.emplace_back(preset->label);
    }
    if (g_col.on) return false;         // the panel's first page has the presets as tiles
    const std::string cur = graphics_preset_current();
    int idx = 0;
    for (size_t i = 0; i < ids.size(); ++i)
        if (ids[i] == cur) idx = static_cast<int>(i);
    if (!card_choice_vec("graphics_preset", "图形预设", "Graphics preset",
                         "一次性应用一组推荐设置。低/中/高/极高调整画质，并使用适合帧生成的快速（mailbox）垂直同步和自动低延迟，不改分辨率、帧率和超分器/帧生成；"
                         "Steam Deck 设置 1280x720、16:10、掌机模式、30 fps、mailbox 和自动低延迟；Steam Machine 不修改输出分辨率、宽高比和 HUD，设置底座模式、60 fps、mailbox、自动低延迟、67% 渲染、默认绘制距离/阴影和 AMD FSR 超分（支持时使用 FSR 4，否则使用 FSR 3.1）。"
                         "切换到不设置某项的预设时会恢复之前的值；之后单独修改任何预设内的选项会自动变为「自定义」（超分器和帧生成始终由玩家选择）。",
                         "Applies a recommended set of options. Low/Medium/High/Ultra change rendering quality and use frame-generation-friendly Fast (mailbox) V-sync and Auto low latency, "
                         "leaving your resolution, fps limit, upscaler and frame generation alone. "
                         "Steam Deck sets 1280x720, 16:10, handheld mode, 30 fps, mailbox and Auto low latency. "
                         "Steam Machine leaves the output resolution, aspect and HUD alone and sets docked mode, 60 fps, mailbox, Auto low latency, 67% render quality, default draw distances/shadows and AMD FSR (FSR 4 when available, otherwise FSR 3.1). "
                         "Switching to a preset that does not set an option restores the value it had before the previous preset changed it. "
                         "Changing any preset-owned option afterwards switches this to Custom (the upscaler and frame generation stay the player's choice).",
                         &idx, labels))
        return true;
    if (idx <= 0) {
        graphics_preset_mark_custom("");
        set_notice(p, tr("图形预设：自定义（当前数值保持不变）", "Graphics preset: Custom (current values kept)"), false);
        return true;
    }
    return apply_graphics_preset(host, p, ids[static_cast<size_t>(idx)].c_str());
}

// ---- Tab 1: Graphics ----------------------------------------------------------------------------------------------------------------
void tab_graphics(UiHost& host, const LiveStatus& live, Page& p, float bottom_h) {
    DisplaySettings& d = p.edit.display;
    Game3dSettings& g3d = p.edit.game3d;
    extras::PictureSettings& pic = p.edit.extras.picture;
    extras::HdrSettings& hdr = p.edit.extras.hdr;
    extras::UpscaleSettings& up = p.edit.extras.upscale;

    pane_begin("tab_graphics", bottom_h);

    card_group("图形预设", "Graphics Preset");
    card_graphics_preset(host, p);

    card_group("主机模式", "Console mode");
    {
        static constexpr const char* kOp[] = {"docked", "handheld"};
        static constexpr const char* kOpZh[] = {"主机模式 (底座)", "掌机模式"};
        static constexpr const char* kOpEn[] = {"Docked", "Handheld"};
        card_ini_choice(p, "op_mode", "主机模式", "Console mode",
                        "掌机模式会让游戏使用较轻的掌机画面设置。重启后生效。",
                        "Handheld makes the game pick its lighter handheld settings. Takes effect after a restart.",
                        "am", "operation_mode", "docked", kOp, kOpZh, kOpEn, 2);
    }

    card_group("超分与抗锯齿", "Upscaling & Anti-Aliasing");
    const nvn::UpscaleCaps caps = nvn::upscale_caps();
    {
        std::vector<const char*> up_keys, up_zh, up_en;
        for (int i = 0; i < kGame3dUpCount; ++i) {
            if (std::strcmp(kGame3dUpKeys[i], "dlss") == 0 && !caps.dlss) continue;
            if (std::strcmp(kGame3dUpKeys[i], "fsr") == 0 && !caps.fsr) continue;
            up_keys.push_back(kGame3dUpKeys[i]);
            up_zh.push_back(kGame3dUpZh[i]);
            up_en.push_back(kGame3dUpEn[i]);
        }
        int gidx = 0;
        for (size_t i = 0; i < up_keys.size(); ++i)
            if (g3d.upscaler == up_keys[i]) gidx = static_cast<int>(i);
        if (card_choice("dlss_up", "超分器", "Upscaler",
                        "3D 画面使用的超分 / 抗锯齿技术，点「应用并保存」后实时切换并写入 nxrt.ini。内置时序适用于所有显卡；DLSS 需要 NVIDIA RTX 显卡（其他显卡不显示此选项）；"
                        "AMD FSR 为单一选项：显卡和驱动支持 FSR 4 时自动使用 FSR 4，否则自动使用 FSR 3.1。",
                        "How the 3D picture is brought up to the resolution. Temporal is built in and works on every card; DLSS needs an "
                        "NVIDIA RTX card (hidden on other devices). AMD FSR is one choice: it uses FSR 4 automatically when the card and "
                        "provider offer it, otherwise FSR 3.1. Switches live when applied.",
                        &gidx, up_zh.data(), up_en.data(), static_cast<int>(up_keys.size()), false, true)) {
            g3d.upscaler = up_keys[static_cast<size_t>(gidx)];
            mark(p);
        }
        const bool is_fsr = g3d.upscaler == "fsr";
        if (is_fsr) {
            const nvn::DlssLiveInfo now = nvn::dlss_live_info();
            const char* hint = nullptr;
            if (!now.fsr_available)
                hint = tr("找不到 AMD FSR 文件：可在启动器的「设置 → 超分」中从 AMD 下载。现在使用内置时序。",
                          "AMD's FSR files are missing: the launcher downloads them from AMD (Settings, under Upscaler). Until then the built-in one is used.");
            else if (now.upscaler == "fsr" && now.active_name.rfind("FSR 3", 0) == 0)
                hint = tr("这张显卡未提供 FSR 4：现在自动使用 FSR 3.1。", "FSR 4 is not offered on this card: FSR 3.1 is used automatically.");
            if (hint && !noted("dlss_up", hint)) {
                ImGui::PushStyleColor(ImGuiCol_Text, kGold);
                ImGui::TextWrapped("%s", hint);
                ImGui::PopStyleColor();
            }
        }
        // The mode: the share of the output the 3D scene renders at, named after the upscaler (DLSS / FSR modes, plain shares when off)
        const bool is_dlss = g3d.upscaler == "dlss" && caps.dlss, is_off = g3d.upscaler == "bilinear";
        const char* const* mzh = is_dlss ? kModeDlssZh : is_off ? kModeOffZh : kModeTemporalZh;
        const char* const* men = is_dlss ? kModeDlssEn : is_off ? kModeOffEn : kModeTemporalEn;
        if (card_choice("game_res", "渲染质量", "Render quality",
                        "3D 场景按输出分辨率的百分比渲染，再放大到输出；百分比越低越快、越模糊。「主机原版」= 游戏自己的动态 720p。重启后生效。",
                        "The 3D scene renders at this share of the output and is brought up to it: lower is faster and softer. "
                        "Console = the game's own dynamic 720p. Takes effect after a restart.",
                        &g3d.res_preset, mzh, men, kGameResCount, true)) {
            mark(p);
        }
        {   // the size this mode renders at, so the percentages mean something
            const int out_h = render_output_height(), out_w = out_h * 16 / 9;
            const double share = kRenderQuality[std::clamp(g3d.res_preset, 0, kRenderQualityCount - 1)].share;
            char line[160];
            if (share > 0.0) {
                const int in_h = static_cast<int>(std::lround(out_h * share)), in_w = static_cast<int>(std::lround(out_w * share));
                std::snprintf(line, sizeof line, tr("渲染 %dx%d -> 输出 %dx%d（输出分辨率见「显示」页）", "Renders %dx%d -> output %dx%d (output resolution: Display page)"), in_w, in_h, out_w, out_h);
            } else {
                std::snprintf(line, sizeof line, "%s", tr("渲染 最高 1280x720（游戏动态分辨率）-> 1920x1080 -> 窗口",
                                                         "Renders up to 1280x720 (the game's dynamic resolution) -> 1920x1080 -> the window"));
            }
            if (!noted("game_res", line)) ImGui::TextDisabled("%s", line);
        }
        static constexpr const char* kSceneScale[] = {"true", "false"};
        static constexpr const char* kSceneScaleZh[] = {"开启", "关闭（始终全尺寸）"};
        static constexpr const char* kSceneScaleEn[] = {"On", "Off (always full size)"};
        card_ini_choice(p, "scene_scaling", "3D 场景动态缩放", "3D scene scaling",
                        "开启（与主机相同）：显卡长时间繁忙时，游戏会暂时以 88% 或 75% 的尺寸渲染 3D 场景。关闭：3D 场景始终保持全尺寸，画面更清晰稳定，"
                        "但在显卡成为瓶颈的地方帧数会更低。立即生效。",
                        "On, as on the console: while the graphics card is busy for long, the game draws its 3D scene at 88% or 75% of the size "
                        "until it has caught up. Off keeps the scene at its full size: a sharper and steadier picture, but fewer frames a second "
                        "where the card is the limit. Applies at once.",
                        "xc3", "scene_scaling", "true", kSceneScale, kSceneScaleZh, kSceneScaleEn, 2, false);
        // A hint, not a gate: native 4K plus the capture's copies is what runs out of video memory first on small cards.
        if (g3d.res_preset == 0 && render_output_height() >= 2160 && nvn::mirror_device_vram() < (10ull << 30)) {
            const char* hint = tr("注意：这台显卡的显存不到 10 GB，4K 会与 mirror capture 的拷贝（约 2–3.5 GiB）叠加，"
                                  "附加内容场景最容易撑不住；较低的档位更稳。",
                                  "This card has under 10 GB of video memory: a 4K scene stacks with the mirror capture's copies "
                                  "(~2-3.5 GiB), and the add-on scenes are where it runs out first; a lower step is safer.");
            if (!noted("game_res", hint)) {
                ImGui::PushStyleColor(ImGuiCol_Text, kGold);
                ImGui::TextWrapped("%s", hint);
                ImGui::PopStyleColor();
            }
        }
        if (g3d.upscaler == "dlss" && caps.dlss) {
            // DLSS runs through Streamline, which has to be loaded before the Vulkan device: switching to it live works only when the
            // game started with it (or with auto and the DLLs there); otherwise the choice is saved and applies at the next start.
            if (!extras::temporal_dlss_started()) {
                const char* hint = extras::temporal_dlss_available()
                                       ? tr("DLSS 需要在启动时加载：已保存，重启游戏后生效。", "DLSS loads at start-up: saved, it applies after a restart.")
                                       : tr("找不到 DLSS 文件：可在启动器的「设置 → 超分」中准备 DLSS。", "The DLSS files are missing: the launcher prepares them from NVIDIA (Settings, under Upscaler).");
                if (!noted("dlss_up", hint)) {
                    ImGui::PushStyleColor(ImGuiCol_Text, kGold);
                    ImGui::TextWrapped("%s", hint);
                    ImGui::PopStyleColor();
                }
            }
            int pidx = dlss_preset_index(g3d.dlss_preset);
            if (card_choice("dlss_preset", "DLSS 模型", "DLSS model",
                            "DLSS 使用的 AI 模型（实时切换）。默认由 NVIDIA 按模式选择；K 是 Transformer 模型，画质最好；J 拖影更少但更闪；L 和 M 用于性能模式。",
                            "Which AI model DLSS uses (applies live). NVIDIA's choice picks per mode; K is the transformer model and "
                            "looks best; J ghosts less but flickers more; L and M are meant for the Performance modes.",
                            &pidx, kDlssPresetZh, kDlssPresetEn, kDlssPresetCount, false, true)) {
                g3d.dlss_preset = kDlssPresetKeys[pidx];
                mark(p);
            }
        }
        {
            static constexpr const char* modes[] = {"off", "on"};
            static constexpr const char* zh[] = {"关闭", "开启"};
            static constexpr const char* en[] = {"Off", "On"};
            card_ini_choice(p, "hwdec", "硬件视频解码", "Hardware video decoding",
                            "使用显卡播放过场动画。下次启动时将下载 FFmpeg（78 MiB），不可用时使用 CPU 解码。",
                            "Use the GPU for cutscenes. On next launch, download FFmpeg from FFmpeg-Builds (78 MiB) once. "
                            "Falls back to CPU decoding if unavailable.",
                            "media", "hwdec", "off", modes, zh, en, 2);
        }
        {   // [dlss] frame_gen in nxrt.ini, the launcher's Frame generation
            struct FgOpt {
                const char* value;
                const char* zh;
                const char* en;
            };
            static constexpr FgOpt kAll[] = {
                {"0", "关闭", "Off"},
                {"1", "开启 (RTX 40 及更新)", "On (RTX 40 and newer)"},
                {"dynamic", "需要时 (RTX 40 及更新)", "When needed (RTX 40 and newer)"},
                {"fsr", "AMD FSR 帧生成", "AMD FSR Frame Generation"},
            };
            std::string cur = ini_str("dlss", "frame_gen", "0");
            const auto first = cur.find_first_not_of(" \t\r\n");
            cur = first == std::string::npos ? std::string("0") : cur.substr(first, cur.find_last_not_of(" \t\r\n") - first + 1);
            for (char& c : cur) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            if (cur.empty() || cur == "off") cur = "0";
            else if (cur == "dlss" || cur == "dlssg" || cur == "on") cur = "1";
            else if (cur == "dynamic") cur = "dynamic";
            else if (cur == "3" || cur == "5" || cur == "fsr3" || cur == "fsr4" || cur == "fsr") cur = "fsr";
            std::vector<FgOpt> opts;
            for (const FgOpt& o : kAll) {
                const std::string v = o.value;
                if ((v == "1" || v == "dynamic") && !caps.dlss_framegen) continue;
                if (v == "fsr" && !caps.fsr_framegen) continue;
                opts.push_back(o);
            }
            int fidx = 0;
            for (size_t i = 0; i < opts.size(); ++i)
                if (cur == opts[i].value) fidx = static_cast<int>(i);
            const int fn = static_cast<int>(opts.size());
            const char* shown = g_zh ? opts[static_cast<size_t>(fidx)].zh : opts[static_cast<size_t>(fidx)].en;
            const bool live = extras::framegen_live_available();
#ifndef _WIN32
            if (const char* hint = tr("注意：Linux 上的 DLSS 帧生成需要关闭 HDR（「显示」页）。", "Note: on Linux, DLSS Frame Generation needs HDR off (Display page).");
                (cur == "1" || cur == "dynamic") && extras::hdr_state().output != extras::OutputKind::Sdr8 && !noted("frame_gen", hint))
                ImGui::TextWrapped("%s", hint);
#endif
            if (g_col.on) {
                g_card = {{}, fidx};
                for (const FgOpt& o : opts) g_card.names.emplace_back(g_zh ? o.zh : o.en);
            }
            const int st = draw_card_raw("frame_gen", tr("帧生成", "Frame generation"), shown,
                                         tr("帧生成在游戏的每两帧之间插入一帧，60 fps 显示为 120。DLSS 帧生成需要 RTX 40 系或更新的显卡（其他设备不显示此选项），"
                                            "Windows 使用 Streamline，Linux 使用 sl-ngx；"
                                            "AMD FSR 帧生成在 Windows 与 Linux 上可用，自动在支持的显卡上使用 FSR 4、否则使用 FSR 3。"
                                            "所需文件由启动器或首次运行时准备。可与预设的快速（mailbox）垂直同步和自动低延迟配合使用；切换帧生成不会使预设变为「自定义」。"
                                            "在已加载的后端之间切换实时生效，否则保存后下次启动生效。",
                                            "Frame generation shows an extra frame between the game's own, so 60 fps is displayed as 120. DLSS "
                                            "needs an RTX 40 or newer card (hidden on other devices): Streamline on Windows, sl-ngx on Linux, "
                                            "where it also needs HDR off; "
                                            "AMD FSR frame generation works on Windows and Linux, using FSR 4 automatically where supported "
                                            "and FSR 3 elsewhere. The launcher or first use prepares the files. Works with the preset "
                                            "defaults: Fast (mailbox) V-sync and Auto low latency. Changing it never switches the preset to "
                                            "Custom. Switching between loaded backends applies live; otherwise it is saved for the next start."),
                                         fn > 1, !live, live, false, false);
            if (st != 0 && fn > 1) {
                const int next = st >= kPick ? std::min(st - kPick, fn - 1) : st == -1 ? (fidx + fn - 1) % fn : (fidx + 1) % fn;
                if (next != fidx) {
                    const char* value = opts[static_cast<size_t>(next)].value;
                    std::string err;
                    if (!config_write("dlss", "frame_gen", value, &err)) {
                        set_notice(p, std::string(tr("无法写入 ", "Could not save ")) + "frame_gen: " + err, true);
                    } else {
                        graphics_preset_note_config_value("main", "dlss", "frame_gen", value);
                        const bool applied = extras::framegen_apply_live(value);
                        const char* label = g_zh ? opts[static_cast<size_t>(next)].zh : opts[static_cast<size_t>(next)].en;
                        set_notice(p, std::string(tr("帧生成", "Frame generation")) + ": " + label +
                                          (applied ? tr("（已实时生效）", " (applied live)")
                                                   : tr("（已保存，下次启动生效）", " (saved, applies at the next start)")),
                                   false);
                    }
                }
            }
        }
        // FSR's own sharpening ([dlss] sharpness, the launcher's FSR sharpness); the built-in upscaler and DLSS have none
        if (is_fsr && card_slider_f("dlss_sharp", "FSR 锐化", "FSR sharpness",
                          "FSR 自带的锐化强度：0 为关闭，1 为最强。只对 AMD FSR 有效，点应用后实时生效。",
                          "How strongly FSR sharpens the finished picture: 0 is off, 1 the strongest. For AMD FSR only. Applies live.",
                          &g3d.sharpness, 0.0, 1.0, 0.05, "%.2f", false, true)) {
            mark(p);
        }
    }

    card_group("画面色调 (拖动实时生效)", "Colour Grading (Live)");
    if (card_button("pic_neutral", "恢复原版色调", "Preset: Neutral",
                    "将对比度、饱和度、黑位、伽马恢复为游戏原始输出，实时生效。",
                    "Resets contrast, saturation, black level and gamma to untouched game output.",
                    pic.neutral() ? tr("当前", "Active") : "")) {
        if (extras::picture_preset("neutral", &pic)) {
            extras::set_picture_live(pic);
            mark(p);
        }
    }
    if (card_button("pic_vivid", "鲜艳通透预设", "Preset: Vivid",
                    "适度提升通透度：对比度 1.10、饱和度 1.15、黑位 -0.03，可有效消除画面灰蒙感，实时生效。",
                    "Modest boost: contrast 1.10, saturation 1.15, black level -0.03. Live preview.",
                    pic.vivid() ? tr("当前", "Active") : "")) {
        if (extras::picture_preset("vivid", &pic)) {
            extras::set_picture_live(pic);
            mark(p);
        }
    }
    const SliderHint h_pic_con = hint_contrast(pic.contrast);
    if (card_slider_f("pic_con", "对比度", "Contrast",
                      "拉大明暗反差。1.00 为游戏原版默认值，修改时画面实时变化。\n\n调高直到画面不再发平；如果阴影变成死黑，就调低。",
                      "Spreads tones from mid-grey; 1.00 is untouched. Applies live.\n\n"
                      "Raise it until the picture stops looking flat. Lower it if shadows turn solid black.",
                      &pic.contrast, 0.50, 1.50, 0.02, "%.2f", false, true, hint_tag(h_pic_con))) {
        extras::set_picture_live(pic);
        mark(p);
    }
    const SliderHint h_pic_sat = hint_saturation(pic.saturation);
    if (card_slider_f("pic_sat", "饱和度", "Saturation",
                      "调整画面色彩鲜艳程度。0.00 为黑白，1.00 为原版，推荐 1.00~1.20。\n\n调高直到颜色显得鲜活；如果皮肤或草地开始不自然，就调低。",
                      "Colour intensity; 1.00 is untouched. Applies live.\n\n"
                      "Raise it until colours look lively. Lower it if skin or grass starts to look unnatural.",
                      &pic.saturation, 0.00, 2.00, 0.05, "%.2f", false, true, hint_tag(h_pic_sat))) {
        extras::set_picture_live(pic);
        mark(p);
    }
    const SliderHint h_pic_blk = hint_black(pic.black);
    if (card_slider_f("pic_blk", "黑位调整", "Black level",
                      "设为负值（如 -0.03）可压暗发灰的暗部，让夜景和阴影更通透；0.00 为原版。\n\n把 HDR 测试图设为「黑位」，然后调整此项，直到最暗的方块刚好勉强可见。",
                      "Negative pulls hazy shadows toward pure black; 0.00 is untouched.\n\n"
                      "Set HDR test pattern to Black level, then adjust this until the darkest squares are only just visible.",
                      &pic.black, -0.25, 0.25, 0.01, "%+.2f", false, true, hint_tag(h_pic_blk))) {
        extras::set_picture_live(pic);
        mark(p);
    }
    const SliderHint h_pic_gam = hint_gamma(pic.gamma);
    if (card_slider_f("pic_gam", "伽马亮度", "Gamma",
                      "调整中间调亮度：大于 1.00 画面更亮，小于 1.00 更暗，不影响纯黑和纯白。\n\n如果人脸和场景太暗就调高，显得发白就调低。",
                      "Mid-tone brightness; 1.00 is untouched.\n\n"
                      "Raise it if faces and scenery look too dark. Lower it if they look washed out.",
                      &pic.gamma, 0.50, 2.00, 0.05, "%.2f", false, true, hint_tag(h_pic_gam))) {
        extras::set_picture_live(pic);
        mark(p);
    }

    card_group("贴图与渲染优化", "Textures & Rendering");
    int aniso = 0;
    for (int i = 0; i < kAnisoCount; ++i)
        if (kAnisoValues[i] == d.anisotropy) aniso = i;
    if (card_choice("aniso", "贴图过滤", "Texture filtering",
                    "大幅提升地面、石板和远景斜向贴图的清晰度，几乎无性能损耗（推荐 8x 或 16x）。",
                    "Sharpens angled ground and distant textures at almost zero GPU cost (8x/16x recommended).",
                    &aniso, kAnisoZh, kAnisoEn, kAnisoCount)) {
        d.anisotropy = kAnisoValues[aniso];
        mark(p);
    }
    if (card_slider_f("lod_bias", "贴图 LOD 偏移", "Texture LOD bias",
                      "负值（如 -0.50）会优先选用更清晰的贴图细节，正值更柔和。原生 1440p / 4K 下 0.00 ~ -0.50 最佳。",
                      "Negative values select sharper mip levels; 0.00 to -0.50 is ideal at 1440p / 4K.",
                      &d.lod_bias, -2.0, 2.0, 0.25, "%+.2f")) {
        mark(p);
    }
    int astc = 1;
    for (int i = 0; i < kAstcCount; ++i)
        if (d.astc_quality == kAstcValues[i]) astc = i;
    if (card_choice("astc", "ASTC 贴图转码质量", "ASTC texture quality",
                    "PC 显卡不支持主机 ASTC 压缩，需转码为 BC7。「高质量」会在后台精编并缓存到磁盘，画质与显存最均衡。",
                    "Converts Switch ASTC textures to BC7. High re-encodes cleanly in background and caches to disk.",
                    &astc, kAstcZh, kAstcEn, kAstcCount, true)) {
        d.astc_quality = kAstcValues[astc];
        mark(p);
    }
    if (card_toggle("prewarm", "着色器预热", "Shader warm-up",
                    "启动时在后台提前编译历史记录的渲染管线，大幅减少跑图进新区域时的首次编译卡顿。",
                    "Precompiles previously seen pipelines on background threads to reduce area-load stutter.",
                    &d.shader_prewarm, true)) {
        mark(p);
    }
    if (card_toggle("fast_vram", "显存镜像加速", "Faster GPU memory",
                    "在独立显存保留常用缓冲副本（需额外最多 2 GiB 显存）。nxrt.ini 中的 [nvn] 设置优先于此项。",
                    "Keeps device-local copies of frequently read buffers. [nvn] in nxrt.ini takes priority.",
                    &d.fast_gpu_memory, true)) {
        mark(p);
    }
    if (card_toggle("barriers", "精简管线屏障", "Fewer GPU waits",
                    "减少冗余渲染屏障以略微提升性能；如遇老驱动花屏可关闭（使用完整屏障）。",
                    "Reduces redundant barriers for slightly higher speed; turn off if driver artifacts appear.",
                    &d.fewer_gpu_waits, true)) {
        mark(p);
    }

    card_group("后处理窗口缩放锐化 (可选)", "Post-Present Spatial Upscale (Optional)");
    {
        int sidx = 0;
        for (int i = 0; i < kSpatialUpCount; ++i)
            if (kSpatialUpModes[i] == up.mode) sidx = i;
        if (card_choice("up_mode", "窗口空间锐化器", "Spatial window sharpener",
                        "仅当游戏输出分辨率低于屏幕/窗口尺寸时触发（例如 1080p/1440p 游戏拉伸到 4K 全屏）；1:1 真原生输出时保持关闭即可。",
                        "Applies FSR 1 or NIS when upscaling a smaller game output to a larger window (no-op at 1:1 native).",
                        &sidx, kSpatialUpZh, kSpatialUpEn, kSpatialUpCount)) {
            up.mode = kSpatialUpModes[sidx];
            mark(p);
        }
    }
    if (up.mode == extras::UpscaleMode::Fsr1 || up.mode == extras::UpscaleMode::Nis) {
        if (card_slider_f("up_sharp", "空间锐化强度", "Spatial sharpness",
                          "调整 FSR 1 / NIS 窗口后处理锐化强度（0.00 关闭，1.00 最强）。",
                          "Sharpening strength for post-present FSR 1 / NIS.",
                          &up.sharpness, 0.0, 1.0, 0.05, "%.2f")) {
            mark(p);
        }
    }

    card_group("HDR 高动态范围输出", "HDR Output");
    // Native uses the HDR levels a game declares (nn::vi / NVN window metadata); offered only when the running game declares them
    const extras::HdrState hst = extras::hdr_state();
    const bool game_levels = hst.game_standard_nits >= 80.0f || hst.game_max_cll > 0.0f;
    // started in HDR: mode and format switch live; started with HDR off: turning it on needs a restart
    const bool hdr_live = hst.scene_hdr;
    int hmode = static_cast<int>(hdr.mode);
    if (card_choice("hdr_mode", "HDR", "HDR",
                    "需要显示器和 Windows 都开启 HDR。游戏以 HDR 启动时可随时切换；以「关闭」启动时，开启 HDR 需要重启游戏。\n\n选「自动」，Windows 开启 HDR 时就会使用 HDR。",
                    "Needs an HDR display with Windows HDR turned on. Switches right away when the game started with HDR; if it started with HDR off, "
                    "turning HDR on needs a restart.\n\nChoose Auto to use HDR whenever Windows has HDR on.",
                    &hmode, kHdrModeZh, kHdrModeEn, game_levels || hmode == 3 ? 4 : 3, !hdr_live, hdr_live)) {
        hdr.mode = static_cast<extras::HdrMode>(hmode);
        mark(p);
    }
    int hstyle = static_cast<int>(hdr.style);
    if (card_choice("hdr_style", "HDR 风格", "HDR style",
                    "「准确」保留游戏原本的画面，只加上游戏里真实存在的高光亮度。「鲜艳」把画面拉伸得更亮、更有冲击力。\n\n想看到美术设计的原貌就选「准确」；想要更亮的画面就选「鲜艳」，再用「HDR 高光增强」调整。",
                    "Accurate keeps the game's own picture and adds only the brightness its highlights really have. Vivid stretches the picture for a brighter, punchier look.\n\n"
                    "Choose Accurate to see the game as its artists made it. Choose Vivid for a brighter look, then adjust it with HDR highlight boost.",
                    &hstyle, kHdrStyleZh, kHdrStyleEn, 2, false, true)) {
        hdr.style = static_cast<extras::HdrStyle>(hstyle);
        mark(p);
    }
    int hfmt = static_cast<int>(hdr.format);
    if (card_choice("hdr_fmt", "HDR 信号格式", "HDR format",
                    "发送给显示器的信号格式：HDR10 或 scRGB，自动会优先选用显示器原生支持的 HDR10。\n\n保持「自动」。只有显示器或录制软件需要 scRGB 时才修改。",
                    "Signal format sent to display (HDR10 or scRGB).\n\n"
                    "Leave this on Auto. Only change it if your display or recording software needs scRGB.",
                    &hfmt, kHdrFmtZh, kHdrFmtEn, 3, !hdr_live, hdr_live)) {
        hdr.format = static_cast<extras::HdrFormat>(hfmt);
        mark(p);
    }
    int peak = static_cast<int>(std::lround(hdr.peak_nits));
    const SliderHint h_peak = hint_peak(peak);
    if (card_slider_i("hdr_peak", "HDR 峰值亮度", "HDR peak brightness",
                      "高光能达到的最大亮度（尼特），设为自动则直接读取显示器上报的峰值亮度。\n\n把 HDR 测试图设为「峰值亮度」，然后调高此项，直到小方块消失。拿不准时，使用显示器规格中的最高亮度。",
                      "Maximum highlight brightness in nits (Auto reads display capability).\n\n"
                      "Set HDR test pattern to Peak brightness, then raise this until the small squares disappear. If you can't tell, use the maximum brightness from your display's specs.",
                      &peak, 0, 2000, 50, "%d nits", false, false, tr("自动", "Auto"), 200, hint_tag(h_peak))) {
        hdr.peak_nits = peak;
        mark(p);
    }
    int paper = static_cast<int>(std::lround(hdr.paper_white_nits));
    const SliderHint h_paper = hint_paper_white(paper);
    if (card_slider_i("hdr_paper", "HDR 纸白亮度", "HDR paper white",
                      "普通白色的亮度（尼特），自动会跟随 Windows SDR 内容亮度设置。「HDR 界面亮度」为自动时，界面也使用此亮度。\n\n调整此项，直到云和雪等白色的东西明亮干净，看起来又不累眼。",
                      "Standard white luminance in nits. The UI uses it too while HDR UI brightness is on Auto.\n\n"
                      "Adjust this until white things like clouds and snow look bright and clean, but comfortable to look at.",
                      &paper, 0, 500, 10, "%d nits", false, false, tr("自动", "Auto"), 80, hint_tag(h_paper))) {
        hdr.paper_white_nits = paper;
        mark(p);
    }
    const SliderHint h_boost = hint_boost(hdr.highlight_boost);
    if (hdr.style == extras::HdrStyle::Vivid && card_slider_f("hdr_boost", "HDR 高光增强", "HDR highlight boost",
                      "控制高光向峰值亮度扩展的幅度，0.00 接近 SDR，1.00 标准 HDR。\n\n调高直到太阳和反光闪耀；如果明亮的天空变成一片白，就调低。",
                      "Expands highlights toward peak brightness.\n\n"
                      "Raise it until the sun and reflections sparkle. Lower it if bright skies turn into plain white.",
                      &hdr.highlight_boost, 0.0, 2.0, 0.10, "%.2f", false, true, hint_tag(h_boost))) {
        mark(p);
    }
    int ui_white = static_cast<int>(std::lround(hdr.ui_white_nits));
    const SliderHint h_ui = hint_ui_white(ui_white, hdr.paper_white_nits);
    if (card_slider_i("hdr_ui", "HDR 界面亮度", "HDR UI brightness",
                      "游戏菜单、HUD 与字幕的亮度（尼特），与画面其余部分分开调整。「自动」与纸白相同。\n\n调整此项，直到菜单和字幕清晰易读又不刺眼。",
                      "Brightness of the game's menus, HUD and subtitles in nits, separate from the rest of the picture. Auto matches paper white.\n\n"
                      "Adjust this until menus and subtitles are easy to read without glaring.",
                      &ui_white, 0, 500, 10, "%d nits", false, false, tr("自动", "Auto"), 80, hint_tag(h_ui))) {
        hdr.ui_white_nits = ui_white;
        mark(p);
    }
    if (card_toggle("hdr_deband", "HDR 去色带", "HDR debanding",
                    "用细微的噪点消除 HDR 拉伸后天空、雾气和光晕中出现的色带。\n\n保持开启。只有在画面中看到颗粒感时才关闭。",
                    "Hides the colour banding HDR can show in skies, fog and glows, using a very fine noise.\n\n"
                    "Leave this on. Turn it off only if you notice grain in the picture.", &hdr.deband, false, true)) {
        mark(p);
    }
    card_choice("hdr_pattern", "HDR 测试图", "HDR test pattern",
                "选择一张测试图，然后：\n- 峰值亮度：调高「HDR 峰值亮度」，直到小方块消失。\n- 亮度阶梯：把「HDR 峰值亮度」设为最后一格仍比左边更亮的那一格的亮度（从左到右 300 至 1000 尼特）。\n- 黑位：调整「黑位」，直到最暗的方块刚好勉强可见。",
                "Pick a test pattern, then:\n- Peak brightness: raise HDR peak brightness until the small squares disappear.\n- Brightness staircase: set HDR peak brightness to the last bar that is still brighter than the one to its left (bars go 300 to 1000 nits, left to right).\n- Black level: adjust Black level until the darkest squares are only just visible.",
                &g_hdr_pattern, kHdrPatternZh, kHdrPatternEn, 4, false, true);
    if (chosen_pattern() != extras::HdrPattern::None && !g_col.on) extras::set_hdr_pattern(chosen_pattern(), static_cast<float>(hdr.peak_nits));

    // ---- Experimental: options of this PC version, not of the game, each with what it costs ----
    card_group("实验性功能", "Experimental");
    if (!g_col.on) {
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));   // a plain note, not a warning
        ImGui::TextWrapped("%s", tr("实验性功能：并非在所有系统上效果都一样。",
                                    "Experimental features: they may not work the same way on every system."));
        ImGui::PopStyleColor();
    }
    {   // [nvn] mirror_capture: auto / on / off, with what it does and what it costs
        static constexpr const char* kCapKeys[] = {"auto", "on", "off"};
        static constexpr const char* kCapZh[] = {"自动 (显存足够时开启)", "开启", "关闭 (节省显存)"};
        static constexpr const char* kCapEn[] = {"Automatic (on when the card has room)", "On", "Off (saves video memory)"};
        int ci = 0;
        for (int i = 0; i < 3; ++i)
            if (g3d.capture == kCapKeys[i]) ci = i;
        if (card_choice("mirror_cap", "帧流水线 (Mirror Capture)", "Frame pipelining (mirror capture)",
                        "在显存中保留一份游戏图形内存的副本，显卡不必每次绘制都从系统内存读取，游戏也能在当前画面还在绘制时准备下一帧。代价：多占用 0.7 至 3 GB 显存，游玩越久占用越多（不超过显存的四分之一）。自动：显存 6 GB 及以上时开启。重启后生效。",
                        "Keeps a copy of the game's graphics memory in video memory, so the card does not fetch it from system memory "
                        "for every draw, and lets the game get the next frame ready while the current one is still being drawn. It costs "
                        "0.7 to 3 GB of video memory, more the longer you play (never over a quarter of the card's). Automatic turns it on when the card has 6 GB or more. Takes effect after a restart.",
                        &ci, kCapZh, kCapEn, 3, true)) {
            g3d.capture = kCapKeys[ci];
            mark(p);
        }
    }
    if (card_toggle("cpu_assist", "旧处理器辅助 (实验性)", "Help for older processors (experimental)",
                    "将每帧的大块内存复制分给多个线程，并在 Linux 上减少写入跟踪的中断。针对核心较慢的处理器；在较快的电脑上不会更快，也可能更慢。需开启帧流水线。重启后生效。",
                    "Shares each frame's large memory copies out to more threads and, on Linux, tracks the game's writes with fewer interruptions. "
                    "Meant for processors with slow cores; a fast PC gains nothing and may lose a little. Needs frame pipelining. Takes effect after a restart.",
                    &g3d.cpu_assist, true)) {
        mark(p);
    }

    pane_end(live);
}

// ---- Tab 2: Audio -------------------------------------------------------------------------------------------------------------------
void tab_audio(const LiveStatus& live, Page& p, float bottom_h) {
    AudioSettings& a = p.edit.audio;
    if (!p.audio_loaded && !(g_col.on && g_col.defaults)) load_audio_devices(p);

    pane_begin("tab_audio", bottom_h);

    card_group("音量控制", "Volume");
    int vol_pct = static_cast<int>(std::lround(a.volume * 100.0));
    if (card_slider_i("vol", "音量", "Volume",
                      "控制游戏整体输出音量（0% 静音 ~ 100% 满音量）。",
                      "Master audio output gain (0% to 100%).",
                      &vol_pct, 0, 100, 5, "%d%%")) {
        a.volume = std::clamp(vol_pct, 0, 100) / 100.0;
        mark(p);
    }
    if (card_toggle("mute_bg", "在后台时静音", "Mute in the background",
                    "当你 Alt+Tab 切换到桌面或其他软件时自动静音，切回游戏自动恢复。",
                    "Mutes the game while its window is not the one in front.", &a.mute_unfocused)) {
        mark(p);
    }
    {   // [audio] channels in nxrt.ini, the launcher's Speakers
        static constexpr const char* kCh[] = {"2", "6"};
        static constexpr const char* kChZh[] = {"立体声", "5.1 环绕声"};
        static constexpr const char* kChEn[] = {"Stereo", "5.1 surround"};
        card_ini_choice(p, "speakers", "扬声器", "Speakers",
                        "5.1 让游戏为六个扬声器混音，只在有 5.1 系统时使用。重启后生效。",
                        "5.1 lets the game mix for six speakers. Use it only with a 5.1 system. Takes effect after a restart.",
                        "audio", "channels", "2", kCh, kChZh, kChEn, 2);
    }

    card_group("游戏音乐", "Game Music");
    {
        static constexpr const char* kMusic[] = {"true", "false"};
        static constexpr const char* kMusicZh[] = {"开", "关"};
        static constexpr const char* kMusicEn[] = {"On", "Off"};
        card_ini_choice(p, "chain_music", "连锁攻击音乐", "Chain Attack music",
                        "关闭后，连锁攻击时不切换音乐，继续播放当前的战斗音乐。从下一次连锁攻击开始生效。",
                        "Off keeps the music of the battle playing through a Chain Attack instead of changing to the Chain Attack's own. Applies from the next Chain Attack.",
                        "xc3", "chain_attack_music", "true", kMusic, kMusicZh, kMusicEn, 2, false);
        card_ini_choice(p, "menu_music", "菜单音乐", "Menu music",
                        "关闭后，打开主菜单时不切换音乐，继续播放所在区域的音乐。立即生效。",
                        "Off keeps the music of the area playing while the main menu is open instead of changing to the menu's own. Applies at once.",
                        "xc3", "menu_music", "true", kMusic, kMusicZh, kMusicEn, 2, false);
    }

    card_group("战斗音乐", "Battle Music");
    {   // The choices are those of kMusic in xc3/src/xc3_battle_music.h, in its order.
        static constexpr const char* kPiece[] = {"game", "regular", "keves", "agnus", "sea", "elite", "unique", "boss", "moebius1", "moebius2",
                                                 "story1", "story2", "story3", "story4", "superboss",
                                                 "challenge1", "challenge2", "challenge3", "challenge4",
                                                 "redeemed", "redeemed_fog", "redeemed_boss1", "redeemed_boss2"};
        static constexpr const char* kPieceZh[] = {"游戏原有音乐", "普通战斗", "科维斯战斗", "安格努斯战斗", "海上战斗", "精英怪", "珍稀种怪物", "首领", "梅比乌斯 1", "梅比乌斯 2",
                                                   "剧情战斗 1", "剧情战斗 2", "剧情战斗 3", "剧情战斗 4", "最强怪物",
                                                   "挑战战斗 1", "挑战战斗 2", "挑战战斗 3", "挑战战斗 4",
                                                   "《崭新的未来》普通战斗", "《崭新的未来》迷雾敌人", "《崭新的未来》首领 1", "《崭新的未来》首领 2"};
        static constexpr const char* kPieceEn[] = {"The game's own", "Regular battle", "Keves battle", "Agnus battle", "Sea battle", "Elite monster", "Unique monster", "Boss", "Moebius 1", "Moebius 2",
                                                   "Story battle 1", "Story battle 2", "Story battle 3", "Story battle 4", "Superboss",
                                                   "Challenge Battle 1", "Challenge Battle 2", "Challenge Battle 3", "Challenge Battle 4",
                                                   "Future Redeemed battle", "Future Redeemed fog enemy", "Future Redeemed boss 1", "Future Redeemed boss 2"};
        constexpr int kPieces = static_cast<int>(std::size(kPiece));
        static_assert(std::size(kPieceZh) == std::size(kPiece) && std::size(kPieceEn) == std::size(kPiece));
        static constexpr struct { const char *key, *zh, *en, *what_zh, *what_en; } kBattles[] = {
            {"battle_music_regular", "普通战斗", "Regular battles", "普通敌人", "ordinary enemies"},
            {"battle_music_sea", "海上战斗", "Sea battles", "海中的敌人", "enemies in the sea"},
            {"battle_music_elite", "精英怪", "Elite monsters", "精英怪", "elite monsters"},
            {"battle_music_unique", "珍稀种怪物", "Unique monsters", "珍稀种怪物", "unique monsters"},
            {"battle_music_boss", "首领", "Bosses", "首领", "bosses in the story and in quests"},
            {"battle_music_moebius", "梅比乌斯", "Moebius battles", "梅比乌斯和执政官", "Moebius and Consuls"},
        };
        for (const auto& b : kBattles) {
            const std::string zh = std::string("与") + b.what_zh + "战斗时播放的音乐。挑战战斗 3 和 4 以及《崭新的未来》的音乐需要扩展票，没有时播放游戏原有音乐。在战斗中也立即生效。";
            const std::string en = std::string("The music of battles with ") + b.what_en + ". Challenge Battle 3 and 4 and the Future Redeemed music need the Expansion Pass; without it the game's own plays. Applies at once, in a battle too.";
            card_ini_choice(p, b.key, b.zh, b.en, zh.c_str(), en.c_str(), "xc3", b.key, "game", kPiece, kPieceZh, kPieceEn, kPieces, false);
        }
    }

    card_group("输出设备", "Output Device");
    {
        std::vector<std::string> devs;
        devs.emplace_back(tr("系统默认设备", "System default"));
        int cur = 0;
        for (std::size_t i = 0; i < p.audio_devices.size(); ++i) {
            devs.push_back(p.audio_devices[i]);
            if (a.device == p.audio_devices[i]) cur = static_cast<int>(i) + 1;
        }
        if (card_choice_vec("adev", "音频输出设备", "Output device",
                            "选择播放游戏声音的扬声器或耳机设备。更改输出设备需重启游戏生效。",
                            "Selects the audio output device (takes effect on next launch).",
                            &cur, devs, true)) {
            a.device = cur == 0 ? "default" : p.audio_devices[static_cast<std::size_t>(cur - 1)];
            mark(p);
        }
    }
    {
        char cnt[48];
        std::snprintf(cnt, sizeof cnt, tr("共 %d 个设备", "%d devices"), static_cast<int>(p.audio_devices.size()));
        if (card_button("refresh_audio", "刷新音频设备列表", "Refresh audio devices",
                        "如果刚插入耳机或切换了声卡，点击此项重新扫描可用输出设备。",
                        "Rescans available Windows audio output devices.", cnt)) {
            load_audio_devices(p);
            set_notice(p, tr("音频设备列表已刷新", "Audio device list refreshed"), false);
        }
    }

    pane_end(live);
}

// The actions the key bindings offer, in order. The four extra sets and the page shortcuts only where the game has a name for them.
bool is_page_act(Act a) { return a >= kFirstPage && a <= kLastPage; }
std::vector<Act> bindable_acts() {
    std::vector<Act> v = {
        Act::MoveForward, Act::MoveBack, Act::MoveLeft, Act::MoveRight,
        Act::LookUp, Act::LookDown, Act::LookLeft, Act::LookRight,
        Act::BtnA, Act::BtnB, Act::BtnX, Act::BtnY,
        Act::BtnL, Act::BtnR, Act::BtnZL, Act::BtnZR,
        Act::DpadUp, Act::DpadDown, Act::DpadLeft, Act::DpadRight,
        Act::BtnPlus, Act::BtnMinus, Act::BtnLStick, Act::BtnRStick,
        Act::SetA1, Act::SetA2, Act::SetA3, Act::SetA4, Act::SpeedUp,
    };
    for (int a = static_cast<int>(kFirstPage); a <= static_cast<int>(kLastPage); ++a) v.push_back(static_cast<Act>(a));
    const auto named = [](Act a) {
        const GameVocabulary* g = game_vocabulary();
        if (!g || !g->labels) return false;
        for (unsigned i = 0; i < g->label_count; ++i)
            if (g->labels[i].act == a && g->labels[i].label) return true;
        return false;
    };
    v.erase(std::remove_if(v.begin(), v.end(), [&](Act a) {
        return (a == Act::SetA1 || a == Act::SetA2 || a == Act::SetA3 || a == Act::SetA4 || a == Act::SpeedUp || is_page_act(a)) && !named(a);
    }), v.end());
    return v;
}

// The rows of p.edit.bindings an action is on, of the layers that apply while the game runs.
std::vector<int> bindings_of(const Page& p, Act a) {
    std::vector<int> rows;
    for (int i = 0; i < static_cast<int>(p.edit.bindings.size()); ++i) {
        const Binding& b = p.edit.bindings[static_cast<std::size_t>(i)];
        if (b.act == a && b.in.kind != InKind::None && (b.ctx == Ctx::All || b.ctx == Ctx::Menu)) rows.push_back(i);
    }
    return rows;
}
void rebind_key(UiHost& host, Page& p, int row) {
    p.rebind = row;
    host.begin_capture();
}
void add_key(UiHost& host, Page& p, Act a) {
    p.edit.bindings.push_back(Binding{InputId{}, Ctx::All, a, Trig::Press, 0});
    mark(p);
    rebind_key(host, p, static_cast<int>(p.edit.bindings.size()) - 1);
}
void remove_key(Page& p, int row) {
    p.edit.bindings.erase(p.edit.bindings.begin() + row);
    mark(p);
    set_notice(p, tr("已删除该按键绑定", "Binding removed"), false);
}
const char* shortcuts_note() {
    return tr("按一下即可执行按住 ZL 时的快捷菜单中的操作，无需先打开该菜单。点 + 后按键盘按键、鼠标按键或手柄的额外按键（背键、M 键、触摸板、摇杆按下、View / -）。"
              "标准按键绑定后不再执行原来的功能。",
              "One press does what the shortcuts under ZL do, without opening them first. Click +, then press a key, a mouse button or a spare "
              "button of the controller: a paddle, an M button, the touchpad, a stick click or View / -. A stick click or View / - then no longer "
              "does what it did before.");
}

// ---- Tab 3: Controls ----------------------------------------------------------------------------------------------------------------
void tab_controls(UiHost& host, const LiveStatus& live, Page& p, float bottom_h) {
    (void)host;
    PadSettings& pad = p.edit.pad;

    pane_begin("tab_controls", bottom_h);

    card_group("手柄参数设置 (实时生效)", "Gamepad Tuning (Live)");
    {
        static const char* const kPromptZh[] = {"自动识别 (推荐)", "任天堂 Switch", "微软 Xbox", "索尼 PlayStation", "键盘鼠标"};
        static const char* const kPromptEn[] = {"Auto (recommended)", "Nintendo Switch", "Xbox", "PlayStation", "Keyboard & Mouse"};
        int ps_idx = 0;
        switch (p.edit.prompts.style) {
            case PromptStyle::Switch:      ps_idx = 1; break;
            case PromptStyle::Xbox:        ps_idx = 2; break;
            case PromptStyle::PlayStation: ps_idx = 3; break;
            case PromptStyle::Keyboard:    ps_idx = 4; break;
            default:                       ps_idx = 0; break;
        }
        if (card_choice("prompt_style", "按键图标", "Button icons",
                        "更改菜单、提示和战斗中显示的按键图标，不更改按键功能（由“按键布局”决定）。自动模式跟随使用中的手柄。键盘模式保留 Switch 图标。",
                        "The button icons in menus, tips and battle. What the buttons do is set by Button layout. Auto follows the controller in use. Keyboard keeps the Switch icons.",
                        &ps_idx, kPromptZh, kPromptEn, 5, false, true)) {
            static const PromptStyle kMap[] = {PromptStyle::Auto, PromptStyle::Switch, PromptStyle::Xbox, PromptStyle::PlayStation,
                                               PromptStyle::Keyboard};
            p.edit.prompts.style = kMap[ps_idx];
            Settings cur = host.settings();
            cur.prompts.style = p.edit.prompts.style;
            host.apply(cur);
        }
    }
    {   // [pad] label_abxy: what XC3's pad mapping reads (xc3_boot), the launcher's Button layout
        static constexpr const char* kLayoutZh[] = {"任天堂 (按位置)", "Xbox (按字母)"};
        static constexpr const char* kLayoutEn[] = {"Nintendo (by position)", "Xbox (by label)"};
        int li = pad.label_abxy ? 1 : 0;
        if (card_choice("btn_layout", "按键布局", "Button layout",
                        "Xbox 布局：标着 A 的按键确认，与 Xbox 手柄一致。任天堂布局：位于 A 位置（右侧）的按键确认，与 Switch 一致。",
                        "Xbox layout: the button marked A confirms, as on an Xbox pad. Nintendo layout: the button in the A position (right) confirms, as on the Switch.",
                        &li, kLayoutZh, kLayoutEn, 2, false, true)) {
            pad.label_abxy = li == 1;
            mark(p);
        }
        static constexpr const char* kFightZh[] = {"与菜单相同", "按位置 (与 Switch 相同)"};
        static constexpr const char* kFightEn[] = {"Same as in menus", "By position (as on a Switch)"};
        int fi = pad.combat_by_position ? 1 : 0;
        if (card_choice("combat_buttons", "战斗中的按键", "Buttons in combat",
                        "仅用于“Xbox (按字母)”布局。按位置：菜单中仍由 A 确认、B 取消，但在战斗、连锁攻击和快捷操作（ZL）中，四个按键按位置生效，下方的按键使用下方的战技。",
                        "Only for the Xbox layout. By position: A still confirms and B cancels in menus, but in fights, Chain Attacks and shortcuts (ZL) the four buttons go by their place, so the bottom one uses the bottom Art.",
                        &fi, kFightZh, kFightEn, 2, false, true)) {
            pad.combat_by_position = fi == 1;
            mark(p);
        }
        static constexpr const char* kConfirmZh[] = {"游戏默认 (右侧 B / ○)", "底部 A / ×"};
        static constexpr const char* kConfirmEn[] = {"Game default (right B / Circle)", "Bottom A / Cross"};
        int mi = pad.confirm_a ? 1 : 0;
        if (card_choice("confirm_a", "确认键 (非任天堂手柄)", "Confirm button (non-Nintendo pads)",
                        "仅对非任天堂手柄生效：开启后，手柄底部的 A / × 确认，右侧的 B / ○ 取消，适用于菜单、对话框和场景（与人交谈、互动、拾取等都用 A）；战斗、连锁攻击和按住 ZL 的快捷菜单仍按位置。Switch 手柄保持原来的 A/B，键盘鼠标不受影响。Xbox/PlayStation 按键图标也会跟着变化。使用“Xbox (按字母)”布局时本来就以 A 确认。点「应用并保存」后生效。",
                        "For non-Nintendo controllers: with this on, the bottom button (Xbox A / PlayStation Cross) confirms and the right one (Xbox B / Circle) cancels in menus, dialogs and the field (talking, interacting and picking up use A); combat, Chain Attacks and the ZL shortcuts stay by position. A Switch controller keeps its own A/B, and keyboard/mouse input is unchanged. The Xbox/PlayStation button icons follow. Xbox layout (by label) already confirms with A. Applies when applied and saved.",
                        &mi, kConfirmZh, kConfirmEn, 2, false, false)) {
            pad.confirm_a = mi == 1;
            mark(p);
        }
    }
    if (card_slider_f("ls_dz", "左摇杆死区", "Left stick dead zone",
                      "过滤左摇杆（移动）中心轻微漂移，数值越大需要推得越远才开始响应。",
                      "Filters minor left-stick drift near centre.", &pad.stick_deadzone, 0.0, 0.50, 0.02, "%.2f", false, true)) {
        mark(p);
    }
    if (card_slider_f("ls_max", "左摇杆满推量程", "Left stick outer range",
                      "达到满速奔跑所需的推杆幅度（0.50 ~ 1.00，实时生效）。如果摇杆推到底只报 0.90 导致人物只能慢走，调低此项即可。",
                      "Stick travel that counts as full deflection (0.50 - 1.00, live). Lower this if full tilt only reaches ~0.9 and makes the character walk.",
                      &pad.stick_max, 0.50, 1.00, 0.02, "%.2f", false, true)) {
        mark(p);
    }
    if (card_slider_f("rs_dz", "右摇杆死区", "Right stick dead zone",
                      "过滤右摇杆（旋转视角）中心轻微漂移。",
                      "Filters minor right-stick drift near centre.", &pad.right_deadzone, 0.0, 0.50, 0.02, "%.2f", false, true)) {
        mark(p);
    }
    {   // Stick calibration (issue #76): a stick that rests off zero cannot be fixed by a dead zone - the dead zone
        // removes the small signal, but the axis still leans, so one direction walks slowly (left) or the camera
        // creeps (right). The measured rest position is subtracted from the raw axis before the dead zone.
        const nxrt::play::LivePadConfig lp = nxrt::play::live_pad_config();
        auto stick_calibration = [&](const char* id, const char* zh, const char* en, float rawX, float rawY, int* cx, int* cy) {
            if (g_col.on) {             // the panel shows the sticks themselves above these
                const bool left = cx == &p.edit.pad.ls_center_x;
                const std::string sid = id;
                if (card_button((sid + "_set").c_str(), left ? "左摇杆：以此为中位" : "右摇杆：以此为中位", left ? "Left stick: set the centre" : "Right stick: set the centre",
                                "松开摇杆，让它静止，然后按下。", "Let go of the stick, let it rest, then press this.")) {
                    *cx = static_cast<int>(std::lround(static_cast<double>(rawX) * 32767.0));
                    *cy = static_cast<int>(std::lround(static_cast<double>(rawY) * 32767.0));
                    mark(p);
                }
                for (int k = 0; k < 2; ++k) {
                    int* c = k ? cy : cx;
                    double v = static_cast<double>(*c);
                    const char* lzh = left ? (k ? "左摇杆中位 Y" : "左摇杆中位 X") : (k ? "右摇杆中位 Y" : "右摇杆中位 X");
                    const char* len = left ? (k ? "Left stick centre, Y" : "Left stick centre, X") : (k ? "Right stick centre, Y" : "Right stick centre, X");
                    if (card_slider_f((sid + (k ? "_y" : "_x")).c_str(), lzh, len, "静止时摇杆报出的值（原始单位）。手柄用久了会偏向一侧，把静止位置设成中位即可抵消。",
                                      "What the stick reports at rest, in raw units. A worn stick leans to one side: that direction then walks slowly, or the camera creeps.",
                                      &v, -8000.0, 8000.0, 25.0, "%.0f", false, true)) {
                        *c = static_cast<int>(std::lround(v));
                        mark(p);
                    }
                }
                return;
            }
            ImGui::PushID(id);
            ImGui::TextColored(kDimText, "%s  x %+.2f  y %+.2f", tr(zh, en), rawX, rawY);
            ImGui::SameLine();
            if (ImGui::SmallButton(tr("以此为中位", "Set centre here"))) {
                *cx = static_cast<int>(std::lround(static_cast<double>(rawX) * 32767.0));
                *cy = static_cast<int>(std::lround(static_cast<double>(rawY) * 32767.0));
                mark(p);
            }
            ImGui::SameLine();
            if (ImGui::SmallButton(tr("清除校准", "Clear"))) {
                *cx = *cy = 0;
                mark(p);
            }
            double dx = static_cast<double>(*cx), dy = static_cast<double>(*cy);
            const std::string sid_x = std::string(id) + "_x", sid_y = std::string(id) + "_y";
            if (card_slider_f(sid_x.c_str(), "中位 X", "Centre X",
                              "静止时摇杆报出的 X 值（原始单位）。手柄用久了会偏向一侧，把静止位置设成中位即可抵消。",
                              "The X the stick reports at rest, in raw units. A worn stick leans one way and that direction then walks slowly.",
                              &dx, -8000.0, 8000.0, 25.0, "%.0f", false, true)) {
                *cx = static_cast<int>(std::lround(dx));
                mark(p);
            }
            if (card_slider_f(sid_y.c_str(), "中位 Y", "Centre Y",
                              "同上，Y 轴。先按住不动，看上面的原始值稳定后点「以此为中位」。",
                              "Same for Y. Hold the stick still, watch the raw value settle, then press Set centre here.",
                              &dy, -8000.0, 8000.0, 25.0, "%.0f", false, true)) {
                *cy = static_cast<int>(std::lround(dy));
                mark(p);
            }
            ImGui::PopID();
        };
        stick_calibration("ls_cal", "左摇杆原始值:", "Left stick, raw:", lp.raw_ls_x, lp.raw_ls_y,
                          &p.edit.pad.ls_center_x, &p.edit.pad.ls_center_y);
        stick_calibration("rs_cal", "右摇杆原始值:", "Right stick, raw:", lp.raw_rs_x, lp.raw_rs_y,
                          &p.edit.pad.rs_center_x, &p.edit.pad.rs_center_y);
    }
    if (card_slider_f("look_s", "右摇杆视角灵敏度", "Right-stick look sensitivity",
                      "控制手柄右摇杆旋转镜头的速度倍率（0.25x ~ 3.00x，实时生效）。",
                      "Multiplier for right-stick camera rotation speed (0.25x - 3.00x).", &pad.look_sens, 0.25, 3.00, 0.05, "%.2fx", false, true)) {
        mark(p);
    }
    card_group("鼠标 (应用后实时生效)", "Mouse (Live)");
    if (card_toggle("mouse_cap", "鼠标锁定视角", "Mouse camera capture",
                    "开启：游戏聚焦时锁定指针并旋转视角。关闭：释放鼠标指针，适合纯手柄或窗口多任务（实时生效）。",
                    "On: capture pointer for mouse camera while focused. Off: leave the cursor free (applies live).",
                    &p.edit.mouse.camera_capture, false, true)) {
        mark(p);
    }
    if (card_slider_f("mouse_scale", "鼠标灵敏度", "Mouse sensitivity",
                      "鼠标移动多少计数让右摇杆满偏：数值越小转得越快（1 ~ 60）。",
                      "Mouse counts for a fully deflected right stick: smaller turns faster (1 - 60).",
                      &p.edit.mouse.stick_scale, 1.0, 60.0, 1.0, "%.0f", false, true)) {
        mark(p);
    }
    if (card_toggle("pad_invy", "反转手柄垂直视角", "Invert right-stick Y",
                    "开启后右摇杆向上推会向下看（实时生效）。",
                    "Pushing right stick up looks down (applies live).", &pad.invert_y, false, true)) {
        mark(p);
    }
    if (card_toggle("rumble", "震动", "Rumble",
                    "开启或关闭游戏内对手柄发送的震动反馈（实时生效）。",
                    "Enables or disables gamepad vibration (applies live).", &pad.rumble, false, true)) {
        mark(p);
    }
    if (card_slider_f("rumble_s", "震动强度", "Rumble strength",
                      "调整手柄震动的强弱（0.00x 静音 ~ 1.00x 标准强度，实时生效）。",
                      "Scales gamepad vibration intensity (0.00x - 1.00x).", &pad.rumble_scale, 0.0, 1.0, 0.10, "%.2fx", false, true)) {
        mark(p);
    }
    if (card_toggle("hd_rumble", "HD 震动 (RenHDrum)", "HD Rumble (RenHDrum)",
                    "把游戏的 HD 震动原样送到支持的手柄（DualSense、Switch Pro、Xbox 等）；关闭后使用普通的双马达震动（实时生效）。",
                    "Plays the game's HD Rumble on controllers that support it (DualSense, Switch Pro, Xbox and others). Off: the "
                    "plain two-motor rumble (applies live).", &pad.hd_rumble, false, true)) {
        mark(p);
    }
    if (g_col.on) {                     // the keys and the live view are pages of their own in the panel
        noted("hd_rumble", hdrumble::status());
        return;
    }
    ImGui::TextDisabled("%s", hdrumble::status());

    ImGui::Spacing();
    ImGui::PushItemFlag(ImGuiItemFlags_NoNav, true);
    if (ImGui::CollapsingHeader(tr("实时手柄 / 键盘输入状态测试", "Live Switch Pad Monitor"), ImGuiTreeNodeFlags_DefaultOpen)) {
        for (int i = 0; i < kSwitchButtonCount; ++i) {
            const bool on = (live.out.buttons & hid::btn(kSwitchButtons[i].bit)) != 0;
            ImGui::PushID(i);
            ImGui::PushStyleColor(ImGuiCol_Button, on ? kPressed : kReleased);
            ImGui::Button(kSwitchButtons[i].name, ImVec2(px(58.0f), 0.0f));
            ImGui::PopStyleColor();
            ImGui::PopID();
            if (i % 8 != 7) ImGui::SameLine();
        }
        ImGui::Text("LS (%.2f, %.2f)   RS (%.2f, %.2f)", live.out.lx, live.out.ly, live.out.rx, live.out.ry);
    }
    ImGui::PopItemFlag();

    // Generated from the bindings that are actually loaded, and editable in place: a key chip starts a capture for
    // that row, "x" removes it, "+" adds another key to the action. Conflicts unbind the other action (see
    // poll_capture), so one input never drives two things.
    card_group("按键绑定（点按键重新绑定 · × 移除 · + 增加）", "Key bindings (click a key to rebind · × remove · + add)");
    // Resetting the keys is its own action: the footer's Defaults button reloads every setting, which is a heavy way
    // to undo one bad rebind.
    if (ImGui::SmallButton(tr("恢复默认按键", "Reset keys"))) {
        p.edit.bindings = host.factory().bindings;
        mark(p);
        set_notice(p, tr("按键已恢复默认，点「应用并保存」生效", "Keys back to the factory set; Apply & Save to keep it"), false);
    }
    {
        int shown = 0;
        int erase_at = -1;
        for (Act a : bindable_acts()) {
            if (a == kFirstPage) {
                ImGui::Spacing();
                ImGui::TextUnformatted(tr("快捷键：直接打开页面", "Shortcuts: straight to a page"));
                ImGui::PushStyleColor(ImGuiCol_Text, kDimText);
                ImGui::TextWrapped("%s", shortcuts_note());
                ImGui::PopStyleColor();
            }
            const std::vector<int> rows = bindings_of(p, a);
            ++shown;
            ImGui::TextUnformatted(act_label(a));
            ImGui::SameLine(230.0f);
            if (rows.empty()) {
                ImGui::TextColored(kDimText, "%s", tr("（未绑定）", "(unbound)"));
                ImGui::SameLine();
            }
            for (int idx : rows) {
                ImGui::PushID(idx);
                const std::string nm = pretty_input(p.edit.bindings[static_cast<std::size_t>(idx)].in);
                if (ImGui::SmallButton(nm.c_str())) rebind_key(host, p, idx);
                ImGui::SameLine();
                if (ImGui::SmallButton("×")) erase_at = idx;
                ImGui::PopID();
                ImGui::SameLine();
            }
            ImGui::PushID(1000 + static_cast<int>(a));
            if (ImGui::SmallButton("+")) add_key(host, p, a);
            ImGui::PopID();
        }
        if (shown == 0) ImGui::TextColored(kDimText, "%s", tr("（没有任何绑定）", "(no bindings)"));
        if (erase_at >= 0) remove_key(p, erase_at);
    }
    ImGui::TextColored(kDimText, "%s", tr("鼠标灵敏度在「鼠标」分组里调；按 F1（或手柄同时按 - 与 +）呼出本菜单。",
                                         "Mouse sensitivity is in the Mouse group above; gamepad MINUS + PLUS opens this menu."));

    pane_end(live);
}

// [xc3] chain_attack_button: the values are Switch buttons, the names what the controller in use has printed on them (xc3_chain_speed.h
// knows the same values).
void speed_button_card(Page& p) {
    struct Choice { const char* value; Btn btn; const char *zh, *en; };
    static constexpr Choice kChoices[] = {
        {"x", Btn::X}, {"a", Btn::A}, {"b", Btn::B}, {"y", Btn::Y}, {"l", Btn::L}, {"r", Btn::R}, {"zl", Btn::ZL}, {"zr", Btn::ZR},
        {"up", Btn::None, "十字键上", "D-pad up"}, {"down", Btn::None, "十字键下", "D-pad down"},
        {"lstick", Btn::None, "按下左摇杆", "Left stick click"}, {"rstick", Btn::None, "按下右摇杆", "Right stick click"},
    };
    constexpr int kCount = static_cast<int>(std::size(kChoices));
    const int kind = live_pad_config().last_pad_kind;
    const char *values[kCount], *zh[kCount], *en[kCount];
    for (int i = 0; i < kCount; ++i) {
        const Choice& c = kChoices[i];
        const char* word = c.btn == Btn::None ? "" : external_button_word(p.edit.prompts.style, p.edit.pad.label_abxy, kind, c.btn);
        values[i] = c.value;
        zh[i] = c.btn == Btn::None ? c.zh : word;
        en[i] = c.btn == Btn::None ? c.en : word;
    }
    card_ini_choice(p, "chain_attack_button", "动画加速按键", "Speed-up button",
                    "“连锁攻击与英雄宝库动画”设为 2 倍或 4 倍速时要按住的按键。名称与当前手柄上的标识一致。该按键在游戏中的原有功能不变。也可以在「控制」>「按键绑定」的“Speed up Arts (hold)”中另外绑定键盘按键、鼠标按键或手柄的额外按键。实时生效。",
                    "The button to hold when Chain Attack and Vault animations is on 2x or 4x, named as on your controller. It still does what it does in the game. "
                    "A key, a mouse button or a spare controller button can be added in Controls, Key bindings, Speed up Arts (hold). Applies live.",
                    "xc3", "chain_attack_button", "x", values, zh, en, kCount, false);
}

// ---- Tab 4: Gameplay & Extras (runtime save safety + title-registered live toggles) ------------------------------------------------
void tab_gameplay(const LiveStatus& live, Page& p, float bottom_h) {
    pane_begin("tab_gameplay", bottom_h);

    auto draw_game_toggles = [&](bool experimental, const char* zh_group, const char* en_group) {
        const GameDefaults* gd = game_defaults();
        if (!gd || !gd->toggles || gd->toggle_count == 0) return;
        bool any = false;
        for (unsigned i = 0; i < gd->toggle_count; ++i) {
            const GameToggle& t = gd->toggles[i];
            if (t.id && t.section && t.key && t.experimental == experimental) {
                any = true;
                break;
            }
        }
        if (!any) return;
        card_group(zh_group, en_group);
        for (unsigned i = 0; i < gd->toggle_count; ++i) {
            const GameToggle& t = gd->toggles[i];
            if (!t.id || !t.section || !t.key || t.experimental != experimental) continue;
            bool val = ini_flag(t.section, t.key, t.default_val);
            const char* lzh = t.label_zh ? t.label_zh : t.key;
            const char* len = t.label_en ? t.label_en : lzh;
            const char* dzh = t.desc_zh ? t.desc_zh : "";
            const char* den = t.desc_en ? t.desc_en : dzh;
            if (card_toggle(t.id, lzh, len, dzh, den, &val, false, true)) {
                std::string err;
                if (!config_write(t.section, t.key, val ? "true" : "false", &err)) {
                    set_notice(p, std::string(tr("无法写入 ", "Could not save ")) + t.key + ": " + err, true);
                } else {
                    const char* nzh = val ? t.on_notice_zh : t.off_notice_zh;
                    const char* nen = val ? t.on_notice_en : t.off_notice_en;
                    if (nzh || nen) {
                        set_notice(p, tr(nzh ? nzh : nen, nen ? nen : nzh), false);
                    } else {
                        set_notice(p, std::string(tr(lzh, len)) + (val ? tr(" 已开启", " on") : tr(" 已关闭", " off")), false);
                    }
                }
            }
        }
    };

    draw_game_toggles(false, "游戏体验增强 (实时生效)", "Game Enhancements (Live)");
    draw_game_toggles(true, "实验性玩法功能 (实时生效)", "Experimental Gameplay (Live)");

    card_group("游戏", "Game");
    {
        static constexpr const char* kHero[] = {"false", "true"};
        static constexpr const char* kHeroZh[] = {"关", "开"};
        static constexpr const char* kHeroEn[] = {"Off", "On"};
        static constexpr const char* kTactics[] = {"off", "session", "always"};
        static constexpr const char* kTacticsZh[] = {"关", "本次游戏", "跨游戏会话"};
        static constexpr const char* kTacticsEn[] = {"Off", "This session", "Across sessions"};
        card_ini_choice(p, "remember_tactics", "记住战斗战术", "Remember battle tactics",
                        "在下一场战斗中沿用所选的战术。选择“本次游戏”会在退出游戏时清除记忆。“跨游戏会话”会将战术写入 nxrt.ini，所有存档共用，本篇和追加剧情分别记录。关闭时按游戏原有规则重置。",
                        "Keep the tactics you choose between battles. This session forgets them when the game closes. Across sessions stores them in nxrt.ini for all saves, separately for each story. Off leaves the game's resets in place.",
                        "xc3", "remember_tactics", "off", kTactics, kTacticsZh, kTacticsEn, 3, false);
        card_ini_choice(p, "hero_leader", "操控英雄", "Play as heroes",
                        "开启后，可以在原野和战斗中操控同行的英雄：按住 ZL，再按 L 或 R 切换到该英雄。游戏本身只能操控六名主角。在 Future Redeemed 中也有效。把存档带到主机或旧版本之前，请先切换回六名主角之一。切换角色立即生效。开启后请重启游戏，以添加爬梯、攀爬藤蔓、滑索和开启空投补给的动作。可在“英雄战斗面板”中选择战斗时左侧显示的内容。",
                        "On lets you take control of the hero travelling with you, in the field and in battle: hold ZL and press L or R until it is their turn. The game itself only offers the main six. Works in Future Redeemed too. Before you take a save to a console or an older version, switch back to one of the six. You can switch leaders immediately. Restart the game after enabling this to add animations for ladders, climbable vines, ropes and supply drops. The Hero battle panel setting controls the left side in combat.",
                        "xc3", "hero_leader", "false", kHero, kHeroZh, kHeroEn, 2, false);
        static constexpr const char* kPanel[] = {"tactics", "interlink"};
        static constexpr const char* kPanelZh[] = {"战术", "灵衔连结组合"};
        static constexpr const char* kPanelEn[] = {"Tactics", "Interlink pairs"};
        card_ini_choice(p, "hero_palette", "英雄战斗面板", "Hero battle panel",
                        "操控英雄时选择左侧面板。战术模式无需按住 ZL。灵衔连结模式显示三组等级，按上、下、左分别发动上、中、下组的可用连结并接管操控，也可接管已连结的组合。连结或战斗结束后自动切回英雄，手动切换则取消返回。按住 ZL 可使用战术。追加剧情中只显示战术。",
                        "With Play as heroes enabled, choose the left battle panel. Tactics works without holding ZL. Interlink pairs shows three levels. Press Up, Down or Left to start or take control of the top, middle or bottom pair when available. Control returns to the hero when the link or the battle ends. A manual leader change cancels the return. Hold ZL for Tactics. Future Redeemed uses Tactics.",
                        "xc3", "hero_palette", "tactics", kPanel, kPanelZh, kPanelEn, 2, false);
        card_ini_choice(p, "vault_steady_walk", "英雄宝库中保持移动速度", "Steady walking in Heroes' Vault",
                        "在英雄宝库中，按住方向移动时发动自动攻击，角色会短暂停下再重新加速，游戏本身就是如此。开启后保持速度。实时生效。",
                        "In Heroes' Vault your character stops for a moment and builds up speed again whenever an auto-attack starts while you move: that is how the game is made. On keeps the speed. Applies live.",
                        "xc3", "vault_steady_walk", "false", kHero, kHeroZh, kHeroEn, 2, false);
        static constexpr const char* kChain[] = {"off", "2x", "4x", "skip"};
        static constexpr const char* kChainZh[] = {"正常", "按住时 2 倍速", "按住时 4 倍速", "始终以最快速度"};
        static constexpr const char* kChainEn[] = {"Normal", "2x (hold)", "4x (hold)", "Always as fast as possible"};
        card_ini_choice(p, "chain_attack_speed", "连锁攻击与英雄宝库动画", "Chain Attack and Vault animations",
                        "按住“加速按键”（下一项设置）时，连锁攻击的战技和终结技以及英雄宝库中的战技会以 2 倍或 4 倍速播放。选择最快速度时会自动加速，最高为 8 倍速。不会跳过任何内容。菜单和普通攻击保持正常速度。超过 2 倍速需要电脑能达到 60 FPS 以上。实时生效。",
                        "At 2x or 4x, hold the speed-up button (the next setting) to speed up Chain Attack Arts, finishers and Heroes' Vault Arts. The fastest option works automatically, up to 8x. Nothing is cut. Menus and regular attacks stay at normal speed. Speeds above 2x require more than 60 FPS. Applies live.",
                        "xc3", "chain_attack_speed", "off", kChain, kChainZh, kChainEn, 4, false);
        speed_button_card(p);
        static constexpr const char* kSequence[] = {"off", "chapter", "all"};
        static constexpr const char* kSequenceZh[] = {"关", "播放到本章结束", "播放全部"};
        static constexpr const char* kSequenceEn[] = {"Off", "To the chapter's end", "All of them"};
        card_ini_choice(p, "theater_sequence", "事件剧场连续播放", "Event Theater in sequence",
                        "事件剧场里的一个场景结束后，接着播放下一个已解锁的场景：直到本章结束，或直到列表结束。长按 X 跳过当前场景并进入下一个。要返回列表，请先按住 X，再同时按住 B，直到画面变黑。实时生效。",
                        "After a scene in the Event Theater, the next one you have unlocked plays by itself: to the end of the chapter, or to the end of the list. Start from any scene. Hold X to skip to the next one. To go back to the list, hold X and then B as well until the picture is black. Applies live.",
                        "xc3", "theater_sequence", "off", kSequence, kSequenceZh, kSequenceEn, 3, false);
        static constexpr const char* kBanner[] = {"aionios", "switch2", "none"};
        static constexpr const char* kBannerZh[] = {"Aionios Native Edition", "Nintendo Switch 2 Edition", "无横幅"};
        static constexpr const char* kBannerEn[] = {"Aionios Native Edition", "Nintendo Switch 2 Edition", "No ribbon"};
        card_ini_choice(p, "title_banner", "标题徽标", "Title logo",
                        "标题画面徽标下方的红色横幅：Aionios Native Edition、游戏原有的 Nintendo Switch 2 Edition，或不显示横幅、并使用初代 Switch 的较大徽标。实时生效。",
                        "The red ribbon under the logo on the title screen: Aionios Native Edition, the game's own Nintendo Switch 2 Edition, or no ribbon and the larger logo of the first Switch. Applies live.",
                        "xc3", "title_banner", "aionios", kBanner, kBannerZh, kBannerEn, 3, false);
    }
    {   // [amiibo] file in nxrt.ini: a dump of a figure in the place of the figure. The folder is looked through once a second.
        namespace amiibo = nxrt::services::amiibo;
        static std::vector<std::string> names;
        static double next = 0.0;
        if (ImGui::GetTime() >= next) {
            names = amiibo::files();
            next = ImGui::GetTime() + 1.0;
        }
        if (!g_col.on) amiibo::choosing();     // the panel says it for its own page
        std::vector<const char*> values{""}, zh{"无"}, en{"None"};
        for (const std::string& n : names)
            for (auto* v : {&values, &zh, &en}) v->push_back(n.c_str());
        if (card_ini_choice(p, "amiibo_file", "amiibo 文件", "amiibo file",
                            "用您自己手办的转储文件（.bin）代替手办。请把文件放进数据文件夹（save 文件夹所在的位置）中的 amiibo 文件夹，在这里选择一个，然后在游戏中打开主菜单 > 系统 > amiibo。关闭此菜单后读取文件，每次读取一次：要再次读取，请选择另一个文件或重新打开该页面。选择“无”时使用真正的手办和 Pro 手柄。实时生效。",
                            "Uses a dump (.bin) of a figure you own in place of the figure. Put the file into the amiibo folder in the data folder, where the save folder is, choose it here, then open the main menu, System, amiibo in the game. The file is read once this menu is closed, and once only: for the next scan choose another one or open that page again. None reads a real figure through a Pro Controller. Applies live.",
                            "amiibo", "file", "", values.data(), zh.data(), en.data(), static_cast<int>(values.size()), false)) {
            const std::string name = amiibo::chosen_file();
            amiibo::Tag tag;
            if (const char* why = name.empty() ? nullptr : amiibo::read_file(name, tag)) set_notice(p, name + " " + why, true);
        }
    }
    {   // [system] language in nxrt.ini, the launcher's Language (Console mode is on the Graphics page)
        static constexpr const char* kLang[] = {"auto", "BritishEnglish", "Japanese", "French", "German", "Italian", "Spanish", "Korean",
                                                "SimplifiedChinese", "TraditionalChinese"};
        // Plain names: the menu's fonts have no Hangul, and not every accented letter
        static constexpr const char* kLangZh[] = {"跟随 Windows", "英语", "日语", "法语", "德语", "意大利语", "西班牙语", "韩语",
                                                  "简体中文", "繁体中文"};
        static constexpr const char* kLangEn[] = {"Like Windows", "English", "Japanese", "French", "German", "Italian", "Spanish", "Korean",
                                                  "Chinese (Simplified)", "Chinese (Traditional)"};
        card_ini_choice(p, "game_lang", "游戏语言", "Language",
                        "游戏本身的文字与语音所用的语言（不是这个菜单的语言，后者在「界面」页）。重启后生效。",
                        "The language of the game itself: its text and voices. (This menu's own language is on the Overlay page.) Takes effect after a restart.",
                        "system", "language", "auto", kLang, kLangZh, kLangEn, 10);
    }

    card_group("存档与系统 (实时生效)", "Save & System (Live)");
    {
        bool backups = ini_flag("fs", "save_backups", true);
        if (card_toggle("save_bak", "自动备份存档", "Save backups",
                        "每次存档前，把整个存档文件夹复制到旁边的 save_backups 里一个以日期时间命名的文件夹：保留最近 10 份，以及最近 7 个游玩日每天一份。"
                        "要回到某份存档，把其中一个文件夹里的全部内容复制到 save 文件夹并覆盖。写入 [fs] save_backups，实时生效。",
                        "Before each save, the save folder as it was is copied to a folder named by date and time, in save_backups next "
                        "to it: the last 10, plus one for each of the last 7 days you played. To go back, copy everything inside one "
                        "of those folders into the save folder and replace. Writes [fs] save_backups; applies live.",
                        &backups, false, true)) {
            std::string err;
            if (!config_write("fs", "save_backups", backups ? "true" : "false", &err)) {
                set_notice(p, tr("无法写入 save_backups：", "Could not save save_backups: ") + err, true);
            } else {
                set_notice(p, backups ? tr("自动备份存档已开启", "Save backups on") : tr("自动备份存档已关闭", "Save backups off"), false);
            }
        }
    }

    pane_end(live);
}

// ---- Tab 5: Overlay, Hotkeys & Language ---------------------------------------------------------------------------------------------
void tab_overlay(UiHost& host, const LiveStatus& live, Page& p, float bottom_h) {
    const FpsSettings fps = g_col.on && g_col.defaults ? p.edit.fps : host.settings().fps;

    pane_begin("tab_overlay", bottom_h);

    card_group("帧率与性能监控 (实时生效)", "Performance Overlay (Live)");
    bool show = fps.show;
    if (card_toggle("fps_show", "帧率显示", "FPS counter",
                    "在屏幕角落实时显示当前帧率，也可随时按 F10 开关。",
                    "Shows a live frame rate counter in the corner (hotkey F10).", &show, false, true)) {
        FpsSettings f = fps;
        f.show = show;
        set_fps_live(host, f);
    }

    int corner = static_cast<int>(fps.corner);
    if (card_choice("fps_corner", "监控显示位置", "Overlay corner",
                    "选择帧率监控卡片停靠在屏幕的哪一个角落。",
                    "Selects which corner displays the FPS counter.",
                    &corner, kCornerZh, kCornerEn, kCornerCount, false, true)) {
        FpsSettings f = fps;
        f.corner = static_cast<Corner>(corner);
        set_fps_live(host, f);
    }

    int detail = std::clamp(fps.detail, 0, kFpsDetailCount - 1);
    if (card_choice("fps_detail", "监控信息详细度", "Counter detail",
                    "可选仅显示 FPS、简洁统计，或开启「详细性能监控面板」实时查看 GPU/显存/CPU/内存、帧时间曲线、渲染管线耗时与当前分辨率/超分状态。",
                    "Choose compact FPS-only counter or the full Detailed Performance HUD (GPU/VRAM/CPU/RAM, frame-time graph, pipeline timings, resolution & scaling).",
                    &detail, kFpsDetailZh, kFpsDetailEn, kFpsDetailCount, false, true)) {
        FpsSettings f = fps;
        f.detail = detail;
        set_fps_live(host, f);
    }

    bool in_shots = fps.in_screenshots;
    if (card_toggle("fps_shots", "截图时包含帧率监控", "Include counter in screenshots",
                    "关闭（推荐）：按 F12 截图时会保存纯净无遮挡的游戏画面。",
                    "Off (recommended) keeps F12 screenshots clean without the FPS counter.", &in_shots, false, true)) {
        FpsSettings f = fps;
        f.in_screenshots = in_shots;
        set_fps_live(host, f);
    }

    {
        const std::string key = input_name(fps.key);
        const char* right = p.fps_capture ? tr("请按键盘按键...", "Press a key...") : (key.empty() ? "F10" : key.c_str());
        if (card_button("fps_key", "更改帧率监控快捷键", "Change FPS hotkey",
                        "点击后按任意键盘按键即可替换默认的 F10 帧率开关快捷键，按 Esc 取消。",
                        "Click and press any keyboard key to rebind the FPS overlay toggle.", right)) {
            stop_rebind(host, p);
            p.fps_capture = true;
            host.begin_capture();
        }
    }

    card_group("菜单外观与语言", "Menu & Language");
    {
        static const char* const kLangs[] = {"简体中文", "English"};
        int lang = g_zh ? 0 : 1;
        if ((g_zh || can_draw_chinese()) &&
            card_choice("menu_lang", "菜单界面语言", "Menu language",
                        "在简体中文与英文之间实时切换当前 F1 设置菜单的显示语言，并自动保存到 controls.ini。",
                        "Switches the F1 settings menu between Simplified Chinese and English (saved automatically).",
                        &lang, kLangs, kLangs, 2, false, true)) {
            g_zh = (lang == 0);
            FpsSettings f = fps;
            f.menu_lang = g_zh ? "zh" : "en";
            set_fps_live(host, f);
        }
        static constexpr const char* kMenus[] = {"panel", "window"};
        static constexpr const char* kMenusZh[] = {"侧边面板（新）", "窗口（旧）"};
        static constexpr const char* kMenusEn[] = {"Side panel (new)", "Window (old)"};
        card_ini_choice(p, "f1_menu", "设置菜单样式 (F1)", "Settings menu (F1)",
                        "按 F1 打开的菜单：屏幕左侧的面板，或之前的窗口。两者的设置相同。立即生效。",
                        "The menu that F1 opens: the panel at the left side of the screen, or the window it had before. Both have the same settings. Applies at once.",
                        "xc3", "f1_menu", "panel", kMenus, kMenusZh, kMenusEn, 2, false);
        const auto percent = [](float v) { return static_cast<int>(std::lround(v * 100.0f)); };
        card_ini_percent(p, "f1_menu_size", "侧边面板大小", "Side panel size",
                         "屏幕左侧的设置面板的大小，越小一次能看到的设置越多。不影响此窗口。",
                         "The size of the settings panel at the left side of the screen: smaller shows more settings at once. This window keeps its size.",
                         "xc3", "f1_menu_size", 1.0, percent(panel::kSizeMin), percent(panel::kSizeMax), 5);
        card_ini_percent(p, "f1_menu_background", "侧边面板背景", "Side panel background",
                         "屏幕左侧的设置面板的背景不透明度。数值越低，调整设置时越能看清后面的游戏画面。不影响此窗口。",
                         "How solid the background of the settings panel at the left side of the screen is. Lower lets you see the game behind it. This window stays as it is.",
                         "xc3", "f1_menu_background", 0.95, percent(panel::kGroundMin), 100, 5);
    }

    if (g_col.on) return;
    card_group("常用快捷键速查", "Hotkeys Reference");
    card_button("hk_f1", "打开 / 关闭系统设置菜单", "Toggle settings menu",
                "随时唤出或隐藏本设置菜单；菜单打开期间自动屏蔽游戏内按键输入，防止误操作。手柄按 - + + 也可呼出。",
                "Opens or closes this menu while blocking game input. Gamepad: Minus + Plus.", "F1 / Esc");
    card_button("hk_f10", "开关帧率性能监控", "Toggle FPS counter",
                "随时在右上角显示或隐藏实时帧率与帧时间监控。",
                "Toggles the live corner FPS overlay.", "F10");
    card_button("hk_f11", "切换全屏 / 窗口模式", "Toggle fullscreen",
                "在无边框全屏与窗口模式之间瞬间切换。",
                "Instantly toggles borderless fullscreen and windowed mode.", "F11 / Alt+Enter");
    card_button("hk_f12", "保存无损 PNG 截图", "Save PNG screenshot",
                "将当前原生高清画面保存为无损 PNG 到 xc2/build/boot/shots_manual/ 目录。",
                "Saves a lossless PNG screenshot into shots_manual/.", "F12");

    pane_end(live);
}

void tab_iris(const LiveStatus& live, Page& p, float bottom_h) {
    pane_begin("tab_iris", bottom_h);
    card_group("插件与快捷键", "Plug-in & Shortcut");
    {
        static constexpr const char* irisValues[] = {"false", "true"};
        static constexpr const char* irisZh[] = {"关闭", "开启"};
        static constexpr const char* irisEn[] = {"Off", "On"};
        card_ini_choice(p, "iris", "Iris 战斗统计", "Iris combat analytics",
                        "下次启动时加载 mods/Iris.zip 中的可选插件。只安装可信的插件。F2 打开 Iris，F3 切换显示。",
                        "Install a trusted Iris ZIP through Mods or Easy Setup, or copy it to recompdata/mods/Iris.zip. Restart to load. F2 opens Iris and F3 toggles the meter.",
                        "xc3", "iris", "false", irisValues, irisZh, irisEn, 2);
        auto iris_slider = [&](const char* key, const char* zh, const char* label, const char* desc, const char* help,
                               int def, int lo, int hi, int step) {
            int value = static_cast<int>(std::clamp<int64_t>(g_col.on && g_col.defaults ? def : config_get_int("xc3", key, def), lo, hi));
            if (!card_slider_i(key, zh, label, desc, help, &value, lo, hi, step, "%d", false, true)) return;
            std::string err;
            if (!config_write("xc3", key, std::to_string(value), &err)) set_notice(p, err, true);
        };
        static constexpr const char* iris_pad_values[] = {"0", "1", "2"};
        static constexpr const char* iris_pad_zh[] = {"返回键 + 右摇杆", "返回键 + 左摇杆", "关闭"};
        static constexpr const char* iris_pad_labels[] = {"Back + right stick", "Back + left stick", "Off"};
        card_ini_choice(p, "iris_pad", "Iris 手柄快捷键", "Iris controller shortcut", "选择打开 Iris 的手柄组合键。下次启动时生效。", "Choose the controller buttons that open Iris. Takes effect on the next start.",
                        "xc3", "iris_pad", "0", iris_pad_values, iris_pad_zh, iris_pad_labels, 3, true);
        card_group("统计与历史", "Meter & History");
        static constexpr const char* iris_metric_values[] = {"0", "1", "2", "3"};
        static constexpr const char* iris_metric_zh[] = {"伤害", "治疗", "承受伤害", "DPS"};
        static constexpr const char* iris_metric_labels[] = {"Damage", "Healing", "Taken", "DPS"};
        card_ini_choice(p, "iris_metric", "Iris 统计项目", "Iris meter", "选择战斗统计条显示的数据。", "Choose the value shown on the compact meter.",
                        "xc3", "iris_metric", "0", iris_metric_values, iris_metric_zh, iris_metric_labels, 4, false);
        static constexpr const char* iris_visibility_values[] = {"0", "1", "2", "3"};
        static constexpr const char* iris_visibility_zh[] = {"始终显示", "仅战斗时", "战斗后淡出", "隐藏"};
        static constexpr const char* iris_visibility_labels[] = {"Always", "Combat only", "Fade after combat", "Hidden"};
        card_ini_choice(p, "iris_visibility", "Iris 显示方式", "Iris visibility", "选择何时显示战斗统计条。", "Choose when to show the compact meter.",
                        "xc3", "iris_visibility", "2", iris_visibility_values, iris_visibility_zh, iris_visibility_labels, 4, false);
        static constexpr const char* iris_dps_values[] = {"0", "1"};
        static constexpr const char* iris_dps_zh[] = {"总时间", "有效时间"};
        static constexpr const char* iris_dps_labels[] = {"Elapsed", "Active"};
        card_ini_choice(p, "iris_dps", "Iris 每秒伤害模式", "Iris DPS mode", "有效时间排除暂停和连锁攻击，需要经过验证的时间数据。", "Active DPS excludes pauses and Chain Attacks. It requires verified timing.",
                        "xc3", "iris_dps", "0", iris_dps_values, iris_dps_zh, iris_dps_labels, 2, false);
        static constexpr const char* iris_retention_values[] = {"25", "50", "100", "250", "500", "0"};
        static constexpr const char* iris_retention_zh[] = {"25", "50", "100", "250", "500", "无限制"};
        static constexpr const char* iris_retention_labels[] = {"25", "50", "100", "250", "500", "Unlimited"};
        card_ini_choice(p, "iris_retention", "Iris 历史记录上限", "Iris history limit", "限制普通战斗的保留数量。降低上限会删除旧记录，但保留收藏。", "Keep this many ordinary battles per history. Favourites are exempt. Lowering this limit removes older entries.",
                        "xc3", "iris_retention", "100", iris_retention_values, iris_retention_zh, iris_retention_labels, 6, false);
        card_group("位置与外观", "Position & Appearance");
        iris_slider("iris_scale", "Iris 大小", "Iris size", "统计条大小（百分比）。", "Meter size in percent.", 100, 60, 160, 5);
        iris_slider("iris_opacity", "Iris 不透明度", "Iris opacity", "统计条不透明度（百分比）。", "Meter opacity in percent.", 100, 20, 100, 5);
        iris_slider("iris_x", "Iris 水平位置", "Iris horizontal position", "水平位置占屏幕宽度的百分比。", "Horizontal position in percent of the screen.", 79, 0, 100, 1);
        iris_slider("iris_y", "Iris 垂直位置", "Iris vertical position", "垂直位置占屏幕高度的百分比。", "Vertical position in percent of the screen.", 13, 0, 100, 1);
        iris_slider("iris_hold", "Iris 淡出延迟", "Iris fade delay", "战斗结束后统计条淡出前的等待秒数。", "Seconds before the meter fades after combat.", 8, 0, 60, 1);
        static constexpr const char* iris_colour_values[] = {"0", "1", "2", "3"};
        static constexpr const char* iris_colour_zh[] = {"角色", "自定义", "职业", "职责"};
        static constexpr const char* iris_colour_labels[] = {"Character", "Custom", "Class", "Role"};
        card_ini_choice(p, "iris_colour", "Iris 统计条颜色", "Iris bar colour", "按角色、职业或职责设置颜色，也可使用统一的自定义颜色。", "Colour bars by character, class or role, or use one custom colour.",
                        "xc3", "iris_colour", "0", iris_colour_values, iris_colour_zh, iris_colour_labels, 4, false);
        iris_slider("iris_red", "Iris 自定义红色", "Iris custom red", "设置自定义统计条颜色的红色通道。", "Set the red channel of the custom bar colour.", 104, 0, 255, 1);
        iris_slider("iris_green", "Iris 自定义绿色", "Iris custom green", "设置自定义统计条颜色的绿色通道。", "Set the green channel of the custom bar colour.", 238, 0, 255, 1);
        iris_slider("iris_blue", "Iris 自定义蓝色", "Iris custom blue", "设置自定义统计条颜色的蓝色通道。", "Set the blue channel of the custom bar colour.", 224, 0, 255, 1);
    }
    pane_end(live);
}

// ---- Tab 7: Cheats ----------------------------------------------------------------------------------------------------------------
// Behind a question: the tab opens only after the player agreed once ([xc3] cheats = true, asked again after switching it off).
// The battle reward rates ([xc3] reward_*, xc3/src/xc3_rewards.cpp) apply live. Below them, the cheats of the player's own mods
// (mods/<name>/cheats), read when the menu opens and after each switch: a title "Group = choice" is one choice of a group (one at
// a time), any other title a plain switch. The runtime rewrites mods/.cheats_enabled.tsv and reloads at once.
constexpr int kCheatsTab = 7;
std::vector<nxrt::cheats::CheatEntry> g_cheats;
bool g_ask_cheats = false;   // open the question on the next frame

const char* cheats_question() {
    return tr("金手指会改变游戏的玩法，例如战斗奖励、受到的伤害、战技的冷却和拾取的物品。你的选择和设置会被记住，可以随时在此页关闭。",
              "Cheats change how the game plays: what battles give, how much your party is hurt, how long Arts take, what you pick up. Your choice and "
              "what you set are remembered. You can turn cheats off again in this tab.");
}
void refresh_cheats() { g_cheats = nxrt::cheats::list_available(); }
bool cheats_on() { return config_get_bool("xc3", "cheats", false); }

// One of the port's own cheats. While a mod's cheat does the same in the running game the card only says so: the two would add up, or
// one would hide the other. The player's choice is kept and counts again once the mod's is off.
void own_cheat(Page& p, const char* id, const char* lzh, const char* len, const char* dzh, const char* den, const char* key, const char* def,
               const char* const* values, const char* const* zh_names, const char* const* en_names, int count) {
    nxrt::cheats::TakenBy by;
    if (!nxrt::cheats::taken_by_mod(key, &by)) {
        card_ini_choice(p, id, lzh, len, dzh, den, "xc3", key, def, values, zh_names, en_names, count, false);
        return;
    }
    using Kind = nxrt::cheats::TakenBy::Kind;
    std::string text = g_zh ? "你的模组“" + by.mod + "”已包含此功能（" + by.title + "）。" : "Your mod \"" + by.mod + "\" does this already (" + by.title + "). ";
    text += by.kind == Kind::Patch     ? tr("移除该模组后即可使用此选项。", "Take that mod out to use this one.")
            : by.kind == Kind::BuiltIn ? tr("在下方关闭它并重新启动游戏后即可使用此选项。", "Switch it off below and start the game again to use this one.")
                                       : tr("在下方关闭它后即可使用此选项。", "Switch it off below to use this one.");
    draw_card_raw(id, tr(lzh, len), tr("由模组提供", "In your mod"), text.c_str(), false, false, false, false, true);
}

void tab_cheats(const LiveStatus& live, Page& p, float bottom_h) {
    pane_begin("tab_cheats", bottom_h);
    bool on = true;
    if (card_toggle("cheats_on", "金手指", "Cheats", "关闭后以下选项全部停用，恢复游戏原本的规则。之后再打开此页时会再次询问。",
                    "Off stops everything below and the game's own rules are back. Opening this tab asks again after that.", &on, false, true)) {
        std::string err;
        if (config_write("xc3", "cheats", "false", &err)) {
            set_notice(p, tr("金手指已关闭：恢复游戏原本的规则", "Cheats off: the game's own rules are back"), false);
            p.active_tab = 0;
            g_pane.shown.valid = false;
            g_pane.focus_first = true;
        } else {
            set_notice(p, std::string(tr("无法写入 ", "Could not save ")) + "cheats: " + err, true);
        }
        pane_end(live);
        return;
    }
    static constexpr const char* kRate[] = {"0", "0.25", "0.5", "0.75", "1", "1.25", "1.5", "2", "3", "4", "5", "10"};
    static constexpr const char* kRateNames[] = {"0x", "0.25x", "0.5x", "0.75x", "1x", "1.25x", "1.5x", "2x", "3x", "4x", "5x", "10x"};
    constexpr int kRates = static_cast<int>(sizeof kRate / sizeof kRate[0]);
    static constexpr const char* kMeal[] = {"1", "1.5", "2", "3", "4", "5", "10"};
    static constexpr const char* kMealNames[] = {"1x", "1.5x", "2x", "3x", "4x", "5x", "10x"};
    card_group("战斗奖励", "Battle rewards");
    own_cheat(p, "reward_exp", "经验值倍率", "EXP rate", "打倒敌人获得的经验值。1x 为游戏原本的数值，从下一个敌人开始生效。",
              "EXP from defeated enemies. 1x is the game's own amount. Applies from the next enemy.",
              "reward_exp", "1", kRate, kRateNames, kRateNames, kRates);
    own_cheat(p, "reward_class_exp", "职业经验倍率", "Class EXP rate", "打倒敌人获得的职业经验。1x 为游戏原本的数值，从下一个敌人开始生效。",
              "Class EXP from defeated enemies. 1x is the game's own amount. Applies from the next enemy.",
              "reward_class_exp", "1", kRate, kRateNames, kRateNames, kRates);
    own_cheat(p, "reward_class_unlock", "职业解锁速度", "Class unlock speed", "未解锁职业的图标在战斗中的填充速度，与职业经验倍率无关。从下一个敌人开始生效。",
              "How fast the icon of a locked class fills up in battle. The Class EXP rate does not change this. Applies from the next enemy.",
              "reward_class_unlock", "1", kMeal, kMealNames, kMealNames, static_cast<int>(sizeof kMeal / sizeof kMeal[0]));
    own_cheat(p, "reward_gold", "金币倍率", "Gold rate", "打倒敌人获得的金币。1x 为游戏原本的数值，从下一个敌人开始生效。",
              "Gold from defeated enemies. 1x is the game's own amount. Applies from the next enemy.",
              "reward_gold", "1", kRate, kRateNames, kRateNames, kRates);
    card_group("料理", "Meals");
    own_cheat(p, "meal_duration", "料理效果时间", "Meal duration", "料理效果的持续时间。1x 为游戏原本的时间，从下一次用餐开始生效。",
              "How long the bonus of a meal lasts. 1x is the game's own time. Applies from the next meal.",
              "meal_duration", "1", kMeal, kMealNames, kMealNames, static_cast<int>(sizeof kMeal / sizeof kMeal[0]));
    // xc3/src/xc3_cheats.cpp
    static constexpr const char* kSwitch[] = {"false", "true"};
    static constexpr const char* kSwitchZh[] = {"关", "开"};
    static constexpr const char* kSwitchEn[] = {"Off", "On"};
    static constexpr const char* kTaken[] = {"1", "0.5", "0.25", "0.1", "0"};
    static constexpr const char* kTakenNames[] = {"100%", "50%", "25%", "10%", "0%"};
    card_group("战斗", "Battle");
    own_cheat(p, "damage_taken", "受到的伤害", "Damage taken", "我方全员受到的伤害。0% 表示完全不受伤害。立即生效。",
              "How much of each hit your party takes, heroes and Ouroboros forms too. At 0% nothing hurts them. Applies at once.",
              "damage_taken", "1", kTaken, kTakenNames, kTakenNames, 5);
    own_cheat(p, "arts_ready", "战技无需冷却", "No Arts cooldown", "战技与大师战技始终可用。对全体队员有效，敌人不变。立即生效。",
              "Arts and Master Arts are always ready, for the whole party. Enemies keep their own waits. Applies at once.",
              "arts_ready", "false", kSwitch, kSwitchZh, kSwitchEn, 2);
    static constexpr const char* kRadius[] = {"1", "2", "3", "4", "5"};
    static constexpr const char* kRadiusNames[] = {"1x", "2x", "3x", "4x", "5x"};
    own_cheat(p, "support_radius", "支援战技范围", "Support Art radius", "扩大我方圆形治疗、增益战技和新放置的领域。敌人、攻击和单体战技不变。",
              "Widens circular party healing and buff Arts, including newly placed fields. Leaves attacks, enemies and single targets unchanged.",
              "support_radius", "1", kRadius, kRadiusNames, kRadiusNames, 5);
    own_cheat(p, "arts_fill", "战技恢复速度", "Arts fill rate", "战技与大师战技槽的恢复速度。对全体队员有效，敌人不变。立即生效。",
              "How fast Arts and Master Arts recharge, for the whole party. Enemies keep their own speed. Applies at once.",
              "arts_fill", "1", kMeal, kMealNames, kMealNames, static_cast<int>(sizeof kMeal / sizeof kMeal[0]));
    own_cheat(p, "talent_arts_ready", "天赋战技始终可用", "Talent Arts always ready", "全体队员的天赋战技槽始终充满。立即生效。",
              "The gauge of the Talent Art stays full, for the whole party. Applies at once.",
              "talent_arts_ready", "false", kSwitch, kSwitchZh, kSwitchEn, 2);
    own_cheat(p, "talent_arts_fill", "天赋战技恢复速度", "Talent Arts fill rate", "天赋战技槽的积累速度。对全体队员有效。立即生效。",
              "How fast the gauge of the Talent Art fills, for the whole party. Applies at once.",
              "talent_arts_fill", "1", kMeal, kMealNames, kMealNames, static_cast<int>(sizeof kMeal / sizeof kMeal[0]));
    own_cheat(p, "chain_gauge_full", "连锁攻击槽始终充满", "Chain Attack always ready", "战斗中连锁攻击槽始终充满。需要剧情中已解锁连锁攻击。立即生效。",
              "The Chain Attack gauge stays full in battle, once the story has given you Chain Attacks. Applies at once.",
              "chain_gauge_full", "false", kSwitch, kSwitchZh, kSwitchEn, 2);
    own_cheat(p, "chain_gauge_fill", "连锁攻击槽积累速度", "Chain Attack fill rate", "战斗中连锁攻击槽的积累速度。连锁攻击进行中保持游戏原本的数值。立即生效。",
              "How fast the Chain Attack gauge fills in battle. During a Chain Attack the game's own amounts count. Applies at once.",
              "chain_gauge_fill", "1", kMeal, kMealNames, kMealNames, static_cast<int>(sizeof kMeal / sizeof kMeal[0]));
    static constexpr const char* kMore[] = {"1", "2", "3", "4", "5", "8", "10"};
    static constexpr const char* kMoreNames[] = {"1x", "2x", "3x", "4x", "5x", "8x", "10x"};
    static constexpr const char* kReach[] = {"1", "3", "5", "10", "25", "50", "100"};
    static constexpr const char* kReachNames[] = {"1x", "3x", "5x", "10x", "25x", "50x", "100x"};
    static constexpr const char* kWho[] = {"off", "met", "all"};
    static constexpr const char* kWhoZh[] = {"关闭", "已登场的英雄", "全部英雄"};
    static constexpr const char* kWhoEn[] = {"Off", "Heroes met", "All heroes"};
    card_group("探索", "Exploration");
    own_cheat(p, "any_hero", "自选英雄", "Pick any hero", "在主菜单的英雄页面可选择的英雄。已登场的英雄：剧情中暂时离开的也可选择。全部英雄：尚未登场的也可选择，加入过队伍后存档会记为已登场，请先保留一份存档。仅限本篇。",
              "Who the Heroes page lets you pick. Heroes met: also while the story has them away. All heroes: also those you have not met; once one has joined, "
              "your save counts them as met, so keep an earlier save. Main game only.",
              "any_hero", "off", kWho, kWhoZh, kWhoEn, 3);
    static constexpr const char* kMove[] = {"1", "1.25", "1.5", "2", "2.5", "3"};
    static constexpr const char* kMoveNames[] = {"1x", "1.25x", "1.5x", "2x", "2.5x", "3x"};
    own_cheat(p, "move_speed", "移动速度", "Movement speed", "我方全员在地图上行走和奔跑的速度，与角色自身的速度加成叠加。战斗中保持游戏原本的速度。立即生效。",
              "How fast your party walks and runs, on top of the characters' own speed bonuses. Fights keep the game's own speed. Applies at once.",
              "move_speed", "1", kMove, kMoveNames, kMoveNames, 6);
    own_cheat(p, "no_fall_damage", "无坠落伤害", "No fall damage", "我方全员从任何高度落下都不会受伤，敌人不变。掉出地图时仍会回到之前的地点。立即生效。",
              "Your party lands from any height unhurt. Enemies still get hurt, and falling out of the map still puts you back. Applies at once.",
              "no_fall_damage", "false", kSwitch, kSwitchZh, kSwitchEn, 2);
    own_cheat(p, "item_amount", "拾取数量", "Items picked up", "拾取的每件物品（包括敌人与宝箱掉落的物品和诺彭币）以及以太通道的以太所得数量。重要物品除外。立即生效。",
              "How many of each item you get from one pick-up (collectables, drops, Nopon Coins), and how much Ether from a channel. Not key items. Applies at once.",
              "item_amount", "1", kMore, kMoreNames, kMoreNames, 7);
    own_cheat(p, "pickup_reach", "拾取范围", "Pick-up range", "多近才能拾取物品。1x 为游戏原本的 1.8 米，100x 为 180 米。立即生效。",
              "How close you have to be to pick an item up. 1x is the game's own 1.8 m, 100x is 180 m. Applies at once.",
              "pickup_reach", "1", kReach, kReachNames, kReachNames, 7);
    own_cheat(p, "affinity_points", "好感度倍率", "Affinity Points rate", "从各殖民地获得的好感度点数。立即生效。",
              "Affinity Points you earn with the colonies. Applies at once.",
              "affinity_points", "1", kMore, kMoreNames, kMoreNames, 7);
    card_group("休息地点", "Rest spots");
    own_cheat(p, "early_level_down", "提前降低等级", "Lower levels early", "通关前也可在休息地点降低等级。修改后请重新打开升级菜单。确认后的等级和奖励经验值会保存在存档中。",
              "Lower levels at a rest spot before clearing the story. Reopen the Level Up menu after changing this. Confirmed level and Bonus EXP changes stay in your save.",
              "early_level_down", "false", kSwitch, kSwitchZh, kSwitchEn, 2);
    card_group("英雄宝库", "Heroes' Vault");
    static constexpr const char* kVaultRate[] = {"1", "2", "5", "10"};
    static constexpr const char* kVaultNames[] = {"1x", "2x", "5x", "10x"};
    own_cheat(p, "vault_hero_hp", "英雄生命值倍率", "Vault hero HP", "从下一场任务开始，提高英雄的基础生命值。",
              "Multiplies your heroes' base HP from the start of the next mission.",
              "vault_hero_hp", "1", kVaultRate, kVaultNames, kVaultNames, 4);
    own_cheat(p, "vault_target_hp", "保护目标生命值倍率", "Vault protection target HP", "从下一场保护任务开始，提高保护目标的生命值。",
              "Multiplies the protected target's HP from the start of the next protection mission.",
              "vault_target_hp", "1", kVaultRate, kVaultNames, kVaultNames, 4);
    own_cheat(p, "vault_build_points", "构筑点数倍率", "Vault Build Points", "提高任务结算时获得的构筑点数。首次通关奖励和点数上限不变。获得的点数会保存。",
              "Multiplies Build Points earned at mission results. The first-clear bonus and the points cap stay the same. Earned points stay in your save.",
              "vault_build_points", "1", kVaultRate, kVaultNames, kVaultNames, 4);
    if (!g_cheats.empty()) {
        const char* about = tr("以下金手指来自你自己放入 mods 文件夹的模组，更改立即生效。关闭会停止它，但它已经改变的内容会保留到游戏重启，除非它有恢复原值的选项。",
                               "The cheats below come from mods you put in the mods folder yourself. A change applies at once, "
                               "except where a cheat says it applies at the next start. "
                               "Switching one off stops it, but what it already changed stays until the game restarts, unless it "
                               "has a choice that puts the game's own values back.");
        if (!noted("cheat_0", about)) {
            ImGui::Dummy(ImVec2(0.0f, px(6.0f)));
            ImGui::PushStyleColor(ImGuiCol_Text, kDimText);
            ImGui::TextWrapped("%s", about);
            ImGui::PopStyleColor();
        }
    }
    bool changed = false;
    std::string last_mod;
    std::vector<std::string> done;   // groups already drawn, as "mod\tgroup"
    for (std::size_t i = 0; i < g_cheats.size() && !changed; ++i) {
        const auto& c = g_cheats[i];
        if (c.mod != last_mod) {
            card_group(c.mod.c_str(), c.mod.c_str());
            last_mod = c.mod;
        }
        const std::string id = "cheat_" + std::to_string(i);
        std::string err;
        if (c.group.empty()) {
            bool on = c.enabled;
            // a cheat that rewrites the game's code is built into the game by the setup: the switch is kept for the next start
            if (card_toggle(id.c_str(), c.title.c_str(), c.title.c_str(), c.code ? "会修改游戏代码：下次启动游戏时生效（启动前会重新构建，约一分钟）。" : "",
                            c.code ? "Changes the game's code: applies the next time the game starts (it is built in first, about a minute)." : "",
                            &on, c.code, !c.code)) {
                if (nxrt::cheats::set_enabled(c.mod, c.title, on, &err)) {
                    set_notice(p, c.title + (c.code ? (on ? tr("：下次启动游戏时开启", ": on from the next start of the game")
                                                         : tr("：下次启动游戏时关闭", ": off from the next start of the game"))
                                                    : (on ? tr("：已开启", ": on") : tr("：已关闭", ": off"))), false);
                } else {
                    set_notice(p, std::string(tr("无法保存：", "Could not save: ")) + err, true);
                }
                changed = true;
            }
            continue;
        }
        const std::string key = c.mod + "\t" + c.group;
        if (std::find(done.begin(), done.end(), key) != done.end()) continue;
        done.push_back(key);
        std::vector<std::string> items, titles;
        int idx = -1;
        bool code = false;
        for (const auto& o : g_cheats) {
            if (o.mod != c.mod || o.group != c.group) continue;
            code = code || o.code;
            if (o.enabled && idx < 0) idx = static_cast<int>(items.size());
            items.push_back(o.choice);
            titles.push_back(o.title);
        }
        items.push_back(tr("关闭", "Off"));
        const int off = static_cast<int>(items.size()) - 1;
        if (idx < 0) idx = off;
        const int was = idx;
        if (card_choice_vec(id.c_str(), c.group.c_str(), c.group.c_str(),
                            code ? "一次只能选一个。会修改游戏代码：下次启动游戏时生效（启动前会重新构建，约一分钟）。" : "一次只能选一个，立即生效。",
                            code ? "One choice at a time. Changes the game's code: applies the next time the game starts (it is built in first, about a minute)."
                                 : "One choice at a time. Applies at once.",
                            &idx, items, code) && idx != was) {
            const bool ok = idx == off ? nxrt::cheats::set_enabled(c.mod, titles[static_cast<std::size_t>(was)], false, &err)
                                       : nxrt::cheats::set_enabled(c.mod, titles[static_cast<std::size_t>(idx)], true, &err);
            if (ok) set_notice(p, c.group + ": " + items[static_cast<std::size_t>(idx)] + (code ? tr("（下次启动游戏时生效）", " (from the next start of the game)") : ""), false);
            else set_notice(p, std::string(tr("无法保存：", "Could not save: ")) + err, true);
            changed = true;
        }
    }
    if (changed) refresh_cheats();
    pane_end(live);
}

// ---- Tab bar helper -----------------------------------------------------------------------------------------------------------------
void draw_category_tabs(Page& p) {
    struct TabDef {
        const char* zh;
        const char* en;
    };
    static const TabDef kTabs[] = {
        {"显示", "Display"},
        {"画质", "Graphics"},
        {"音频", "Audio"},
        {"控制", "Controls"},
        {"玩法", "Gameplay"},
        {"界面与快捷键", "Overlay"},
        {"Iris", "Iris"},
        {"金手指", "Cheats"},
        {"报告", "Report"},
    };
    constexpr int kTabCount = static_cast<int>(sizeof kTabs / sizeof kTabs[0]);
    // the Cheats tab asks first, every time until the player agrees (a "Not now" leaves the current tab as it is)
    auto go = [&](int t) {
        if (t == kCheatsTab && !cheats_on()) {
            g_ask_cheats = true;
            return;
        }
        p.active_tab = t;
        g_pane.shown.valid = false;
        g_pane.focus_first = true;
    };
    if (p.active_tab == kCheatsTab && !cheats_on()) p.active_tab = 0;   // switched off from outside (the file)

    const float total_w = ImGui::GetContentRegionAvail().x;
    const float gap = px(8.0f);
    const float btn_w = (total_w - gap * (kTabCount - 1)) / static_cast<float>(kTabCount);
    const float btn_h = px(38.0f);
    ImDrawList* dl = ImGui::GetWindowDrawList();

    for (int i = 0; i < kTabCount; ++i) {
        if (i > 0) ImGui::SameLine(0.0f, gap);
        const bool sel = (p.active_tab == i);
        const ImVec2 pos = ImGui::GetCursorScreenPos();
        ImGui::PushID(i);
        const bool clicked = ImGui::InvisibleButton("##cat_tab", ImVec2(btn_w, btn_h));
        const bool hov = ImGui::IsItemHovered();
        const bool foc = ImGui::IsItemFocused();
        ImGui::PopID();
        if (clicked) go(i);
        const ImU32 bg = sel ? IM_COL32(28, 86, 102, 235)
                             : (hov || foc) ? IM_COL32(24, 64, 82, 195) : IM_COL32(12, 24, 40, 175);
        dl->AddRectFilled(pos, ImVec2(pos.x + btn_w, pos.y + btn_h), bg, px(8.0f));
        if (sel) {
            dl->AddRect(pos, ImVec2(pos.x + btn_w, pos.y + btn_h), kColGold, px(8.0f), 0, 1.5f);
            dl->AddRectFilled(ImVec2(pos.x + px(14.0f), pos.y + btn_h - px(3.0f)),
                              ImVec2(pos.x + btn_w - px(14.0f), pos.y + btn_h), kColGold, px(2.0f));
        } else {
            dl->AddRect(pos, ImVec2(pos.x + btn_w, pos.y + btn_h), IM_COL32(65, 130, 150, 65), px(8.0f), 0, 1.0f);
        }
        const char* lbl = tr(kTabs[i].zh, kTabs[i].en);
        const ImVec2 ts = ImGui::CalcTextSize(lbl);
        dl->AddText(ImVec2(pos.x + (btn_w - ts.x) * 0.5f, pos.y + (btn_h - ts.y) * 0.5f),
                    sel ? kColGold : kColWhite, lbl);
    }

    // L1 / R1 gamepad shoulder buttons switch tabs cleanly
    if (ImGui::IsKeyPressed(ImGuiKey_GamepadL1, false)) go((p.active_tab + kTabCount - 1) % kTabCount);
    if (ImGui::IsKeyPressed(ImGuiKey_GamepadR1, false)) go((p.active_tab + 1) % kTabCount);

    if (g_ask_cheats) {
        ImGui::OpenPopup("##cheats_confirm");
        g_ask_cheats = false;
    }
    if (ImGui::BeginPopupModal("##cheats_confirm", nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoTitleBar)) {
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + px(460.0f));
        ImGui::TextUnformatted(tr("开启金手指？", "Turn on cheats?"));
        ImGui::Dummy(ImVec2(0.0f, px(4.0f)));
        ImGui::TextUnformatted(cheats_question());
        ImGui::PopTextWrapPos();
        ImGui::Dummy(ImVec2(0.0f, px(6.0f)));
        if (ImGui::Button(tr("开启", "Turn on"), ImVec2(px(120.0f), 0.0f))) {
            std::string err;
            if (config_write("xc3", "cheats", "true", &err)) {
                p.active_tab = kCheatsTab;
                g_pane.shown.valid = false;
                g_pane.focus_first = true;
                refresh_cheats();
            } else {
                set_notice(p, std::string(tr("无法写入 ", "Could not save ")) + "cheats: " + err, true);
            }
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();   // "Not now" has the focus: a stray confirm press turns nothing on
        if (ImGui::Button(tr("暂不", "Not now"), ImVec2(px(120.0f), 0.0f)) || ImGui::IsKeyPressed(ImGuiKey_Escape))
            ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
}

// From one settings menu to the other, from the next frame on.
bool use_menu(Page& p, const char* which) {
    std::string err;
    if (config_write("xc3", "f1_menu", which, &err)) return true;
    set_notice(p, std::string(tr("无法写入 ", "Could not save ")) + "f1_menu: " + err, true);
    return false;
}

// The names and pictures on the controller in use, for the buttons the menu listens to.
MenuGlyphs glyphs_now(PromptStyle style, const PadSettings& pad) {
    const LivePadConfig live = live_pad_config();
    return live.external_pad ? external_menu_glyphs(style, pad, live.last_pad_kind)
                             : menu_glyphs(prompts_effective_style(), pad, live.last_pad_kind != static_cast<int>(input::PadKind::Switch));
}

#include "play_ui_pages.inl"

}  // namespace

void settings_closed(gfx::Overlay* ov) { pages::leave(ov); }
bool settings_typing() { return report_typing() || pages::g_typing.load(std::memory_order_relaxed); }

void draw_settings_page(UiHost& host) {
    Page& page = settings_page();
    Page& p = page;
    static int last_frame = -2;
    const int frame = ImGui::GetFrameCount();
    const bool just_opened = frame != last_frame + 1;
    if (just_opened) {
        leave_report();
        g_pane.focus_first = true;
        refresh_cheats();   // the menu has just opened: read the cheats again (a mod may have been added or changed)
    }
    last_frame = frame;
    if (!p.loaded) {
        p.edit = host.settings();
        p.edit.fps = host.settings().fps;
        g_zh = (p.edit.fps.menu_lang != "en");
        refresh_out_text(p);
        p.loaded = true;
    }
    poll_capture(host, p);
    const LiveStatus live = host.status();

    constexpr int kReportTab = 8;
    const int old_tab = p.active_tab;
    draw_category_tabs(p);
    if (p.active_tab == kReportTab) {
        g_pane.rows_focused = false;
        draw_report(g_zh, old_tab != kReportTab || just_opened);
        return;
    }
    if (old_tab == kReportTab) leave_report();
    ImGui::Dummy(ImVec2(0.0f, px(6.0f)));

    const float bottom_h = px(56.0f);
    switch (p.active_tab) {
        case 0: tab_display(live, p, bottom_h); break;
        case 1: tab_graphics(host, live, p, bottom_h); break;
        case 2: tab_audio(live, p, bottom_h); break;
        case 3: tab_controls(host, live, p, bottom_h); break;
        case 4: tab_gameplay(live, p, bottom_h); break;
        case 6: tab_iris(live, p, bottom_h); break;
        case 7: tab_cheats(live, p, bottom_h); break;
        default: tab_overlay(host, live, p, bottom_h); break;
    }

    // Pinned bottom action bar
    ImGui::Separator();
    ImGui::Dummy(ImVec2(0.0f, px(3.0f)));

    const bool was_dirty = p.dirty;
    if (was_dirty) {
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.14f, 0.50f, 0.46f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.18f, 0.64f, 0.58f, 1.0f));
    }
    if (ImGui::Button(tr("应用并保存", "Apply & Save"), ImVec2(px(138.0f), px(34.0f))) ||
        (!host.capturing() && !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopup) && ImGui::IsKeyPressed(ImGuiKey_GamepadR2, false)))
        apply_now(host, p);
    const ImGuiID apply_id = ImGui::GetItemID();
    const bool apply_foc = ImGui::IsItemFocused();
    if (was_dirty) ImGui::PopStyleColor(2);

    ImGui::SameLine();
    if (ImGui::Button(tr("放弃修改", "Revert"), ImVec2(px(108.0f), px(34.0f)))) revert_to_saved(host, p);
    const bool revert_foc = ImGui::IsItemFocused();
    ImGui::SameLine();
    if (ImGui::Button(tr("恢复默认", "Defaults"), ImVec2(px(108.0f), px(34.0f)))) load_factory(host, p);
    const bool defaults_foc = ImGui::IsItemFocused();
    bool ftr_foc = apply_foc || revert_foc || defaults_foc;
    if (g_pane.focus_footer && !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopup)) {
        focus_widget(apply_id, ImGui::GetCurrentWindow());
        g_pane.focus_footer = false;
        g_pane.rows_focused = false;
        ftr_foc = true;
    }
    g_pane.footer_focused = ftr_foc;
    if (ftr_foc && !host.capturing() && !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopup) && any_dir_pressed(true)) {
        g_pane.focus_last = true;
        ImGui::NavMoveRequestCancel();
    }

    ImGui::SameLine(0.0f, px(16.0f));
    if (host.capturing()) {
        ImGui::AlignTextToFramePadding();
        ImGui::TextColored(kGold, "%s", tr("请按下要绑定的按键，按 Esc 取消...", "Press a key or a spare controller button, Esc to cancel..."));
    } else if (p.dirty) {
        ImGui::AlignTextToFramePadding();
        ImGui::TextColored(kOrange, "%s", tr("● 有未保存的修改（点「应用并保存」保存）", "● Unsaved changes (click Apply & Save)"));
    } else if (!p.notice.empty()) {
        ImGui::AlignTextToFramePadding();
        ImGui::TextColored(p.notice_warn ? kOrange : kEmerald, "%s", p.notice.c_str());
    } else {
        ImGui::AlignTextToFramePadding();
        ImGui::TextColored(kDimText, "%s", tr("点击选项或使用方向键调整。", "Click a row or use the D-pad to adjust."));
    }
}

void draw_settings_panel(UiHost& host, gfx::Overlay* ov) {
    if (!pages::s.have_base) pages::first_look(host);
    pages::frame(host, ov);
}

void draw_settings_menu(UiHost& host, gfx::Overlay& ov) {
    static bool lang_init = false;
    if (!lang_init) {
        lang_init = true;
        g_zh = (host.settings().fps.menu_lang != "en");
    }
    static int last_frame = -2;
    const int frame = ImGui::GetFrameCount();
    bool opened = frame != last_frame + 1;
    last_frame = frame;
    if (opened) {   // hidden with the editor on (F1): the menu comes back, not the editor
        hud_edit_close(ov);
        g_edit_hud = false;
    }
    const bool window = config_get_str("xc3", "f1_menu", "panel") == "window";   // the menu as it was before the side panel
    if (g_edit_hud || window) pages::leave(&ov);
    if (g_edit_hud) {
        g_edit_hud = false;
        hud_edit_open(ov);
    }
    static bool edited = false;
    if (hud_edit_active()) {
        edited = true;
        const Settings now = host.settings();
        hud_edit_draw(ov, g_zh, glyphs_now(now.prompts.style, now.pad));
        return;
    }
    static bool was_window = false;
    if (edited || was_window != window) opened = true;   // back from the editor, or from the other menu
    edited = false;
    was_window = window;
    if (!pages::s.have_base) pages::first_look(host);
    if (!window) return draw_settings_panel(host, &ov);
    if (opened) {
        g_pane.rows_focused = false;
        g_pane.focus_header = false;
        g_pane.focus_footer = false;
        g_pane.header_focused = false;
        g_pane.footer_focused = false;
        g_pane.prev_first_card_id = 0;
        g_pane.prev_last_card_id = 0;
    } else if (g_pane.rows_focused && !g_pane.focus_header && !g_pane.header_focused && !g_pane.footer_focused &&
               !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopup)) {
        // Keep Left/Right/Stick-X adjusting left-pane option cards instead of triggering horizontal ImGui nav moves.
        lock_rows_step_keys(g_pane.rows_step_owner);
        if (ImGuiContext* ctx = ImGui::GetCurrentContext()) {
            if (ctx->NavMoveDir == ImGuiDir_Left || ctx->NavMoveDir == ImGuiDir_Right) ImGui::NavMoveRequestCancel();
        }
    }
    if (!opened && !host.capturing() && !ImGui::IsAnyItemActive() && !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopup) &&
        (ImGui::IsKeyPressed(ImGuiKey_Escape, false) || ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false))) {
        ov.request_hide();
    }

    const ImVec2 disp = ImGui::GetIO().DisplaySize;
    if (extras::hdr_pattern().kind == extras::HdrPattern::None)   // a test pattern is shown undimmed
        ImGui::GetBackgroundDrawList()->AddRectFilled(ImVec2(0.0f, 0.0f), disp, IM_COL32(3, 8, 16, 155));

    const float em = ImGui::GetFontSize();
    const float w = std::min(disp.x - 2.5f * em, std::max(54.0f * em, disp.x * 0.74f));
    const float h = std::min(disp.y - 2.5f * em, std::max(34.0f * em, disp.y * 0.82f));
    ImGui::SetNextWindowPos(ImVec2(disp.x * 0.5f, disp.y * 0.5f), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(w, h), ImGuiCond_Always);
    if (opened) ImGui::SetNextWindowFocus();

    constexpr ImGuiWindowFlags kFlags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoCollapse |
                                        ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove;
    if (ImGui::Begin("##xc2_settings_modal", nullptr, kFlags)) {
        // Custom sleek top header bar
        ImGui::PushStyleColor(ImGuiCol_Text, kGold);
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(tr("Aionios Native  ·  系统设置", "Aionios Native  ·  Settings"));
        ImGui::PopStyleColor();

        const float close_w = px(92.0f);
        const float lang_w = px(96.0f);
        const float quit_w = px(104.0f);
        const float new_w = px(104.0f);
        const bool can_restart = host.can_restart();
        const float restart_w = can_restart ? px(104.0f) : 0.0f;
        const float right_x = ImGui::GetWindowContentRegionMax().x;
        ImGui::SameLine(std::max(px(260.0f), right_x - close_w - lang_w - new_w - quit_w - restart_w - (can_restart ? 4.0f : 3.0f) * ImGui::GetStyle().ItemSpacing.x));
        // A question before the running game is ended. True: the player said yes.
        const auto confirm = [](const char* id, const char* question, const char* yes) {
            bool go = false;
            if (!ImGui::BeginPopupModal(id, nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoTitleBar)) return go;
            ImGui::TextUnformatted(question);
            ImGui::Dummy(ImVec2(0.0f, px(6.0f)));
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.46f, 0.14f, 0.16f, 1.0f));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.62f, 0.20f, 0.22f, 1.0f));
            if (ImGui::Button(yes, ImVec2(px(104.0f), 0.0f))) {
                ImGui::CloseCurrentPopup();
                go = true;
            }
            ImGui::PopStyleColor(2);
            ImGui::SameLine();
            // Cancel, Esc, or a click anywhere outside the dialog closes it. Outside is where the press landed against the dialog's
            // rectangle, not ImGui's hover state: in play that reads "not hovered" even on the dialog's own buttons.
            const ImVec2 wp = ImGui::GetWindowPos(), ws = ImGui::GetWindowSize(), cp = ImGui::GetIO().MouseClickedPos[ImGuiMouseButton_Left];
            const bool outside = !ImGui::IsWindowAppearing() && ImGui::IsMouseClicked(ImGuiMouseButton_Left) &&
                                 (cp.x < wp.x || cp.y < wp.y || cp.x >= wp.x + ws.x || cp.y >= wp.y + ws.y);
            if (ImGui::Button(tr("取消", "Cancel"), ImVec2(px(104.0f), 0.0f)) || ImGui::IsKeyPressed(ImGuiKey_Escape) || outside)
                ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
            return go;
        };
        bool restart_foc = false;
        if (can_restart) {
            if (ImGui::Button(tr("重新启动", "Restart"), ImVec2(restart_w, 0.0f))) ImGui::OpenPopup("##restart_confirm");
            restart_foc = ImGui::IsItemFocused();
            if (confirm("##restart_confirm", tr("重新启动游戏？上次存档之后的进度将会丢失。", "Restart the game? Progress since your last save is lost."),
                        tr("重新启动", "Restart"))) {
                if (Page& p = settings_page(); p.dirty) apply_now(host, p);     // Apply & Save was forgotten
                host.request_restart();
            }
            ImGui::SameLine();
        }
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.46f, 0.14f, 0.16f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.62f, 0.20f, 0.22f, 1.0f));
        if (ImGui::Button(tr("退出游戏", "Quit game"), ImVec2(quit_w, 0.0f))) ImGui::OpenPopup("##quit_confirm");
        const ImGuiID quit_id = ImGui::GetItemID();
        const bool quit_foc = ImGui::IsItemFocused();
        ImGui::PopStyleColor(2);
        if (confirm("##quit_confirm", tr("退出游戏？上次存档之后的进度将会丢失。", "Quit the game? Progress since your last save is lost."), tr("退出", "Quit")))
            host.request_exit();
        ImGui::SameLine();
        if (ImGui::Button(tr("新菜单", "New menu"), ImVec2(new_w, 0.0f))) {
            Page& p = settings_page();
            stop_rebind(host, p);
            leave_report();
            if (use_menu(p, "panel") && p.dirty) apply_now(host, p);    // the panel saves by itself, so nothing waits there
        }
        const bool new_foc = ImGui::IsItemFocused();
        ImGui::SameLine();
        if (ImGui::Button(g_zh ? "EN / 中文" : "中文 / EN", ImVec2(lang_w, 0.0f))) {
            g_zh = !g_zh;
            FpsSettings f = host.settings().fps;
            f.menu_lang = g_zh ? "zh" : "en";
            set_fps_live(host, f);
        }
        const bool lang_foc = ImGui::IsItemFocused();
        ImGui::SameLine();
        if (ImGui::Button(tr("关闭 (F1)", "Close (F1)"), ImVec2(close_w, 0.0f))) ov.request_hide();
        const bool close_foc = ImGui::IsItemFocused();
        bool hdr_foc = restart_foc || quit_foc || new_foc || lang_foc || close_foc;
        if (g_pane.focus_header && !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopup)) {
            focus_widget(quit_id, ImGui::GetCurrentWindow());
            g_pane.focus_header = false;
            g_pane.rows_focused = false;
            hdr_foc = true;
        }
        g_pane.header_focused = hdr_foc;
        if (hdr_foc && !host.capturing() && !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopup) && any_dir_pressed(false)) {
            g_pane.focus_first = true;
            ImGui::NavMoveRequestCancel();
        }

        ImGui::Dummy(ImVec2(0.0f, px(4.0f)));
        draw_settings_page(host);
    }
    ImGui::End();
}

}  // namespace nxrt::play
