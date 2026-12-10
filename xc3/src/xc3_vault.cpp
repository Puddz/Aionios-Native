// SPDX-License-Identifier: GPL-3.0-or-later
// xc3_vault: the standalone Heroes' Vault ([xc3] vault): the Vault's own menu with no main game, its own save folder, and stages
// and heroes that unlock from play inside it. docs/HEROES_VAULT.md describes it and says which lists to edit.
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "nxrt/abi.h"
#include "nxrt/config.h"
#include "nxrt/dispatch.h"
#include "nxrt/hooks.h"
#include "nxrt/log.h"
#include "nxrt/memory.h"
#include "nxrt/platform.h"
#include "nxrt/services.h"

namespace {
constexpr const char* kTag = "vault";
constexpr uint64_t kBlockOff = 0x60, kBlockSize = 0x340;   // the Vault's progress in its component (and in a main-game save)
uint64_t g_base = 0;
uint64_t g_app = 0, g_component = 0;
bool g_on = false;
std::string g_dir;                       // the standalone's own save folder
std::vector<uint8_t> g_saved;            // the progress block as last written
bool g_mission_started = false;
int g_menu_frames = -1;               // frames since the top menu opened; -1 once its notice has been shown
bool s_notices = true;
bool g_leaving = false;

template <typename T> T rd(uint64_t a) { T v{}; std::memcpy(&v, reinterpret_cast<const void*>(static_cast<uintptr_t>(a)), sizeof v); return v; }
template <typename T> void wr(uint64_t a, T v) { std::memcpy(reinterpret_cast<void*>(static_cast<uintptr_t>(a)), &v, sizeof v); }
uint8_t* ptr(uint64_t a) { return reinterpret_cast<uint8_t*>(static_cast<uintptr_t>(a)); }

// Calls a guest function from inside a hook and puts the hook's own link register and stack pointer back.
uint64_t call(Ctx* c, uint64_t fn, uint64_t a0 = 0, uint64_t a1 = 0, uint64_t a2 = 0) {
    const uint64_t lr = c->x[30], sp = c->x[31];
    c->x[0] = a0; c->x[1] = a1; c->x[2] = a2;
    nxrt::dispatch_call(c, g_base + fn);
    c->x[30] = lr; c->x[31] = sp;
    return c->x[0];
}

uint64_t call8(Ctx* c, uint64_t fn, uint64_t x8, uint64_t a0 = 0, uint64_t a1 = 0, uint64_t a2 = 0) {
    c->x[8] = x8;
    return call(c, fn, a0, a1, a2);
}

// Stage progression. In the main game every stage has a condition on the story or on a quest (BTL_BladeOps_Stage, UnlockCondition);
// the standalone has neither, so a stage opens once this many stages have been cleared. The list is the stage's own difficulty
// rating minus one, which leaves every stage reachable.
constexpr int kStages = 20;
constexpr uint8_t kClearsNeeded[kStages + 1] = {0,
    0, 1, 1, 2, 3, 4, 5, 5, 1, 5,      // stages 1-10
    6, 3, 7, 5, 9, 9, 8, 7, 9, 9};     // stages 11-20
constexpr uint32_t kOwnCondition = 0xff00;   // UnlockCondition values the standalone answers itself: 0xff00 + stage

bool stage_cleared(int stage) { return g_component && rd<uint8_t>(g_component + kBlockOff + static_cast<uint64_t>(stage - 1) * 0xc + 0xf) == 1; }
int stages_cleared() { int n = 0; for (int s = 1; s <= kStages; ++s) n += stage_cleared(s); return n; }
bool stage_open(int stage) { return stage >= 1 && stage <= kStages && stages_cleared() >= kClearsNeeded[stage]; }

// Points every stage's UnlockCondition at the standalone's own answer (the table is the game's copy in memory; no file is changed).
void stages_take_over(Ctx* c) {
    const uint64_t ctx = g_app + 0x208;
    const uint64_t reg = call(c, 0x356d50, ctx);
    const uint64_t table = call(c, 0x31cd10, reg, 0x20c);
    if (!table) return;
    const uint32_t first = static_cast<uint32_t>(call(c, 0x312090, table)), last = static_cast<uint32_t>(call(c, 0x3120a0, table));
    int n = 0;
    for (uint32_t id = first; id <= last && id <= kStages; ++id) {
        const uint64_t row = call(c, 0xe1c7f0, table + 0x18, id);
        if (!row) continue;
        const uint16_t want = static_cast<uint16_t>(kOwnCondition + id);
        if (rd<uint16_t>(row + 4) != want) { wr<uint16_t>(row + 4, want); ++n; }
    }
    if (n) NXLOG_I(kTag, "stage conditions taken over: %d rows (ids %u..%u), %d cleared so far", n, first, last, stages_cleared());
}

// Hero progression. In the main game a hero is usable in the Vault once they have joined the party there. The standalone has
// no main game: the six main characters are there from the start and every other hero joins when the Build Points earned so far
// (the Vault's own lifetime total, which spending in the Build Crafter does not lower) reach the number beside them.
// THE LIST TO EDIT: one line per hero, in the order they join. pc = the game's character number.
struct HeroUnlock { uint8_t pc; uint32_t points; const char* name; };
constexpr HeroUnlock kHeroes[] = {
    { 7,   1000, "Ethel"},
    {17,   2500, "Valdi"},
    {18,   4500, "Zeon"},
    { 8,   7000, "Riku & Manana"},
    {19,  10000, "Teach"},
    {27,  13000, "Gray"},
    {10,  16500, "Isurd"},
    {21,  20000, "Juniper"},
    {22,  24000, "Ashera"},
    {20,  28000, "Alexandria"},
    {13,  32500, "Monica"},
    {24,  37000, "Fiona"},
    {23,  42000, "Triton"},
    {26,  47000, "Ghondor"},
    {11,  52500, "Miyabi"},
    {12,  58000, "Cammuravi"},
    {25,  64000, "Segiri"},
    {15,  70000, "Nia"},
    {16,  76000, "Melia"},
    {29,  82000, "Mwamba"},
    {32,  86000, "Ino"},
    {33,  90000, "Masha"},
    {44,  94000, "Shimmer"},
    {34,  97000, "Shulk"},
    {35, 100000, "Rex"},
};
uint32_t build_points() { return g_component ? rd<uint32_t>(g_component + kBlockOff + 0x330) : 0; }
bool hero_open(uint32_t pc) {
    if (pc >= 1 && pc <= 6) return true;
    const uint32_t pts = build_points();
    for (const HeroUnlock& h : kHeroes)
        if (h.pc == pc) return pts >= h.points;
    return false;
}

// What the standalone keeps between sessions, in one file of its own: the Vault's progress block (scores, clears, Build Points,
// Build Crafter levels) and the game's one-bit flags, which is where "this tutorial has been shown" lives.
constexpr uint64_t kFlagsOff = 0x1700, kFlagsSize = 0x2000;   // one-bit flags in the game data
uint64_t g_gamedata = 0;
uint64_t g_announced = 0;          // the heroes the player has been told about: bit = character number
std::vector<uint8_t> g_file_flags; // the flags as read from the file, until the game data is known
std::filesystem::path progress_path() { return std::filesystem::u8path(g_dir) / "vault_progress.bin"; }
constexpr char kMagic[] = "XC3VLT04";
constexpr size_t kStateSize = kBlockSize + kFlagsSize + 8;

void state_read(std::vector<uint8_t>& out) {
    out.resize(kStateSize);
    std::memcpy(out.data(), ptr(g_component + kBlockOff), kBlockSize);
    if (g_gamedata) std::memcpy(out.data() + kBlockSize, ptr(g_gamedata + kFlagsOff), kFlagsSize);
    else if (g_file_flags.size() == kFlagsSize) std::memcpy(out.data() + kBlockSize, g_file_flags.data(), kFlagsSize);
    else std::memset(out.data() + kBlockSize, 0, kFlagsSize);
    std::memcpy(out.data() + kBlockSize + kFlagsSize, &g_announced, 8);
}

void progress_load() {
    if (!g_component) return;
    std::vector<uint8_t> b(kStateSize);
    char head[8] = {};
    bool ok = false;
    const std::filesystem::path file = progress_path();
    std::error_code ec;
    if (std::filesystem::exists(file, ec)) {
        std::ifstream f(file, std::ios::binary);
        f.read(head, 8);
        f.read(reinterpret_cast<char*>(b.data()), static_cast<std::streamsize>(b.size()));
        ok = f.good() && !std::memcmp(head, kMagic, 8);
        f.close();
        if (!ok) {   // keep what cannot be read: the new Vault must not overwrite it
            std::filesystem::path bad = file;
            bad += ".bad";
            std::filesystem::rename(file, bad, ec);
            NXLOG_W(kTag, "vault_progress.bin is not a Vault progress file of this version: kept as vault_progress.bin.bad, a new Vault starts");
        }
    } else {
        NXLOG_I(kTag, "no saved progress in %s: a new Vault", g_dir.c_str());
    }
    if (ok) {
        std::memcpy(ptr(g_component + kBlockOff), b.data(), kBlockSize);
        g_file_flags.assign(b.begin() + kBlockSize, b.begin() + kBlockSize + kFlagsSize);
        if (g_gamedata) std::memcpy(ptr(g_gamedata + kFlagsOff), g_file_flags.data(), kFlagsSize);
        std::memcpy(&g_announced, b.data() + kBlockSize + kFlagsSize, 8);
        NXLOG_I(kTag, "progress loaded from %s", g_dir.c_str());
    }
    // Test aids (environment only): start with this many Build Points / with the first N stages cleared.
    if (const char* e = std::getenv("XC3_VAULT_TEST_POINTS")) {
        const uint32_t want = static_cast<uint32_t>(std::strtoul(e, nullptr, 10));
        if (rd<uint32_t>(g_component + kBlockOff + 0x330) < want) wr<uint32_t>(g_component + kBlockOff + 0x330, want);
    }
    if (const char* e = std::getenv("XC3_VAULT_TEST_CLEARED")) {
        const int n = std::atoi(e);
        for (int st = 1; st <= n && st <= 20; ++st) {
            const uint64_t rec = g_component + kBlockOff + 4 + static_cast<uint64_t>(st - 1) * 0xc;
            if (rd<uint32_t>(rec) < 2) wr<uint32_t>(rec, 2);
            wr<uint8_t>(rec + 0xb, 1);
        }
    }
    state_read(g_saved);
    if (!ok) g_saved.clear();   // a new Vault is written on the first check
}

// Writes the file when its content would differ: to a temporary file first, which replaces the old one only when it is whole.
void progress_save_if_changed() {
    if (!g_component) return;
    std::vector<uint8_t> now;
    state_read(now);
    if (now == g_saved) return;
    std::error_code ec;
    std::filesystem::create_directories(std::filesystem::u8path(g_dir), ec);
    const std::filesystem::path file = progress_path();
    std::filesystem::path tmp = file;
    tmp += ".tmp";
    bool ok = false;
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        f.write(kMagic, 8);
        f.write(reinterpret_cast<const char*>(now.data()), static_cast<std::streamsize>(now.size()));
        f.flush();
        ok = f.good();
    }
    if (ok) {
        std::filesystem::rename(tmp, file, ec);
        ok = !ec;
    }
    static bool s_warned = false;
    if (!ok) {   // tried again at the next check
        if (!s_warned) NXLOG_W(kTag, "the progress could not be written to %s%s%s", g_dir.c_str(), ec ? ": " : "", ec ? ec.message().c_str() : "");
        s_warned = true;
        return;
    }
    s_warned = false;
    g_saved = std::move(now);
    NXLOG_I(kTag, "progress saved: %u Build Points, %d stages cleared", build_points(), stages_cleared());
}

