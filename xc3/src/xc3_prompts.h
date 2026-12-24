// SPDX-License-Identifier: GPL-3.0-or-later
// Live Xbox / PlayStation / Switch button icons for Xenoblade Chronicles 3 (Switch 2 Edition).
// Finding the pictures by their content and the BC7 encoder: adapted from oakosb/xc3-ns2-recomp 52c1a03, xc3/src/xc3_prompts.h.
//
// The game draws its button icons from four sheets, all BC7 with the same order of icons (menu/image/*.wilay):
//   icon_button     1024x512, cells of 128x128: white; most menus
//   icon_button_y   1152x576, 144x144: cream with a warm glow
//   font_icon       384x560, 48x56: cream; the icons inside a text (tips, the control guide). dlc04/bf3_dlc04.ard, the one in use
//   font_icon       448x653, 56x64: the same, bf3.ard's copy, for a game without that add-on
// Row 0, columns 2..7: - + X Y A B. Row 1, columns 4..7: L R ZL ZR. The rest (sticks, d-pad, HOME) fits every controller.
// Some screens bring a single button as a picture of its own (kPictures after the sheets): ZL and ZR beside the battle's Arts, A to
// sheathe the weapon and others.
//
// A picture is known by its format, size and a hash of the first 4096 bytes of its storage, so one from a mod is left alone. Those bytes
// are the picture's left edge, where two of them may look alike once they are changed; a changed picture is therefore signed in its first
// block, a corner that is transparent in all of them. The letters A, B, X and Y of a sheet come from the sheet itself; everything else is
// drawn (xc3_prompt_art.h). The game's own blocks are kept, so another choice in the F1 menu applies in the running game.
#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <optional>
#include <thread>
#include <utility>
#include <vector>

#include <nxrt/input.h>
#include <nxrt/log.h>
#include <nxrt/play.h>
#include <nxrt/tex_patch.h>

#include "xc3_combat_buttons.h"
#include "xc3_prompt_art.h"

