// SPDX-License-Identifier: GPL-3.0-or-later
// nvn_tex_rim.h ([nvn] smooth_rims): the list, which picture it means, and the blocks of a rim.
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "test_framework.h"

#include "nvn/nvn_tex_rim.h"

NXTEST_GROUP(tex_rim)

namespace {
using namespace nxrt::nvn::be;

// Each block says where it is: its column and its row.
std::vector<uint8_t> numbered(uint32_t w, uint32_t h) {
    const uint32_t bw = (w + 3) / 4, bh = (h + 3) / 4;
    std::vector<uint8_t> b(static_cast<size_t>(bw) * bh * 16);
    for (uint32_t y = 0; y < bh; ++y)
        for (uint32_t x = 0; x < bw; ++x)
            for (uint32_t i = 0; i < 16; ++i) b[(static_cast<size_t>(y) * bw + x) * 16 + i] = static_cast<uint8_t>(i & 1 ? y : x);
    return b;
}

// Every block must come from the nearest one that lies n blocks or more inside.
bool rim_is(const std::vector<uint8_t>& b, uint32_t w, uint32_t h, uint32_t n) {
    const uint32_t bw = (w + 3) / 4, bh = (h + 3) / 4;
    auto in = [n](uint32_t v, uint32_t count) { return v < n ? n : v > count - 1 - n ? count - 1 - n : v; };
    for (uint32_t y = 0; y < bh; ++y)
        for (uint32_t x = 0; x < bw; ++x)
            for (uint32_t i = 0; i < 16; ++i)
                if (b[(static_cast<size_t>(y) * bw + x) * 16 + i] != static_cast<uint8_t>(i & 1 ? in(y, bh) : in(x, bw))) return false;
    return true;
}
}  // namespace

NXTEST(list_reads_pictures_and_leaves_out_the_rest) {
    const auto v = parse_rim_list("640x360:36d39c572e6026e0,none,1280x:12,8x8:,16x16:12z,1280x720:0a");
    REQUIRE(v.size() == 2);
    CHECK(v[0].width == 640 && v[0].height == 360 && v[0].hash == 0x36d39c572e6026e0ull);
    CHECK(v[1].width == 1280 && v[1].height == 720 && v[1].hash == 0x0a);
    CHECK(parse_rim_list("").empty() && parse_rim_list("none").empty());
}

NXTEST(picture_is_known_by_size_and_first_bytes) {
    std::vector<uint8_t> storage(5000, 7);
    uint64_t hash = 0xcbf29ce484222325ull;
    for (int i = 0; i < 4096; ++i) hash = (hash ^ 7) * 0x100000001b3ull;
    char one[64];
    std::snprintf(one, sizeof one, "64x32:%016llx", static_cast<unsigned long long>(hash));
    const auto v = parse_rim_list(one);
    CHECK(rim_listed(v, 64, 32, storage.data(), storage.size()));
    CHECK(!rim_listed(v, 32, 64, storage.data(), storage.size()));
    CHECK(!rim_listed(v, 64, 32, storage.data(), 4095));
    storage[4999] = 1;   // past what is hashed
    CHECK(rim_listed(v, 64, 32, storage.data(), storage.size()));
    storage[4095] = 1;
    CHECK(!rim_listed(v, 64, 32, storage.data(), storage.size()));
}

NXTEST(rim_takes_the_blocks_inside_it) {
    std::vector<uint8_t> b = numbered(640, 360);
    smooth_rim(b.data(), 640, 360, 0);
    CHECK(rim_is(b, 640, 360, 2));
    b = numbered(160, 90);      // half a block at the bottom
    smooth_rim(b.data(), 160, 90, 2);
    CHECK(rim_is(b, 160, 90, 1));
    b = numbered(12, 8);        // too small: nothing is changed
    smooth_rim(b.data(), 12, 8, 5);
    CHECK(rim_is(b, 12, 8, 0));
}
