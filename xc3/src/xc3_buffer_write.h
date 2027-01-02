// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>

// Linux tracks CPU writes to imported GPU buffers with page protection. Let
// the runtime handle the first store before a signal is needed. Keep the
// original stores, including their order when source and destination overlap.
// An older runtime can still run the object using ordinary write faults.
extern "C" __attribute__((weak)) void xc3_rt_buffer_write_hint(uint64_t addr, uint64_t bytes);

static inline void xc3_buffer_write_hint(uint64_t addr, uint64_t bytes) {
    if (!xc3_rt_buffer_write_hint || !bytes || bytes > 65536) return;
    // Consecutive updates often fit the same page. If a submit has armed
    // that page again in the meantime, the real store takes the usual fault.
    static thread_local uint64_t last_page = UINT64_MAX;
    const uint64_t end_page = (addr + bytes - 1) >> 12;
    if ((addr >> 12) == last_page && end_page == last_page) return;
    last_page = end_page;
    xc3_rt_buffer_write_hint(addr, bytes);
}

static inline void xc3_buffer_word_hint(uint64_t addr, int32_t count) {
    if (count > 0) xc3_buffer_write_hint(addr, uint64_t(count) * 4);
}
