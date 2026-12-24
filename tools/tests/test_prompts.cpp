// SPDX-License-Identifier: GPL-3.0-or-later
#include "../../xc3/src/xc3_prompts.h"
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cstdio>
#include <map>
#include <set>

namespace {
size_t pads = 0;
// The fake runtime's textures. A hash sees their first block only, which leaves nothing but the signature to tell changed ones by. Two ids may share one storage, as two texture objects of the game over the same memory do.
struct Storage {
    std::vector<nxrt::gfx::Bc7Level> levels;
    uint64_t hash = 0;              // stands for the hash of its first bytes
};
std::map<uint32_t, std::shared_ptr<Storage>> textures;
int writes = 0;
std::map<uint64_t, uint64_t> games;             // the hash of a made-up picture -> the one its real picture has
uint64_t hash_of(const std::vector<nxrt::gfx::Bc7Level>& levels) {
    uint64_t h = 0xcbf29ce484222325ull;
    for (size_t i = 0; i < 16; ++i) h = (h ^ levels[0].blocks[i]) * 0x100000001b3ull;
    return games.count(h) ? games[h] : h;
}
}
namespace nxrt {
void logf(LogLevel, const char*, const char*, ...) {}
bool log_enabled(LogLevel) { return false; }
namespace input {
size_t gamepad_count() { return pads; }
}
namespace gfx {
bool texture_read_bc7_levels(uint32_t id, std::vector<Bc7Level>* levels, bool) {
    if (!textures.count(id)) return false;
    *levels = textures[id]->levels;
    return true;
}
bool texture_write_bc7_levels(uint32_t id, const std::vector<Bc7Level>& levels) {
    if (!textures.count(id)) return false;
    Storage& s = *textures[id];
    for (size_t l = 0; l < levels.size(); ++l)
        if (!levels[l].blocks.empty()) s.levels[l] = levels[l];
    s.hash = hash_of(s.levels);
    ++writes;
    return true;
}
bool texture_hash_prefix(uint32_t id, size_t, uint64_t* hash) {
    if (!textures.count(id)) return false;
    *hash = textures[id]->hash;
    return true;
}
}
}

using namespace xc3::prompts;
using namespace xc3::prompts::detail;