// Hero notices, in the game's own message window (the one that asks "Sortie as this Hero?"). The window's parameters:
// +0x00 its type, +0x08 the message, +0x38 the buttons (0x30 each), +0x1c4 two numbers the game's own callers set to 8 and 2,
// +0x1b8 the number of buttons. A text is 0x30 bytes and f91a60 fills one from a plain string.
std::string with_commas(uint32_t v) {
    std::string s = std::to_string(v);
    for (int i = static_cast<int>(s.size()) - 3; i > 0; i -= 3) s.insert(static_cast<size_t>(i), ",");
    return s;
}

// The text of the notice: the heroes that became available since the last one, and the locked hero that costs least. Marks the
// heroes it names as announced. The list may be in any order.
std::string notice_text() {
    const uint32_t pts = build_points();
    std::string names;
    int fresh = 0;
    const HeroUnlock* next = nullptr;
    for (const HeroUnlock& h : kHeroes) {
        const uint64_t bit = 1ull << (h.pc & 63);
        if (pts >= h.points) {
            if (!(g_announced & bit)) { names += fresh++ ? ", " : ""; names += h.name; g_announced |= bit; }
        } else if (!next || h.points < next->points) {
            next = &h;
        }
    }
    std::string t;
    if (fresh) t = std::string(fresh == 1 ? "New Hero unlocked: " : "New Heroes unlocked: ") + names + "\n";
    if (next)
        t += std::string("Next Hero: ") + next->name + " at " + with_commas(next->points) + " Build Points (" + with_commas(next->points - pts) + " to go)";
    else
        t += "Every Hero is unlocked.";
    return t;
}

