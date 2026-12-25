// SPDX-License-Identifier: GPL-3.0-or-later
// nxrt::nvn::exact_depth (nvn_spirv_exact_depth.h): against a shader written for this test, and against the shader cache of Xenoblade
// Chronicles 3. That cache is game-derived data: it is read at run time from the folder in NXTEST_XC3_SPIRV (a cache's spirv folder) and
// never copied into the repository. The case that needs it skips when it is not set.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <random>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include "test_framework.h"

#include "exact_depth_spirv.inc"
#include "nvn/nvn_spirv_exact_depth.h"

NXTEST_GROUP(exact_depth)

namespace {

namespace fs = std::filesystem;
const char* kSpirvVal = "C:\\VulkanSDK\\1.4.363.0\\Bin\\spirv-val.exe";
constexpr nxrt::nvn::DepthPlanes kPlanes[] = {{0.1f, 40000.0f}, {0.1f, 80000.0f}};

std::vector<uint32_t> test_shader() { return {std::begin(kExactDepthSpv), std::end(kExactDepthSpv)}; }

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
    const fs::path tmp = fs::path(temp ? temp : ".") / "nxrt_exact_depth.spv";
    {
        std::ofstream f(tmp, std::ios::binary);
        f.write(reinterpret_cast<const char*>(w.data()), static_cast<std::streamsize>(w.size() * 4));
    }
    const std::string cmd = std::string("\"\"") + kSpirvVal + "\" --target-env vulkan1.3 \"" + tmp.string() + "\"\"";
    const bool ok = std::system(cmd.c_str()) == 0;
    fs::remove(tmp, ec);
    return ok;
}

// What the added instructions work out, in the same order.
float exact_z(float z, float w, float tolerance) {
    float off = 0;
    bool first = true;
    for (const auto& p : kPlanes) {
        const double n = p.near_plane, f = p.far_plane;
        const float d = (w + std::fma(w, float(2 * n / (f - n)), float(-2 * f * n / (f - n)))) - z;
        if (first || std::fabs(d) <= std::fabs(off)) off = d;
        first = false;
    }
    return z + off * (std::fabs(off) <= w * tolerance ? 1.0f : 0.0f);
}

}  // namespace

NXTEST(z_is_stored_once_more_before_every_return) {
    const std::vector<uint32_t> in = test_shader();
    std::vector<uint32_t> w = in;
    REQUIRE(nxrt::nvn::exact_depth(w, kPlanes, 2, 1e-6f));
    CHECK_EQ(count(in, 253), 2);
    CHECK_EQ(count(w, 253), 2);
    CHECK_EQ(count(w, 62), count(in, 62) + 2);
    CHECK_EQ(count(w, 65), count(in, 65) + 4);
    CHECK(valid(in));
    CHECK(valid(w));
}

NXTEST(only_the_rounding_goes) {
    std::mt19937 rng(7);
    std::uniform_real_distribution<double> far_away(300.0, 5000.0), noise(-3.0, 3.0);
    double before = 0, after = 0;
    for (int i = 0; i < 20000; ++i) {
        const double dist = far_away(rng), a = 40000.1 / 39999.9, b = -2 * 40000.0 * 0.1 / 39999.9;
        const float w = float(dist), step = std::nextafter(w, 1e9f) - w;
        const float z = float(double(w) * a + b + noise(rng) * step), fixed = exact_z(z, w, 1e-6f);
        const double want = double(w) * a + b;
        before = std::max(before, std::fabs(z - want) / step);
        after = std::max(after, std::fabs(fixed - want) / step);
        CHECK(std::fabs(fixed - z) <= w * 1e-6f);
    }
    CHECK(before > 2.5);
    CHECK(after < 0.6);
    // other cameras keep their z: a near plane of 1 m, one of 39 cm, a flat projection, the far plane at 20 km
    for (const double w : {5.0, 60.0, 1200.0}) {
        for (const auto& [n, f] : {std::pair{1.0, 40000.0}, std::pair{0.39, 40000.0}, std::pair{0.1, 200.0}}) {
            const float z = float(w * (f + n) / (f - n) - 2 * f * n / (f - n));
            CHECK_EQ(exact_z(z, float(w), 1e-6f), z);
        }
    }
    for (const float z : {-1.0f, 0.0f, 0.25f, 0.9f, 1.0f}) CHECK_EQ(exact_z(z, 1.0f, 1e-6f), z);
}

NXTEST(other_shaders_are_left_alone) {
    std::vector<uint32_t> w = test_shader();
    for (size_t i = 5; i < w.size(); i += w[i] >> 16)
        if ((w[i] & 0xffffu) == 15) w[i + 1] = 4;            // a fragment shader
    const std::vector<uint32_t> fragment = w;
    CHECK(!nxrt::nvn::exact_depth(w, kPlanes, 2, 1e-6f));
    CHECK(w == fragment);
    w = test_shader();
    CHECK(!nxrt::nvn::exact_depth(w, kPlanes, 0, 1e-6f));
    CHECK(w == test_shader());
    std::vector<uint32_t> none;
    CHECK(!nxrt::nvn::exact_depth(none, kPlanes, 2, 1e-6f));
    w.resize(w.size() / 2);
    nxrt::nvn::exact_depth(w, kPlanes, 2, 1e-6f);           // cut short: no crash
}

NXTEST(every_vertex_shader_of_the_game_with_a_camera) {
    const char* dir = std::getenv("NXTEST_XC3_SPIRV");
    std::error_code ec;
    if (!dir || !*dir || !fs::is_directory(dir, ec)) {
        nxtest::skip("NXTEST_XC3_SPIRV not set");
        return;
    }
    int tried = 0, hits = 0, bad = 0;
    for (const auto& ent : fs::directory_iterator(dir)) {
        if (ent.path().extension() != ".spv") continue;
        std::ifstream f(ent.path(), std::ios::binary);
        std::vector<uint32_t> w(size_t(ent.file_size()) / 4);
        f.read(reinterpret_cast<char*>(w.data()), static_cast<std::streamsize>(w.size() * 4));
        bool vertex = false;
        for (size_t i = 5; i < w.size() && (w[i] >> 16) && !vertex; i += w[i] >> 16) vertex = (w[i] & 0xffffu) == 15 && w[i + 1] == 0;
        if (!vertex) continue;
        ++tried;
        if (nxrt::nvn::exact_depth(w, kPlanes, 2, 1e-6f) && ++hits % 200 == 1 && !valid(w)) ++bad;
    }
    std::printf("  exact_depth: %d of %d vertex shaders\n", hits, tried);
    CHECK_EQ(bad, 0);
    CHECK(tried - hits < 60);                                // the rest have no camera: full-screen passes
}
