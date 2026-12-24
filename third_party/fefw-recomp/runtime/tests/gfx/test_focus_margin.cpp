// SPDX-License-Identifier: GPL-3.0-or-later
// nxrt::nvn::focus_margin (nvn_spirv_focus_margin.h): against a shader written for this test, and against the shader cache of Xenoblade
// Chronicles 3. That cache is game-derived data: it is read at run time from the folder in NXTEST_XC3_SPIRV (a cache's spirv folder) and
// never copied into the repository. The case that needs it skips when it is not set.
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>
#include <vector>

#include "test_framework.h"

#include "focus_margin_spirv.inc"
#include "nvn/nvn_spirv_focus_margin.h"

NXTEST_GROUP(focus_margin)

namespace {

namespace fs = std::filesystem;
const char* kSpirvVal = "C:\\VulkanSDK\\1.4.363.0\\Bin\\spirv-val.exe";

std::vector<uint32_t> test_shader() { return {std::begin(kFocusMarginSpv), std::end(kFocusMarginSpv)}; }

// True, or spirv-val is not on this machine.
bool valid(const std::vector<uint32_t>& w) {
    std::error_code ec;
    if (!fs::is_regular_file(kSpirvVal, ec)) return true;
    const char* temp = std::getenv("TEMP");
    const fs::path tmp = fs::path(temp ? temp : ".") / "nxrt_focus_margin.spv";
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

// The sum whose sign is turned gets max(c[0].y, -0.2) in place of c[0].y; the other sum stays.
NXTEST(only_the_margin_behind_the_measured_point_is_held) {
    const std::vector<uint32_t> in = test_shader();
    std::vector<uint32_t> w = in;
    REQUIRE(nxrt::nvn::focus_margin(w, 0.2f));
    CHECK_EQ(w.size(), in.size() + 4 + 7);
    CHECK_EQ(w[3], in[3] + 2);
    const uint32_t limit = in[3], held = in[3] + 1;
    int constants = 0, maxima = 0, sums = 0, others = 0;
    for (size_t i = 5; i < w.size(); i += w[i] >> 16) {
        const uint32_t op = w[i] & 0xffffu;
        if (op == 43 && w[i + 2] == limit) { ++constants; CHECK_EQ(w[i + 3], 0xbe4ccccdu); }   // -0.2
        if (op == 12 && w[i + 2] == held) { ++maxima; CHECK_EQ(w[i + 4], 40u); CHECK_EQ(w[i + 6], limit); }
        if (op == 12 && w[i + 4] == 50) ++(w[i + 7] == held ? sums : others);
    }
    CHECK_EQ(constants, 1);
    CHECK_EQ(maxima, 1);
    CHECK_EQ(sums, 1);
    CHECK_EQ(others, 1);
    CHECK(valid(w));
}

// Another stage, or without the limit of 100,000 m: not the pass this is for.
NXTEST(leaves_other_shaders_alone) {
    std::vector<uint32_t> vertex = test_shader(), nearer = test_shader();
    for (size_t i = 5; i < vertex.size(); i += vertex[i] >> 16) {
        if ((vertex[i] & 0xffffu) == 15) vertex[i + 1] = 0;
        if ((nearer[i] & 0xffffu) == 43 && nearer[i + 3] == 0x47c35000u) nearer[i + 3] = 0x47c35001u;
    }
    for (std::vector<uint32_t>* w : {&vertex, &nearer}) {
        const std::vector<uint32_t> before = *w;
        CHECK(!nxrt::nvn::focus_margin(*w, 0.2f));
        CHECK(*w == before);
    }
}

NXTEST(refuses_broken_words) {
    std::vector<uint32_t> w = test_shader();
    w.resize(w.size() - 3);
    w.back() = 0;
    const std::vector<uint32_t> before = w;
    CHECK(!nxrt::nvn::focus_margin(w, 0.2f));
    CHECK(w == before);
    std::vector<uint32_t> none;
    CHECK(!nxrt::nvn::focus_margin(none, 0.2f));
}

NXTEST(xc3_cache_counts) {
    const char* d = std::getenv("NXTEST_XC3_SPIRV");
    std::error_code ec;
    if (!d || !*d || !fs::is_directory(d, ec)) {
        nxtest::skip("NXTEST_XC3_SPIRV not set");
        return;
    }
    int tried = 0, hits = 0, bad = 0;
    for (const auto& ent : fs::directory_iterator(d, ec)) {
        if (ent.path().extension() != ".spv") continue;
        std::ifstream f(ent.path(), std::ios::binary | std::ios::ate);
        std::vector<uint32_t> w(static_cast<size_t>(f.tellg()) / 4);
        f.seekg(0);
        f.read(reinterpret_cast<char*>(w.data()), static_cast<std::streamsize>(w.size() * 4));
        ++tried;
        if (!nxrt::nvn::focus_margin(w, 0.2f)) continue;
        ++hits;
        bad += !valid(w);
        std::printf("  focus_margin: %s\n", ent.path().stem().string().c_str());
    }
    std::printf("  focus_margin: %d of %d shaders\n", hits, tried);
    CHECK_EQ(bad, 0);
    CHECK_EQ(hits, 1);
}
