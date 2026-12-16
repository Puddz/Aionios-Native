// SPDX-License-Identifier: GPL-3.0-or-later
#include "nvn_mirror_ranges.h"
#include <array>
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>

using namespace nxrt::nvn;
int main() {
    // Alternating feedback destinations and a four-byte counter share one watched page.
    std::array<unsigned char, 4096> gpu{}, host{};
    MirrorRanges spans;
    for (unsigned frame = 0; frame < 8; ++frame) {
        const unsigned active = frame % 2 ? 256 : 0;
        const unsigned other = 256 - active;
        const unsigned char value = frame + 1;
        std::fill_n(gpu.begin() + active, 172, value);
        gpu[512] = value;
        host[other + 4] = 100 + frame;
        host[516] = 200 + frame;
        const MirrorRanges writes{{active, active + 128}, {active + 8, active + 16},
                                  {active + 112, active + 172}, {512, 516}};
        assert(cpu_upload_spans(0, 4096, writes, spans) == 176);
        for (auto [lo, hi] : spans) std::copy(host.begin() + lo, host.begin() + hi, gpu.begin() + lo);
        assert(gpu[active] == value && gpu[active + 171] == value);
        assert(gpu[other + 4] == 100 + frame && gpu[512] == value && gpu[516] == 200 + frame);
        host = gpu;  // completed write-back
        host[active + 42] = 99;
        assert(cpu_upload_spans(active + 42, active + 43, {}, spans) == 0);
        for (auto [lo, hi] : spans) std::copy(host.begin() + lo, host.begin() + hi, gpu.begin() + lo);
        assert(gpu[active + 41] == value && gpu[active + 42] == 99 && gpu[active + 43] == value);
    }
    assert(cpu_upload_spans(16, 48, {{0, 24}, {24, 50}}, spans) == 32 && spans.empty());
    assert(cpu_upload_spans(16, 48, {{0, 16}, {48, 64}}, spans) == 0);
    assert((spans == MirrorRanges{{16, 48}}));
}