namespace xc3::prompts {

namespace detail {

constexpr const char *kTag = "xc3.prompts";
constexpr int kNvnFormatBptcUnorm = 0x4d;  // NVN_FORMAT_BPTC_UNORM (77)

enum Style : int {
    kStyleSwitch = 0,
    kStyleXbox = 1,
    kStylePlayStation = 2,
};

using Levels = std::vector<nxrt::gfx::Bc7Level>;

// The icons that change, by the Switch button they stand for.
enum Button : int { kMinus, kPlus, kX, kY, kA, kB, kL, kR, kZL, kZR, kButtons };
constexpr std::array<uint32_t, kButtons> kColumn{2, 3, 4, 5, 6, 7, 4, 5, 6, 7};
constexpr uint32_t row_of(int b) { return b >= kL ? 1 : 0; }

struct Picture {
    const char *name;
    uint32_t width, height;
    uint32_t cell_w, cell_h;
    uint64_t prefix_hash;
    art::Look look;
    float scale;                    // texels to a unit of xc3_prompt_art.h
    art::Pt disc, l, r, zl, zr;     // the middle of each kind of icon in its cell
    int only = -1;                  // a picture of this one button (Button); -1: a sheet
    bool fight = false;             // it names a button of a fight: by position with [pad] combat_by_position (xc3_combat_buttons.cpp)
};

constexpr Picture single(const char *name, Button b, uint32_t size, uint64_t prefix_hash, const art::Look &look, float scale,
                         float middle, bool fight = false) {
    const art::Pt c{middle, middle};
    return {name, size, size, size, size, prefix_hash, look, scale, c, c, c, c, c, b, fight};
}

constexpr art::Look kWhite{{255, 255, 255}, {}};
constexpr art::Look kCream{{254, 250, 232}, {}};
constexpr art::Look kGlow{{255, 251, 233}, {255, 124, 98}, 0.55f, 0.55f, 12.5f, 1.8f};
constexpr art::Look kSmallGlow{{255, 250, 232}, {236, 126, 106}, 0.78f, 1.0f, 24.2f, 1.6f};
constexpr art::Look kYellow{{255, 242, 80}, {159, 120, 51}, 0.85f, 1.0f, 10.5f, 1.9f};

constexpr Picture kPictures[] = {
    {"icon_button", 1024, 512, 128, 128, 0xa5eeb559b9f2c026ull, kWhite, 1.0f, {64, 64}, {64, 64}, {64.5f, 64}, {64, 64}, {64, 64}},
    {"icon_button_y", 1152, 576, 144, 144, 0x16d7685c30d45f95ull, kGlow, 1.0f, {72, 72}, {72, 76}, {70.5f, 76}, {70.3f, 74}, {74, 74}},
    {"font_icon", 384, 560, 48, 56, 0x1de4dfcc9fecc24cull, kCream, 0.381f, {24.5f, 28.5f}, {24.5f, 28.5f}, {24.5f, 28.5f}, {24, 28}, {24, 28}},
    {"font_icon (bf3)", 448, 653, 56, 64, 0x9963a361cc264e7ull, kCream, 0.4385f, {28, 32}, {28.1f, 33}, {28.2f, 33}, {28, 33}, {28, 33}},
    // Named after the layout they come in; mnu417 has the same ZL and ZR as mnu403.
    single("mnu403 ZL", kZL, 80, 0xf1d2ac4a1758ef1cull, kWhite, 0.644f, 40),
    single("mnu403 ZL, lit", kZL, 88, 0xa632c1d4404a80dull, kSmallGlow, 0.371f, 44),
    single("mnu403 ZR, lit", kZR, 88, 0xf20ac4cdc7caa47full, kSmallGlow, 0.371f, 44),
    single("mnu106 ZR", kZR, 88, 0x79ebcec04e87501full, kSmallGlow, 0.371f, 44),
    single("mnu420 A", kA, 80, 0x7d669e952aa1cb33ull, kWhite, 0.423f, 40, true),     // hold it to put the weapon away
    single("mnu615 A, lit", kA, 144, 0x705d88860efa9d8cull, kGlow, 1.0f, 72),
    single("mnu615 A", kA, 120, 0x6081b07b223fa2b8ull, kWhite, 0.9615f, 60),
    single("mnu623 B, lit", kB, 144, 0x1121ad4b9fa93fa0ull, kGlow, 1.0f, 72),
    single("mnu623 A", kA, 96, 0xe2d69b53103b50aaull, kWhite, 0.769f, 48),
    single("mnu820 A", kA, 48, 0x45eade832bd31b38ull, kWhite, 0.381f, 24),
    single("mnu102 -", kMinus, 128, 0x43398846c78369feull, kWhite, 1.0f, 64),
    single("mnu104 +", kPlus, 144, 0x7222cb73331b3392ull, kYellow, 1.0f, 72),
};
constexpr size_t kPrefix = 4096;

// What is printed on the button of that controller that presses each Switch button. The input poll maps by position unless label_abxy is
// set (xc3_boot.cpp): the icon follows it and never changes it. For the Switch only the letters count: the rest is never drawn.
inline std::array<art::Label, kButtons> labels(Style style, bool label_abxy) {
    using L = art::Label;
    if (style == kStyleSwitch) return {L::View, L::Menu, L::X, L::Y, L::A, L::B, L::LB, L::RB, L::LT, L::RT};
    if (style == kStyleXbox) {
        if (label_abxy) return {L::View, L::Menu, L::X, L::Y, L::A, L::B, L::LB, L::RB, L::LT, L::RT};
        return {L::View, L::Menu, L::Y, L::X, L::B, L::A, L::LB, L::RB, L::LT, L::RT};
    }
    if (label_abxy) return {L::Create, L::Options, L::Square, L::Triangle, L::Cross, L::Circle, L::L1, L::R1, L::L2, L::R2};
    return {L::Create, L::Options, L::Triangle, L::Square, L::Circle, L::Cross, L::L1, L::R1, L::L2, L::R2};
}

inline std::atomic<int> active_kind{-1};

inline Style resolve_style(const nxrt::play::LivePadConfig &pcfg) {
    switch (pcfg.prompt_style) {
        case 0: return kStyleSwitch;
        case 1: return kStyleXbox;
        case 2: return kStylePlayStation;
        case 3: return kStyleSwitch;  // Keyboard: keep the Switch icons
        default: break;               // Auto (4)
    }
    // The input poll already knows which pad was actually used, even
    // when an idle virtual Xbox pad enumerated before the physical pad.
    const int kind = active_kind.load(std::memory_order_relaxed);
    if (kind < 0 || !nxrt::input::gamepad_count()) return kStyleSwitch;
    switch (static_cast<nxrt::input::PadKind>(kind)) {
        case nxrt::input::PadKind::PlayStation: return kStylePlayStation;
        case nxrt::input::PadKind::Switch: return kStyleSwitch;
        default: return kStyleXbox;
    }
}

inline const char *style_name(Style s) {
    switch (s) {
        case kStyleXbox: return "Xbox";
        case kStylePlayStation: return "PlayStation";
        default: return "Switch";
    }
}

// Self-contained BC7 mode 6 encoder (1 subset, 7-bit RGBA endpoints + p-bit, 4-bit indices), so the icons look the same
// when NXRT_ASTC2BC7 is off. A block of one of these icons holds two colours and what lies between them.
inline void encode_bc7_mode6_block(const uint8_t *rgba, uint32_t stride_px, uint8_t out[16]) {
    uint8_t px[16][4];
    int e0[4] = {255, 255, 255, 255};
    int e1[4] = {0, 0, 0, 0};
    for (uint32_t y = 0; y < 4; ++y) {
        for (uint32_t x = 0; x < 4; ++x) {
            const uint8_t *p = rgba + (static_cast<size_t>(y) * stride_px + x) * 4;
            const int i = static_cast<int>(y * 4 + x);
            for (int c = 0; c < 4; ++c) {
                px[i][c] = p[c];
                if (p[c] < e0[c]) e0[c] = p[c];
                if (p[c] > e1[c]) e1[c] = p[c];
            }
        }
    }
    int p0 = 0, p1 = 0;
    for (int c = 0; c < 4; ++c) {
        p0 += (e0[c] & 1);
        p1 += (e1[c] & 1);
    }
    p0 = (p0 >= 2) ? 1 : 0;
    p1 = (p1 >= 2) ? 1 : 0;
    int q0[4], q1[4];
    for (int c = 0; c < 4; ++c) {
        q0[c] = (e0[c] & 0xfe) | p0;
        q1[c] = (e1[c] & 0xfe) | p1;
    }
    static constexpr int kW4[16] = {0, 4, 9, 13, 17, 21, 26, 30, 34, 38, 43, 47, 51, 55, 60, 64};
    uint8_t idx[16];
    for (int i = 0; i < 16; ++i) {
        int best_k = 0, best_err = 0x7fffffff;
        for (int k = 0; k < 16; ++k) {
            const int w = kW4[k];
            int err = 0;
            for (int c = 0; c < 4; ++c) {
                const int v = ((64 - w) * q0[c] + w * q1[c] + 32) >> 6;
                const int d = static_cast<int>(px[i][c]) - v;
                err += d * d;
            }
            if (err < best_err) {
                best_err = err;
                best_k = k;
            }
        }
        idx[i] = static_cast<uint8_t>(best_k);
    }
    if (idx[0] >= 8) {
        for (int c = 0; c < 4; ++c) std::swap(q0[c], q1[c]);
        std::swap(p0, p1);
        for (int i = 0; i < 16; ++i) idx[i] = static_cast<uint8_t>(15 - idx[i]);
    }
    std::fill(out, out + 16, uint8_t{0});
    unsigned bitpos = 0;
    auto put = [&](unsigned val, unsigned n) {
        for (unsigned b = 0; b < n; ++b, ++bitpos) {
            if ((val >> b) & 1u) out[bitpos >> 3] |= static_cast<uint8_t>(1u << (bitpos & 7));
        }
    };
    put(0x40u, 7);  // mode 6
    for (int c = 0; c < 4; ++c) {
        put(static_cast<unsigned>(q0[c] >> 1), 7);
        put(static_cast<unsigned>(q1[c] >> 1), 7);
    }
    put(static_cast<unsigned>(p0), 1);
    put(static_cast<unsigned>(p1), 1);
    put(idx[0], 3);
    for (int i = 1; i < 16; ++i) put(idx[i], 4);
}

// One choice of icons. The Switch's own are the same by position and by label. `traded`: A stands for B and X for Y, as in a fight by
// position while the rest is by label. The game's own pictures are Choice{}.
struct Choice {
    Style style = kStyleSwitch;
    bool label_abxy = false;
    bool traded = false;
    bool operator==(const Choice &) const = default;
};
inline Choice choice(Style style, bool label_abxy, bool traded = false) { return {style, style != kStyleSwitch && label_abxy, traded}; }

// The first block of a changed picture: a transparent block whose second colour, which no texel uses, says what the picture is.
inline void sign(const Picture &pic, const Choice &c, uint8_t out[16]) {
    const uint64_t mark = (pic.prefix_hash ^ (uint64_t{1} << (2 * c.style + c.label_abxy + 6 * c.traded))) * 0x9e3779b97f4a7c15ull >> 43;     // 21 bits
    std::fill(out, out + 16, uint8_t{0});
    auto put = [&](unsigned at, unsigned n, uint64_t v) {
        for (unsigned b = 0; b < n; ++b)
            if ((v >> b) & 1u) out[(at + b) >> 3] |= static_cast<uint8_t>(1u << ((at + b) & 7));
    };
    put(0, 7, 0x40);    // mode 6: after it red, green, blue and alpha of the first and the second colour in turn, 7 bits each
    for (unsigned c3 = 0; c3 < 3; ++c3) {
        put(7 + 14 * c3, 7, 0x7f);
        put(14 + 14 * c3, 7, mark >> (7 * c3) & 0x7f);
    }
}

// The game's picture with another controller's icons in it, level by level; a level nothing changed in stays empty.
//
// On a sheet's smaller levels a cell no longer starts at a block. The blocks two cells share are left as they are: they hold the rim of
// the icons, which is the same for every controller. Levels on which an icon is under 8 texels across are left alone too.
inline Levels compose(const Picture &pic, const Levels &game, const Choice &choice) {
    Levels out(game.size());
    if (choice == Choice{}) return game;
    std::array<art::Label, kButtons> want = labels(choice.style, choice.label_abxy);
    if (choice.traded) std::swap(want[kA], want[kB]), std::swap(want[kX], want[kY]);
    const bool sheet = pic.only < 0;
    for (uint32_t l = 0; l < game.size(); ++l) {
        const uint32_t cw = pic.cell_w >> l, ch = pic.cell_h >> l;
        const float scale = pic.scale / static_cast<float>(1u << l);
        if (cw << l != pic.cell_w || ch << l != pic.cell_h || scale * 104.0f < 8.0f) break;
        if (game[l].width < (sheet ? 8 * cw : cw & ~3u) || game[l].height < (sheet ? 2 * ch : ch & ~3u)) break;
        out[l] = game[l];
        const uint32_t pitch = game[l].width / 4;
        for (int b = sheet ? 0 : pic.only; b < (sheet ? int{kButtons} : pic.only + 1); ++b) {
            const uint32_t x0 = sheet ? kColumn[b] * cw : 0, y0 = sheet ? row_of(b) * ch : 0;
            // A letter the game has: its blocks, where the two cells lie the same way on the grid of blocks. A single picture has its own.
            static constexpr Button kLetter[4] = {kA, kB, kX, kY};      // in the order of art::Label
            const int letter = static_cast<int>(want[b]);
            const bool copy = letter < 4 && (sheet ? (cw & 3u) == 0 : kLetter[letter] == b);
            const uint32_t from = copy && sheet ? kColumn[kLetter[letter]] * cw : x0;
            std::vector<uint8_t> px;
            if (!copy) {
                const art::Pt c = b == kL ? pic.l : b == kR ? pic.r : b == kZL ? pic.zl : b == kZR ? pic.zr : pic.disc;
                const float s = 1.0f / static_cast<float>(1u << l);
                px = art::draw(want[b], pic.look, cw, ch, c.x * s, c.y * s, scale);
            }
            for (uint32_t by = (y0 + 3) / 4; (by + 1) * 4 <= y0 + ch; ++by) {
                for (uint32_t bx = (x0 + 3) / 4; (bx + 1) * 4 <= x0 + cw; ++bx) {
                    uint8_t *dst = &out[l].blocks[(static_cast<size_t>(by) * pitch + bx) * 16];
                    if (copy) std::memcpy(dst, &game[l].blocks[(static_cast<size_t>(by) * pitch + bx + from / 4 - x0 / 4) * 16], 16);
                    else encode_bc7_mode6_block(&px[(static_cast<size_t>(by * 4 - y0) * cw + bx * 4 - x0) * 4], cw, dst);
                }
            }
        }
    }
    if (!out.empty() && !out[0].blocks.empty()) sign(pic, choice, out[0].blocks.data());
    return out;
}

// A picture with that choice in it, and the hash of its storage's first bytes once it has been in a texture.
struct Made {
    Choice choice;
    Levels levels;
    std::optional<uint64_t> prefix_hash;
};

// Drawing and encoding a sheet takes up to a few tenths of a second, so a thread does it. It works on its own copies only and touches no
// texture: the frame gate puts the result into the picture.
struct Job {
    Levels game;
    Made made;
    std::atomic<bool> done{false};
};

// Keeps every live texture that holds one picture at the wanted icons. A screen's picture is a new texture each time the screen opens,
// so what was drawn once is kept, and textures over the same storage show each other's change.
class Watcher {
public:
    explicit Watcher(const Picture &pic) : pic_(pic) {}

