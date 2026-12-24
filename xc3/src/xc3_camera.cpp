// SPDX-License-Identifier: GPL-3.0-or-later
// xc3_camera: a fast camera turn that is shown at 30 pictures a second ([xc3] blend_fast_turns), and the near plane of
// a camera that is zoomed in ([xc3] zoom_near_plane, xc3_zoom_near.h).
//
// The game moves its camera 30 times a second and the renderer draws the pictures in between as a blend of the last
// two positions (0x710146ca60). Before it blends, it asks whether the camera was cut to another place (0x7101467df0):
// among other rules, a camera that turned by more than 5 degrees and moved by more than 2 m within one such step, or
// turned by 10 degrees or more, counts as cut. Then that step is not blended, for the camera and for everything else
// on screen. A camera that circles its target far away does both in every step of a fast turn: in Heroes' Vault, 21 m
// from the hero, with the camera speed raised in the game's options (8.0 degrees and 2.2 m a step; the default speed,
// 7.0 degrees and 1.95 m, just passes). The picture then moves 30 times a second at any frame rate.
//
// Here such a step is told from a cut by its shape: circling a point keeps that point where it was. The distance to
// the point follows from the two positions and directions, and what is left of the movement after that is what the
// point itself moved. When that is little, the step is a turn and is blended like any other. A cut the game marks
// itself, a jump of the field of view and everything slower than 5 degrees a step are left to the game.
//
// 0x710146ca60 is reached through a pointer, so it is wrapped in the function table and no lifter site is needed. It
// reads the position at +0x20 and the rotation at +0x130 for the cut question only, so it is given a copy of the older
// camera state in which those two are the newer one's. The game's own "this was a cut" switch, which other threads
// read, is never touched.
#include <cmath>
#include <cstdint>
#include <cstring>

#include "nxrt/abi.h"
#include "nxrt/config.h"
#include "nxrt/dispatch.h"
#include "nxrt/log.h"
#include "xc3_zoom_near.h"

