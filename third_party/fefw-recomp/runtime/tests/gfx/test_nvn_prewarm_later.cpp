// SPDX-License-Identifier: GPL-3.0-or-later
// What the pipeline prewarm keeps and what it leaves to the driver (src/gfx/nvn/nvn_prewarm.cpp): a recorded pipeline whose shaders the game has
// not set is built once and not kept, and is there again when the game sets them; a later start does not build it at all while the file beside
// the key file says that this driver has it; another preparation makes that file void; [nvn] prewarm_keep_all is the old way. The shaders are the
// test shaders of tests/gfx/shaderint_spirv.inc, served from a shader cache this file writes, so no game's data is needed.
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

#include "nvn_app.h"
#include "nvn_pipeline.h"
#include "nvn_shaders.h"
#include "nxrt/config.h"
#include "shaderint_spirv.inc"
NXTEST_GROUP(gfx_nvn_prewarm_later)

using namespace nxrt::nvn::be;
using nvnapp::App;
namespace fs = std::filesystem;
namespace gpu = nxrt::nvn::be::gpu;
using namespace std::chrono_literals;

namespace {

constexpr int kW = 16, kH = 16;

// A shader as a game hands it in: a code block (its hash names the SPIR-V in the cache) and a control section.
struct Block {
    std::vector<uint8_t> code, control;
    std::string hash;
};

template <size_t N>
Block make_block(uint8_t seed, int stage, const uint32_t (&spirv)[N], const char* resources, const fs::path& dir, std::string* tsv) {
    Block b;
    b.code.resize(0x100);
    for (size_t i = 0; i < b.code.size(); ++i) b.code[i] = static_cast<uint8_t>(seed * 37 + i * 5);
    b.control.assign(0xe0, 0);
    auto put = [&b](size_t off, uint32_t v, size_t n) { std::memcpy(b.control.data() + off, &v, n); };
    put(0, kShaderControlMagic, 4);
    put(4, 201, 4);
    put(8, 20, 4);
    put(0x38, 0x100, 4);
    put(0x44, 0x100, 4);
    put(0x56, static_cast<uint32_t>(stage), 2);
    b.hash = shader_hash(b.code.data(), static_cast<uint32_t>(b.code.size()));
    std::ofstream(dir / (b.hash + ".spv"), std::ios::binary).write(reinterpret_cast<const char*>(spirv), static_cast<std::streamsize>(N * 4));
    *tsv += b.hash + "\t-\tok\t" + resources + "\n";
    return b;
}

// The cache of these cases, with the state file of a whole preparation beside it. False when the process has opened another cache already.
struct Cache {
    fs::path root = fs::temp_directory_path() / "nxrt_test_prewarm_later";
    Block vs, fsh;
    bool ready = false;
    Cache() {
        const fs::path dir = root / "shaders" / "spirv";
        std::error_code ec;
        fs::remove_all(root, ec);
        fs::create_directories(dir, ec);
        std::string tsv = "hash\tstage\tstatus\tresources\n";
        vs = make_block(11, 0, kSpvFullscreenVs, "", dir, &tsv);
        fsh = make_block(12, 1, kSpvPushFs, "cb24=s0b111", dir, &tsv);
        std::ofstream(dir / "results.tsv", std::ios::binary) << tsv;
        const std::string d = dir.generic_string();
        _putenv_s("NXRT_NVN_SHADER_CACHE", d.c_str());           // the environment wins over the config
        nxrt::config_set("nvn", "shader_order", "");
        nxrt::config_set("nvn", "shader_pack", "false");
        ready = shader_cache().is_open() && fs::path(shader_cache().dir()).lexically_normal() == dir.lexically_normal();
    }
    void prepared_as(const char* build) const {
        std::ofstream(root / "shaders" / "prepare.state", std::ios::binary)
            << "key: test\noptions: none\ncode: 0\nbuild: " << build << "\ncomplete: 1\n";
    }
};
Cache& cache() {
    static Cache c;
    return c;
}

struct Settings {
    std::string keys = nxrt::config_get_str("nvn", "pipeline_keys", "pipeline_keys.bin"), file = nxrt::config_get_str("nvn", "pipeline_cache", "pipeline_cache.bin");
    explicit Settings(const fs::path& dir) {
        std::error_code ec;
        fs::remove_all(dir, ec);
        fs::create_directories(dir, ec);
        nxrt::config_set("nvn", "pipeline_keys", (dir / "keys.bin").string().c_str());
        nxrt::config_set("nvn", "pipeline_cache", (dir / "cache.bin").string().c_str());
        nxrt::config_set("nvn", "prewarm", "1");
    }
    ~Settings() {
        nxrt::config_set("nvn", "pipeline_keys", keys.c_str());
        nxrt::config_set("nvn", "pipeline_cache", file.c_str());
        nxrt::config_set("nvn", "prewarm_keep_all", "false");
    }
};

// Until nothing is queued or being built, 10 s at most.
gpu::PrewarmStats settled() {
    const auto t0 = std::chrono::steady_clock::now();
    for (;;) {
        std::this_thread::sleep_for(20ms);
        const gpu::PrewarmStats s = gpu::prewarm_stats();
        if (!s.waiting || std::chrono::steady_clock::now() - t0 > 10s) return s;
    }
}

struct Session {
    gpu::PrewarmStats at_start, after_draw;      // counters once the start's work is done, and after the program was set and drawn with
    bool drawn = false;
};

// One run of a "game": the back end starts, its prewarm does what the files ask for, and then (when `draw`) the program is set and drawn with once.
Session run(bool draw) {
    Session r;
    App app;
    App::Opts o;
    o.width = kW;
    o.height = kH;
    if (!app.init(o)) {
        std::printf("    app init failed: %s\n", app.error.c_str());
        return r;
    }
    gpu::prewarm_init();
    r.at_start = settled();
    if (draw) {
        App::ShaderBlob vs{cache().vs.code, cache().vs.control, "", "vertex"}, fsh{cache().fsh.code, cache().fsh.control, "", "fragment"};
        auto prog = app.make_program({&vs, &fsh});
        if (!prog) return r;
        settled();
        auto rt = app.make_texture_2d(NVN_FORMAT_RGBA8, kW, kH, 0, 1, false);
        auto cb = app.make_cmdbuf();
        if (!rt || !cb) return r;
        NVNcommandBuffer* c = cb->obj.get();
        auto& api = app.api;
        api.nvnCommandBufferBeginRecording(c);
        NVNtexture* t = rt->obj.get();
        api.nvnCommandBufferSetRenderTargets(c, 1, &t, nullptr, nullptr, nullptr);
        api.nvnCommandBufferSetViewport(c, 0, 0, kW, kH);
        api.nvnCommandBufferSetScissor(c, 0, 0, kW, kH);
        api.nvnCommandBufferBindProgram(c, prog.get(), NVN_SHADER_STAGE_VERTEX_BIT | NVN_SHADER_STAGE_FRAGMENT_BIT);
        api.nvnCommandBufferDrawArrays(c, NVN_DRAW_PRIMITIVE_TRIANGLES, 0, 3);
        app.end_and_submit(*cb);
        app.finish();
        r.drawn = app.validation().errors == 0;
        r.after_draw = gpu::prewarm_stats();
    }
    app.shutdown();
    return r;
}

void print(const char* what, const gpu::PrewarmStats& s) {
    std::printf("    %s: recorded %llu, loaded %llu, queued %llu, built %llu, not kept %llu, made again %llu, taken %llu\n", what, static_cast<unsigned long long>(s.recorded),
                static_cast<unsigned long long>(s.loaded), static_cast<unsigned long long>(s.queued), static_cast<unsigned long long>(s.built),
                static_cast<unsigned long long>(s.dropped), static_cast<unsigned long long>(s.rebuilt), static_cast<unsigned long long>(s.taken));
}

}  // namespace

