// SPDX-License-Identifier: GPL-3.0-or-later
// Pipeline prewarm (S10). A graphics pipeline is created the first time a draw needs its combination of shaders and baked state,
// and on the real GPU that costs from a few to a few hundred milliseconds on the render thread. Two things keep it off the frame:
//
//  * Recording. Every key a draw asks for is appended to the key file ([nvn] pipeline_keys, default pipeline_keys.bin), whether it was built,
//    linked or had to wait for its parts: the hashes of its shaders (the cache's code hashes, stable between runs) and the rest of the key
//    (formats, blend, topology ...) as plain bytes. The file is in the order the keys were first used, so the ones boot needs come first.
//  * Prewarming. At start every recorded key is queued in that order. Worker threads build each one whole with the on-disk VkPipelineCache,
//    from stand-in shaders of the shader cache (ShaderCache::load_stub: the same SPIR-V and reflection the game's own ShaderInfo gets, and the
//    same shared pipeline layout), so nothing waits for the game to set a program's shaders. The four shader parts of each key are also queued
//    for the pipeline-library threads (nvn_gpl.cpp, gpl_prebuild) once the game has set all of its shaders; those keys also go first.
//    A draw finds its pipeline by content (shader hashes and key bytes): it takes the finished one, links one from the parts while the whole
//    one is still being built (the whole one then replaces it), or builds it itself.
//  * Memory. A pipeline and its parts take about 230 KB of the driver's memory, and a list of all places of a game has thousands that one
//    session never draws. So a pipeline whose shaders the game has not set is thrown away as soon as it is built: the driver has compiled it, and
//    the VkPipelineCache holds the result. When the game sets the last of its shaders it is made again, in under a millisecond, and stays.
//  * Later starts. The pipelines the driver has compiled are listed beside the key file (load_built). They are not built at the start any more, only
//    when the game sets their shaders, as long as a few samples show that the driver still has them (check_built).
//
// The VkPipelineCache is also written to disk here: a background thread saves it while new pipelines appear, because a window that is
// closed ends the process without running the shutdown path. The same thread logs a summary line every 30 s.
#include <algorithm>
#include <array>

#include "nxrt/diag.h"
#include "nxrt/gfx_tuning.h"
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "nxrt/config.h"
#include "nxrt/ftrace.h"
#include "nxrt/gauge.h"
#include "nxrt/log.h"
#include "nvn_gpu_internal.h"
#include "nvn_pipeline.h"