    nxrt::gfx::TexShape shape() const { return {kNvnFormatBptcUnorm, pic_.width, pic_.height}; }
    bool fight() const { return pic_.fight; }

    // Whose icons a texture of this picture holds, by the hash of its storage's first bytes. Nothing: it is not this picture.
    std::optional<Choice> holds(uint64_t hash) const {
        if (hash == pic_.prefix_hash) return Choice{};
        for (const Made &m : made_)
            if (m.prefix_hash == hash) return m.choice;
        return {};
    }

    // What a look at the live textures found. True for each texture with this picture; the others are for somebody else.
    bool found(const nxrt::gfx::TexPrefix &t) {
        if (t.shape.width != pic_.width || t.shape.height != pic_.height) return false;
        const auto now = holds(t.hash);
        if (!now) return false;
        auto it = std::find_if(textures_.begin(), textures_.end(), [&](const Tracked &k) { return k.id == t.id; });
        if (it == textures_.end()) {
            NXLOG_D(kTag, "found %s as texture %u", pic_.name, t.id);
            it = textures_.emplace(textures_.end());
            it->id = t.id;
        }
        it->seen = true;
        it->applied = *now;
        return true;
    }
    void looked() {     // after the last found() of a look: the textures it did not name are gone
        std::erase_if(textures_, [](const Tracked &t) { return !t.seen; });
        for (Tracked &t : textures_) t.seen = false;
    }

