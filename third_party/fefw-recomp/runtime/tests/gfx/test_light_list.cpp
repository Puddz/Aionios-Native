// SPDX-License-Identifier: GPL-3.0-or-later
// nxrt::nvn::light_mask_from_list (nvn_spirv_light_list.h): against a shader written for this test, whose added instructions are worked out here for
// made-up lists, and against the shader cache of Xenoblade Chronicles 3. That cache is game-derived data: it is read at run time from the folder in
// NXTEST_XC3_SPIRV (a cache's spirv folder) and never copied into the repository. The case that needs it skips when it is not set.
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <system_error>
#include <vector>

#include "test_framework.h"

#include "light_list_spirv.inc"
#include "nvn/nvn_spirv_light_list.h"

NXTEST_GROUP(light_list)

namespace {

namespace fs = std::filesystem;
enum : uint32_t { kConstant = 43, kConstruct = 80, kExtract = 81, kImageRead = 98, kBitcast = 124, kSelect = 169, kNotEqual = 171, kShiftRight = 194,
                  kShiftLeft = 196, kOr = 197, kAnd = 199, kBitCount = 205 };

std::vector<uint32_t> plain() { return {std::begin(kLightListSpv), std::end(kLightListSpv)}; }

int count(const std::vector<uint32_t>& w, uint32_t op) {
    int n = 0;
    for (size_t i = 5; i < w.size() && (w[i] >> 16); i += w[i] >> 16) n += (w[i] & 0xffffu) == op;
    return n;
}

// What the shader goes on with as the image's value, for a texel (numbers, flags) of the list: the instructions from the image read to the vector built in
// its place. ~0 when one of them is not expected there.
uint32_t value_for(const std::vector<uint32_t>& w, uint32_t result, uint32_t numbers, uint32_t flags) {
    std::map<uint32_t, uint32_t> v;
    uint32_t texel = 0;
    for (size_t i = 5; i < w.size() && (w[i] >> 16); i += w[i] >> 16) {
        const uint32_t op = w[i] & 0xffffu;
        const uint32_t* a = &w[i];
        if (op == kConstant) v[a[2]] = a[3];
        if (op == kImageRead) { texel = a[2]; continue; }
        if (!texel) continue;
        if (op == kExtract && a[3] == texel) v[a[2]] = a[4] == 0 ? numbers : a[4] == 1 ? flags : ~0u;
        else if (op == kBitcast) v[a[2]] = v[a[3]];
        else if (op == kShiftRight) v[a[2]] = v[a[3]] >> v[a[4]];
        else if (op == kShiftLeft) v[a[2]] = v[a[3]] << v[a[4]];
        else if (op == kAnd) v[a[2]] = v[a[3]] & v[a[4]];
        else if (op == kOr) v[a[2]] = v[a[3]] | v[a[4]];
        else if (op == kNotEqual) v[a[2]] = v[a[3]] != v[a[4]];
        else if (op == kSelect) v[a[2]] = v[a[3]] ? v[a[4]] : v[a[5]];
        else if (op == kConstruct) return a[2] == result ? v[a[3]] : ~0u;
        else return ~0u;
    }
    return ~0u;
}

// The mask as the replay's own shader derives it (earlyz_mask.comp).
uint32_t mask_of(uint32_t numbers, uint32_t flags) {
    uint32_t m = 0;
    for (int k = 0; k < 4; ++k)
        if ((flags >> (8 * k)) & 255) m |= 1u << ((numbers >> (8 * k)) & 31);
    return m;
}

uint32_t read_result(const std::vector<uint32_t>& w) {
    for (size_t i = 5; i < w.size() && (w[i] >> 16); i += w[i] >> 16)
        if ((w[i] & 0xffffu) == kImageRead) return w[i + 2];
    return 0;
}

}  // namespace

NXTEST(the_list_gives_the_mask) {
    std::vector<uint32_t> w = plain();
    const uint32_t result = read_result(w);
    REQUIRE(result != 0);
    REQUIRE(nxrt::nvn::light_mask_from_list(w));
    CHECK_EQ(count(w, kImageRead), 1);
    CHECK_EQ(count(w, kBitCount), 2);           // the shader's own arithmetic stays
    CHECK(w[3] > plain()[3]);
    const uint32_t lists[][2] = {{0, 0}, {5, 0xff}, {0, 0xff}, {0x00000301, 0x0000ffff}, {0x00030001, 0x00ffffff}, {0x1f1e0201, 0xffffffff},
                                 {0x04030201, 0x03000100}, {0x25, 0x01}, {0x07070707, 0xff00ff00}, {0xffffffff, 0x80000000}};
    for (const auto& l : lists) CHECK_EQ(value_for(w, result, l[0], l[1]), mask_of(l[0], l[1]));
}

NXTEST(leaves_other_shaders_alone) {
    std::vector<uint32_t> w = plain();
    w.resize(w.size() - 3);                     // in the middle of an instruction
    w.back() = 0;
    std::vector<uint32_t> before = w;
    CHECK(!nxrt::nvn::light_mask_from_list(w));
    CHECK(w == before);
    std::vector<uint32_t> none;
    CHECK(!nxrt::nvn::light_mask_from_list(none));
    w = plain();                                // one bit count only: not a light
    for (size_t i = 5; i < w.size() && (w[i] >> 16); i += w[i] >> 16)
        if ((w[i] & 0xffffu) == kBitCount) { w[i] = (w[i] & 0xffff0000u) | kBitcast; break; }
    before = w;
    CHECK(!nxrt::nvn::light_mask_from_list(w));
    CHECK(w == before);
    w = plain();                                // the second component of the image is looked at as well
    const uint32_t result = read_result(w);
    for (size_t i = 5; i < w.size() && (w[i] >> 16); i += w[i] >> 16)
        if ((w[i] & 0xffffu) == kExtract && w[i + 3] == result) w[i + 4] = 1;
    before = w;
    CHECK(!nxrt::nvn::light_mask_from_list(w));
    CHECK(w == before);
}

NXTEST(xc3_cache_counts) {
    const char* d = std::getenv("NXTEST_XC3_SPIRV");
    std::error_code ec;
    if (!d || !*d || !fs::is_directory(d, ec)) {
        nxtest::skip("NXTEST_XC3_SPIRV not set");
        return;
    }
    int all = 0, hits = 0, wrong = 0;
    for (const auto& ent : fs::directory_iterator(d, ec)) {
        if (ent.path().extension() != ".spv") continue;
        std::ifstream f(ent.path(), std::ios::binary | std::ios::ate);
        std::vector<uint32_t> w(static_cast<size_t>(f.tellg()) / 4);
        f.seekg(0);
        f.read(reinterpret_cast<char*>(w.data()), static_cast<std::streamsize>(w.size() * 4));
        ++all;
        const uint32_t result = read_result(w);
        if (!nxrt::nvn::light_mask_from_list(w)) continue;
        ++hits;
        wrong += value_for(w, result, 0x1f1e0201, 0xff00ffff) != mask_of(0x1f1e0201, 0xff00ffff);
    }
    std::printf("  light_list: %d of %d shaders\n", hits, all);
    CHECK(hits > 0);
    CHECK_EQ(wrong, 0);
}
