// SPDX-License-Identifier: GPL-3.0-or-later
#include "../../xc3/src/xc3_prompts.h"
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>

namespace {
size_t pads = 0;
std::array<std::vector<uint8_t>, 4> cells;
}
namespace nxrt {
void logf(LogLevel, const char*, const char*, ...) {}
namespace input {
size_t gamepad_count() { return pads; }
}
namespace gfx {
bool texture_read_bc7_mip_blocks(uint32_t, uint32_t x, uint32_t, uint32_t w, uint32_t, std::vector<uint8_t>* data) {
    *data = cells.at(x / w - 4);
    return true;
}
bool texture_write_bc7_mip_blocks(uint32_t, uint32_t x, uint32_t, uint32_t w, uint32_t, const uint8_t* data, size_t n) {
    cells.at(x / w - 4).assign(data, data + n);
    return true;
}
}
}

int main() {
    using namespace xc3::prompts::detail;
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
    for (const auto& spec : kAtlases) {
        for (int reload = 0; reload < 2; ++reload) {
            TrackedAtlas atlas;
            atlas.tex_id = 1 + reload;
            for (int i = 0; i < 4; ++i) cells[i].assign(16, uint8_t(i + reload * 4));
            const auto original = cells;
            assert(apply_atlas(spec, atlas, kStyleXbox, false));
            for (int i = 0; i < 4; ++i) assert(cells[i] == original[i ^ 1]);
            assert(apply_atlas(spec, atlas, kStylePlayStation, false));
            const auto positional = cells;
            for (int i = 0; i < 4; ++i) {
                assert(cells[i].size() >= spec.cell * spec.cell);
                for (int j = 0; j < i; ++j) assert(cells[i] != cells[j]);
            }
            assert(apply_atlas(spec, atlas, kStylePlayStation, true));
            for (int i = 0; i < 4; ++i) assert(cells[i] == positional[i ^ 1]);
            assert(apply_atlas(spec, atlas, kStyleXbox, true) && cells == original);
            assert(apply_atlas(spec, atlas, kStyleXbox, false));
            assert(apply_atlas(spec, atlas, kStyleSwitch, false) && cells == original);
        }
    }
}