    // Starts the drawing, or puts a finished picture in place. Called often.
    void update(const Choice &want) {
        if (job_ && job_->done.load(std::memory_order_acquire)) {
            made_.push_back(std::move(job_->made));
            job_.reset();
        }
        for (Tracked &t : textures_) {
            if (t.applied == want) continue;
            if (game_.empty() && !read_game(t.id)) {
                t.lost = true;
                continue;
            }
            if (want == Choice{}) {
                put(t, want, game_);
                continue;
            }
            const auto m = std::find_if(made_.begin(), made_.end(), [&](const Made &k) { return k.choice == want; });
            if (m != made_.end()) {
                if (put(t, want, m->levels) && !m->prefix_hash) m->prefix_hash = hash_of(t.id);
            } else if (!job_) {
                job_ = std::make_shared<Job>();
                job_->game = game_;
                job_->made.choice = want;
                std::thread([job = job_, pic = pic_] {
                    job->made.levels = compose(pic, job->game, job->made.choice);
                    job->done.store(true, std::memory_order_release);
                }).detach();
            }
        }
        std::erase_if(textures_, [](const Tracked &t) { return t.lost; });
    }
    bool busy() const { return job_ != nullptr; }
    size_t textures() const { return textures_.size(); }

private:
    struct Tracked {
        uint32_t id = 0;
        bool seen = false, lost = false;
        Choice applied;             // what it holds
    };