namespace {

// A picture of that size with a different content in every block.
Levels made_up(const Picture& s) {
    Levels out;
    uint32_t n = static_cast<uint32_t>(&s - kPictures + 1) << 20;
    for (uint32_t w = s.width, h = s.height; (w & ~3u) && (h & ~3u); w /= 2, h /= 2) {
        nxrt::gfx::Bc7Level l;
        l.width = w & ~3u;
        l.height = h & ~3u;
        l.blocks.resize(static_cast<size_t>(l.width / 4) * (l.height / 4) * 16);
        for (size_t i = 0; i < l.blocks.size(); i += 16, ++n) std::memcpy(&l.blocks[i], &n, 4);
        out.push_back(std::move(l));
    }
    return out;
}

const uint8_t* block(const nxrt::gfx::Bc7Level& l, uint32_t bx, uint32_t by) { return &l.blocks[(static_cast<size_t>(by) * (l.width / 4) + bx) * 16]; }

// Alpha of a texel of a mode 6 block, as the graphics card decodes it.
int alpha(const uint8_t* b, uint32_t x, uint32_t y) {
    auto bits = [b](unsigned at, unsigned n) {
        unsigned v = 0;
        for (unsigned i = 0; i < n; ++i) v |= ((b[(at + i) >> 3] >> ((at + i) & 7)) & 1u) << i;
        return v;
    };
    assert(bits(0, 7) == 0x40);
    const int e0 = static_cast<int>(bits(49, 7) << 1 | bits(63, 1)), e1 = static_cast<int>(bits(56, 7) << 1 | bits(64, 1));
    const unsigned i = y * 4 + x;
    const unsigned k = i ? bits(65 + 3 + (i - 1) * 4, 4) : bits(65, 3);
    static const int w[16] = {0, 4, 9, 13, 17, 21, 26, 30, 34, 38, 43, 47, 51, 55, 60, 64};
    return ((64 - w[k]) * e0 + w[k] * e1 + 32) >> 6;
}

void styles() {
    using nxrt::input::PadKind;
    nxrt::play::LivePadConfig config;
    config.prompt_style = 4;
    assert(resolve_style(config) == kStyleSwitch);
    pads = 2;
    for (auto kind : {PadKind::Xbox, PadKind::PlayStation, PadKind::Switch, PadKind::Xbox}) {
        active_kind.store(static_cast<int>(kind));
        assert(resolve_style(config) == (kind == PadKind::Xbox ? kStyleXbox :
               kind == PadKind::PlayStation ? kStylePlayStation : kStyleSwitch));
    }
    pads = 0;
    assert(resolve_style(config) == kStyleSwitch);
    for (int style = 0; style < 3; ++style) {
        config.prompt_style = style;
        assert(resolve_style(config) == style);
    }
}

// Every picture signs every choice differently: a texture is told by it whatever its left edge looks like.
void signatures() {
    std::set<std::array<uint8_t, 16>> seen;
    for (const Picture& s : kPictures)
        for (const Choice& c : {choice(kStyleXbox, false), choice(kStyleXbox, true), choice(kStylePlayStation, false), choice(kStylePlayStation, true),
                                choice(kStyleXbox, true, true), choice(kStylePlayStation, true, true), choice(kStyleSwitch, true, true)}) {
            std::array<uint8_t, 16> b{};
            sign(s, c, b.data());
            for (uint32_t i = 0; i < 16; ++i) assert(alpha(b.data(), i % 4, i / 4) == 0);
            assert(seen.insert(b).second);
        }
}

void which_label() {
    using L = art::Label;
    // By position: the button on the right confirms (Switch A), which an Xbox pad calls B and a PlayStation pad circle.
    assert(labels(kStyleXbox, false)[kA] == L::B && labels(kStyleXbox, false)[kY] == L::X);
    assert(labels(kStyleXbox, true)[kA] == L::A && labels(kStyleXbox, true)[kY] == L::Y);
    assert(labels(kStylePlayStation, false)[kA] == L::Circle && labels(kStylePlayStation, true)[kA] == L::Cross);
    for (bool by_label : {false, true}) {
        const auto x = labels(kStyleXbox, by_label);
        assert(x[kL] == L::LB && x[kR] == L::RB && x[kZL] == L::LT && x[kZR] == L::RT && x[kMinus] == L::View && x[kPlus] == L::Menu);
    }
}

void sheets() {
    for (const Picture& s : kPictures) {
        if (s.only >= 0) continue;
        const Levels game = made_up(s);
        const Levels same = compose(s, game, choice(kStyleSwitch, true));
        for (size_t l = 0; l < game.size(); ++l) assert(same[l].blocks == game[l].blocks);
        const Levels xbox = compose(s, game, choice(kStyleXbox, false)), by_label = compose(s, game, choice(kStyleXbox, true));
        assert(!xbox[0].blocks.empty() && !xbox[1].blocks.empty() && xbox.size() == game.size());
        for (uint32_t l = 0; l < game.size(); ++l) {
            if (xbox[l].blocks.empty()) continue;
            const uint32_t cw = s.cell_w >> l, ch = s.cell_h >> l;
            for (uint32_t by = 0; by < game[l].height / 4; ++by) {
                for (uint32_t bx = 0; bx < game[l].width / 4; ++bx) {
                    const uint32_t col = bx * 4 / cw, row = by * 4 / ch;
                    const bool whole = (bx * 4 + 3) / cw == col && (by * 4 + 3) / ch == row;
                    const bool ours = whole && ((row == 0 && col >= 2 && col < 8) || (row == 1 && col >= 4 && col < 8));
                    const bool changed = std::memcmp(block(xbox[l], bx, by), block(game[l], bx, by), 16) != 0;
                    if (l == 0 && bx == 0 && by == 0) {       // the signature: nothing to see
                        for (uint32_t i = 0; i < 16; ++i) assert(alpha(block(xbox[l], 0, 0), i % 4, i / 4) == 0);
                        continue;
                    }
                    assert(changed == ours);
                    if (!ours || row != 0 || col < 4 || (cw & 3)) continue;
                    // X and Y, A and B change places; by label they stay.
                    const uint32_t other = bx + ((col & 1) ? 0u - cw / 4 : cw / 4);
                    assert(!std::memcmp(block(xbox[l], bx, by), block(game[l], other, by), 16));
                    assert(!std::memcmp(block(by_label[l], bx, by), block(game[l], bx, by), 16));
                }
            }
        }
        // PlayStation: ten different icons, each solid at its rim with a hole somewhere.
        const Levels ps = compose(s, game, choice(kStylePlayStation, false));
        for (int b = 0; b < kButtons; ++b) {
            int low = 255, high = 0;
            for (uint32_t y = 0; y < s.cell_h; ++y)
                for (uint32_t x = 0; x < s.cell_w; ++x) {
                    const uint32_t tx = kColumn[b] * s.cell_w + x, ty = row_of(b) * s.cell_h + y;
                    const int a = alpha(block(ps[0], tx / 4, ty / 4), tx % 4, ty % 4);
                    const float ux = (x + 0.5f - s.disc.x) / s.scale, uy = (y + 0.5f - s.disc.y) / s.scale;
                    if (std::fabs(ux) < 30 && std::fabs(uy) < 30) low = (std::min)(low, a);
                    high = (std::max)(high, a);
                }
            assert(high >= 250 && low <= (s.look.rim > 0 ? 150 : 60));
        }
    }
}

void singles() {
    int n = 0;
    for (const Picture& s : kPictures) {
        for (const Picture& o : kPictures) assert(&s == &o || s.prefix_hash != o.prefix_hash);
        if (s.only < 0) continue;
        ++n;
        const Levels game = made_up(s);
        for (bool by_label : {false, true}) {
            for (Style style : {kStyleXbox, kStylePlayStation}) {
                const Levels out = compose(s, game, choice(style, by_label));
                // A pad that calls the button what the picture already says keeps the game's picture.
                const art::Label want = labels(style, by_label)[s.only];
                const bool same = (s.only == kA && want == art::Label::A) || (s.only == kB && want == art::Label::B);
                assert(same == std::equal(out[0].blocks.begin() + 16, out[0].blocks.end(), game[0].blocks.begin() + 16));
                if (same) continue;
                int low = 255, high = 0, corner = 0;
                for (uint32_t y = 0; y < s.height; ++y)
                    for (uint32_t x = 0; x < s.width; ++x) {
                        const int a = alpha(block(out[0], x / 4, y / 4), x % 4, y % 4);
                        const float ux = (x + 0.5f - s.disc.x) / s.scale, uy = (y + 0.5f - s.disc.y) / s.scale;
                        if (std::fabs(ux) < 30 && std::fabs(uy) < 30) low = (std::min)(low, a);
                        high = (std::max)(high, a);
                        if ((x < 2 || x + 2 >= s.width) && (y < 2 || y + 2 >= s.height)) corner = (std::max)(corner, a);
                    }
                // The shape is solid and fits the picture. The letters are holes, or on a lit picture filled with its light.
                assert(high >= 250 && corner <= 8 && low <= (s.look.rim > 0 ? 255 : 60));
            }
        }
    }
    assert(n == 12);
}

const Picture& picture(const char* name) {
    for (const Picture& p : kPictures)
        if (!std::strcmp(p.name, name)) return p;
    assert(false);
    std::abort();
}

struct Screen {
    const Picture& pic;
    Watcher w;
    explicit Screen(const char* name) : pic(picture(name)), w(pic) { textures.clear(); writes = 0; }
    void load(uint32_t id) {
        const Levels game = made_up(pic);
        games.emplace(hash_of(game), pic.prefix_hash);
        textures[id] = std::make_shared<Storage>(Storage{game, pic.prefix_hash});
    }
    void look() {
        for (const auto& [id, s] : textures) w.found({id, true, w.shape(), s->hash});
        w.looked();
    }
    void settle(Style style, bool by_label) { settle(choice(style, by_label)); }
    void settle(const Choice& c) {
        w.update(c);
        for (int i = 0; w.busy() && i < 2000; ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
            w.update(c);
        }
        assert(!w.busy());
    }
};

// A fight by position while the rest is by label: its A is the button the menus call B, whatever that is on the controller in use.
void fights() {
    int n = 0;
    for (const Picture& s : kPictures) {
        if (!s.fight) continue;
        ++n;
        assert(s.only == kA);
        const Levels game = made_up(s);
        const auto shape = [&](const Levels& l) { return std::vector<uint8_t>(l[0].blocks.begin() + 16, l[0].blocks.end()); };   // without the signature
        assert(shape(compose(s, game, choice(kStyleXbox, true, true))) == shape(compose(s, game, choice(kStyleXbox, false))));             // B
        assert(shape(compose(s, game, choice(kStylePlayStation, true, true))) == shape(compose(s, game, choice(kStylePlayStation, false))));     // circle
        assert(shape(compose(s, game, choice(kStyleSwitch, true, true))) == shape(compose(s, game, choice(kStyleXbox, false))));           // B again
        assert(shape(compose(s, game, choice(kStyleXbox, true))) == shape(game));
    }
    assert(n == 1);
    Screen s("mnu420 A");
    s.load(1);
    s.look();
    const auto game = textures[1]->levels[0].blocks;
    s.settle(choice(kStyleSwitch, true, true));
    assert(writes == 1 && textures[1]->levels[0].blocks != game);
    s.look();
    s.settle(choice(kStyleSwitch, true));
    assert(writes == 2 && textures[1]->levels[0].blocks == game);
}

// Two pictures of one size, one saying A and one saying B: changed, each says what the other did. Each stays what it is.
void look_alikes() {
    Screen a("mnu615 A, lit"), b("mnu623 B, lit");
    a.load(1);
    b.load(2);
    const Levels game_a = textures[1]->levels, game_b = textures[2]->levels;
    auto look = [&] {
        for (const auto& [id, s] : textures) {
            const nxrt::gfx::TexPrefix t{id, true, a.w.shape(), s->hash};
            assert(int{a.w.found(t)} + int{b.w.found(t)} == 1);
        }
        a.w.looked();
        b.w.looked();
        assert(a.w.textures() == 1 && b.w.textures() == 1);
    };
    for (auto [style, by_label] : {std::pair{kStyleXbox, false}, {kStylePlayStation, false}, {kStylePlayStation, true}, {kStyleXbox, true}}) {
        look();
        a.settle(style, by_label);
        b.settle(style, by_label);
        look();
    }
    a.settle(kStyleSwitch, false);
    b.settle(kStyleSwitch, false);
    look();
    for (size_t l = 0; l < game_a.size(); ++l)
        assert(textures[1]->levels[l].blocks == game_a[l].blocks && textures[2]->levels[l].blocks == game_b[l].blocks);
}

void live() {
    for (const char* name : {"icon_button", "mnu403 ZL"}) {
        Screen s(name);
        const Levels game = made_up(s.pic);
        s.load(1);
        s.look();
        s.settle(kStyleSwitch, true);
        assert(writes == 0);                    // the game's own icons: nothing is touched
        s.settle(kStyleXbox, false);
        assert(writes == 1 && textures[1]->levels[0].blocks != game[0].blocks);
        const auto xbox = textures[1]->levels[0].blocks;
        s.look();
        s.settle(kStyleXbox, false);
        assert(writes == 1 && s.w.textures() == 1);
        s.settle(kStylePlayStation, true);
        assert(writes == 2 && textures[1]->levels[0].blocks != xbox);
        s.look();
        s.settle(kStyleXbox, false);
        assert(textures[1]->levels[0].blocks == xbox);

        // The screen closes and opens again: a new texture from the file. What was drawn is used again at once.
        textures.clear();
        s.look();
        assert(s.w.textures() == 0);
        s.load(2);
        s.look();
        s.w.update(choice(kStyleXbox, false));
        assert(textures[2]->levels[0].blocks == xbox);

        // Another texture over the same storage, which holds the changed picture already: back to the game's own through either.
        textures[3] = textures[2];
        textures.erase(2);
        s.look();
        assert(s.w.textures() == 1);
        s.settle(kStyleSwitch, false);
        for (size_t l = 0; l < game.size(); ++l) assert(textures[3]->levels[l].blocks == game[l].blocks);

        s.look();
        assert(s.w.textures() == 1);

        // The game puts something else into the storage: it is not written over, whether a look came between or not.
        s.look();
        textures[3]->hash = 12345;
        const int before = writes;
        s.settle(kStyleXbox, false);
        assert(writes == before && s.w.textures() == 0);
        s.look();
        assert(s.w.textures() == 0);
    }
    // The same before anything was read: nothing foreign is taken for the game's picture.
    Screen s("mnu420 A");
    s.load(1);
    s.look();
    textures[1]->hash = 12345;
    s.settle(kStyleXbox, false);
    assert(writes == 0 && s.w.textures() == 0);
    s.load(2);
    s.look();
    s.settle(kStyleXbox, false);
    assert(writes == 1);
}

}  // namespace

int main() {
    styles();
    which_label();
    signatures();
    sheets();
    singles();
    live();
    look_alikes();
    fights();
    std::puts("prompts: ok");
}
