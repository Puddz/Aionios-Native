// SPDX-License-Identifier: GPL-3.0-or-later
#include "nxrt/hud_parts.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <vector>

#include "nxrt/gfx_tuning.h"

namespace nxrt::hud {
namespace {

struct State {
    std::mutex mu;
    const Part* parts = nullptr;
    int count = 0;
    std::vector<Place> places;
    std::vector<Base> bases;
    bool enabled = false;
    bool battle = false;
    std::string saved;         // the layout's text as last loaded or saved
    bool changed = false;      // places were set since
    int64_t edited_ms = -1'000'000;
    int sample = -1;
    Box picture{0.0f, 0.0f, 1.0f, 1.0f};
};
State& st() {
    static State s;
    return s;
}

float scale_in_range(float s) { return std::isfinite(s) ? std::clamp(s, kMinScale, kMaxScale) : 1.0f; }
float opacity_in_range(float o) { return std::isfinite(o) ? std::clamp(o, 0.0f, 1.0f) : 1.0f; }

Root root_of(const Part& p, const Base& b, const Place& pl) {
    const float ax = b.x + b.scale * p.ax, ay = b.y + b.scale * p.ay;   // the anchor before the player's place
    Root r;
    r.scale = b.scale * pl.scale;
    r.x = ax + pl.x + pl.scale * (b.x - ax);
    r.y = ay + pl.y + pl.scale * (b.y - ay);
    r.hidden = pl.hidden;
    r.opacity = pl.opacity;
    return r;
}

Box box_of(const Part& p, const Root& r) { return {r.x + r.scale * p.x, r.y + r.scale * p.y, r.scale * p.w, r.scale * p.h}; }

// One axis: how far to move [at, at + len] so that kKeepInView units of it are inside [lo, hi].
float push_in(float at, float len, float lo, float hi) {
    const float keep = std::min(len, kKeepInView);
    return std::clamp(at, lo + keep - len, hi - keep) - at;
}

int64_t now_ms() { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

std::string format_of(const State& s) {
    std::string out;
    for (int i = 0; i < s.count; ++i) {
        const Place& p = s.places[static_cast<size_t>(i)];
        if (p.own()) continue;
        char line[160], fade[16] = "";
        if (p.opacity != 1.0f) std::snprintf(fade, sizeof fade, " %.0f%%", static_cast<double>(p.opacity) * 100.0);
        std::snprintf(line, sizeof line, "%s%s %.0f %.0f %.0f%s%s", out.empty() ? "" : ", ", s.parts[i].id, static_cast<double>(p.x), static_cast<double>(p.y),
                      static_cast<double>(p.scale) * 100.0, p.hidden ? " hidden" : "", fade);
        out += line;
    }
    return out;
}

void parse_into(State& s, const std::string& text) {
    std::fill(s.places.begin(), s.places.end(), Place{});
    size_t at = 0;
    while (at < text.size()) {
        size_t end = text.find(',', at);
        if (end == std::string::npos) end = text.size();
        const std::string item = text.substr(at, end - at);
        at = end + 1;
        char id[64] = {}, words[2][16] = {};
        float x = 0, y = 0, size = 100, opacity = 100;
        const int n = std::sscanf(item.c_str(), " %63s %f %f %f %15s %15s", id, &x, &y, &size, words[0], words[1]);
        if (n < 4 || !std::isfinite(x) || !std::isfinite(y) || !std::isfinite(size)) continue;
        bool hidden = false;
        for (const char* w : words) {
            hidden |= !std::strcmp(w, "hidden");
            float o = 0;
            if (std::strchr(w, '%') && std::sscanf(w, "%f", &o) == 1) opacity = o;
        }
        for (int i = 0; i < s.count; ++i)
            if (!std::strcmp(s.parts[i].id, id))
                s.places[static_cast<size_t>(i)] = {std::clamp(x, -4.0f * kWidth, 4.0f * kWidth), std::clamp(y, -4.0f * kHeight, 4.0f * kHeight),
                                                    scale_in_range(size / 100.0f), hidden, opacity_in_range(opacity / 100.0f)};
    }
}

}  // namespace

void set_parts(const Part* parts, int count) {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    s.parts = parts;
    s.count = count;
    s.places.assign(static_cast<size_t>(count), {});
    s.bases.assign(static_cast<size_t>(count), {});
}

void set_base(int i, const Base& b) {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    if (i >= 0 && i < s.count) s.bases[static_cast<size_t>(i)] = b;
}

Root root(int i) {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    if (i < 0 || i >= s.count) return {};
    return root_of(s.parts[i], s.bases[static_cast<size_t>(i)], s.enabled ? s.places[static_cast<size_t>(i)] : Place{});
}

int count() {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    return s.count;
}

const Part& part(int i) {
    static const Part none{"", "", "", false, false, 0, 0, 0, 0, 0, 0};
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    return i >= 0 && i < s.count ? s.parts[i] : none;
}

Place place(int i) {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    return i >= 0 && i < s.count ? s.places[static_cast<size_t>(i)] : Place{};
}

void set_place(int i, const Place& p) {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    if (i < 0 || i >= s.count) return;
    Place q = p;
    q.scale = scale_in_range(q.scale);
    q.opacity = opacity_in_range(q.opacity);
    if (!std::isfinite(q.x) || !std::isfinite(q.y)) q.x = q.y = 0.0f;
    s.places[static_cast<size_t>(i)] = q;
    s.changed = true;
}

void reset() {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    std::fill(s.places.begin(), s.places.end(), Place{});
    s.changed = true;
}

Box box_at(int i, const Place& p) {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    if (i < 0 || i >= s.count) return {};
    return box_of(s.parts[i], root_of(s.parts[i], s.bases[static_cast<size_t>(i)], p));
}

Box box(int i) { return box_at(i, enabled() ? place(i) : Place{}); }

Place keep_in_view(int i, Place p) {
    const Box v = view(), b = box_at(i, p);
    p.x += push_in(b.x, b.w, v.x, v.x + v.w);
    p.y += push_in(b.y, b.h, v.y, v.y + v.h);
    return p;
}

std::string format() {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    return format_of(s);
}

void parse(const std::string& text) {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    parse_into(s, text);
    s.changed = true;
}

void load(const std::string& text) {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    if (!s.changed && text == s.saved) return;
    parse_into(s, text);
    s.saved = text;
    s.changed = false;
}

std::string save() {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    s.saved = format_of(s);
    s.changed = false;
    return s.saved;
}

void edit_frame() {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    s.edited_ms = now_ms();
}

bool editing() {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    return now_ms() - s.edited_ms < 500;
}

void set_sample(int i) {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    s.sample = i;
}

int sample() {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    return now_ms() - s.edited_ms < 500 ? s.sample : -1;
}

void set_battle(bool on) {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    s.battle = on;
}

bool battle() {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    return s.battle;
}

void set_enabled(bool on) {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    s.enabled = on;
}

bool enabled() {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    return s.enabled;
}

void set_picture(float x, float y, float w, float h) {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    if (w > 0.0f && h > 0.0f) s.picture = {x, y, w, h};
}

Box picture() {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    return s.picture;
}

Box view() {
    const float k = gfx::tuning().ui_squeeze.load(std::memory_order_relaxed);
    if (k > 1.0f) return {0.5f * kWidth * (1.0f - k), 0.0f, kWidth * k, kHeight};
    if (k > 0.0f && k < 1.0f) return {0.0f, 0.5f * kHeight * (1.0f - 1.0f / k), kWidth, kHeight / k};
    return {0.0f, 0.0f, kWidth, kHeight};
}

}  // namespace nxrt::hud
