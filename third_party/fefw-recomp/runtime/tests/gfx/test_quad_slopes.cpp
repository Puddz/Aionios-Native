// SPDX-License-Identifier: GPL-3.0-or-later
// nxrt::nvn::quad_slopes (nvn_spirv_quad_slope.h): against two shaders written for this test, and against the shader cache of Xenoblade
// Chronicles 3. That cache is game-derived data: it is read at run time from the folder in NXTEST_XC3_SPIRV (a cache's spirv folder) and
// never copied into the repository. The case that needs it skips when it is not set.
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <system_error>
#include <vector>

#include "test_framework.h"

#include "quad_slopes_spirv.inc"
#include "nvn/nvn_spirv_quad_slope.h"

NXTEST_GROUP(quad_slopes)

namespace {

namespace fs = std::filesystem;
const char* kSpirvVal = "C:\\VulkanSDK\\1.4.363.0\\Bin\\spirv-val.exe";
enum : uint32_t { kEntryPoint = 15, kConstant = 43, kCall = 57, kAdd = 129, kSlopeX = 210, kSlopeY = 211, kShuffle = 345 };

std::vector<uint32_t> plain() { return {std::begin(kQuadSlopesSpv), std::end(kQuadSlopesSpv)}; }
std::vector<uint32_t> handed_on() { return {std::begin(kQuadSlopesHandedOnSpv), std::end(kQuadSlopesHandedOnSpv)}; }

int count(const std::vector<uint32_t>& w, uint32_t op) {
    int n = 0;
    for (size_t i = 5; i < w.size() && (w[i] >> 16); i += w[i] >> 16) n += (w[i] & 0xffffu) == op;
    return n;
}

// True, or spirv-val is not on this machine.
bool valid(const std::vector<uint32_t>& w) {
    std::error_code ec;
    if (!fs::is_regular_file(kSpirvVal, ec)) return true;
    const char* temp = std::getenv("TEMP");
    const fs::path tmp = fs::path(temp ? temp : ".") / "nxrt_quad_slopes.spv";
    {
        std::ofstream f(tmp, std::ios::binary);
        f.write(reinterpret_cast<const char*>(w.data()), static_cast<std::streamsize>(w.size() * 4));
    }
    const std::string cmd = std::string("\"\"") + kSpirvVal + "\" --target-env vulkan1.3 \"" + tmp.string() + "\"\"";
    const bool ok = std::system(cmd.c_str()) == 0;
    fs::remove(tmp, ec);
    return ok;
}

}  // namespace

NXTEST(both_differences_become_derivatives) {
    std::vector<uint32_t> w = plain();
    CHECK_EQ(count(w, kCall), 2);
    CHECK_EQ(count(w, kAdd), 2);
    REQUIRE(nxrt::nvn::quad_slopes(w));
    CHECK_EQ(count(w, kCall), 0);       // the shuffle's function is left, and nobody calls it
    CHECK_EQ(count(w, kAdd), 0);
    CHECK_EQ(count(w, kSlopeX), 1);
    CHECK_EQ(count(w, kSlopeY), 1);
    CHECK(valid(w));
    const std::vector<uint32_t> once = w;
    CHECK(!nxrt::nvn::quad_slopes(w));
    CHECK(w == once);
}

// The value of the pixel beside goes to the picture as well: that call has to stay, its difference does not.
NXTEST(a_neighbour_that_is_read_again_stays) {
    std::vector<uint32_t> w = handed_on();
    REQUIRE(nxrt::nvn::quad_slopes(w));
    CHECK_EQ(count(w, kCall), 1);
    CHECK_EQ(count(w, kAdd), 0);
    CHECK_EQ(count(w, kSlopeX), 1);
    CHECK_EQ(count(w, kSlopeY), 1);
    CHECK(valid(w));
}

// Another stage, another pattern of signs, another neighbour, another block: not the difference this is for.
NXTEST(leaves_other_shaders_alone) {
    std::vector<uint32_t> vertex = plain();
    for (size_t i = 5; i < vertex.size(); i += vertex[i] >> 16)
        if ((vertex[i] & 0xffffu) == kEntryPoint) vertex[i + 1] = 0;
    CHECK(!nxrt::nvn::quad_slopes(vertex));
    for (const auto& [from, to] : {std::pair<uint32_t, uint32_t>{0x66, 0x99}, {0x5a, 0xa5}, {0x1c03, 0x1c07}}) {
        std::vector<uint32_t> w = plain();
        int changed = 0;
        for (size_t i = 5; i < w.size(); i += w[i] >> 16)
            if ((w[i] & 0xffffu) == kConstant && w[i + 3] == from) { w[i + 3] = to; ++changed; }
        REQUIRE(changed >= 1);
        const std::vector<uint32_t> before = w;
        CHECK(!nxrt::nvn::quad_slopes(w));
        CHECK(w == before);
    }
}

NXTEST(refuses_broken_words) {
    std::vector<uint32_t> w = plain();
    w.resize(w.size() - 4);             // in the middle of an instruction
    const std::vector<uint32_t> before = w;
    CHECK(!nxrt::nvn::quad_slopes(w));
    CHECK(w == before);
    std::vector<uint32_t> none;
    CHECK(!nxrt::nvn::quad_slopes(none));
}

// Every fragment shader of the cache that shuffles is changed; spirv-val looks at one in fifty.
NXTEST(xc3_cache_counts) {
    const char* d = std::getenv("NXTEST_XC3_SPIRV");
    std::error_code ec;
    if (!d || !*d || !fs::is_directory(d, ec)) {
        nxtest::skip("NXTEST_XC3_SPIRV not set");
        return;
    }
    int tried = 0, shuffle = 0, hits = 0, bad = 0;
    for (const auto& ent : fs::directory_iterator(d, ec)) {
        if (ent.path().extension() != ".spv") continue;
        std::ifstream f(ent.path(), std::ios::binary | std::ios::ate);
        std::vector<uint32_t> w(static_cast<size_t>(f.tellg()) / 4);
        f.seekg(0);
        f.read(reinterpret_cast<char*>(w.data()), static_cast<std::streamsize>(w.size() * 4));
        ++tried;
        bool fragment = false;
        for (size_t i = 5; i < w.size() && (w[i] >> 16); i += w[i] >> 16)
            if ((w[i] & 0xffffu) == kEntryPoint) { fragment = w[i + 1] == 4; break; }
        shuffle += fragment && count(w, kShuffle) > 0;
        if (nxrt::nvn::quad_slopes(w) && ++hits % 50 == 0) bad += !valid(w);
    }
    std::printf("  quad_slopes: %d of %d shaders, %d fragment shaders shuffle\n", hits, tried, shuffle);
    CHECK_EQ(bad, 0);
    CHECK(hits > 0);
    CHECK_EQ(hits, shuffle);
}
