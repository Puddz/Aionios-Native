// SPDX-License-Identifier: GPL-3.0-or-later
// HD Rumble through RenHDrum (include/nxrt/hd_rumble.h). This file is the host side of RenHDrum's recomp bridge
// (third_party/renhdrum/renhdrum_recomp_bridge.c): the three functions the bridge asks the host for, the table that stands in for
// SDL3.dll (SDL is linked statically here, so the bridge cannot look its functions up in a DLL), and the list of open pads.
#include "nxrt/hd_rumble.h"

#include <SDL3/SDL.h>

#include <atomic>
#include <chrono>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <vector>

#include "nxrt/log.h"
#include "renhdrum_recomp_bridge.h"

// ---- what the bridge asks the host for --------------------------------------------------------------------------------------------------
extern "C" {

void hos_log(const char* fmt, ...) {
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    NXLOG_I("hdrumble", "%s", buf);
}

int64_t hos_now_ns(void) {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

// The bridge asks for the audio subsystem (0x10, the same bit in SDL2 and SDL3) before it opens a wired DualSense's audio endpoint.
int hos_sdl_init(uint32_t subsystems) { return SDL_InitSubSystem(static_cast<SDL_InitFlags>(subsystems)) ? 0 : -1; }

// The address of an SDL3 function by name, or NULL. Two groups are left out on purpose:
//  - SDL_PumpEvents: the bridge calls it on its worker thread to refresh the audio device list. Events are pumped on the platform
//    thread every frame here, which refreshes the same list, and SDL wants the pump on the thread that owns the window.
//  - SDL_HDRumbleSet*: these exist only in an SDL built with RenHDrum's patches. Without them the bridge uses its "Compatible" pacing.
void* hos_sdl_symbol(const char* name) {
    struct Sym {
        const char* name;
        void* fn;
    };
#define NXRT_SDL_SYM(f) {#f, reinterpret_cast<void*>(&f)}
    static const Sym kSyms[] = {
        NXRT_SDL_SYM(SDL_GetGamepadVendor),
        NXRT_SDL_SYM(SDL_GetGamepadProduct),
        NXRT_SDL_SYM(SDL_GetGamepadConnectionState),
        NXRT_SDL_SYM(SDL_GetGamepadJoystick),
        NXRT_SDL_SYM(SDL_GetJoystickID),
        NXRT_SDL_SYM(SDL_IsJoystickVirtual),
        NXRT_SDL_SYM(SDL_SendJoystickEffect),
        NXRT_SDL_SYM(SDL_CloseGamepad),
        NXRT_SDL_SYM(SDL_RumbleGamepad),
        NXRT_SDL_SYM(SDL_free),
        NXRT_SDL_SYM(SDL_GetGamepadType),
        NXRT_SDL_SYM(SDL_GetGamepadSteamHandle),
        NXRT_SDL_SYM(SDL_RumbleJoystick),
        NXRT_SDL_SYM(SDL_RumbleJoystickTriggers),
        NXRT_SDL_SYM(SDL_GetGamepadAxis),
        NXRT_SDL_SYM(SDL_GetGamepadButton),
        NXRT_SDL_SYM(SDL_GetJoystickProperties),
        NXRT_SDL_SYM(SDL_GetBooleanProperty),
        NXRT_SDL_SYM(SDL_GetGamepadPath),
        NXRT_SDL_SYM(SDL_GetJoystickPath),
        NXRT_SDL_SYM(SDL_hid_open_path),
        NXRT_SDL_SYM(SDL_hid_write),
        NXRT_SDL_SYM(SDL_hid_close),
        NXRT_SDL_SYM(SDL_hid_enumerate),
        NXRT_SDL_SYM(SDL_hid_free_enumeration),
        NXRT_SDL_SYM(SDL_GetAudioPlaybackDevices),
        NXRT_SDL_SYM(SDL_GetAudioDeviceName),
        NXRT_SDL_SYM(SDL_GetAudioDeviceFormat),
        NXRT_SDL_SYM(SDL_OpenAudioDeviceStream),
        NXRT_SDL_SYM(SDL_ResumeAudioStreamDevice),
        NXRT_SDL_SYM(SDL_PauseAudioStreamDevice),
        NXRT_SDL_SYM(SDL_ClearAudioStream),
        NXRT_SDL_SYM(SDL_DestroyAudioStream),
        NXRT_SDL_SYM(SDL_PutAudioStreamData),
    };
#undef NXRT_SDL_SYM
    for (const Sym& s : kSyms) {
        if (std::strcmp(s.name, name) == 0) return s.fn;
    }
    return nullptr;
}

}  // extern "C"

namespace nxrt::hdrumble {
namespace {

std::timed_mutex g_mu;           // the pad list and the calls that attach or detach; never held around vibration()
std::vector<void*> g_pads;       // every SDL_Gamepad* the platform layer has open
bool g_loaded = false;           // rh_load() accepted the DLL
bool g_attached = false;         // the open pads were handed to the bridge (between init and shutdown)
bool g_want = true;              // the host's switch
std::atomic<bool> g_on{false};   // loaded, attached and wanted: vibration() and pad_claimed() do something
std::atomic<int> g_gen{0};       // the Switch generation the bridge was last told (0: not yet)

void refresh_on() { g_on.store(g_loaded && g_attached && g_want, std::memory_order_relaxed); }

}  // namespace

bool init() {
    std::lock_guard<std::timed_mutex> lk(g_mu);
    if (g_attached) return g_loaded;
    if (!g_loaded) {
        rh_set_switch_gen(2);
        g_gen.store(2, std::memory_order_relaxed);
        const auto start = std::chrono::steady_clock::now();
        NXLOG_I("hdrumble", "loading RenHDrum");
        g_loaded = rh_load() != 0;
        NXLOG_I("hdrumble", "library initialisation %.2f ms",
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
        if (!g_loaded) {
            NXLOG_I("hdrumble", "not in use: %s", rh_status_line());
            return false;
        }
    }
    rh_set_enabled(g_want ? 1 : 0);
    const auto start = std::chrono::steady_clock::now();
    for (void* pad : g_pads) rh_attach(pad);
    if (!g_pads.empty())
        NXLOG_I("hdrumble", "attached %zu controller(s) in %.2f ms", g_pads.size(),
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
    g_attached = true;
    refresh_on();
    NXLOG_I("hdrumble", "%s", rh_status_line());
    return true;
}

void shutdown() {
    // On the way out of the process the thread that holds the lock may be the one that is stuck: wait a little, then leave it.
    std::unique_lock<std::timed_mutex> lk(g_mu, std::chrono::milliseconds(500));
    if (!lk.owns_lock()) {
        NXLOG_W("hdrumble", "shutdown skipped: the pad list is busy");
        return;
    }
    if (!g_attached) return;
    g_attached = false;
    refresh_on();
    rh_shutdown();
}

void set_enabled(bool on) {
    std::lock_guard<std::timed_mutex> lk(g_mu);
    if (g_want == on) return;
    g_want = on;
    if (g_loaded && g_attached) {
        rh_set_enabled(on ? 1 : 0);
        NXLOG_I("hdrumble", "%s", rh_status_line());
    }
    refresh_on();
}

void pad_opened(void* pad) {
    if (!pad) return;
    std::lock_guard<std::timed_mutex> lk(g_mu);
    g_pads.push_back(pad);
    if (g_loaded && g_attached) {
        rh_attach(pad);
        NXLOG_I("hdrumble", "%s", rh_status_line());
    }
}

void pad_closed(void* pad) {
    if (!pad) return;
    std::lock_guard<std::timed_mutex> lk(g_mu);
    for (auto it = g_pads.begin(); it != g_pads.end(); ++it) {
        if (*it != pad) continue;
        g_pads.erase(it);
        break;
    }
    if (g_loaded) rh_detach(pad);
}

bool pad_claimed(void* pad) { return pad && g_on.load(std::memory_order_relaxed) && rh_is_active(pad) != 0; }

bool vibration(int hand, bool switch2, float amp_low, float freq_low, float amp_high, float freq_high) {
    if (!g_on.load(std::memory_order_relaxed)) return false;
    const int gen = switch2 ? 2 : 1;
    if (g_gen.exchange(gen, std::memory_order_relaxed) != gen) rh_set_switch_gen(gen);
    return rh_vibration(hand, amp_low, freq_low, amp_high, freq_high) != 0;
}

const char* status() { return rh_status_line(); }

}  // namespace nxrt::hdrumble
