// SPDX-License-Identifier: GPL-3.0-or-later
// xc3_quit_menu: "Return to Desktop" at the end of the main menu's System page and "Quit Game" at the end of the title screen's list
// ([xc3] quit_in_menus). Both ask first, in the window the game itself uses for "Return to Title Screen".
//
// The System page is a table of the game (nine rows: name, hint, command). The port hands the game a copy with a tenth row. It carries the
// command of "Return to Title Screen", so the game treats it alike in every way and opens its window; only the question in it and what
// happens after Yes are the port's. The title screen's list is made by code, one call for each entry, and gets one call more. What the
// game does with an entry it does not know is nothing, so the button is taken there before the game sees it.
//
// The texts are the port's own, in the nine languages of the game, and stand in copies of three text tables. The tables the game loaded
// are left as they are. Nothing here needs a lifter site: every function is called through a table and is wrapped in it.
#include "xc3_quit_menu.h"

#include <chrono>
#include <cstring>

#include "nxrt/abi.h"
#include "nxrt/config.h"
#include "nxrt/diag.h"
#include "nxrt/dispatch.h"
#include "nxrt/log.h"
#include "nxrt/memory.h"
#include "nxrt/platform.h"
#include "nxrt/services.h"

namespace xc3::quit_menu {
namespace {
constexpr const char* kTag = "xc3";

// Called through a table: wrapped.
constexpr uint64_t kTitleUpdate  = 0x7100b89110ull;     // (page, time): the title page, once a tick
constexpr uint64_t kTitleEvent   = 0x7100b8c3c0ull;     // (listener, event): its buttons
constexpr uint64_t kTitleAnswer  = 0x7100b8cd40ull;     // (delegate): its Yes/No window has been closed
constexpr uint64_t kSystemChoose = 0x7100ac2e80ull;     // (page, {table, row}): an entry of the System page was chosen
constexpr uint64_t kSystemAnswer = 0x7100ac6040ull;     // (delegate): the window of "Return to Title Screen" has been closed
// Called.
constexpr uint64_t kAddEntry = 0x7100971ea0ull;         // (panel, key of msg_mnu_title, number): one more entry of the title's list
constexpr uint64_t kSetCount = 0x7100830670ull;         // (list, entries)
constexpr uint64_t kDrawList = 0x710082ee80ull;         // (list)
constexpr uint64_t kAsk      = 0x7100b8bbe0ull;         // (title page): opens its Yes/No window, about Future Redeemed

constexpr uint64_t kLists = 0x7101ae7940ull;            // -> 21 lists of {hash of the name, table}
constexpr uint32_t kEntry = 9;                          // our entry's number in the title's list; the game's are 1 to 8

// A table with a row of ours, or with one text of the game's that ours takes the place of while our window is open.
struct Table {
    const char* what;
    uint32_t name;
    uint32_t like;      // key of the row our row is a copy of; 0: no row
    uint32_t key;       // our row's key
    uint32_t asks;      // key of the row whose text is the question; 0: none
};
enum { kTitleText, kMenuText, kWindowText, kSystemPage };
constexpr uint32_t kTitleKey = 0x51a17001, kMenuKey = 0x51a17002, kPageKey = 0x51a17003;
constexpr Table kTables[] = {
    {"msg_mnu_title", 0x6d15742f, 0x0481736a, kTitleKey, 0x0ac03341},
    {"msg_mnu_mainmenu", 0x73566a46, 0x5797b9fb, kMenuKey, 0},
    {"msg_mnu_generic_window_ms", 0x1b7362ad, 0, 0, 0xde113226},
    {"the System page", 0xb30ae3f7, 0x7cc46ee4, kPageKey, 0},
};

uint64_t g_base = 0;
nxrt::GuestFn g_title_update = nullptr, g_title_event = nullptr, g_title_answer = nullptr, g_choose = nullptr, g_system_answer = nullptr;
bool g_asking = false;          // the window that is open is ours

uint64_t at(uint64_t guest) { return g_base + (guest - 0x7100000000ull); }
uint8_t* ptr(uint64_t a) { return reinterpret_cast<uint8_t*>(static_cast<uintptr_t>(a)); }
template <class T> T rd(uint64_t a) { T v; std::memcpy(&v, ptr(a), sizeof v); return v; }
template <class T> void wr(uint64_t a, T v) { std::memcpy(ptr(a), &v, sizeof v); }
template <class T> bool read(uint64_t a, T& v) { return a >= 0x10000 && nxrt::mem::is_mapped(a, sizeof v) && (v = rd<T>(a), true); }

uint64_t call(Ctx* c, uint64_t guest, uint64_t x0, uint64_t x1 = 0, uint64_t x2 = 0) {
    Ctx saved;
    std::memcpy(&saved, c, sizeof saved);
    c->x[0] = x0; c->x[1] = x1; c->x[2] = x2;
    nxrt::dispatch_call(c, at(guest));
    const uint64_t r = c->x[0];
    std::memcpy(c, &saved, sizeof saved);
    return r;
}

const Words& words() {
    using L = nxrt::services::Language;
    switch (nxrt::services::profile().language) {
        case L::Japanese: return kWords[1];
        case L::French: case L::CanadianFrench: return kWords[2];
        case L::German: return kWords[3];
        case L::Italian: return kWords[4];
        case L::Spanish: case L::LatinAmericanSpanish: return kWords[5];
        case L::Chinese: case L::SimplifiedChinese: return kWords[6];
        case L::Taiwanese: case L::TraditionalChinese: return kWords[7];
        case L::Korean: return kWords[8];
        default: return kWords[0];
    }
}

// ---- the tables -------------------------------------------------------------------------------------------------------------------

struct Copy {
    std::vector<uint8_t> bytes;             // empty: not made
    uint32_t question = 0;                  // where in it the place of the question's text stands; 0: none
    uint32_t theirs = 0, ours = 0;          // the two texts
    uint64_t address() const { return static_cast<uint64_t>(reinterpret_cast<uintptr_t>(bytes.data())); }
};
Copy g_copy[std::size(kTables)];
std::vector<std::vector<uint8_t>> g_old;    // copies made for tables the game has loaded again since: a page may still point into them

bool make(size_t i, uint64_t from) {
    const Table& t = kTables[i];
    const Words& w = words();
    if (!nxrt::mem::is_mapped(from, kHeader)) return false;
    const uint32_t size = rd<uint32_t>(from + 0x28) + rd<uint32_t>(from + 0x2c);
    if (size < kHeader || size > 0x100000 || !nxrt::mem::is_mapped(from, size)) return false;
    Grown g(std::vector<uint8_t>(ptr(from), ptr(from) + size));
    if (!g.good()) return false;
    Copy made;
    if (t.like) {
        const int row = g.add_row(t.like, t.key);
        if (row < 0) return false;
        // The System page's row names its text by the row's number in msg_mnu_mainmenu.
        if (i == kSystemPage) {
            // Without the other two there is no name or no question for it: then no row either.
            if (g_copy[kMenuText].bytes.empty() || g_copy[kWindowText].bytes.empty()) return false;
            const int text = Grown(g_copy[kMenuText].bytes).row_of(kMenuKey);
            g.set_u16(row, 4, static_cast<uint16_t>(text + 1));
        } else {
            g.set_u32(row, kTextAt, g.add_text(i == kTitleText ? w.quit : w.desktop));
        }
    }
    if (t.asks) {
        const int row = g.row_of(t.asks);
        if (row < 0) return false;
        made.ours = g.add_text(i == kTitleText ? w.ask : w.ask_unsaved);
        made.theirs = g.u32(row, kTextAt);
        made.question = g.place(row, kTextAt);
    }
    made.bytes = g.take();
    if (!g_copy[i].bytes.empty()) g_old.push_back(std::move(g_copy[i].bytes));
    g_copy[i] = std::move(made);
    return true;
}

// The game keeps its tables' places in 21 lists of {hash of the name, table} (0x7100e1b340) and, while a save is loaded, by number as well
// (0x710031ccd0, 0x710031cd10).
void hand_out() {
    static bool told[std::size(kTables)] = {}, failed[std::size(kTables)] = {};
    uint64_t numbered = 0;
    int32_t which = 0;
    uint64_t p = 0;
    if (read(at(0x7101b000f8ull), which) && which > 0 && which <= 64 && read(at(0x7101b27b68ull), p) && read(p + 8, p) && read(p, p) && read(p + 0x678, p) &&
        read(p + 0x198, p) && read(p + 8ull * static_cast<uint32_t>(which), p) && nxrt::mem::is_mapped(p + 0x23a000, 0x2b00))
        numbered = p + 0x23a000;
    const uint64_t lists = rd<uint64_t>(at(kLists));
    if (!lists || !nxrt::mem::is_mapped(lists, 21 * 16)) return;
    for (size_t i = 0; i < std::size(kTables); ++i) {
        uint64_t from = 0;
        for (uint64_t l = lists; l < lists + 21 * 16; l += 16) {
            const uint64_t v = rd<uint64_t>(l) ? rd<uint64_t>(l + 8) : 0;
            if (!v || !nxrt::mem::is_mapped(v, 16)) continue;
            const uint64_t first = rd<uint64_t>(v), end = rd<uint64_t>(v + 8);
            if (!first || end <= first || end - first > 0x10000 || !nxrt::mem::is_mapped(first, end - first)) continue;
            for (uint64_t r = first; r < end; r += 16) {
                if (rd<uint32_t>(r) != kTables[i].name) continue;
                const uint64_t now = rd<uint64_t>(r + 8);
                if (!now || (!g_copy[i].bytes.empty() && now == g_copy[i].address())) continue;
                if (!make(i, now)) {
                    if (!failed[i]) NXLOG_W(kTag, "quit in the menus: %s is not the table this was written for", kTables[i].what);
                    failed[i] = true;
                    continue;
                }
                from = now;
                wr(r + 8, g_copy[i].address());
            }
        }
        if (g_copy[i].bytes.empty()) continue;
        static uint64_t own[std::size(kTables)] = {};
        if (from) own[i] = from;
        if (numbered && own[i])
            for (uint32_t n = 0; n < 0x2a7; ++n) {
                if (rd<uint64_t>(numbered + 8ull * n) == own[i]) wr(numbered + 8ull * n, g_copy[i].address());
                const uint64_t o = rd<uint64_t>(numbered + 0x1540 + 8ull * n);
                if (o && nxrt::mem::is_mapped(o, 0x20) && rd<uint64_t>(o + 0x18) == own[i]) wr(o + 0x18, g_copy[i].address());
            }
        if (from && !told[i]) { told[i] = true; NXLOG_I(kTag, "quit in the menus: %s has the port's text or row", kTables[i].what); }
    }
}

void question(size_t table, bool ours) {
    Copy& c = g_copy[table];
    if (c.question) std::memcpy(c.bytes.data() + c.question, ours ? &c.ours : &c.theirs, 4);
}

// The window of a page: +0x33 closed by an answer, +0x28 which (1 yes).
bool said_yes(uint64_t window) { return window && rd<uint8_t>(window + 0x33) == 1 && rd<uint32_t>(window + 0x28) == 1; }

void quit(const char* from) {
    NXLOG_I(kTag, "quit from %s", from);
    nxrt::diag_set_exiting();
    nxrt::platform::request_quit();
}

// ---- the title screen -------------------------------------------------------------------------------------------------------------

void title_update(Ctx* c) {
    const uint64_t panel = rd<uint64_t>(c->x[0] + 0xa28), list = panel ? rd<uint64_t>(panel + 0x6b8) : 0;
    if (list && !g_copy[kTitleText].bytes.empty()) {
        const uint64_t first = rd<uint64_t>(panel + 0x28), end = rd<uint64_t>(panel + 0x30);
        if (first && end >= first + 0x38 && end - first < 32 * 0x38 && rd<uint32_t>(end - 8) != kEntry) {
            call(c, kAddEntry, panel, kTitleKey, kEntry);
            const uint64_t n = (rd<uint64_t>(panel + 0x30) - rd<uint64_t>(panel + 0x28)) / 0x38;
            call(c, kSetCount, list, n);
            call(c, kDrawList, list);
        }
    }
    g_title_update(c);
}

void title_event(Ctx* c) {
    const uint64_t page = rd<uint64_t>(c->x[0] + 0x18), event = c->x[1];
    const uint64_t panel = page ? rd<uint64_t>(page + 0xa28) : 0;
    if (panel && event && rd<uint8_t>(page + 0x61) == 1 && !(rd<uint8_t>(page + 0xf2) & 1) && rd<uint32_t>(panel + 0x18) == kEntry) {
        const uint16_t row = rd<uint16_t>(event);
        const uint32_t name = rd<uint32_t>(event + 4);
        const bool direction = rd<uint8_t>(event + 8) & 4;
        if (!direction && (row == 84 || row == 130 || row == 30) && (name == 0x6b0735f2 || (row != 84 && name == 0x7e9a3179))) {
            question(kTitleText, true);
            g_asking = true;
            wr<uint8_t>(page + 0xf2, 1);        // the page takes no buttons until the window is closed
            call(c, kAsk, page);
            c->x[0] = 1;
            return;
        }
    }
    g_title_event(c);
}

void title_answer(Ctx* c) {
    if (g_asking) {
        const uint64_t page = rd<uint64_t>(c->x[0] + 8), window = page ? rd<uint64_t>(page + 0x200) : 0;
        g_asking = false;
        question(kTitleText, false);
        if (said_yes(window)) { quit("the title screen"); return; }
        if (page) wr<uint8_t>(page + 0xf2, 0);
        return;
    }
    g_title_answer(c);
}

// ---- the System page --------------------------------------------------------------------------------------------------------------

void system_choose(Ctx* c) {
    const uint64_t item = c->x[1], table = item ? rd<uint64_t>(item) : 0;
    const Copy& page = g_copy[kSystemPage];
    if (table && !page.bytes.empty() && table == page.address() && !g_copy[kWindowText].bytes.empty()) {
        const uint32_t row = rd<uint32_t>(item + 8) - rd<uint32_t>(table + 0x10);
        g_asking = row < rd<uint32_t>(table + 0xc) && rd<uint32_t>(table + rd<uint32_t>(table + 0x20) + row * rd<uint32_t>(table + 0x24)) == kPageKey;
        question(kWindowText, g_asking);
    }
    g_choose(c);
}

void system_answer(Ctx* c) {
    if (g_asking) {
        const uint64_t page = rd<uint64_t>(c->x[0] + 8);
        g_asking = false;
        question(kWindowText, false);
        if (page && said_yes(rd<uint64_t>(page + 0x9d0))) { quit("the System page"); return; }
    }
    g_system_answer(c);
}

bool wrap(uint64_t guest, nxrt::GuestFn& orig, nxrt::GuestFn ours) {
    orig = nxrt::fn_lookup(at(guest));
    if (orig) nxrt::fn_register(at(guest), ours);
    else NXLOG_W(kTag, "quit in the menus: no function at 0x%llx", static_cast<unsigned long long>(guest));
    return orig != nullptr;
}
}  // namespace

void install(uint64_t main_base) {
    if (!nxrt::config_get_bool("xc3", "quit_in_menus", true)) return;
    g_base = main_base;
    wrap(kTitleUpdate, g_title_update, title_update);
    wrap(kTitleEvent, g_title_event, title_event);
    wrap(kTitleAnswer, g_title_answer, title_answer);
    wrap(kSystemChoose, g_choose, system_choose);
    wrap(kSystemAnswer, g_system_answer, system_answer);
}

void tick() {
    using namespace std::chrono;
    static steady_clock::time_point next;
    const auto now = steady_clock::now();
    if (!g_base || now < next) return;
    next = now + milliseconds(200);
    hand_out();
}

}  // namespace xc3::quit_menu
