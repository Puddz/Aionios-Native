// SPDX-License-Identifier: GPL-3.0-or-later
// What the detailed performance overlay says about the PC: load of the processor and the card, memory, temperature, power, clock.
//
// How long the graphics driver takes to answer is up to the driver and the card: 0.02 ms on an RTX 4090, but nothing says that it is quick
// everywhere. They were once asked for on the presenting thread every half second, where 10 ms make every thirtieth frame late (GitHub issue #16:
// an even spike each half second with the detailed overlay on). So they are asked for on a thread of their own, which sleeps while nobody looks.
#pragma once
#include <volk.h>

#include <algorithm>
#include <cstdint>
#include <memory>

namespace nxrt::gfx {

struct HwReadings {
    int cpu_total_pct = -1, cpu_game_pct = -1;                         // -1: not known
    double ram_used_gb = 0.0, ram_total_gb = 0.0, ram_game_gb = 0.0;   // 0: not known
    double vram_used_gb = 0.0, vram_total_gb = 0.0;
    int gpu_util_pct = -1, gpu_temp_c = -1, gpu_power_w = -1, gpu_clock_mhz = -1;
};

// The pause after a round of questions that took `cost_ms`: half a second, longer where they are slow, so that they take at most a two
// hundredth of the time, but never more than three seconds.
inline double hw_pause_ms(double cost_ms) { return std::clamp(cost_ms * 200.0, 500.0, 3000.0); }

class HwTelemetry {
public:
    struct Card {
        VkPhysicalDevice physical = VK_NULL_HANDLE;
        bool memory_budget = false;      // VK_EXT_memory_budget
        uint64_t vram_bytes = 0;
        uint32_t vendor_id = 0;
    };
    HwTelemetry();
    ~HwTelemetry();
    HwTelemetry(const HwTelemetry&) = delete;
    HwTelemetry& operator=(const HwTelemetry&) = delete;

    // The newest readings. Called each frame the overlay shows them, which keeps the thread going (started by the first call; it sleeps when
    // nobody has asked for a second). Never waits for it: while the thread hands over new ones the caller gets those of the call before.
    const HwReadings& read(const Card& card);
    void stop();                         // ends the thread; read() would start another

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace nxrt::gfx