uint64_t g_dialog = 0;     // the window's handle (the game's object), made once
void notice_show(Ctx* c, const std::string& text) {
    static uint8_t params[0x210];
    static uint64_t slot[2];
    static std::string kept;
    const uint64_t ctx = g_app + 0x208;
    if (!g_dialog) {
        call8(c, 0x5a92a0, reinterpret_cast<uint64_t>(&g_dialog), ctx, 4);
        if (!g_dialog) { NXLOG_W(kTag, "no message window handle: the notice is not shown"); return; }
    }
    call(c, 0x5a9390, g_dialog);
    kept = text;
    std::memset(params, 0, sizeof params);
    const uint64_t p = reinterpret_cast<uint64_t>(params);
    wr<uint64_t>(p, g_base + 0x1a2c720);
    call(c, 0xf91a60, p + 8, reinterpret_cast<uint64_t>(kept.c_str()));
    call(c, 0xf91a60, p + 0x38, reinterpret_cast<uint64_t>("OK"));
    wr<uint64_t>(p + 0x1b8, 1);
    wr<uint64_t>(p + 0x1c4, 8ull | (2ull << 32));
    slot[0] = g_dialog;
    call(c, 0x5d4380, ctx, p, reinterpret_cast<uint64_t>(slot));
    NXLOG_I(kTag, "notice: %s", text.c_str());
}
}  // namespace

