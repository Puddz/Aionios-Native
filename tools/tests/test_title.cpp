// SPDX-License-Identifier: GPL-3.0-or-later
// The title screen's ribbon (xc3/src/xc3_title.h) against a made-up runtime: which textures it changes, to what, and back.
#define NOMINMAX
#include "../../xc3/src/xc3_title.h"
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cstdio>
#include <map>

namespace {
using xc3::title::detail::Levels;
struct Texture {
    Levels levels;
    bool uploaded = true;
};
std::map<uint32_t, Texture> textures;
int writes = 0, patches = 0;
}  // namespace

namespace nxrt {
void logf(LogLevel, const char *, const char *, ...) {}
bool log_enabled(LogLevel) { return false; }
std::string config_get_str(const char *, const char *, const char *def) { return def; }
namespace gfx {
std::vector<TexPrefix> texture_hash_prefixes(const TexShape *, size_t, size_t, const std::vector<uint64_t> *skip) {
    std::vector<TexPrefix> out;
    for (const auto &[id, t] : textures) {
        TexPrefix p;
        p.id = id;
        p.uploaded = t.uploaded;
        if (!std::binary_search(skip->begin(), skip->end(), p.key())) out.push_back(p);
    }
    return out;
}
bool texture_read_bc7_levels(uint32_t id, std::vector<Bc7Level> *levels, bool whole) {
    assert(whole);
    if (!textures.count(id)) return false;
    *levels = textures[id].levels;
    return true;
}
bool texture_write_bc7_levels(uint32_t id, const std::vector<Bc7Level> &levels) {
    if (!textures.count(id)) return false;
    textures[id].levels = levels;
    ++writes;
    return true;
}
// As the real one: every texture whose strip matches is changed there.
int texture_patch_bc7_matching(const Bc7Match &m, const uint8_t *rgba, std::vector<uint32_t> *) {
    int n = 0;
    for (auto &[id, t] : textures) {
        if (xc3::title::detail::strip_hash(t.levels, m) != m.hash) continue;
        for (uint32_t y = m.y / 4; y < (m.y + m.h) / 4; ++y)
            std::memset(&t.levels[0].blocks[(size_t{y} * (m.width / 4) + m.x / 4) * 16], rgba[0] | 1, size_t{m.w / 4} * 16);
        ++n;
    }
    patches += n;
    return n;
}
}  // namespace gfx
}  // namespace nxrt

using namespace xc3::title;
using namespace xc3::title::detail;

namespace {
// A picture of that size, every block different.
Levels made_up(uint32_t seed) {
    Levels out;
    uint32_t n = seed << 20;
    for (uint32_t w = kWidth, h = kHeight; w || h; w /= 2, h /= 2) {
        nxrt::gfx::Bc7Level l;
        l.width = (std::max(w, 1u) + 3) & ~3u;
        l.height = (std::max(h, 1u) + 3) & ~3u;
        l.blocks.resize(static_cast<size_t>(l.width / 4) * (l.height / 4) * 16);
        for (size_t i = 0; i < l.blocks.size(); i += 16, ++n) std::memcpy(&l.blocks[i], &n, 4);
        out.push_back(std::move(l));
    }
    return out;
}
bool same(const Levels &a, const Levels &b) {
    if (a.size() != b.size()) return false;
    for (size_t l = 0; l < a.size(); ++l)
        if (a[l].blocks != b[l].blocks) return false;
    return true;
}
}  // namespace

