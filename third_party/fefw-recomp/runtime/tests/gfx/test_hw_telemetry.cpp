// SPDX-License-Identifier: GPL-3.0-or-later
// The readings of the detailed performance overlay: how often they are taken, that asking for them never waits, that they arrive, and that the
// thread sleeps while nobody looks and wakes up again.
#include <chrono>
#include <thread>

#include "gfx_test_util.h"
#include "hw_telemetry.h"
NXTEST_GROUP(gfx_hw_telemetry)

using namespace nxrt::gfx;

namespace {
double ms_since(std::chrono::steady_clock::time_point t) { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count(); }

// Asks sixty times a second, as the overlay does, until `done` or the time is up. 
template <class F> bool look(HwTelemetry& t, double for_ms, F done) {
    const auto start = std::chrono::steady_clock::now();
    while (ms_since(start) < for_ms) {
        const HwReadings& r = t.read({});
        if (done(r)) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(16));
    }
    return false;
}
}  // namespace

NXTEST(hw_pause_grows_with_the_cost) {
    CHECK(hw_pause_ms(0.02) == 500.0);     // a card that answers at once
    CHECK(hw_pause_ms(2.5) == 500.0);
    CHECK(hw_pause_ms(10.0) == 2000.0);    // a slow one: still a two hundredth of the time
    CHECK(hw_pause_ms(400.0) == 3000.0);
}

NXTEST(hw_readings_arrive_and_the_thread_can_be_stopped) {
    HwTelemetry t;
    const HwReadings first = t.read({});   // starts the thread: nothing known yet, nothing waited for
    CHECK(first.cpu_total_pct == -1);
    CHECK(look(t, 5000.0, [](const HwReadings& r) { return r.ram_total_gb > 0.0 && r.ram_game_gb > 0.0 && r.cpu_total_pct >= 0 && r.cpu_total_pct <= 100 && r.cpu_game_pct >= 0; }));
    t.stop();
    CHECK(t.read({}).ram_total_gb >= 0.0);  // starts another one
    CHECK(look(t, 5000.0, [](const HwReadings& r) { return r.ram_total_gb > 0.0; }));
}

NXTEST(hw_thread_wakes_up_after_nobody_looked) {
    HwTelemetry t;
    CHECK(look(t, 5000.0, [](const HwReadings& r) { return r.cpu_total_pct >= 0; }));
    std::this_thread::sleep_for(std::chrono::milliseconds(2000));   // the overlay is hidden: the thread goes to sleep
    // Its first round after that knows no load yet, the next one does: seeing both says that it is taking readings again.
    CHECK(look(t, 5000.0, [](const HwReadings& r) { return r.cpu_total_pct == -1; }));
    CHECK(look(t, 5000.0, [](const HwReadings& r) { return r.cpu_total_pct >= 0; }));
}