namespace {
constexpr const char* kTag = "xc3";
constexpr uint64_t kBlend = 0x710146ca60ull;         // (older state, out, newer state), q0 = how far from older to newer
constexpr size_t kStateSize = 0x3a0;
constexpr size_t kPos = 0x20, kUnitRot = 0x120, kRot = 0x130, kFov = 0x1f8;
constexpr size_t kHasLast = 0x390, kLastTurn = 0x394, kLastMove = 0x398, kMoved = 0x39c, kCutCount = 0x39d;
constexpr size_t kCot = 0x1fc, kNear = 0x204;        // 1 / tan(half the field of view), near plane in metres
constexpr float kFromDeg = 5.0f, kToDeg = 25.0f;     // the turns looked at, degrees a step
constexpr float kTargetMove = 1.0f;                  // the most the circled point may move, metres a step (30 m/s)
constexpr float kFarthest = 60.0f;                   // the farthest it may be, metres

nxrt::GuestFn g_orig = nullptr;
bool g_fast_turns = true, g_zoom_near = true;

template <typename T> T rd(uint64_t at) { T v; std::memcpy(&v, reinterpret_cast<const void*>(static_cast<uintptr_t>(at)), sizeof v); return v; }
template <typename T> void wr(uint64_t at, T v) { std::memcpy(reinterpret_cast<void*>(static_cast<uintptr_t>(at)), &v, sizeof v); }

struct V3 { float x, y, z; };
V3 sub(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
float dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }

struct Quat { float x, y, z, w; };

bool rotation(uint64_t state, Quat& q) {
    q = rd<Quat>(state + kRot);
    const float n = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
    if (!(n > 0.5f && n < 2.0f)) return false;
    q = {q.x / n, q.y / n, q.z / n, q.w / n};
    return true;
}

// The z axis of a rotation: the line the camera looks along (which of its two ends does not matter here).
V3 axis(const Quat& q) {
    return {2.0f * (q.x * q.z + q.w * q.y), 2.0f * (q.y * q.z - q.w * q.x), 1.0f - 2.0f * (q.x * q.x + q.y * q.y)};
}

// The angle between two rotations in degrees, by the distance between them: exact for small angles too.
float angle(const Quat& a, Quat b) {
    if (a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w < 0.0f) b = {-b.x, -b.y, -b.z, -b.w};
    const float x = b.x - a.x, y = b.y - a.y, z = b.z - a.z, w = b.w - a.w;
    return 4.0f * std::asin(std::fmin(1.0f, 0.5f * std::sqrt(x * x + y * y + z * z + w * w))) * 57.29578f;
}

struct Step { float turn = 0, move = 0, radius = 0, rest = 0; bool circling = false; };

Step look(uint64_t older, uint64_t newer) {
    Step s;
    Quat a, b;
    if (!rotation(older, a) || !rotation(newer, b)) return s;
    s.turn = angle(a, b);
    const V3 df = sub(axis(b), axis(a)), dp = sub(rd<V3>(newer + kPos), rd<V3>(older + kPos));
    s.move = std::sqrt(dot(dp, dp));
    if (!(s.turn > kFromDeg && s.turn < kToDeg) || !std::isfinite(s.move)) return s;
    const float ff = dot(df, df);
    s.radius = ff > 1e-6f ? -dot(dp, df) / ff : 0.0f;                // looking straight down the line does not turn at all
    const V3 rest{dp.x + s.radius * df.x, dp.y + s.radius * df.y, dp.z + s.radius * df.z};
    s.rest = std::sqrt(dot(rest, rest));
    s.circling = s.rest <= kTargetMove && std::fabs(s.radius) <= kFarthest;
    return s;
}

void blend_turns(Ctx* c) {
    const uint64_t older = c->x[0], newer = c->x[2];
    const bool marked = (rd<uint8_t>(newer + kMoved) & 1) || rd<uint8_t>(older + kCutCount) != rd<uint8_t>(newer + kCutCount);
    if (marked || std::fabs(rd<float>(older + kFov) - rd<float>(newer + kFov)) >= 1.0f) { g_orig(c); return; }
    const Step s = look(older, newer);
    if (!s.circling) { g_orig(c); return; }

    alignas(16) static thread_local uint8_t copy[kStateSize];
    std::memcpy(copy, reinterpret_cast<const void*>(static_cast<uintptr_t>(older)), sizeof copy);
    std::memcpy(copy + kPos, reinterpret_cast<const void*>(static_cast<uintptr_t>(newer + kPos)), 16);
    std::memcpy(copy + kRot, reinterpret_cast<const void*>(static_cast<uintptr_t>(newer + kRot)), 16);
    copy[kHasLast] = 0;                                              // no comparison with the step before either
    c->x[0] = reinterpret_cast<uintptr_t>(copy);
    g_orig(c);
    // what it writes to the older state: the rotation made unit length, and the mark cleared on a step
    std::memcpy(reinterpret_cast<void*>(static_cast<uintptr_t>(older + kUnitRot)), copy + kUnitRot, 16);
    wr<uint8_t>(older + kMoved, copy[kMoved]);
    // the turn and the movement it keeps for the next step's question: the real ones
    wr<float>(newer + kLastTurn, s.turn);
    wr<float>(newer + kLastMove, s.move);
}

void blend(Ctx* c) {
    const uint64_t drawn = c->x[1];
    if (g_fast_turns) blend_turns(c);
    else g_orig(c);
    // The camera that is drawn is written anew for every picture, near plane included: the factor never adds up.
    if (g_zoom_near) wr<float>(drawn + kNear, xc3::zoomed_near_plane(rd<float>(drawn + kNear), rd<float>(drawn + kCot)));
}
}  // namespace

void xc3_camera_install(uint64_t main_base) {
    g_fast_turns = nxrt::config_get_bool("xc3", "blend_fast_turns", true);
    g_zoom_near = nxrt::config_get_bool("xc3", "zoom_near_plane", true);
    if (!g_fast_turns) NXLOG_I(kTag, "camera: fast turns are left to the game ([xc3] blend_fast_turns = false)");
    if (!g_zoom_near) NXLOG_I(kTag, "camera: the near plane is left to the game ([xc3] zoom_near_plane = false)");
    if (!g_fast_turns && !g_zoom_near) return;
    const uint64_t at = main_base + (kBlend - 0x7100000000ull);
    g_orig = nxrt::fn_lookup(at);
    if (!g_orig) { NXLOG_W(kTag, "camera: no lifted function at 0x%llx, the camera is left to the game", static_cast<unsigned long long>(at)); return; }
    nxrt::fn_register(at, blend);
    if (g_fast_turns) NXLOG_I(kTag, "camera: fast turns are drawn with the pictures in between ([xc3] blend_fast_turns)");
    if (g_zoom_near) NXLOG_I(kTag, "camera: finer depth for what a zoomed camera sees far away ([xc3] zoom_near_plane)");
}