int main() {
    assert(banner_of("aionios") == kAionios && banner_of("switch2") == kSwitch2 && banner_of("none") == kNone);
    assert(banner_of("") == kAionios && banner_of("something else") == kAionios);

    for (const Ribbon &r : kRibbons) {
        // The strip lies in the ribbon, on whole blocks down to a quarter of the size, and the letters lie in the strip.
        assert(!((r.strip.x | r.strip.y | r.strip.w | r.strip.h) % 16) && !(r.top % 32));
        assert(r.strip.width == kWidth && r.strip.height == kHeight && r.strip.y >= r.top);
        assert(r.strip.x + r.strip.w <= kWidth && r.strip.y + r.strip.h <= kHeight);
        assert(r.x >= 0 && r.y >= 0 && r.x + r.w <= static_cast<int>(r.strip.w) && r.y + r.h <= static_cast<int>(r.strip.h));
        const auto px = lettering(r);
        assert(px.size() == size_t{r.strip.w} * r.strip.h * 4);
        size_t white = 0;
        for (size_t i = 0; i < px.size(); i += 4) {
            assert(px[i + 3] == 255 && px[i] >= 180 && px[i + 1] == px[i + 2]);
            white += px[i + 1] > 200;
        }
        assert(white > px.size() / 4 / 8 && white < px.size() / 4 / 2);
        assert(px[1] == 0 && px[px.size() - 3] == 0);       // the corners are plain red
    }

    // Without the ribbon: everything above it is kept, everything below is a transparent block, on every level.
    const Levels whole = made_up(1), bare = without_ribbon(whole, 192);
    assert(whole.size() == bare.size());
    for (size_t l = 0; l < whole.size(); ++l) {
        const size_t row = size_t{whole[l].width / 4} * 16, from = ((192u >> l) / 4) * row;
        assert(std::equal(whole[l].blocks.begin(), whole[l].blocks.begin() + from, bare[l].blocks.begin()));
        for (size_t i = from; i < bare[l].blocks.size(); ++i) assert(bare[l].blocks[i] == (i % 16 ? 0 : 0x40));
    }

    // A picture that is none of the game's (a mod's) is left alone, whatever the choice.
    Watcher real;
    textures[1] = {whole};
    for (Banner b : {kAionios, kNone, kSwitch2}) {
        real.look();
        real.update(b);
    }
    assert(!writes && !patches && same(textures[1].levels, whole));
    real.look();
    real.update(kNone);
    assert(!real.bare());                               // so a mod's logo keeps its size

    // Pictures the watcher knows, one for each ribbon.
    Ribbons ribbons = kRibbons;
    std::array<Levels, 3> game;
    for (uint32_t r = 0; r < 3; ++r) {
        game[r] = made_up(r + 2);
        ribbons[r].strip.hash = strip_hash(game[r], ribbons[r].strip);
    }
    Watcher w(ribbons);
    const auto choose = [&](Banner b) { w.look(); w.update(b); };
    for (uint32_t r = 0; r < 3; ++r) {
        const uint32_t id = 10 + r;
        const int before = patches;
        textures[id] = {game[r], false};
        choose(kAionios);
        assert(same(textures[id].levels, game[r]));     // not drawn yet: the game may still be filling it
        textures[id].uploaded = true;
        choose(kAionios);
        const Levels ours = textures[id].levels;
        assert(patches == before + 1 && !same(ours, game[r]));
        choose(kSwitch2);
        assert(same(textures[id].levels, game[r]) && !w.bare());
        choose(kNone);
        assert(w.bare());
        assert(same(textures[id].levels, without_ribbon(game[r], ribbons[r].top)));
        const int written = writes;
        choose(kNone);
        assert(writes == written);                      // nothing to do
        choose(kAionios);
        assert(same(textures[id].levels, ours) && patches == before + 1);   // made once
        choose(kNone);

        // Back on the title screen: a new texture, over the storage as it was left or loaded again from the game's file.
        textures[id + 10] = {textures[id].levels};
        textures[id + 20] = {game[r]};
        textures.erase(id);
        choose(kSwitch2);
        assert(same(textures[id + 10].levels, game[r]) && same(textures[id + 20].levels, game[r]));
        choose(kNone);

        // The game puts another picture into that storage: it is not written over.
        textures[id + 10].levels = whole;
        choose(kAionios);
        assert(same(textures[id + 10].levels, whole) && same(textures[id + 20].levels, ours));
        textures.erase(id + 10);
        textures.erase(id + 20);
    }

    // Without the ribbon first, then with the port's: the lettering goes over the game's own picture, not over the bare one.
    Watcher late(ribbons);
    textures[50] = {game[0]};
    late.look(); late.update(kNone);
    late.look(); late.update(kAionios);
    assert(strip_hash(textures[50].levels, ribbons[0].strip) != ribbons[0].strip.hash);
    assert(textures[50].levels[0].blocks.back() == game[0][0].blocks.back() && textures[50].levels[1].blocks == game[0][1].blocks);
    // The game's own logo is known before it is drawn: its place is right from the first frame. A mod's is never taken for it.
    textures.clear();
    Watcher soon(ribbons);
    soon.look(); soon.update(kNone);
    assert(!soon.waiting(false) && soon.waiting(true) && !soon.bare());     // nothing there yet
    textures[60] = {whole, false};                                          // still being filled
    soon.look(); soon.update(kNone);
    assert(soon.waiting(true) && !soon.bare());
    textures[60].levels = game[1];
    soon.look(); soon.update(kNone);
    assert(!soon.waiting(true) && soon.bare() && same(textures[60].levels, game[1]));
    soon.update(kAionios);
    assert(!soon.bare());
    textures[60].uploaded = true;
    soon.look(); soon.update(kNone);
    assert(!soon.waiting(true) && soon.bare() && same(textures[60].levels, without_ribbon(game[1], ribbons[1].top)));
    textures.clear();
    soon.look(); soon.update(kAionios); soon.update(kNone);
    assert(!soon.waiting(false) && soon.waiting(true));                     // the next title screen
    textures[61] = {whole, false};
    soon.look(); soon.update(kNone);
    assert(soon.waiting(true) && !soon.bare());
    textures[61].uploaded = true;
    soon.look(); soon.update(kNone);
    assert(!soon.waiting(true) && !soon.bare());

    std::puts("title: ok");
}