namespace nxrt::nvn::be::gpu {

bool PrewarmDepthFormats::adapt(GraphicsKey& key) const {
    auto adapt_one = [&](uint32_t& format) {
        if (format == VK_FORMAT_X8_D24_UNORM_PACK32) format = depth24;
        else if (format == VK_FORMAT_D24_UNORM_S8_UINT) format = depth24_stencil8;
        else return true;  // includes unused attachment slots
        return format != VK_FORMAT_UNDEFINED;
    };
    return adapt_one(key.depth_format) && adapt_one(key.stencil_format);
}

namespace {

constexpr const char* kTag = "nvn.prewarm";
constexpr char kMagic[8] = {'N', 'X', 'P', 'K', 'E', 'Y', 'S', '2'};
constexpr size_t kStageBytes = sizeof(const ShaderInfo*) * 3;
constexpr size_t kRestBytes = offsetof(GraphicsKey, tess) - kStageBytes;   // the tessellation stages are not recorded (tessellated keys never are)
static_assert(offsetof(GraphicsKey, stage) == 0, "the shader pointers come first in GraphicsKey");
static_assert(offsetof(GraphicsKey, color_format) == kStageBytes, "the plain key bytes follow the shader pointers");
static_assert(kRestBytes == 280, "the shipped list has this layout too: tools/setup/pipeline_seed.py and pipelines.seed change with it");
constexpr size_t kMaxRecords = 400000;

struct Rec {
    uint64_t h[3];                          // code hashes of vertex, fragment, geometry (0 = stage absent)
    uint64_t uint_samplers;                 // fragment refl.bindings bitmask rewritten to usampler (nvn_replay.cpp)
    uint8_t rest[kRestBytes];               // the key after the shader pointers, byte for byte
};

// One recorded key being built ahead. Guarded by g_mu.
struct Job {
    Rec rec;
    uint64_t digest = 0;
    int state = 0;                          // 0 queued, 1 building, 2 done, 3 taken over by a draw (the worker skips it)
    bool in_queue = false, promoted = false;
    bool keep = false;                      // stays in memory once built: a draw can ask for it (the game has set all of its shaders)
    bool warm = false;                      // the driver has it, from this start or an earlier one: not kept, and made when the game sets its shaders
    bool guessed = false;                   // a stream-out key made up from a program's vertex shader (guess_xfb): recorded when a draw takes it
    VkPipeline pipe = VK_NULL_HANDLE;
    std::shared_ptr<PipeUpgrade> up;        // a draw linked the key from parts meanwhile: the whole pipeline goes here and replaces that one
};

std::mutex g_mu;
std::condition_variable g_cv;
bool g_inited = false, g_enabled = true, g_stop = false;
// Called under g_mu. A lost device can leave the game running for minutes. Let an in-flight
// build settle its waiters, but leave the remaining jobs for normal shutdown to discard.
bool stopping() { return g_stop || device().device_lost(); }
std::string g_path;
std::vector<Rec> g_recs;
std::vector<std::shared_ptr<Job>> g_rec_jobs;                // by index in g_recs (null: recorded this session, built at its draw)
// Programs of one stage each (Pokopia binds a vertex program and a fragment program separately): a record is found by any of its stages.
std::unordered_multimap<uint64_t, size_t> g_by_any;          // any stage's hash -> index in g_recs
std::unordered_set<uint64_t> g_digests;                      // recorded keys
bool g_keep_all = false;                                     // [nvn] prewarm_keep_all
std::unordered_set<uint64_t> g_set_by_game;                  // hashes of the shaders the game has set so far
uint64_t g_built_for = 0;                                    // the card, driver and build that g_built holds for (0: not known, nothing is skipped)
std::unordered_set<uint64_t> g_built;                        // digests of the recorded keys this driver has compiled
bool g_built_dirty = false;
std::deque<std::shared_ptr<Job>> g_queue;                    // a job can sit in it twice (moved ahead): the second visit skips it
std::unordered_map<uint64_t, std::vector<std::shared_ptr<Job>>> g_jobs;   // by digest; a job leaves when a draw takes it or takes it over
std::deque<std::function<void()>> g_async;                   // whole pipelines a skipped draw waits for: ahead of the key file's
// Stream-out (transform feedback) keys hold the vertex and geometry shader and the state of the draw, nothing of the fragment stage (build_key). A game
// captures a model once and draws the result from then on, so that draw can neither be skipped nor wait 300 ms for the driver; but the state
// is the same for every such shader of a game (Xenoblade 3: one shape for 16 vertex shaders). Each distinct state met is kept here, with the
// inputs and outputs of the shaders it came with: a program whose shaders have the same ones gets the key built when it is set.
struct XfbShape {
    uint8_t rest[kRestBytes];
    uint64_t vs = 0, gs = 0;                // gs 0: the vertex shader alone is captured
    std::string io, gs_io;                  // empty: not read yet (or no geometry shader); "-": the shader is not in the cache
};
std::vector<XfbShape> g_xfb_shapes;
std::unordered_set<uint64_t> g_guess_tried;                  // vertex (and geometry) shaders guess_xfb looked at
uint64_t g_guessed = 0, g_guess_taken = 0;
std::vector<std::thread> g_workers;
std::thread g_saver;
PrewarmStats g_stats;

uint64_t parse_hash(const std::string& hex) {
    uint64_t v = 0;
    for (char ch : hex) {
        uint64_t d;
        if (ch >= '0' && ch <= '9') d = static_cast<uint64_t>(ch - '0');
        else if (ch >= 'a' && ch <= 'f') d = static_cast<uint64_t>(ch - 'a' + 10);
        else if (ch >= 'A' && ch <= 'F') d = static_cast<uint64_t>(ch - 'A' + 10);
        else return 0;
        v = (v << 4) | d;
    }
    return v;
}

std::string hex16(uint64_t h) {
    char b[20];
    std::snprintf(b, sizeof b, "%016llx", static_cast<unsigned long long>(h));
    return b;
}

uint64_t digest_of(const Rec& r) {
    uint64_t d = 1469598103934665603ull;
    auto mix = [&d](uint8_t b) { d = (d ^ b) * 1099511628211ull; };
    for (int i = 0; i < 3; ++i)
        for (int k = 0; k < 8; ++k) mix(static_cast<uint8_t>(r.h[i] >> (8 * k)));
    for (int k = 0; k < 8; ++k) mix(static_cast<uint8_t>(r.uint_samplers >> (8 * k)));
    for (size_t i = 0; i < kRestBytes; ++i) mix(r.rest[i]);
    return d;
}

bool stream_out(const Rec& r) { return r.rest[offsetof(GraphicsKey, xfb) - kStageBytes] != 0; }

// Whether the game has set every shader of a record. Before that no draw can ask for it.
bool all_set_locked(const Rec& r) {
    for (uint64_t h : r.h)
        if (h && !g_set_by_game.count(h)) return false;
    return true;
}

void note_xfb_shape_locked(const Rec& r) {
    if (r.h[1] || g_xfb_shapes.size() >= 16 || !stream_out(r)) return;
    for (const XfbShape& s : g_xfb_shapes)
        if (s.gs == r.h[2] && std::memcmp(s.rest, r.rest, kRestBytes) == 0) return;
    XfbShape s;
    std::memcpy(s.rest, r.rest, kRestBytes);
    s.vs = r.h[0];
    s.gs = r.h[2];
    g_xfb_shapes.push_back(std::move(s));
}

// What a vertex shader reads and writes, as text: two shaders with the same text take the same vertex attributes and capture the same outputs.
std::string io_text(const ShaderInfo* s) {
    std::string o;
    auto add = [&o](const std::vector<ShaderIo>& v) {
        for (const ShaderIo& x : v) {
            char b[64];
            std::snprintf(b, sizeof b, "%u.%u.%d.%u.%u,", x.location, x.component, static_cast<int>(x.type), x.components, x.array);
            o += b;
        }
        o += '|';
    };
    add(s->refl.inputs);
    add(s->refl.outputs);
    return o;
}

// The record of a key; false when it cannot be recorded (tessellation or no shader hash).
bool rec_of(const GraphicsKey& key, Rec* r) {
    if (key.tess[0] || key.tess[1]) return false;
    std::memset(r, 0, sizeof *r);
    for (int i = 0; i < 3; ++i) r->h[i] = key.stage[i] ? parse_hash(key.stage[i]->hash) : 0;
    if (!r->h[0]) return false;
    r->uint_samplers = key.uint_samplers;
    std::memcpy(r->rest, reinterpret_cast<const uint8_t*>(&key) + kStageBytes, kRestBytes);
    return true;
}

// The key of a record with stand-in shaders from the shader cache, and its layout (the shared one of the same descriptors, so the same
// VkPipelineLayout the game's program gets). Any thread; takes no lock of this file.
bool stub_key(const Rec& r, GraphicsKey& k, const ProgLayout*& pl) {
    if (!shader_cache().is_open()) return false;
    std::memset(&k, 0, sizeof k);
    std::memcpy(reinterpret_cast<uint8_t*>(&k) + kStageBytes, r.rest, kRestBytes);
    // a stream-out key recorded with its fragment stage, before build_key dropped that: no draw asks for it any more
    if (k.xfb && r.h[1]) return false;
    for (int i = 0; i < 3; ++i) {
        if (!r.h[i]) continue;
        k.stage[i] = shader_cache().load_stub(hex16(r.h[i]));
        if (!k.stage[i]) return false;
    }
    std::memcpy(reinterpret_cast<uint8_t*>(&k) + kStageBytes, r.rest, kRestBytes);
    k.uint_samplers = r.uint_samplers;
    const ShaderInfo* st6[6] = {k.stage[0], k.stage[1], k.stage[2], nullptr, nullptr, nullptr};
    pl = prog_layout(st6);
    return pl != nullptr;
}

// The parts of a record, for the pipeline-library threads.
void queue_parts(const Rec& r, bool front) {
    gpl_prebuild([r](GraphicsKey& k, const ProgLayout*& pl) { return stub_key(r, k, pl); }, front);
}

void erase_job_locked(const std::shared_ptr<Job>& j) {
    auto it = g_jobs.find(j->digest);
    if (it == g_jobs.end()) return;
    auto& vec = it->second;
    vec.erase(std::remove(vec.begin(), vec.end(), j), vec.end());
    if (vec.empty()) g_jobs.erase(it);
}

void load_file() {
    std::ifstream f(g_path, std::ios::binary);
    if (!f) return;
    char magic[8];
    uint32_t size = 0, pad = 0;
    f.read(magic, 8);
    f.read(reinterpret_cast<char*>(&size), 4);
    f.read(reinterpret_cast<char*>(&pad), 4);
    if (!f || std::memcmp(magic, kMagic, 8) != 0 || size != kRestBytes) {
        NXLOG_W(kTag, "%s is not a key file of this build (the record layout changed): ignored, a new one is started", g_path.c_str());
        f.close();
        std::error_code ec;
        std::filesystem::remove(g_path, ec);                 // so the next record writes a fresh header
        return;
    }
    // The shipped list includes D24 keys from other cards. Match the texture's D32 fallback
    // before hashing, so both whole pipelines and their libraries see the same supported key.
    const auto choose = [](VkFormat original, VkFormat fallback) {
        for (VkFormat format : {original, fallback}) {
            VkFormatProperties props{};
            vkGetPhysicalDeviceFormatProperties(device().physical(), format, &props);
            if (props.optimalTilingFeatures & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT) return format;
        }
        return VK_FORMAT_UNDEFINED;
    };
    const PrewarmDepthFormats formats{choose(VK_FORMAT_X8_D24_UNORM_PACK32, VK_FORMAT_D32_SFLOAT),
                                      choose(VK_FORMAT_D24_UNORM_S8_UINT, VK_FORMAT_D32_SFLOAT_S8_UINT)};
    size_t changed = 0, skipped = 0;
    Rec r;
    while (g_recs.size() < kMaxRecords && f.read(reinterpret_cast<char*>(&r), sizeof r)) {
        GraphicsKey key{};
        auto* state = reinterpret_cast<uint8_t*>(&key) + kStageBytes;
        std::memcpy(state, r.rest, kRestBytes);
        const auto depth = key.depth_format, stencil = key.stencil_format;
        if (!formats.adapt(key)) {
            ++skipped;
            continue;
        }
        if (depth != key.depth_format || stencil != key.stencil_format) {
            ++changed;
            std::memcpy(r.rest, state, kRestBytes);
        }
        // [nvn] light_list_pass: a light's stencil draw takes the integer formats of the pass it now shares
        if (light_list_pass_on() && key.logic_op_enable && key.color_count == 2 && !key.write_mask[0] && !key.write_mask[1] &&
            key.color_format[0] == VK_FORMAT_R32G32_SFLOAT && key.color_format[1] == VK_FORMAT_R32_SFLOAT) {
            key.color_format[0] = VK_FORMAT_R32G32_UINT;
            key.color_format[1] = VK_FORMAT_R32_UINT;
            std::memcpy(r.rest, state, kRestBytes);
        }
        if (!g_digests.insert(digest_of(r)).second) continue;
        for (uint64_t h : r.h)
            if (h) g_by_any.emplace(h, g_recs.size());
        g_recs.push_back(r);
        note_xfb_shape_locked(r);
    }
    g_stats.loaded = g_recs.size();
    if (changed || skipped)
        NXLOG_I(kTag, "recorded depth formats: %zu keys using the device fallback, %zu unsupported keys skipped", changed, skipped);
}

// <key file>.built: the digests of the recorded keys this driver has compiled. Building 17,000 known pipelines at every start took two threads 9 s
// and left 1.4 GB more in the process than building what the game asks for (RTX 4090), all for things the driver has on disk.
constexpr char kBuiltMagic[8] = {'N', 'X', 'P', 'B', 'U', 'I', 'L', 'T'};

std::string built_path() { return std::filesystem::path(g_path).replace_extension(".built").string(); }

void load_built() {
    const std::string what = prepared_for();
    if (what.empty()) return;                                // no whole shader preparation was made here: every start builds all of them
    g_built_for = 1469598103934665603ull;
    for (char c : what) g_built_for = (g_built_for ^ static_cast<uint8_t>(c)) * 1099511628211ull;
    std::ifstream f(built_path(), std::ios::binary);
    char magic[8] = {};
    uint64_t made_for = 0, d = 0;
    f.read(magic, 8);
    f.read(reinterpret_cast<char*>(&made_for), 8);
    if (!f || std::memcmp(magic, kBuiltMagic, 8) != 0 || made_for != g_built_for) return;      // another card, driver or build: all again, once
    while (f.read(reinterpret_cast<char*>(&d), 8)) g_built.insert(d);
}

// Written beside and renamed, so a process that ends in the middle of it leaves the old one.
void save_built(const std::vector<uint64_t>& digests, uint64_t made_for) {
    if (device().device_lost()) return;
    const std::string path = built_path(), tmp = path + ".tmp";
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        f.write(kBuiltMagic, 8);
        f.write(reinterpret_cast<const char*>(&made_for), 8);
        f.write(reinterpret_cast<const char*>(digests.data()), static_cast<std::streamsize>(digests.size() * 8));
        if (!f) return;
    }
    std::error_code ec;
    if (device().device_lost()) std::filesystem::remove(tmp, ec);
    else std::filesystem::rename(tmp, path, ec);
}

// The driver's files can be deleted behind our back, and then a pipeline costs what it did the first time, or 18 ms and more when only our own
// cache file has it. A few that should be quick are made as a draw would need them; when most are slow, all are built from the start again.
// A worker; every request of the game goes to the others or waits for one build at most.
void check_built(const std::vector<std::shared_ptr<Job>>& sample) {
    constexpr double kSlowMs = 4.0;
    size_t made = 0, slow = 0;
    double total = 0;
    pipeline_cache_handle();                                 // the first use reads our cache file: not part of the times below
    for (const auto& j : sample) {
        {
            std::lock_guard<std::mutex> lk(g_mu);
            if (stopping()) return;
        }
        if (slow * 2 > sample.size() || (made - slow) * 2 > sample.size()) break;      // decided
        GraphicsKey k;
        const ProgLayout* pl = nullptr;
        StageModules sm;
        if (!stub_key(j->rec, k, pl) || !resolve_stage_modules(k, &sm)) continue;      // the shaders' own reading and patching is not timed
        const auto t0 = std::chrono::steady_clock::now();
        const VkPipeline p = build_graphics_pipeline(k, *pl);
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        if (!p) continue;
        vkDestroyPipeline(vkdev(), p, nullptr);
        ++made;
        total += ms;
        if (ms > kSlowMs) ++slow;
    }
    const bool lost = slow * 2 > made;
    NXLOG_I(kTag, "%zu of %zu sampled pipelines were not ready in the driver (%.1f ms in all)%s", slow, made, total, lost ? ": all are built again" : "");
    if (!lost || device().device_lost()) return;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        g_built.clear();
        g_built_dirty = true;
        for (const auto& j : g_rec_jobs) {
            if (!j || !j->warm || j->in_queue || j->state != 0) continue;
            j->warm = false;
            j->in_queue = true;
            g_queue.push_back(j);
            ++g_stats.queued;
        }
    }
    g_cv.notify_all();
}

