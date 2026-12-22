// SPDX-License-Identifier: GPL-3.0-or-later
// xc3_release_delay: files the game gives back too early above 60 fps ([xc3] release_by_time).
//
// A file the game no longer needs (a map model, a texture set) is not freed at once: 0x7100063500 puts it on a list with a
// count of 7, and 0x7100063380 takes one off every entry each frame and frees what reached 0. The count is there because
// the renderer may still be using the file. The renderer lets go by the clock, though: a map model is unlinked at the
// second tick of a 30 Hz timer (0x710143d540, 0x7100ff00c0), up to 67 ms after the game marked it. 7 frames are 117 ms at
// 60 fps, but 49 ms at 144 and 29 ms at 240. At 240 fps every load of a save ended in 0x710100b7e0 reading a model of the
// title screen's scenery whose file was already gone.
//
// Here the count runs at 60 steps a second at any frame rate. On a frame that is not one of the 60, every entry gets one
// back before the game takes one off. At 60 fps and below nothing is touched.
//
// The task that runs the countdown, 0x7100001300, is called through a pointer, so it is wrapped in the function table and
// no lifter site is needed. Runs on the game's main thread, as the countdown does.
#include <chrono>
#include <cstdint>
#include <cstring>

#include "nxrt/abi.h"
#include "nxrt/config.h"
#include "nxrt/dispatch.h"
#include "nxrt/log.h"

bool xc3_gate_lifted();   // xc3_boot.cpp: the game runs above its own 60 fps

namespace {
constexpr const char* kTag = "xc3";
constexpr uint64_t kWorldTask  = 0x7100001300ull;   // (holder, _, frame): the world's per-frame task, holder + 0x678 is the world
constexpr uint64_t kManagerOf  = 0x7100011640ull;   // (scene) -> the resource manager
constexpr uint64_t kWorldAt = 0x678, kSceneAt = 0x58;
constexpr uint64_t kList = 0x80028;                 // in the manager: a ring of { prev, next, file, u32 count }, its size at +0x10
constexpr uint32_t kFullCount = 7;                  // what the game starts a count at
constexpr double kStep = 1.0 / 60.0;

uint64_t g_base = 0;
nxrt::GuestFn g_orig = nullptr;

template <class T> T& at(uint64_t a) { return *reinterpret_cast<T*>(static_cast<uintptr_t>(a)); }

uint64_t gcall(Ctx* c, uint64_t fn, uint64_t a0) {
    Ctx saved;
    std::memcpy(&saved, c, sizeof saved);
    c->x[0] = a0;
    nxrt::dispatch_call(c, g_base + (fn - 0x7100000000ull));
    const uint64_t r = c->x[0];
    std::memcpy(c, &saved, sizeof saved);
    return r;
}

// Is this frame one of the 60 a second? Each manager has its own count of time.
bool step_due(uint64_t manager) {
    struct Clock { uint64_t manager; double last, owed; };
    static Clock clocks[4] = {};
    static uint32_t turn = 0;
    const double now = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    Clock* k = nullptr;
    for (Clock& e : clocks) if (e.manager == manager) k = &e;
    if (!k) {
        k = &clocks[turn++ % 4];
        *k = {manager, now, 1.0};
    }
    k->owed += (now - k->last) / kStep;
    k->last = now;
    if (k->owed < 1.0) return false;
    k->owed = k->owed - 1.0 < 1.0 ? k->owed - 1.0 : 1.0;   // after a long frame at most one step is made up
    return true;
}

void hold(Ctx* c) {
    const uint64_t holder = c->x[0];
    const uint64_t world = holder ? at<uint64_t>(holder + kWorldAt) : 0;
    const uint64_t scene = world ? at<uint64_t>(world + kSceneAt) : 0;
    if (!scene) return;
    const uint64_t manager = gcall(c, kManagerOf, scene);
    if (!manager || step_due(manager)) return;
    const uint64_t ring = manager + kList;
    uint64_t left = at<uint64_t>(ring + 0x10);
    for (uint64_t n = at<uint64_t>(ring + 8); n && n != ring && left; n = at<uint64_t>(n + 8), --left) {
        uint32_t& count = at<uint32_t>(n + 0x18);
        // 0 is a file that was never loaded, which is given back at once. The upper limit is for a paused world, where the
        // game does not count down.
        if (count > 0 && count <= kFullCount) ++count;
    }
}

void world_task(Ctx* c) {
    if (xc3_gate_lifted()) hold(c);
    g_orig(c);
}
}  // namespace

void xc3_release_delay_install(uint64_t main_base) {
    g_base = main_base;
    if (!nxrt::config_get_bool("xc3", "release_by_time", true)) {
        NXLOG_I(kTag, "files are given back after 7 frames at any frame rate ([xc3] release_by_time = false)");
        return;
    }
    const uint64_t fn = main_base + (kWorldTask - 0x7100000000ull);
    g_orig = nxrt::fn_lookup(fn);
    if (!g_orig) {
        NXLOG_W(kTag, "no lifted function at 0x%llx: above 60 fps files are given back early", static_cast<unsigned long long>(fn));
        return;
    }
    nxrt::fn_register(fn, world_task);
}