// The first run records the pipeline. The second builds it at its start and does not keep it, has it back when the game sets its shaders, and
// notes that the driver has it. The third builds nothing at its start.
NXTEST(built_once_kept_when_the_game_needs_it) {
    if (!cache().ready) { nxtest::skip("another shader cache is open in this process"); return; }
    const fs::path dir = cache().root / "a";
    Settings cfg(dir);
    cache().prepared_as("one");
    const Session first = run(true);
    REQUIRE(first.drawn);
    print("first run", first.after_draw);
    CHECK_EQ(first.after_draw.recorded, 1ull);
    CHECK(fs::exists(dir / "keys.bin"));

    const Session second = run(true);
    print("second run, start", second.at_start);
    print("second run, after its draw", second.after_draw);
    REQUIRE(second.drawn);
    CHECK_EQ(second.at_start.loaded, 1ull);
    CHECK_EQ(second.at_start.queued, 1ull);
    CHECK_EQ(second.at_start.built, 1ull);
    CHECK_EQ(second.at_start.dropped, 1ull);
    CHECK_EQ(second.after_draw.rebuilt, 1ull);
    CHECK_EQ(second.after_draw.taken, 1ull);
    CHECK_EQ(second.after_draw.recorded, 0ull);
    CHECK(fs::exists(dir / "keys.built"));

    const Session third = run(true);
    print("third run, start", third.at_start);
    print("third run, after its draw", third.after_draw);
    REQUIRE(third.drawn);
    CHECK_EQ(third.at_start.loaded, 1ull);
    CHECK_EQ(third.at_start.built + third.at_start.dropped, 0ull);
    CHECK_EQ(third.after_draw.rebuilt, 1ull);
    CHECK_EQ(third.after_draw.taken, 1ull);
}

// Another build of the game (or another card, driver or setting that changes shaders) was prepared since: the list is not believed. Without a
// whole preparation nothing is noted either.
NXTEST(another_preparation_builds_all_again) {
    if (!cache().ready) { nxtest::skip("another shader cache is open in this process"); return; }
    const fs::path dir = cache().root / "b";
    Settings cfg(dir);
    cache().prepared_as("one");
    REQUIRE(run(true).drawn);
    CHECK_EQ(run(false).at_start.built, 1ull);
    CHECK_EQ(run(false).at_start.built, 0ull);
    cache().prepared_as("two");
    CHECK_EQ(run(false).at_start.built, 1ull);
    CHECK_EQ(run(false).at_start.built, 0ull);
    std::error_code ec;
    fs::remove(cache().root / "shaders" / "prepare.state", ec);
    CHECK_EQ(run(false).at_start.built, 1ull);
    CHECK_EQ(run(false).at_start.built, 1ull);
}

// [nvn] prewarm_keep_all: built at every start and kept.
NXTEST(keep_all_is_the_old_way) {
    if (!cache().ready) { nxtest::skip("another shader cache is open in this process"); return; }
    Settings cfg(cache().root / "c");
    cache().prepared_as("one");
    REQUIRE(run(true).drawn);
    nxrt::config_set("nvn", "prewarm_keep_all", "true");
    for (int i = 0; i < 2; ++i) {
        const Session s = run(true);
        print("with keep_all", s.after_draw);
        REQUIRE(s.drawn);
        CHECK_EQ(s.at_start.built, 1ull);
        CHECK_EQ(s.at_start.dropped, 0ull);
        CHECK_EQ(s.after_draw.rebuilt, 0ull);
        CHECK_EQ(s.after_draw.taken, 1ull);
    }
}