void append_record(const Rec& r) {
    bool fresh = false;
    {
        std::ifstream t(g_path, std::ios::binary | std::ios::ate);
        fresh = !t || t.tellg() < 16;
    }
    std::ofstream f(g_path, std::ios::binary | std::ios::app);
    if (!f) return;
    if (fresh) {
        const uint32_t size = static_cast<uint32_t>(kRestBytes), pad = 0;
        f.write(kMagic, 8);
        f.write(reinterpret_cast<const char*>(&size), 4);
        f.write(reinterpret_cast<const char*>(&pad), 4);
    }
    f.write(reinterpret_cast<const char*>(&r), sizeof r);
}

void worker_main() {
    log_set_thread_name("nvn-prewarm");
    set_compile_thread_priority();
    for (;;) {
        std::shared_ptr<Job> j;
        {
            std::unique_lock<std::mutex> lk(g_mu);
            g_cv.wait(lk, [] { return stopping() || !g_queue.empty() || !g_async.empty(); });
            if (stopping()) return;
            if (!g_async.empty()) {
                std::function<void()> fn = std::move(g_async.front());
                g_async.pop_front();
                lk.unlock();
                { NXFT("prewarm.async"); fn(); }
                continue;
            }
            j = std::move(g_queue.front());
            g_queue.pop_front();
            if (j->state != 0) continue;       // built already (it was moved ahead) or a draw took it over
            j->state = 1;
        }
        VkPipeline p = VK_NULL_HANDLE;
        {
            NXFT("prewarm.build");
            GraphicsKey k;
            const ProgLayout* pl = nullptr;
            if (stub_key(j->rec, k, pl)) p = build_graphics_pipeline(k, *pl);
        }
        bool drop = false;
        {
            std::lock_guard<std::mutex> lk(g_mu);
            if (!p) ++g_stats.failed; else if (j->warm) ++g_stats.rebuilt; else ++g_stats.built;
            if (p && !j->guessed && g_built_for && g_built.insert(j->digest).second) g_built_dirty = true;
            if (j->up) {                       // a draw linked it meanwhile: this one replaces the linked one (gpl_take_upgrade)
                j->state = 2;
                j->up->pipe = p;
                j->up->state.store(1, std::memory_order_release);
                j->up.reset();
            } else if (p && !j->keep) {        // the driver has it now; prewarm_program queues it again when the game loads what uses it
                drop = true;
                j->state = 0;
                j->in_queue = false;
                j->warm = true;
                ++g_stats.dropped;
            } else {
                j->state = 2;
                j->pipe = p;
            }
        }
        if (drop) vkDestroyPipeline(vkdev(), p, nullptr);
        g_cv.notify_all();
    }
}

