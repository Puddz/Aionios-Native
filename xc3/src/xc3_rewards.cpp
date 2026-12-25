// SPDX-License-Identifier: GPL-3.0-or-later
// xc3_rewards: battle reward multipliers and longer meals, cheats ([xc3] cheats, reward_exp, reward_class_exp, reward_gold,
// meal_duration).
//
// Off until the player agrees in the F1 menu's Cheats tab (`[xc3] cheats = true`); with it off, or every rate at 1, nothing
// is read or written. The game takes the EXP, class EXP and gold an enemy gives from the BTL_Grow table, one row per enemy
// level (read by 0x71001eed20 for EXP and class EXP, 0x71001e64a0 for gold). This keeps no copy of the table: four times
// a second it finds the table in the running game, remembers the values it holds, and writes them times the chosen rates.
// Back at 1, or with cheats off, the game's own values go back. A table the game loads again (other values than the ones
// written) is taken as the game's own anew. Runs on the game's main thread, from the frame gate hook in xc3_boot.cpp.
// Another cheat that writes the same table (a mod's code list) would be taken for the game and scaled again, so a rate that such a
// cheat names in its title counts as 1 while that is on (xc3_cheat_overlap.h).
//
// Meals work the same way: FLD_PerkTemporary has one row per kind of meal bonus with the seconds it lasts, which the game reads
// when a meal is eaten (0x710036ac18) and when it shows one. A meal eaten already keeps the time it was given.
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>

#include "nxrt/cheats.h"
#include "nxrt/config.h"
#include "nxrt/log.h"
#include "nxrt/memory.h"

namespace {
constexpr const char* kTag = "xc3";
constexpr uint32_t kRows = 201;     // levels 1 to 201
constexpr uint32_t kStride = 31;    // bytes per row

struct Field {
    const char* key;
    const char* name;
    uint32_t off, width;    // in the row's 8 bytes from its EXP column: EXP u16, class EXP u16, gold u32
    uint32_t max;
};
constexpr Field kFields[3] = {
    {"reward_exp", "EXP", 0, 2, 65535},
    {"reward_class_exp", "class EXP", 2, 2, 65535},
    {"reward_gold", "gold", 4, 4, 999999},
};

constexpr uint32_t kMealRows = 49, kMealStride = 28;   // FLD_PerkTemporary
constexpr uint32_t kMealTime = 0x16;                   // its Time column: seconds, u16

uint64_t g_main = 0;
uint64_t g_rows = 0;                           // the first row's EXP column of the table seen last
std::array<uint64_t, kRows> g_orig{};          // the game's own values (8 bytes a row)
std::array<uint64_t, kRows> g_written{};       // what was written last
bool g_touched = false;                        // the table holds values of ours
double g_logged[3] = {-1, -1, -1};
int64_t g_next_ms = 0;

template <typename T>
bool rd(uint64_t a, T& v) {
    if (a < 0x10000 || !nxrt::mem::is_mapped(a, sizeof v)) return false;
    std::memcpy(&v, reinterpret_cast<const void*>(static_cast<uintptr_t>(a)), sizeof v);
    return true;
}

// The pointer chain from the game's data component to one of its tables (3.0.0), by the table's place in the list of loaded
// ones: its first row. 0 when the game has not set it up (title screen, loading) or the table does not look like the one this
// was written for.
constexpr uint64_t kGrowTable = 0x23b8d0, kMealTable = 0x23c088;
uint64_t find_rows(uint64_t table, uint32_t want_rows, uint32_t want_stride) {
    uint64_t p = 0;
    int32_t idx = 0;
    if (!rd(g_main + 0x1b000f8, idx) || idx <= 0 || idx > 64) return 0;
    if (!rd(g_main + 0x1b27b68, p) || !rd(p + 8, p) || !rd(p, p) || !rd(p + 0x678, p) || !rd(p + 0x198, p)) return 0;
    if (!rd(p + 8ull * static_cast<uint32_t>(idx), p) || !rd(p + table, p) || !rd(p + 0x18, p)) return 0;
    uint32_t count = 0, first = 0, stride = 0, rows = 0;
    if (!rd(p + 0x0c, count) || !rd(p + 0x10, first) || !rd(p + 0x24, stride) || !rd(p + 0x20, rows)) return 0;
    if (count != want_rows || first != 1 || stride != want_stride) return 0;
    const uint64_t at = p + rows;
    return nxrt::mem::is_mapped(at, uint64_t{want_rows} * want_stride) ? at : 0;
}

uint32_t field_of(uint64_t row, const Field& f) {
    return f.width == 2 ? static_cast<uint32_t>((row >> (8 * f.off)) & 0xffff) : static_cast<uint32_t>(row >> 32);
}

uint64_t with_field(uint64_t row, const Field& f, uint32_t v) {
    if (f.width == 2) {
        const uint64_t mask = 0xffffull << (8 * f.off);
        return (row & ~mask) | (static_cast<uint64_t>(v & 0xffff) << (8 * f.off));
    }
    return (row & 0xffffffffull) | (static_cast<uint64_t>(v) << 32);
}

// The game's value times the rate: at least 1 unless the rate or the value is 0, at most what the column holds.
uint32_t scaled(uint32_t v, double m, uint32_t max) {
    if (m == 1.0) return v;
    if (m <= 0.0 || v == 0) return 0;
    const double r = std::round(static_cast<double>(v) * m);   // halves away from zero
    return static_cast<uint32_t>(std::clamp(r, 1.0, static_cast<double>(max)));
}

// How long a meal lasts. The same steps as the reward table below, for one column.
uint64_t g_meal_rows = 0;
std::array<uint16_t, kMealRows> g_meal_orig{}, g_meal_written{};
bool g_meal_touched = false;
double g_meal_logged = 1.0;

void meals_tick(bool on) {
    const double v = on && !nxrt::cheats::taken_by_mod("meal_duration") ? nxrt::config_get_double("xc3", "meal_duration", 1.0) : 1.0;
    const double m = std::isfinite(v) ? std::clamp(v, 1.0, 10.0) : 1.0;
    if (m != g_meal_logged) {
        NXLOG_I(kTag, "meal duration: x%.2f%s", m, on ? "" : " (cheats off)");
        g_meal_logged = m;
    }
    if (m == 1.0 && !g_meal_touched) return;
    const uint64_t rows = find_rows(kMealTable, kMealRows, kMealStride);
    if (!rows) return;
    const auto at = [rows](uint32_t i) { return reinterpret_cast<uint8_t*>(static_cast<uintptr_t>(rows + uint64_t{i} * kMealStride + kMealTime)); };
    std::array<uint16_t, kMealRows> cur{};
    for (uint32_t i = 0; i < kMealRows; ++i) std::memcpy(&cur[i], at(i), 2);
    if (rows != g_meal_rows || !g_meal_touched || cur != g_meal_written) {   // the game loaded it (again): its own values
        g_meal_rows = rows;
        g_meal_orig = cur;
        g_meal_touched = false;
    }
    std::array<uint16_t, kMealRows> want{};
    int changed = 0;
    for (uint32_t i = 0; i < kMealRows; ++i) {
        want[i] = static_cast<uint16_t>(scaled(g_meal_orig[i], m, 65535));
        if (want[i] == cur[i]) continue;
        std::memcpy(at(i), &want[i], 2);
        ++changed;
    }
    g_meal_written = want;
    g_meal_touched = want != g_meal_orig;
    if (changed) NXLOG_I(kTag, "meal duration: %d of %u rows written (%s)", changed, kMealRows, g_meal_touched ? "scaled" : "the game's own values back");
}
}  // namespace