// Before the game starts: the standalone keeps everything it writes in a folder of its own.
void xc3_vault_config() {
    g_on = nxrt::config_get_bool("xc3", "vault", false);
    if (!g_on) return;
    std::string save = nxrt::services::save_dir();   // the folder the normal game would use, whatever names it
    while (!save.empty() && (save.back() == '/' || save.back() == '\\')) save.pop_back();
    g_dir = save + "-vault";
    nxrt::config_set("fs", "save_dir", g_dir.c_str());
    _putenv_s("NXRT_FS_SAVE_DIR", g_dir.c_str());    // the environment wins over the settings file: both must name it
    NXLOG_I(kTag, "standalone Heroes' Vault: save folder %s", g_dir.c_str());
}

void xc3_vault_install(uint64_t main_base) {
    if (!g_on) return;
    g_base = main_base;
    static const bool s_menu_first = nxrt::config_get_bool("xc3", "vault_menu_first", true);
    s_notices = nxrt::config_get_bool("xc3", "vault_notices", true);
    // The app object creates the game here (x0 = app). Its start mode (app+0x670) is 0 in the retail game: the title screen. 9 is a
    // start sequence that skips the title and the save files and asks for Vault mission 1.
    nxrt::hook_add_entry(g_base + 0x1280, [](Ctx* c, uint64_t, void*) -> int {
        g_app = c->x[0];
        NXLOG_I(kTag, "create game: app 0x%llx, start mode %u -> 9; [app+0x208] = 0x%llx", static_cast<unsigned long long>(g_app), rd<uint32_t>(g_app + 0x670),
                static_cast<unsigned long long>(rd<uint64_t>(g_app + 0x208)));
        wr<uint32_t>(g_app + 0x670, 9);
        return 0;
    });
    nxrt::hook_add_entry(g_base + 0x27c040, [](Ctx* c, uint64_t, void*) -> int {
        const uint64_t lr = c->x[30] - g_base;
        NXLOG_I(kTag, "start mission: component 0x%llx, mission %u (lr main+0x%llx)", static_cast<unsigned long long>(c->x[0]), c->x[1] ? rd<uint32_t>(c->x[1]) : 0,
                static_cast<unsigned long long>(lr));
        if (!g_component) {
            const Ctx keep = *c;
            g_component = c->x[0];
            static uint64_t slot;
            slot = g_app + 0x208;
            g_gamedata = call(c, 0xf93300, reinterpret_cast<uint64_t>(&slot));
            progress_load();
            *c = keep;
        } else if (g_component != c->x[0]) {
            NXLOG_W(kTag, "the Vault's component moved: 0x%llx -> 0x%llx", static_cast<unsigned long long>(g_component), static_cast<unsigned long long>(c->x[0]));
            g_component = c->x[0];
        }
        if (lr == 0xe3d5cc) {
            if (const char* e = std::getenv("XC3_VAULT_TEST_STAGE")) {   // test aid: load this stage directly
                if (c->x[1]) wr<uint32_t>(c->x[1], static_cast<uint32_t>(std::atoi(e)));
                g_mission_started = true;
                return 0;
            }
        }
        if (lr == 0xe3d5cc && s_menu_first) {   // the start sequence's own request: open the top menu instead of mission 1
            static uint64_t null_handle[2] = {0, 0};
            call(c, 0x603590, g_app + 0x208, reinterpret_cast<uint64_t>(null_handle), 1);
            c->x[0] = 0;
            return 1;
        }
        g_mission_started = true;
        return 0;
    });
    nxrt::hook_add_entry(g_base + 0x603590, [](Ctx* c, uint64_t, void*) -> int {
        NXLOG_I(kTag, "open top menu: ctx 0x%llx, from terminal %u (lr main+0x%llx)", static_cast<unsigned long long>(c->x[0]), static_cast<unsigned>(c->x[2] & 1),
                static_cast<unsigned long long>(c->x[30] - g_base));
        // Test aid: end the run when a mission's result has been written and the menu comes back.
        if (c->x[30] - g_base == 0x29eed8 && std::getenv("XC3_VAULT_TEST_QUIT_AFTER_RESULT")) {
            progress_save_if_changed();
            g_leaving = true;
            nxrt::platform::request_quit();
        }
        return 0;
    });
    // Leaving the Vault restores the main game the session started from. The standalone has none: it saves and closes.
    nxrt::hook_add_entry(g_base + 0x279c80, [](Ctx* c, uint64_t, void*) -> int {
        NXLOG_I(kTag, "leave (lr main+0x%llx): the standalone closes", static_cast<unsigned long long>(c->x[30] - g_base));
        progress_save_if_changed();
        g_leaving = true;
        nxrt::platform::request_quit();
        c->x[0] = 0;
        return 1;
    });
    // The top menu stays alive under the mission list, the roster and the Build Crafter. It goes away in two cases: a
    // mission starts, or the player chose Return. Return would put the player in the main game's field, so the standalone
    // saves and closes instead.
    nxrt::hook_add_entry(g_base + 0x9b45c0, [](Ctx*, uint64_t, void*) -> int {
        g_mission_started = false;
        g_menu_frames = 0;
        return 0;
    });
    nxrt::hook_add_entry(g_base + 0x9b4740, [](Ctx*, uint64_t, void*) -> int {
        if (g_mission_started || g_leaving) return 0;
        NXLOG_I(kTag, "Return on the top menu: the standalone closes");
        progress_save_if_changed();
        g_leaving = true;
        nxrt::platform::request_quit();
        return 0;
    });
    // The top menu's own frame: a moment after it opens, tell the player which heroes are new and what comes next.
    nxrt::hook_add_entry(g_base + 0x9b51c0, [](Ctx* c, uint64_t, void*) -> int {
        if (g_menu_frames < 0 || ++g_menu_frames != 45) return 0;
        if (!s_notices) { notice_text(); g_menu_frames = -1; return 0; }   // still counted as told
        const Ctx keep = *c;                      // the menu's own function runs after this with its registers as they were
        notice_show(c, notice_text());
        *c = keep;
        g_menu_frames = -1;
        return 0;
    });
    // The top menu works out here which of the three modes are locked; the mission list asks the same question per stage.
    nxrt::hook_add_entry(g_base + 0x9b5240, [](Ctx* c, uint64_t, void*) -> int {
        const Ctx keep = *c;
        stages_take_over(c);
        *c = keep;
        return 0;
    });
    nxrt::hook_add_entry(g_base + 0x362870, [](Ctx* c, uint64_t, void*) -> int {
        const uint32_t id = c->x[1] ? rd<uint32_t>(c->x[1]) : 0;
        if ((id & 0xff00) != kOwnCondition || id > 0xffff) return 0;
        c->x[0] = stage_open(static_cast<int>(id & 0xff)) ? 1 : 0;
        return 1;
    });
    // "Is this hero available in the Vault" (x1 = character number): the standalone's own list answers.
    nxrt::hook_add_entry(g_base + 0x28cfb0, [](Ctx* c, uint64_t, void*) -> int {
        c->x[0] = hero_open(static_cast<uint32_t>(c->x[1])) ? 1 : 0;
        return 1;
    });
    // Four stages belong to Shimmer's quests in the main game and force her into the party until the quest is done. The standalone
    // has no quests: they count as done, and those stages take any hero like the others.
    nxrt::hook_add_entry(g_base + 0x28d6d0, [](Ctx* c, uint64_t, void*) -> int {
        c->x[0] = 1;
        return 1;
    });
    // The mission list asks the same of the quest log before it confirms one of those stages ("the playable Hero will be locked to
    // Shimmer"): done here too, so the usual hero choice follows.
    nxrt::hook_add_mid(g_base + 0x9b1558, [](Ctx* c, uint64_t, void*) -> int {
        c->x[0] = 1;
        return 0;
    });
    // The roster lists Nia and Melia only after the main story (a New Game Plus bit): here the list above decides.
    nxrt::hook_add_entry(g_base + 0x660d20, [](Ctx* c, uint64_t, void*) -> int {
        c->x[0] = 1;
        return 1;
    });
    // Once a frame (the frame gate): write the progress when it has changed.
    nxrt::hook_add_mid(g_base + 0x14433a0, [](Ctx*, uint64_t, void*) -> int {
        static uint32_t n = 0;
        if (g_leaving) {
            // The window's own loop ends the process on the request. Where nothing does (a run without a window), end it here,
            // the way the window's close button does: the game must not go on into the field behind the menu.
            static int since = 0;
            if (++since == 6) {
                NXLOG_I(kTag, "the standalone has closed");
                nxrt::log_flush();
                std::_Exit(0);
            }
            return 0;
        }
        if ((++n & 63) == 0) progress_save_if_changed();
        return 0;
    });
}