// The summary line every 30 s: what was deferred, built at the draw and built in the background since the last one (session totals in brackets).
void log_summary_locked() {
    struct Snap { uint64_t deferred = 0, linked = 0, whole_draw = 0, whole_bg = 0, parts_bg = 0, upgrades = 0; };
    static Snap last;
    const GplStats g = gpl_stats();
    Snap now;
    now.deferred = g.draws_deferred;
    now.linked = g.linked;
    now.whole_draw = pipelines_built_at_draw();
    now.whole_bg = g_stats.built;
    now.parts_bg = g.parts_ahead;
    now.upgrades = g.upgrades_done;
    size_t waiting = 0;
    for (const auto& j : g_rec_jobs)
        if (j && (j->state == 1 || (j->state == 0 && j->in_queue))) ++waiting;
    auto d = [](uint64_t a, uint64_t b) { return static_cast<unsigned long long>(a - b); };
    auto u = [](uint64_t a) { return static_cast<unsigned long long>(a); };
    NXLOG_I("nvn.pipe", "pipelines, last 30 s (session): draws deferred %llu (%llu), linked at the draw %llu (%llu), built whole at the draw %llu (%llu); "
                        "background builds %llu (%llu): whole %llu, parts %llu, upgrades %llu; keys known %zu (%llu from the file, %llu new), %zu still to build",
            d(now.deferred, last.deferred), u(now.deferred), d(now.linked, last.linked), u(now.linked), d(now.whole_draw, last.whole_draw), u(now.whole_draw),
            d(now.whole_bg + now.parts_bg + now.upgrades, last.whole_bg + last.parts_bg + last.upgrades), u(now.whole_bg + now.parts_bg + now.upgrades),
            d(now.whole_bg, last.whole_bg), d(now.parts_bg, last.parts_bg), d(now.upgrades, last.upgrades), g_recs.size(), u(g_stats.loaded), u(g_stats.recorded),
            waiting);
    last = now;
}