    static std::optional<uint64_t> hash_of(uint32_t id) {
        uint64_t hash = 0;
        return nxrt::gfx::texture_hash_prefix(id, kPrefix, &hash) ? std::optional(hash) : std::nullopt;
    }
    // The game may have put something else into that storage since the last look: the hash is checked again.
    bool read_game(uint32_t id) {
        if (nxrt::gfx::texture_read_bc7_levels(id, &game_) && hash_of(id) == pic_.prefix_hash) return true;
        game_.clear();
        return false;
    }
    bool put(Tracked &t, const Choice &want, const Levels &levels) {
        const auto hash = hash_of(t.id);
        const auto now = hash ? holds(*hash) : std::nullopt;
        if (!now || (*now != want && !nxrt::gfx::texture_write_bc7_levels(t.id, levels))) {
            t.lost = true;
            return false;
        }
        t.applied = want;
        if (want == last_) return true;
        last_ = want;
        NXLOG_I(kTag, "%s: %s icons%s", pic_.name, style_name(want.style), want.traded ? " (a fight's, by position)" : want.label_abxy ? " (by label)" : "");
        return true;
    }

    Picture pic_;
    Levels game_;                   // as the game loaded it; empty until something is changed
    std::vector<Made> made_;
    std::vector<Tracked> textures_;
    std::shared_ptr<Job> job_;
    Choice last_;                   // for the log
};

}  // namespace detail

// Run on the game's frame gate.
inline void tick() {
    using Clock = std::chrono::steady_clock;
    static Clock::time_point next_poll, next_look;
    const auto now = Clock::now();
    if (now < next_poll) return;
    next_poll = now + std::chrono::milliseconds(100);
    const auto pad = nxrt::play::live_pad_config();
    const auto style = detail::resolve_style(pad);
    const auto want = detail::choice(style, pad.label_abxy), in_fight = detail::choice(style, pad.label_abxy, xc3::combat_buttons::in_force());
    static std::vector<detail::Watcher> pictures(std::begin(detail::kPictures), std::end(detail::kPictures));
    if (now >= next_look) {
        next_look = now + std::chrono::seconds(1);
        static const auto shapes = [] {
            std::vector<nxrt::gfx::TexShape> v;
            for (const auto &p : pictures) v.push_back(p.shape());
            return v;
        }();
        // Textures of the same size that hold another picture: once they have been drawn with, they are not looked at again.
        static std::vector<uint64_t> others;
        for (const auto &t : nxrt::gfx::texture_hash_prefixes(shapes.data(), shapes.size(), detail::kPrefix, &others)) {
            const bool ours = std::any_of(pictures.begin(), pictures.end(), [&](auto &p) { return p.found(t); });
            if (!ours) others.insert(std::upper_bound(others.begin(), others.end(), t.key()), t.key());
        }
        for (auto &p : pictures) p.looked();
    }
    for (auto &p : pictures) p.update(p.fight() ? in_fight : want);
}

}  // namespace xc3::prompts
