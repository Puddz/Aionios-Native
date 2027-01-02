// SPDX-License-Identifier: GPL-3.0-or-later
// Linux C++20, with xc3/src on the include path. Also build with
// -DTEST_OLD_RUNTIME to check the weak reference against an older runtime.
#include "xc3_buffer_write.h"
#include <cassert>
#include <thread>

#ifndef TEST_OLD_RUNTIME
static unsigned calls;
static uint64_t start, size;

extern "C" void xc3_rt_buffer_write_hint(uint64_t addr, uint64_t bytes) {
    ++calls;
    start = addr;
    size = bytes;
}
#endif

int main() {
    xc3_buffer_word_hint(0x1000, 0);
    xc3_buffer_word_hint(0x1000, -1);
    xc3_buffer_word_hint(0x1000, INT32_MAX);
    xc3_buffer_write_hint(0x1000, 0);
    xc3_buffer_word_hint(0x1000, 4);
#ifndef TEST_OLD_RUNTIME
    assert(calls == 1 && start == 0x1000 && size == 16);
    xc3_buffer_write_hint(0x1100, 68);
    assert(calls == 1);
    xc3_buffer_write_hint(0x1ffc, 8);
    assert(calls == 2 && start == 0x1ffc && size == 8);
    xc3_buffer_write_hint(0x2100, 64);
    assert(calls == 2);
    // A second writer to the same page must have its own last-page hint.
    std::thread([] { xc3_buffer_write_hint(0x2100, 64); }).join();
    assert(calls == 3 && start == 0x2100 && size == 64);
    xc3_buffer_write_hint(0x1ffc, 8);
    assert(calls == 4);
#endif
}