void saver_main() {
    log_set_thread_name("nvn-cache-save");
    std::unique_lock<std::mutex> lk(g_mu);
    uint64_t logged = 0;
    bool video_pending = true;
    auto next_summary = std::chrono::steady_clock::now() + std::chrono::seconds(30);
    auto next_cache_save = std::chrono::steady_clock::now() + std::chrono::seconds(30);
    auto next_built_save = std::chrono::steady_clock::now();
    while (!stopping()) {
        g_cv.wait_for(lk, std::chrono::seconds(2), stopping);
        if (stopping()) break;
        const auto now_tp = std::chrono::steady_clock::now();
        const uint64_t sig = g_stats.recorded + g_stats.queued * 3 + g_stats.built * 5 + g_stats.taken * 7 + g_stats.waited * 11 + g_stats.claimed * 13 +
                             g_stats.linked_meanwhile * 17 + g_stats.promoted * 19 + g_stats.rebuilt * 23;
        if (sig != logged) {                       // the process may end without a shutdown: say what the prewarm did while it runs
            logged = sig;
            NXLOG_I(kTag, "prewarm so far: %llu recorded, %llu loaded, %llu queued (%llu moved ahead), %llu built ahead (%llu failed), %llu taken by draws (%llu waited %.1f ms), "
                          "%llu linked from parts while building, %llu built by the draw itself; %llu not kept, %llu the driver had made for shaders the game loaded",
                    static_cast<unsigned long long>(g_stats.recorded), static_cast<unsigned long long>(g_stats.loaded), static_cast<unsigned long long>(g_stats.queued),
                    static_cast<unsigned long long>(g_stats.promoted), static_cast<unsigned long long>(g_stats.built), static_cast<unsigned long long>(g_stats.failed),
                    static_cast<unsigned long long>(g_stats.taken), static_cast<unsigned long long>(g_stats.waited), g_stats.wait_ms,
                    static_cast<unsigned long long>(g_stats.linked_meanwhile), static_cast<unsigned long long>(g_stats.claimed),
                    static_cast<unsigned long long>(g_stats.dropped), static_cast<unsigned long long>(g_stats.rebuilt));
        }
        // The driver can deadlock if FFmpeg creates another Vulkan device during
        // swapchain creation (#42, #91). Wait for actual game presents and a drained
        // boot queue. Never hold the prewarm lock while starting the video worker.
        if (video_pending && counters().presents.load(std::memory_order_relaxed) >= 600 &&
            g_queue.empty() && g_async.empty() && compiles_in_flight().load(std::memory_order_relaxed) == 0) {
            video_pending = false;
            lk.unlock();
            gfx::prewarm_hwdec_async();
            lk.lock();
            if (stopping()) break;
        }
        gpl_progress_log();
        if (now_tp >= next_summary) {
            next_summary += std::chrono::seconds(30);
            log_summary_locked();
        }
        if (g_built_dirty && now_tp >= next_built_save) {
            g_built_dirty = false;
            next_built_save = now_tp + std::chrono::seconds(10);
            const std::vector<uint64_t> digests(g_built.begin(), g_built.end());
            const uint64_t made_for = g_built_for;
            lk.unlock();
            save_built(digests, made_for);
            lk.lock();
            if (stopping()) break;
        }
        // Save the pipeline cache periodically (every 30 s when dirty) rather than on every 2 s tick so the exclusive
        // vkGetPipelineCacheData lock does not stall in-flight shader compiles on the render thread during boot/area loads.
        if (now_tp >= next_cache_save && pipeline_cache_dirty()) {
            next_cache_save = now_tp + std::chrono::seconds(30);
            lk.unlock();
            pipeline_cache_checkpoint();
            lk.lock();
        }
    }
}

}  // namespace