void xc3_rewards_init(uint64_t main_base) { g_main = main_base; }

void xc3_rewards_tick() {
    if (!g_main) return;
    const int64_t now = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    if (now < g_next_ms) return;
    g_next_ms = now + 250;

    const bool on = nxrt::config_get_bool("xc3", "cheats", false);
    meals_tick(on);
    double m[3];
    bool all_one = true;
    for (int i = 0; i < 3; ++i) {
        const double v = on && !nxrt::cheats::taken_by_mod(kFields[i].key) ? nxrt::config_get_double("xc3", kFields[i].key, 1.0) : 1.0;
        m[i] = std::isfinite(v) ? std::clamp(v, 0.0, 10.0) : 1.0;
        all_one = all_one && m[i] == 1.0;
    }
    if (m[0] != g_logged[0] || m[1] != g_logged[1] || m[2] != g_logged[2]) {
        if (g_logged[0] >= 0 || !all_one)
            NXLOG_I(kTag, "battle rewards: EXP x%.2f, class EXP x%.2f, gold x%.2f%s", m[0], m[1], m[2], on ? "" : " (cheats off)");
        std::copy(m, m + 3, g_logged);
    }
    if (all_one && !g_touched) return;   // nothing to do and nothing to put back: the table is not even looked at

    const uint64_t first_row = find_rows(kGrowTable, kRows, kStride);
    if (!first_row) return;
    const uint64_t rows = first_row + 8;   // its EXP column
    std::array<uint64_t, kRows> cur{};
    for (uint32_t i = 0; i < kRows; ++i)
        std::memcpy(&cur[i], reinterpret_cast<const void*>(static_cast<uintptr_t>(rows + uint64_t{i} * kStride)), 8);
    if (rows != g_rows || !g_touched || cur != g_written) {
        if (g_touched && rows == g_rows) NXLOG_I(kTag, "battle rewards: the table holds other values than the ones written: taken as the game's own");
        g_rows = rows;
        g_orig = cur;
        g_touched = false;
    }
    std::array<uint64_t, kRows> want = g_orig;
    for (uint32_t i = 0; i < kRows; ++i)
        for (int k = 0; k < 3; ++k) want[i] = with_field(want[i], kFields[k], scaled(field_of(g_orig[i], kFields[k]), m[k], kFields[k].max));
    int changed = 0;
    for (uint32_t i = 0; i < kRows; ++i) {
        if (want[i] == cur[i]) continue;
        std::memcpy(reinterpret_cast<void*>(static_cast<uintptr_t>(rows + uint64_t{i} * kStride)), &want[i], 8);
        ++changed;
    }
    g_written = want;
    g_touched = want != g_orig;
    if (changed) NXLOG_I(kTag, "battle rewards: %d of %u levels written (%s)", changed, kRows, g_touched ? "scaled" : "the game's own values back");
}
