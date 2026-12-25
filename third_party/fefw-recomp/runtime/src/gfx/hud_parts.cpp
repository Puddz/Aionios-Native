// SPDX-License-Identifier: GPL-3.0-or-later
#include "nxrt/hud_parts.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <utility>
#include <vector>

#include "nxrt/gfx_tuning.h"

namespace nxrt::hud {
namespace {

struct Piece {                  // a piece of the menu page
    MenuPart from;
    Part part;
};
struct State {
    std::mutex mu;
    const Part* parts = nullptr;
    int count = 0;
    std::vector<Place> places;
    std::vector<Base> bases;
    std::vector<std::pair<float, float>> away;   // set_away
    bool enabled = false;
    bool battle = false;
    bool chain = false;
    std::string saved;         // the layout's text as last loaded or saved
    bool changed = false;      // places were set since
    int64_t edited_ms = -1'000'000;
    int sample = -1;
    std::vector<std::unique_ptr<Piece>> menu, menu_next;   // on show; waiting for the editor's next frame
    bool menu_waits = false;
    bool menu_open = false;
    std::map<std::string, Place> menu_places;               // by path. x, y, scale: a point q of the HUD is shown at (x, y) + scale * q
    uint64_t menu_version = 1;
    int64_t menu_changed_ms = -1'000'000;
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

// One axis: how far to move [at, at + len] so that `want` units of it are inside [lo, hi].
float push_in(float at, float len, float lo, float hi, float want = kKeepInView) {
    const float keep = std::min({len, want, hi - lo});
    return std::clamp(at, lo + keep - len, hi - keep) - at;
}

// Part `i` of set_parts (null for a menu piece or a number out of range), and menu piece `i`.
const Part* fixed(const State& s, int i) { return i >= 0 && i < s.count ? &s.parts[i] : nullptr; }
const Piece* piece(const State& s, int i) {
    const int k = i - s.count;
    return i >= s.count && k < static_cast<int>(s.menu.size()) ? s.menu[static_cast<size_t>(k)].get() : nullptr;
}
// Where the game shows fixed part `i` at the moment, and its root, pushed so far that all of a part that roams is on the screen.
Box away_box(const State& s, int i, const Root& r) {
    const auto [x, y] = s.away[static_cast<size_t>(i)];
    Box b = box_of(s.parts[i], r);
    b.x += r.scale * x;
    b.y += r.scale * y;
    return b;
}
Root root_in_view(const State& s, int i, const Place& p) {
    Root r = root_of(s.parts[i], s.bases[static_cast<size_t>(i)], p);
    if (!s.parts[i].roams || p.own()) return r;
    const Box v = view(), b = away_box(s, i, r);
    r.x += push_in(b.x, b.w, v.x, v.x + v.w, b.w);
    r.y += push_in(b.y, b.h, v.y, v.y + v.h, b.h);
    return r;
}
// A menu piece's place is kept for the HUD's plane; the editor sees it from the piece's anchor, like every other part's.
Place piece_place(const State& s, const Piece& p) {
    const auto it = s.menu_places.find(p.from.paths.front());
    if (it == s.menu_places.end()) return {};
    Place q = it->second;
    q.x += (q.scale - 1.0f) * p.part.ax;
    q.y += (q.scale - 1.0f) * p.part.ay;
    return q;
}

Place on_its_spot(const Part& part, Place p) {
    if (part.pinned) p.x = p.y = 0.0f;
    return p;
}

int64_t now_ms() { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

std::string format_of(const State& s) {
    std::string out;
    const auto add = [&](const std::string& id, const Place& p) {
        if (p.own()) return;
        char line[96], fade[16] = "";
        if (p.opacity != 1.0f) std::snprintf(fade, sizeof fade, " %.0f%%", static_cast<double>(p.opacity) * 100.0);
        std::snprintf(line, sizeof line, " %.0f %.0f %.0f%s%s", static_cast<double>(p.x), static_cast<double>(p.y), static_cast<double>(p.scale) * 100.0,
                      p.hidden ? " hidden" : "", fade);
        out += (out.empty() ? "" : ", ") + id + line;
    };
    for (int i = 0; i < s.count; ++i) add(s.parts[i].id, s.places[static_cast<size_t>(i)]);
    for (const auto& [path, p] : s.menu_places) add(path, p);
    return out;
}

void parse_into(State& s, const std::string& text) {
    std::fill(s.places.begin(), s.places.end(), Place{});
    s.menu_places.clear();
    ++s.menu_version;
    size_t at = 0;
    while (at < text.size()) {
        size_t end = text.find(',', at);
        if (end == std::string::npos) end = text.size();
        const std::string item = text.substr(at, end - at);
        at = end + 1;
        char id[256] = {}, words[2][16] = {};
        float x = 0, y = 0, size = 100, opacity = 100;
        const int n = std::sscanf(item.c_str(), " %255s %f %f %f %15s %15s", id, &x, &y, &size, words[0], words[1]);
        if (n < 4 || !std::isfinite(x) || !std::isfinite(y) || !std::isfinite(size)) continue;
        bool hidden = false;
        for (const char* w : words) {
            hidden |= !std::strcmp(w, "hidden");
            float o = 0;
            if (std::strchr(w, '%') && std::sscanf(w, "%f", &o) == 1) opacity = o;
        }
        const Place p{std::clamp(x, -4.0f * kWidth, 4.0f * kWidth), std::clamp(y, -4.0f * kHeight, 4.0f * kHeight), scale_in_range(size / 100.0f), hidden,
                      opacity_in_range(opacity / 100.0f)};
        if (std::strchr(id, '/')) {
            if (!p.own()) s.menu_places[id] = p;
            continue;
        }
        for (int i = 0; i < s.count; ++i)
            if (!std::strcmp(s.parts[i].id, id)) s.places[static_cast<size_t>(i)] = on_its_spot(s.parts[i], p);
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
    s.away.assign(static_cast<size_t>(count), {});
    s.menu.clear();
    s.menu_next.clear();
    s.menu_waits = false;
}

void set_base(int i, const Base& b) {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    if (i >= 0 && i < s.count) s.bases[static_cast<size_t>(i)] = b;
}

Root root(int i) {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    if (const Piece* m = piece(s, i)) return root_of(m->part, Base{}, s.enabled ? piece_place(s, *m) : Place{});
    if (!fixed(s, i)) return {};
    return root_in_view(s, i, s.enabled ? s.places[static_cast<size_t>(i)] : Place{});
}

int count() {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    return s.count + static_cast<int>(s.menu.size());
}

const Part& part(int i) {
    static const Part none{"", "", "", false, false, 0, 0, 0, 0, 0, 0};
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    if (const Piece* m = piece(s, i)) return m->part;
    return fixed(s, i) ? s.parts[i] : none;
}

Place place(int i) {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    if (const Piece* m = piece(s, i)) return piece_place(s, *m);
    return fixed(s, i) ? s.places[static_cast<size_t>(i)] : Place{};
}

void set_place(int i, const Place& p) {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    const Piece* m = piece(s, i);
    if (!m && !fixed(s, i)) return;
    Place q = p;
    q.scale = scale_in_range(q.scale);
    q.opacity = opacity_in_range(q.opacity);
    if (!std::isfinite(q.x) || !std::isfinite(q.y)) q.x = q.y = 0.0f;
    s.changed = true;
    if (!m) {
        s.places[static_cast<size_t>(i)] = on_its_spot(s.parts[i], q);
        return;
    }
    const bool own = q.own();
    q.x -= (q.scale - 1.0f) * m->part.ax;
    q.y -= (q.scale - 1.0f) * m->part.ay;
    for (const std::string& path : m->from.paths) {
        if (own) s.menu_places.erase(path);
        else s.menu_places[path] = q;
    }
    ++s.menu_version;
    s.menu_changed_ms = now_ms();
}

void reset() {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    std::fill(s.places.begin(), s.places.end(), Place{});
    s.menu_places.clear();
    ++s.menu_version;
    s.changed = true;
}

void set_away(int i, float x, float y) {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    if (i >= 0 && i < s.count) s.away[static_cast<size_t>(i)] = {x, y};
}

Box box_at(int i, const Place& p) {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    if (const Piece* m = piece(s, i)) return box_of(m->part, root_of(m->part, Base{}, p));
    if (!fixed(s, i)) return {};
    return away_box(s, i, root_in_view(s, i, p));
}

Box box(int i) { return box_at(i, enabled() ? place(i) : Place{}); }

Place keep_in_view(int i, Place p) {
    if (part(i).pinned) return p;
    if (part(i).roams) {
        State& s = st();
        std::lock_guard<std::mutex> lk(s.mu);
        const Root is = root_of(s.parts[i], s.bases[static_cast<size_t>(i)], p), in = root_in_view(s, i, p);
        p.x += in.x - is.x;
        p.y += in.y - is.y;
        return p;
    }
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
    if (!s.menu_waits) return;   // only here, so that a part() stays good for the whole frame of the editor
    s.menu.swap(s.menu_next);
    s.menu_next.clear();
    s.menu_waits = false;
}

void set_menu_parts(std::vector<MenuPart> parts) {
    std::vector<std::unique_ptr<Piece>> next;
    for (MenuPart& m : parts) {
        if (m.paths.empty()) continue;
        auto p = std::make_unique<Piece>();
        p->from = std::move(m);
        const Box& b = p->from.box;
        // It grows away from the side of the screen it is at.
        const float cx = b.x + 0.5f * b.w, cy = b.y + 0.5f * b.h;
        const float ax = cx < 0.4f * kWidth ? b.x : cx > 0.6f * kWidth ? b.x + b.w : cx, ay = cy < 0.5f * kHeight ? b.y : b.y + b.h;
        p->part = {p->from.paths.front().c_str(), p->from.zh.c_str(), p->from.en.c_str(), false, false, b.x, b.y, b.w, b.h, ax, ay, false, true};
        next.push_back(std::move(p));
    }
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    const auto same = [](const std::vector<std::unique_ptr<Piece>>& a, const std::vector<std::unique_ptr<Piece>>& b) {
        return std::equal(a.begin(), a.end(), b.begin(), b.end(), [](const auto& x, const auto& y) {
            const Box &p = x->from.box, &q = y->from.box;
            return x->from.paths == y->from.paths && std::fabs(p.x - q.x) < 2.0f && std::fabs(p.y - q.y) < 2.0f && std::fabs(p.w - q.w) < 2.0f && std::fabs(p.h - q.h) < 2.0f;
        });
    };
    if (!s.menu_waits && same(s.menu, next)) return;
    s.menu_next = std::move(next);
    s.menu_waits = true;
}

void set_menu(bool open) {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    s.menu_open = open;
}

bool menu() {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    return s.menu_open;
}

bool menu_changing() {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    return now_ms() - s.menu_changed_ms < 330;
}

uint64_t menu_roots(std::vector<MenuRoot>* out) {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    if (out) {
        out->clear();
        if (s.enabled)
            for (const auto& [path, p] : s.menu_places) out->push_back({path, {p.scale, p.x, p.y, p.hidden, p.opacity}});
    }
    return s.menu_version;
}

bool menu_moved() {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    return s.enabled && !s.menu_places.empty();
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

void set_chain(bool on) {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    s.chain = on;
}

bool chain() {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    return s.chain;
}

void set_enabled(bool on) {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    if (s.enabled != on) ++s.menu_version;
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