void prewarm_init() {
    if (device().device_lost()) return;
    // Read [nvn] gpl before anything is queued. It used to be consulted lazily by the first draw, which is after the prewarm has
    // already queued every recorded key: on a machine that dies during the first-frame pipeline batch, the "pipeline libraries off"
    // line never appeared and the switch looked ignored (#154). One call here, and the choice is in the log at boot.
    gpl_active();
    std::vector<Rec> parts;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        if (g_inited) return;
        g_inited = true;
        g_stop = false;
        g_enabled = config_get_bool("nvn", "prewarm", true);
        g_path = config_get_str("nvn", "pipeline_keys", "pipeline_keys.bin");
        if (!g_enabled || g_path.empty()) {
            g_enabled = false;
            return;
        }
        load_file();
        // [nvn] prewarm_boot = false: a key waits until the game has set its shaders (the old behaviour)
        const bool boot = config_get_bool("nvn", "prewarm_boot", true);
        g_keep_all = config_get_bool("nvn", "prewarm_keep_all", false);
        load_built();
        std::vector<std::shared_ptr<Job>> ready;             // the driver has these: built when the game sets their shaders
        g_rec_jobs.resize(g_recs.size());
        for (size_t i = 0; i < g_recs.size(); ++i) {
            auto j = std::make_shared<Job>();
            j->rec = g_recs[i];
            j->digest = digest_of(j->rec);
            j->keep = g_keep_all || stream_out(j->rec);      // a stream-out draw can neither wait nor be skipped, and there are few of them
            j->warm = !j->keep && g_built.count(j->digest) != 0;
            g_rec_jobs[i] = j;
            g_jobs[j->digest].push_back(j);
            if (j->warm) {
                ready.push_back(j);
            } else if (boot) {
                j->in_queue = true;
                g_queue.push_back(j);
                if (g_keep_all) parts.push_back(j->rec);     // else once the game has set the shaders (prewarm_program)
            }
        }
        g_stats.queued = g_queue.size();
        if (boot && !ready.empty()) {
            const size_t n = std::min<size_t>(ready.size(), 24);
            std::vector<std::shared_ptr<Job>> sample;
            for (size_t i = 0; i < n; ++i) sample.push_back(ready[i * ready.size() / n]);
            g_async.push_back([sample = std::move(sample)] { check_built(sample); });
        }
        const unsigned hw = std::max(1u, std::thread::hardware_concurrency());
        const int64_t want = config_get_int("nvn", "prewarm_threads", std::clamp<int64_t>(hw / 6, 1, 4));
        for (int64_t i = 0; i < want; ++i) g_workers.emplace_back(worker_main);
        g_saver = std::thread(saver_main);
        log_report(ReportField::Prewarm, "prewarm at boot %zu recorded %zu queued %zu workers",
                   g_recs.size(), g_queue.size(), g_workers.size());
        NXLOG_I(kTag, "prewarm: %zu recorded pipelines from %s, %zu worker threads; %zu queued from boot in the order they were first used, the others wait until the game "
                      "sets their shaders (%zu of them the driver has compiled before)",
                g_recs.size(), g_path.c_str(), g_workers.size(), g_queue.size(), ready.size());
    }
    for (const Rec& r : parts) queue_parts(r, false);           // outside g_mu: the pipeline-library side takes its own lock
}

void prewarm_record(const GraphicsKey& key) {
    Rec r;
    if (!rec_of(key, &r)) return;                               // the record has no room for tessellation stages
    std::lock_guard<std::mutex> lk(g_mu);
    if (!g_enabled || stopping()) return;
    if (g_recs.size() >= kMaxRecords || !g_digests.insert(digest_of(r)).second) return;
    g_recs.push_back(r);
    g_rec_jobs.push_back(nullptr);                              // built or linked at its draw this session
    ++g_stats.recorded;
    append_record(r);
    note_xfb_shape_locked(r);
}

namespace {
// A program was set: when its shaders read and write what those of a known stream-out key do, that key with these shaders is
// queued first in line. A wrong guess costs one background build; a right one is in before the capture draw asks (prewarm_take), which is
// when it is written to the key file. Game thread; takes g_mu in pieces, the shader cache outside it.
void guess_xfb(const ShaderInfo* vs, const ShaderInfo* gs) {
    if (!vs) return;
    const uint64_t vh = parse_hash(vs->hash), gh = gs ? parse_hash(gs->hash) : 0;
    if (gs && !gh) return;
    std::vector<XfbShape> shapes;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        if (!g_enabled || stopping() || !vh || g_xfb_shapes.empty() || g_workers.empty() ||
            !g_guess_tried.insert(vh ^ (gh * 0x9E3779B97F4A7C15ull)).second) return;
        shapes = g_xfb_shapes;
    }
    const std::string io = io_text(vs), gs_io = gs ? io_text(gs) : std::string();
    std::vector<Rec> fit;
    for (XfbShape& s : shapes) {
        if (s.io.empty()) {
            const bool open = shader_cache().is_open();
            const ShaderInfo* of = open ? shader_cache().load_stub(hex16(s.vs)) : nullptr;
            const ShaderInfo* og = open && s.gs ? shader_cache().load_stub(hex16(s.gs)) : nullptr;
            s.io = of ? io_text(of) : "-";
            s.gs_io = og ? io_text(og) : s.gs ? "-" : "";
        }
        // A program set without a geometry shader may be drawn with one from a program of its own (Xenoblade 3): the one the known key had.
        const uint64_t use_gs = gs ? gh : s.gs;
        if (s.io != io || (gs && s.gs_io != gs_io) || (s.vs == vh && s.gs == use_gs)) continue;
        Rec r;
        std::memset(&r, 0, sizeof r);
        r.h[0] = vh;
        r.h[2] = use_gs;
        std::memcpy(r.rest, s.rest, kRestBytes);
        fit.push_back(r);
    }
    size_t queued = 0;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        if (stopping()) return;
        for (size_t i = 0; i < shapes.size() && i < g_xfb_shapes.size(); ++i)
            if (g_xfb_shapes[i].io.empty()) {
                g_xfb_shapes[i].io = shapes[i].io;
                g_xfb_shapes[i].gs_io = shapes[i].gs_io;
            }
        for (const Rec& r : fit) {
            const uint64_t d = digest_of(r);
            if (g_digests.count(d) || g_jobs.count(d)) continue;         // recorded (built from boot or at its draw) or guessed already
            auto j = std::make_shared<Job>();
            j->rec = r;
            j->digest = d;
            j->guessed = j->keep = true;
            j->in_queue = true;
            g_jobs[d].push_back(j);
            g_queue.push_front(j);
            ++g_guessed;
            ++queued;
        }
    }
    if (!queued) return;
    g_cv.notify_all();
    NXLOG_D(kTag, "stream-out pipeline of vertex shader %s queued ahead of its draw (it reads and writes what a known stream-out shader does)", vs->hash.c_str());
}
}  // namespace

