// SPDX-License-Identifier: GPL-3.0-or-later
// The alias window's address space, held for the whole session (alias_window.cpp). Used by memory.cpp; the calls for the rest of the
// runtime are in include/nxrt/memory.h (window_held, host_range_is_free, host_reserve_at, host_release_at).
#pragma once
#include <windows.h>

#include <cstdint>

namespace nxrt::mem {

// Takes [base, base + kAliasSize) with one placeholder and tries a piece of it out and back. False, with nothing left behind, when
// Windows (or Wine) cannot do it; the log says why.
bool window_hold(uint64_t base);
// Gives the unused rest of the window back to the system (mem::shutdown).
void window_let_go();
// [addr, addr + size) lies inside the held window.
bool window_owns(uint64_t addr, uint64_t size);
// A view of section bytes [offset, offset + size) at exactly `at`, inside the held window, and its end. 64 KiB multiples.
bool window_map_view(HANDLE section, uint64_t offset, uint64_t size, uint64_t at, bool writable);
bool window_unmap_view(uint64_t at, uint64_t size);

}  // namespace nxrt::mem