bool prewarm_enqueue(std::function<void()> job) {
    prewarm_init();
    {
        std::lock_guard<std::mutex> lk(g_mu);
        if (stopping() || g_workers.empty()) return false;
        g_async.push_back(std::move(job));
    }
    g_cv.notify_all();
    return true;
}

std::shared_ptr<PipeUpgrade> prewarm_build_async(const GraphicsKey& key, const ProgLayout& layout) {
    auto up = std::make_shared<PipeUpgrade>();
    const bool queued = prewarm_enqueue([key, pl = &layout, up] {
        const auto t0 = std::chrono::steady_clock::now();
        up->pipe = build_graphics_pipeline(key, *pl);
        NXLOG_I("nvn.pipe", "built in the background in %.1f ms for a skipped draw: vs %s fs %s gs %s%s%s", std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count(),
                key.stage[0] ? key.stage[0]->hash.c_str() : "-", key.stage[1] ? key.stage[1]->hash.c_str() : "-", key.stage[2] ? key.stage[2]->hash.c_str() : "-",
                (key.patch_control_points || key.tess[0] || key.tess[1]) ? ", tessellated" : "", up->pipe ? "" : " (FAILED)");
        up->state.store(1, std::memory_order_release);
    });
    return queued ? up : nullptr;
}

size_t prewarm_program(const ShaderInfo* const stages[6]) {
    if (!stages || stages[3] || stages[4]) return 0;            // tessellated programs are not recorded
    prewarm_init();
    guess_xfb(stages[0], stages[2]);
    std::vector<Rec> ahead;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        if (!g_enabled || stopping()) return 0;
        // The game is about to draw with these shaders: every recorded key whose shaders it has all set now goes first in line, and stays.
        uint64_t fresh[3] = {};
        for (int i = 0; i < 3; ++i) {
            const uint64_t h = stages[i] ? parse_hash(stages[i]->hash) : 0;
            if (h && g_set_by_game.insert(h).second) fresh[i] = h;
        }
        for (uint64_t h : fresh) {
            if (!h) continue;
            auto range = g_by_any.equal_range(h);
            for (auto it = range.first; it != range.second; ++it) {
                const std::shared_ptr<Job>& j = g_rec_jobs[it->second];
                if (!j || j->promoted || !all_set_locked(j->rec)) continue;
                j->promoted = j->keep = true;
                if (j->state != 0) continue;                 // built and kept, being built, or taken by a draw
                if (!j->in_queue) {
                    j->in_queue = true;
                    if (!j->warm) ++g_stats.queued;
                }
                g_queue.push_front(j);
                ++g_stats.promoted;
                ahead.push_back(j->rec);
            }
        }
    }
    if (ahead.empty()) return 0;
    g_cv.notify_all();
    for (const Rec& r : ahead) queue_parts(r, true);
    return ahead.size();
}

bool prewarm_take(const GraphicsKey& key, VkPipeline* out, const std::function<bool()>& can_link, std::shared_ptr<PipeUpgrade>* later) {
    Rec want;
    if (!rec_of(key, &want)) return false;
    const uint64_t digest = digest_of(want);
    std::unique_lock<std::mutex> lk(g_mu);
    if (!g_enabled || stopping()) return false;
    std::shared_ptr<Job> j;
    {
        auto it = g_jobs.find(digest);
        if (it == g_jobs.end()) return false;
        for (const auto& e : it->second)
            if (std::memcmp(&e->rec, &want, sizeof want) == 0) { j = e; break; }
    }
    if (!j) return false;
    j->keep = true;
    bool asked = false;
    for (;;) {
        if (j->state == 2) {
            erase_job_locked(j);
            if (!j->pipe) return false;                          // the build failed: the draw tries itself
            *out = j->pipe;
            j->pipe = VK_NULL_HANDLE;
            ++g_stats.taken;
            if (j->guessed && g_recs.size() < kMaxRecords && g_digests.insert(j->digest).second) {   // the guess was right: from now on it is built from boot
                g_recs.push_back(j->rec);
                g_rec_jobs.push_back(nullptr);
                ++g_stats.recorded;
                ++g_guess_taken;
                append_record(j->rec);
                NXLOG_I(kTag, "stream-out pipeline of vertex shader %s was ready for its draw (%llu of %llu queued ahead were used so far)", hex16(j->rec.h[0]).c_str(),
                        static_cast<unsigned long long>(g_guess_taken), static_cast<unsigned long long>(g_guessed));
            }
            return true;
        }
        if (j->state == 3) return false;
        if (!asked && can_link && later) {                       // queued or building: can the draw link it from its parts now?
            asked = true;
            lk.unlock();
            const bool link = can_link();                        // takes the module and pipeline-library locks
            lk.lock();
            if (j->state == 2 || j->state == 3) continue;
            if (link) {
                j->up = std::make_shared<PipeUpgrade>();
                *later = j->up;
                if (j->state == 0) {   // first in line: it replaces what the draw links (a second place in the queue is skipped)
                    j->in_queue = true;
                    g_queue.push_front(j);
                    g_cv.notify_all();
                }
                erase_job_locked(j);
                ++g_stats.linked_meanwhile;
                return false;
            }
        }
        if (j->state == 0) {                                     // still queued: build it here instead of behind the others
            j->state = 3;
            erase_job_locked(j);
            ++g_stats.claimed;
            return false;
        }
        const auto t0 = std::chrono::steady_clock::now();        // being built: wait for it
        {
            NXFT("prewarm.wait");
            // Device loss is latched by another thread, without taking this lock or signalling g_cv.
            while (j->state != 2 && !stopping()) g_cv.wait_for(lk, std::chrono::milliseconds(100));
        }
        g_stats.wait_ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        ++g_stats.waited;
        if (j->state != 2) return false;
    }
}

// [nvn] spv_hot: the words a shader was built with changed under the running game, so the pipelines of the key file (and the parts built
// ahead from stand-in shaders) were made from words that no longer exist. None of them is taken this run: the draws build what they need
// from the files as they are now.
void prewarm_hot_disable() {
    std::lock_guard<std::mutex> lk(g_mu);
    g_enabled = false;
}

void prewarm_shutdown() {
    std::vector<std::thread> workers;
    std::thread saver;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        if (!g_inited) return;
        g_stop = true;
        workers.swap(g_workers);
        saver = std::move(g_saver);
        g_queue.clear();
    }
    g_cv.notify_all();
    for (auto& t : workers) t.join();
    if (saver.joinable()) saver.join();
    std::lock_guard<std::mutex> lk(g_mu);
    if (g_built_dirty) save_built({g_built.begin(), g_built.end()}, g_built_for);
    for (auto& [h, vec] : g_jobs)
        for (auto& j : vec)
            if (j->state == 2 && j->pipe) vkDestroyPipeline(vkdev(), j->pipe, nullptr);     // built and never used
    g_jobs.clear();
    NXLOG_I(kTag, "prewarm: %llu recorded, %llu loaded, %llu queued, %llu built ahead (%llu failed), %llu taken (%llu waited %.1f ms), %llu linked from parts while building, "
                  "%llu taken over by a draw",
            static_cast<unsigned long long>(g_stats.recorded), static_cast<unsigned long long>(g_stats.loaded), static_cast<unsigned long long>(g_stats.queued),
            static_cast<unsigned long long>(g_stats.built), static_cast<unsigned long long>(g_stats.failed), static_cast<unsigned long long>(g_stats.taken),
            static_cast<unsigned long long>(g_stats.waited), g_stats.wait_ms, static_cast<unsigned long long>(g_stats.linked_meanwhile),
            static_cast<unsigned long long>(g_stats.claimed));
    g_inited = false;
    g_stats = PrewarmStats{};
    g_recs.clear();
    g_rec_jobs.clear();
    g_by_any.clear();
    g_digests.clear();
    g_xfb_shapes.clear();
    g_guess_tried.clear();
    g_set_by_game.clear();
    g_async.clear();
    g_built.clear();
    g_built_for = 0;
    g_built_dirty = false;
    g_guessed = g_guess_taken = 0;
}

PrewarmStats prewarm_stats() {
    std::lock_guard<std::mutex> lk(g_mu);
    PrewarmStats s = g_stats;
    for (const auto& [h, vec] : g_jobs)
        for (const auto& j : vec) s.waiting += j->state == 1 || (j->state == 0 && j->in_queue);
    return s;
}

// A device loss or a freeze report should say whether the prewarm was still building. #32 lost the device 40 s into a
// boss fight, right while the workers had 6242 pipeline parts to build, and nothing in the report could show that - it
// only showed the driver stack. This line goes into both dumps through diag_add_report().
static std::string prewarm_report() {
    const PrewarmStats s = prewarm_stats();
    const uint64_t done = s.built + s.claimed;
    const uint64_t outstanding = s.queued > done ? s.queued - done : 0;
    char buf[320];
    std::snprintf(buf, sizeof buf,
                  "pipeline prewarm: %llu queued, %llu built ahead (%llu failed), %llu taken by draws, %llu built by the draw,"
                  " %llu still outstanding%s\n",
                  static_cast<unsigned long long>(s.queued), static_cast<unsigned long long>(s.built),
                  static_cast<unsigned long long>(s.failed), static_cast<unsigned long long>(s.taken),
                  static_cast<unsigned long long>(s.claimed), static_cast<unsigned long long>(outstanding),
                  outstanding ? " (the workers were still building when this was written)" : "");
    return buf;
}
const bool prewarm_report_registered = (diag_add_report(prewarm_report), true);

// The game set a program's shaders: its recorded pipelines go first in line. Programs with both a vertex and a fragment shader also get
// their shader parts queued by the pipeline-library side when the key file has nothing for them.
void prewarm_program_shaders(const ShaderInfo* const stages[6]) {
    gpl_program(stages, prewarm_program(stages) != 0);
}

void flush_caches() { pipeline_cache_flush(); }

// Gauges (nxrt/gauge.h). The callbacks take g_mu; they are removed before the containers they read are destroyed.
namespace {
struct PrewarmGauges {
    PrewarmGauges() {
        nxrt::gauge_register("nvn.prewarm.records", [] {
            std::lock_guard<std::mutex> lk(g_mu);
            return static_cast<int64_t>(g_recs.size());
        });
        nxrt::gauge_register("nvn.prewarm.records.bytes", [] {
            std::lock_guard<std::mutex> lk(g_mu);
            return static_cast<int64_t>(g_recs.size() * sizeof(Rec));
        });
        nxrt::gauge_register("nvn.prewarm.digests", [] {
            std::lock_guard<std::mutex> lk(g_mu);
            return static_cast<int64_t>(g_digests.size());
        });
        nxrt::gauge_register("nvn.prewarm.queue", [] {
            std::lock_guard<std::mutex> lk(g_mu);
            return static_cast<int64_t>(g_queue.size());
        });
        nxrt::gauge_register("nvn.prewarm.jobs", [] {
            std::lock_guard<std::mutex> lk(g_mu);
            return static_cast<int64_t>(g_jobs.size());
        });
    }
    ~PrewarmGauges() {
        for (const char* n : {"nvn.prewarm.records", "nvn.prewarm.records.bytes", "nvn.prewarm.digests", "nvn.prewarm.queue", "nvn.prewarm.jobs"})
            nxrt::gauge_unregister(n);
    }
};
PrewarmGauges g_prewarm_gauges;
}  // namespace

}  // namespace nxrt::nvn::be::gpu
