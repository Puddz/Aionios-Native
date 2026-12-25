// SPDX-License-Identifier: GPL-3.0-or-later
#include "nxrt/cheats.h"

#include <windows.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <map>
#include <mutex>
#include <set>

#include "nxrt/config.h"
#include "nxrt/input_source.h"
#include "nxrt/log.h"
#include "nxrt/memory.h"

namespace nxrt::cheats {
namespace {

constexpr char kTag[] = "cheats";
constexpr char kAppIdDefault[] = "0100e95004038000";

// Where the main program's parts lie, as offsets from its base. Zero where unknown.
struct MainLayout {
    uint64_t text_end = 0;
    uint64_t ro_start = 0, ro_end = 0;
    uint64_t image_end = 0;                     // after .bss, rounded up to a page
};

struct State {
    std::mutex mu;
    RuntimeConfig cfg{};
    std::vector<CheatProgram> programs;
    std::string nso_bid;
    uint64_t nso_text_end = 0;
    MainLayout layout{};                        // of the main program in [fs] exefs (the game's own, unpatched)
    uint64_t pending_main_base = 0;
    bool pending_config_load = false;
    bool initialized = false;
    bool warned_unsafe = false;
    bool started = false;                       // init_from_config ran: a reload has a base to load against
    bool reloading = false;                     // the next load is a reload (logged even with nothing on)
    bool tsv_known = false;                     // .cheats_enabled.tsv existed at the last load
    std::filesystem::file_time_type tsv_time{}; // its time then
    uint64_t next_check_ms = 0;                 // when the frame tick looks at the file again

    struct BuiltIn { TakenBy by; uint64_t at = 0, size = 0; };
    std::vector<BuiltIn> built;                 // what mods changed in main's code (load_built_in)
    std::vector<OwnCheat> own;                  // the title's own cheats
    std::map<std::string, TakenBy> taken;       // those of them a mod does
    bool taken_known = false;                   // `taken` fits the lists above and `programs`
};

State& state() {
    static State s;
    return s;
}

std::string to_lower(std::string s) {
    for (char& ch : s) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return s;
}

std::string trim(std::string s) {
    auto ws = [](unsigned char c) { return std::isspace(c) != 0; };
    while (!s.empty() && ws(static_cast<unsigned char>(s.front()))) s.erase(s.begin());
    while (!s.empty() && ws(static_cast<unsigned char>(s.back()))) s.pop_back();
    return s;
}

bool is_hex(const std::string& s) {
    if (s.empty()) return false;
    for (unsigned char c : s) {
        if (!std::isxdigit(c)) return false;
    }
    return true;
}

std::vector<std::string> split_csv(const std::string& raw) {
    std::vector<std::string> out;
    size_t i = 0;
    while (i < raw.size()) {
        const size_t comma = raw.find(',', i);
        const size_t end = comma == std::string::npos ? raw.size() : comma;
        std::string item = trim(raw.substr(i, end - i));
        if (!item.empty()) out.push_back(std::move(item));
        if (comma == std::string::npos) break;
        i = comma + 1;
    }
    return out;
}

bool list_has(const std::vector<std::string>& v, const std::string& target) {
    return std::find(v.begin(), v.end(), target) != v.end();
}

uint64_t effective_main_base(const RuntimeConfig& cfg) {
    return cfg.main_base ? cfg.main_base : nxrt::mem::kMainBase;
}
uint64_t effective_heap_base(const RuntimeConfig& cfg) {
    return cfg.heap_base ? cfg.heap_base : nxrt::mem::kHeapBase;
}
uint64_t effective_alias_base(const RuntimeConfig& cfg) {
    return cfg.alias_base ? cfg.alias_base : nxrt::mem::alias_base();
}

// The address this runtime answers for svcGetInfo AslrRegionAddress (kAslrRegionAddress in kernel/svc_info.cpp).
constexpr uint64_t kAslrRegionBase = 0x0008000000ull;
uint64_t effective_aslr_base(const RuntimeConfig& cfg) {
    return cfg.aslr_base ? cfg.aslr_base : kAslrRegionBase;
}

// Memory regions of the cheat format: 0 main, 1 heap, 2 alias, 3 aslr, 4 non-relative (the offset is the address).
bool valid_region(uint32_t region) {
    return region <= 4;
}

uint64_t region_base(const RuntimeConfig& cfg, uint8_t region) {
    switch (region) {
        case 0: return effective_main_base(cfg);
        case 1: return effective_heap_base(cfg);
        case 2: return effective_alias_base(cfg);
        case 3: return effective_aslr_base(cfg);
        default: return 0;
    }
}

bool valid_width(uint32_t w) {
    return w == 1 || w == 2 || w == 4 || w == 8;
}

uint64_t width_mask(uint32_t w) {
    switch (w) {
        case 1: return 0xFFull;
        case 2: return 0xFFFFull;
        case 4: return 0xFFFFFFFFull;
        case 8: return 0xFFFFFFFFFFFFFFFFull;
        default: return 0;
    }
}

bool page_prot_allows_write(DWORD protect) {
    const DWORD base = protect & 0xFF;
    return base == PAGE_READWRITE || base == PAGE_WRITECOPY ||
           base == PAGE_EXECUTE_READWRITE || base == PAGE_EXECUTE_WRITECOPY;
}

bool page_prot_allows_read(DWORD protect) {
    const DWORD base = protect & 0xFF;
    return base == PAGE_READONLY || base == PAGE_READWRITE || base == PAGE_WRITECOPY ||
           base == PAGE_EXECUTE_READ || base == PAGE_EXECUTE_READWRITE || base == PAGE_EXECUTE_WRITECOPY;
}

bool safe_read(uint64_t addr, uint32_t width, uint64_t& out) {
    out = 0;
    if (!valid_width(width) || addr < 0x10000) return false;
    if (addr > UINT64_MAX - width) return false;
    if (!nxrt::mem::is_mapped(addr, width)) {
        // VirtualQuery fallback for standalone tests using regular heap/stack/VirtualAlloc buffers outside nxrt::mem sections.
        MEMORY_BASIC_INFORMATION mbi{};
        if (VirtualQuery(reinterpret_cast<const void*>(addr), &mbi, sizeof mbi) != sizeof mbi) return false;
        const uintptr_t end = reinterpret_cast<uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
        if (mbi.State != MEM_COMMIT || (mbi.Protect & PAGE_GUARD) || !page_prot_allows_read(mbi.Protect) || addr + width > end) {
            return false;
        }
    }
    uint64_t tmp = 0;
    std::memcpy(&tmp, reinterpret_cast<const void*>(addr), width);
    out = tmp & width_mask(width);
    return true;
}

bool safe_write(uint64_t addr, uint32_t width, uint64_t val, bool& warned) {
    if (!valid_width(width) || addr < 0x10000 || addr > UINT64_MAX - width) return false;
    // Commit lazy heap pages first if inside nxrt heap view, then verify VirtualQuery write protection.
    (void)nxrt::mem::is_mapped(addr, width);
    MEMORY_BASIC_INFORMATION mbi{};
    if (VirtualQuery(reinterpret_cast<const void*>(addr), &mbi, sizeof mbi) != sizeof mbi) {
        if (!warned) { warned = true; NXLOG_W(kTag, "cheat write skipped unmapped address 0x%llx", static_cast<unsigned long long>(addr)); }
        return false;
    }
    const uintptr_t end = reinterpret_cast<uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
    if (mbi.State != MEM_COMMIT || (mbi.Protect & PAGE_GUARD) || !page_prot_allows_write(mbi.Protect) || addr + width > end) {
        if (!warned) { warned = true; NXLOG_W(kTag, "cheat write skipped read-only/oob address 0x%llx", static_cast<unsigned long long>(addr)); }
        return false;
    }
    std::memcpy(reinterpret_cast<void*>(addr), &val, width);
    return true;
}

// How many words the instruction at `pc` takes, after the format description in Atmosphere's docs/features/cheats.md.
// 0 for an instruction that is unknown, reserved or whose length cannot be told: the caller stops there.
size_t instr_words(const std::vector<uint32_t>& words, size_t pc) {
    const uint32_t w0 = words[pc];
    const uint32_t op = (w0 >> 28) & 0xF;
    switch (op) {
        case 0:
        case 1: {
            const uint32_t width = (w0 >> 24) & 0xF;
            if (!valid_width(width)) return 0;
            return width == 8 ? 4 : 3;
        }
        case 2:
        case 8: return 1;
        case 3: {
            const uint32_t sub = (w0 >> 24) & 0xF;
            return sub == 0 ? 2 : (sub == 1 ? 1 : 0);
        }
        case 4:
        case 6: return 3;
        case 5:
        case 7: return 2;
        case 9: {
            const uint32_t has_imm = (w0 >> 8) & 0xF;
            const uint32_t width = (w0 >> 24) & 0xF;
            if (has_imm > 1) return 0;
            return has_imm ? (width == 8 ? 3 : 2) : 1;
        }
        case 0xA: {
            const uint32_t off_type = (w0 >> 8) & 0xF;
            if (off_type > 5) return 0;
            return (off_type == 2 || off_type == 4 || off_type == 5) ? 2 : 1;
        }
        case 0xB: return 0;   // reserved
        default: break;
    }
    // 0xC to 0xF: the top two nybbles are the type, for 0xF0 the top three.
    const uint32_t op2 = (w0 >> 24) & 0xFF;
    switch (op2) {
        case 0xC0: {
            const uint32_t operand = (w0 >> 8) & 0xF;
            const uint32_t width = (w0 >> 20) & 0xF;
            switch (operand) {
                case 0:
                case 2: return 2;
                case 1:
                case 3:
                case 5: return 1;
                case 4: return width == 8 ? 3 : 2;
                default: return 0;
            }
        }
        case 0xC1:
        case 0xC2:
        case 0xC3: return 1;
        case 0xC4: return 3;
        default: break;
    }
    switch ((w0 >> 20) & 0xFFF) {
        case 0xFF0:
        case 0xFF1: return 1;
        case 0xFFF: {
            const uint32_t operand = (w0 >> 8) & 0xF;
            if (operand > 4) return 0;
            return (operand == 0 || operand == 2) ? 2 : 1;
        }
        default: return 0;
    }
}

// The instructions that open a conditional block (closed by type 2).
bool opens_conditional(uint32_t w0) {
    const uint32_t op = (w0 >> 28) & 0xF;
    const uint32_t op2 = (w0 >> 24) & 0xFF;
    return op == 1 || op == 8 || op2 == 0xC0 || op2 == 0xC4;
}

// A cheat that only rewrites the program: nothing but "store static value" codes into the main region, each aimed at
// the program's code, its read-only data, or past the end of the program (a code cave: new code for the patched
// instructions to branch to), with at least one in the code. Recompiled code cannot be changed while the game runs, so
// the setup builds such a cheat into the game (tools/mods/exefs_patch.py, which must agree with this test) and the
// interpreter leaves it alone. A section that writes to .data or .bss or uses another code type runs here.
bool is_code_cheat(const std::vector<uint32_t>& words, const MainLayout& lay) {
    if (words.empty() || lay.text_end == 0) return false;
    size_t pc = 0;
    bool has_text_write = false;
    while (pc < words.size()) {
        const uint32_t w0 = words[pc];
        const uint32_t op = (w0 >> 28) & 0xF;
        if (op != 0) return false;
        const uint32_t width = (w0 >> 24) & 0xF;
        const uint32_t region = (w0 >> 20) & 0xF;
        const size_t len = (width == 8) ? 4 : 3;
        if (!valid_width(width) || pc + len > words.size()) return false;
        const uint64_t off = (static_cast<uint64_t>(w0 & 0xFF) << 32) | words[pc + 1];
        if (region != 0) return false;
        if (off < lay.text_end) has_text_write = true;
        else if (off >= lay.ro_start && off < lay.ro_end) {}
        else if (lay.image_end && off >= lay.image_end) {}
        else return false;
        pc += len;
    }
    return has_text_write;
}

bool eval_cond(uint32_t cond, uint64_t mem_val, uint64_t cmp_val) {
    switch (cond) {
        case 1: return mem_val > cmp_val;
        case 2: return mem_val >= cmp_val;
        case 3: return mem_val < cmp_val;
        case 4: return mem_val <= cmp_val;
        case 5: return mem_val == cmp_val;
        case 6: return mem_val != cmp_val;
        default: return false;
    }
}

// Float operations of type 9 (10 add, 11 subtract, 12 multiply, 13 divide) on the bit patterns of two values.
template <typename F, typename U>
uint64_t float_arith(uint32_t op, uint64_t lhs, uint64_t rhs) {
    const U lb = static_cast<U>(lhs), rb = static_cast<U>(rhs);
    F a, b;
    std::memcpy(&a, &lb, sizeof a);
    std::memcpy(&b, &rb, sizeof b);
    F r = a;
    switch (op) {
        case 10: r = a + b; break;
        case 11: r = a - b; break;
        case 12: r = a * b; break;
        default: r = a / b; break;
    }
    U out;
    std::memcpy(&out, &r, sizeof out);
    return out;
}

// False for an operation the format does not have (or a float operation at a width other than 4 or 8).
bool apply_arith(uint32_t op, uint32_t width, uint64_t lhs, uint64_t rhs, uint64_t& result) {
    const uint64_t mask = width_mask(width);
    if (!mask) return false;
    lhs &= mask;
    rhs &= mask;
    uint64_t out = lhs;
    switch (op) {
        case 0: out = lhs + rhs; break;
        case 1: out = lhs - rhs; break;
        case 2: out = lhs * rhs; break;
        case 3: out = rhs < 64 ? lhs << rhs : 0; break;
        case 4: out = rhs < 64 ? lhs >> rhs : 0; break;
        case 5: out = lhs & rhs; break;
        case 6: out = lhs | rhs; break;
        case 7: out = (~lhs); break;
        case 8: out = lhs ^ rhs; break;
        case 9: out = lhs; break;
        case 10:
        case 11:
        case 12:
        case 13:
            if (width == 4) out = float_arith<float, uint32_t>(op, lhs, rhs);
            else if (width == 8) out = float_arith<double, uint64_t>(op, lhs, rhs);
            else return false;
            break;
        default: return false;
    }
    result = out & mask;
    return true;
}

std::pair<std::string, uint64_t> read_main_exefs_info(const std::filesystem::path& exefs_dir, MainLayout* lay = nullptr) {
    std::error_code ec;
    const std::filesystem::path main_p = exefs_dir / "main";
    if (!std::filesystem::is_regular_file(main_p, ec)) return {"", 0};
    std::ifstream in(main_p, std::ios::binary);
    if (!in) return {"", 0};
    std::array<uint8_t, 0x60> h{};
    in.read(reinterpret_cast<char*>(h.data()), static_cast<std::streamsize>(h.size()));
    if (in.gcount() != static_cast<std::streamsize>(h.size())) return {"", 0};
    if (std::memcmp(h.data(), "NSO0", 4) != 0) return {"", 0};
    auto u32 = [&](size_t at) { uint32_t v = 0; std::memcpy(&v, h.data() + at, 4); return static_cast<uint64_t>(v); };
    const uint64_t text_end = u32(0x14) + u32(0x18);
    if (lay) {
        lay->text_end = text_end;
        lay->ro_start = u32(0x24);
        lay->ro_end = u32(0x24) + u32(0x28);
        lay->image_end = (u32(0x34) + u32(0x38) + u32(0x3C) + 0xFFF) & ~0xFFFull;
    }
    char hex[65]{};
    for (size_t i = 0; i < 32; ++i) {
        std::snprintf(hex + i * 2, 3, "%02x", h[0x40 + i]);
    }
    return {std::string(hex), text_end};
}

bool cheat_bid_matches(const std::string& file_stem, const std::string& main_bid) {
    const std::string stem = to_lower(trim(file_stem));
    if (stem.size() < 16 || !is_hex(stem)) return false;
    if (main_bid.empty()) return true;
    const std::string bid = to_lower(trim(main_bid));
    return bid.size() == 64 && bid.rfind(stem, 0) == 0;
}

std::vector<std::filesystem::path> cheat_roots_for_mod(const std::filesystem::path& mod_dir) {
    std::vector<std::filesystem::path> out;
    std::error_code ec;
    if (std::filesystem::is_directory(mod_dir / "cheats", ec)) out.push_back(mod_dir / "cheats");
    // The console's layouts, under any title id: the file name (the program's build id) says which game a list is for.
    for (const auto& base : {mod_dir / "atmosphere" / "contents", mod_dir / "contents", mod_dir}) {
        if (!std::filesystem::is_directory(base, ec)) continue;
        std::vector<std::filesystem::path> ids;
        for (const auto& e : std::filesystem::directory_iterator(base, ec)) {
            const std::string name = e.path().filename().string();
            if (e.is_directory(ec) && name.size() == 16 && is_hex(name) && std::filesystem::is_directory(e.path() / "cheats", ec))
                ids.push_back(e.path() / "cheats");
        }
        std::sort(ids.begin(), ids.end());
        out.insert(out.end(), ids.begin(), ids.end());
    }
    return out;
}

std::map<std::string, std::vector<std::string>> read_cheats_enabled_tsv(const std::filesystem::path& mods_dir) {
    std::map<std::string, std::vector<std::string>> out;
    std::error_code ec;
    const std::filesystem::path p = mods_dir / ".cheats_enabled.tsv";
    if (!std::filesystem::is_regular_file(p, ec)) return out;
    std::ifstream in(p, std::ios::binary);
    if (!in) return out;
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line[0] == '#') continue;
        const size_t tab = line.find('\t');
        if (tab == std::string::npos || tab == 0) continue;
        std::string mod = trim(line.substr(0, tab));
        std::string title = trim(line.substr(tab + 1));
        if (!mod.empty() && !title.empty()) out[mod].push_back(title);
    }
    return out;
}

}  // namespace

namespace {

// Every section of one cheat file that `enabled_titles` names: those the interpreter runs go to `run`, those that only
// rewrite the program (is_code_cheat) to `code` when given. A section in braces, {title}, is the console's master code: it
// is on whenever any cheat of the file is on, and is not listed.
void parse_sections(const std::string& mod_name, const std::string& text, const MainLayout& lay,
                    const std::vector<std::string>& enabled_titles, std::vector<CheatProgram>& run,
                    std::vector<CheatProgram>* code, std::vector<std::string>* masters = nullptr) {
    std::set<std::string> wanted(enabled_titles.begin(), enabled_titles.end());
    std::string cur_title;
    bool cur_master = false;
    std::vector<uint32_t> cur_words;

    auto flush = [&]() {
        if (!cur_title.empty() && !cur_words.empty() && (cur_master ? !wanted.empty() : wanted.count(cur_title) != 0)) {
            if (cur_master && masters) masters->push_back(cur_title);
            if (!is_code_cheat(cur_words, lay)) {
                run.push_back(CheatProgram{mod_name, cur_title, cur_words});
            } else if (code) {
                code->push_back(CheatProgram{mod_name, cur_title, cur_words});
            }
        }
        cur_title.clear();
        cur_words.clear();
        cur_master = false;
    };

    size_t pos = 0;
    while (pos <= text.size()) {
        const size_t nl = text.find('\n', pos);
        const size_t end = (nl == std::string::npos) ? text.size() : nl;
        std::string line = trim(text.substr(pos, end - pos));
        pos = (nl == std::string::npos) ? text.size() + 1 : nl + 1;
        if (line.empty() || line[0] == '#' || line.rfind("//", 0) == 0) continue;
        const bool square = line.front() == '[' && line.back() == ']';
        const bool brace = line.front() == '{' && line.back() == '}';
        if ((square || brace) && line.size() >= 2) {
            flush();
            cur_title = trim(line.substr(1, line.size() - 2));
            cur_master = brace;
            continue;
        }
        if (cur_title.empty()) continue;
        const size_t cpos = std::min(line.find('#'), line.find("//"));
        if (cpos != std::string::npos) line.resize(cpos);
        size_t i = 0;
        while (i < line.size()) {
            while (i < line.size() && std::isspace(static_cast<unsigned char>(line[i]))) ++i;
            if (i >= line.size()) break;
            size_t j = i;
            while (j < line.size() && !std::isspace(static_cast<unsigned char>(line[j]))) ++j;
            const std::string tok = line.substr(i, j - i);
            if (tok.size() == 8 && is_hex(tok)) {
                cur_words.push_back(static_cast<uint32_t>(std::strtoul(tok.c_str(), nullptr, 16)));
            }
            i = j;
        }
    }
    flush();
}

MainLayout layout_for(uint64_t main_text_end) {
    State& st = state();
    MainLayout lay = st.layout.text_end == main_text_end ? st.layout : MainLayout{};
    lay.text_end = main_text_end;
    return lay;
}

}  // namespace

std::vector<CheatProgram> parse_txt_filtered(
    const std::string& mod_name,
    const std::string& text,
    uint64_t main_text_end,
    const std::vector<std::string>& enabled_titles) {
    std::vector<CheatProgram> out;
    parse_sections(mod_name, text, layout_for(main_text_end), enabled_titles, out, nullptr);
    return out;
}

namespace {

constexpr size_t kMaxSteps = 65536;     // instructions one cheat may run in a frame
constexpr uint32_t kMaxDebugLogs = 8;   // type FFF lines one cheat may write in a session

// What a cheat keeps from one frame to the next.
struct VmKeep {
    std::vector<uint32_t> words;          // the program this belongs to: other words under the same name start afresh
    std::array<uint64_t, 16> saved{};     // saved registers (types C1, C2)
    std::vector<uint8_t> key_latched;     // per word: a type C4 block without auto-repeat has run for the keys still held
    uint32_t debug_logs = 0;
    bool warned = false;
};

struct VmShared {
    std::mutex mu;
    std::map<std::string, VmKeep> keep;          // by mod name and title
    std::array<uint64_t, 256> statics{};         // static registers (type C3)
};

VmShared& vm_shared() {
    static VmShared s;
    return s;
}

}  // namespace

uint64_t static_register(uint8_t index) {
    VmShared& vm = vm_shared();
    std::lock_guard<std::mutex> lk(vm.mu);
    return vm.statics[index];
}

void set_static_register(uint8_t index, uint64_t value) {
    VmShared& vm = vm_shared();
    std::lock_guard<std::mutex> lk(vm.mu);
    vm.statics[index] = value;
}

void exec_program(const CheatProgram& prog, const RuntimeConfig& cfg, uint64_t held_buttons) {
    State& st = state();
    VmShared& vm = vm_shared();
    std::lock_guard<std::mutex> vlk(vm.mu);

    const auto& words = prog.words;
    const size_t n = words.size();

    VmKeep& keep = vm.keep[prog.mod_name + '\n' + prog.title];
    if (keep.words != words) {
        keep = VmKeep{};
        keep.words = words;
        keep.key_latched.assign(n, 0);
    }

    std::array<uint64_t, 16> regs{};
    std::array<size_t, 16> loop_pc{};
    std::array<bool, 16> loop_open{};

    size_t pc = 0;
    size_t steps = 0;

    // Stops the cheat for this frame; says why once.
    auto fault = [&](const char* what) {
        if (keep.warned) return;
        keep.warned = true;
        NXLOG_W(kTag, "%s / %s: stopped at word %zu (%08X): %s", prog.mod_name.c_str(), prog.title.c_str(), pc,
                pc < n ? words[pc] : 0u, what);
    };

    // From `start` (inside a block that is not to run) to the word after the block's End, or, with `stop_at_else`,
    // after its Else if that comes first. `n` when the block is never closed or holds an instruction that cannot be read.
    auto skip_block = [&](size_t start, bool stop_at_else) -> size_t {
        size_t p = start;
        uint32_t depth = 1;
        while (p < n) {
            const uint32_t w = words[p];
            const size_t adv = instr_words(words, p);
            if (adv == 0 || p + adv > n) return n;
            if (opens_conditional(w)) {
                ++depth;
            } else if (((w >> 28) & 0xF) == 2) {
                const uint32_t end_type = (w >> 24) & 0xF;
                if (end_type == 1) {
                    if (depth == 1 && stop_at_else) return p + adv;
                } else if (--depth == 0) {
                    return p + adv;
                }
            }
            p += adv;
        }
        return n;
    };

    while (pc < n) {
        if (++steps > kMaxSteps) {
            fault("step limit reached");
            return;
        }
        const size_t len = instr_words(words, pc);
        if (len == 0) {
            fault("unknown instruction");
            return;
        }
        if (pc + len > n) {
            fault("instruction cut off");
            return;
        }
        const uint32_t w0 = words[pc];
        const uint32_t op = (w0 >> 28) & 0xF;
        const uint32_t n6 = (w0 >> 24) & 0xF, n5 = (w0 >> 20) & 0xF, n4 = (w0 >> 16) & 0xF, n3 = (w0 >> 12) & 0xF;
        const uint32_t n2 = (w0 >> 8) & 0xF, n1 = (w0 >> 4) & 0xF, n0 = w0 & 0xF;
        // A value of one word, or of two (high word first) at width 8, starting at word `at` of the instruction.
        auto value_at = [&](size_t at, uint32_t width) -> uint64_t {
            return width == 8 ? ((static_cast<uint64_t>(words[pc + at]) << 32) | words[pc + at + 1]) : words[pc + at];
        };
        // The address operand shared by types C0 and FFF (operand types 0 to 3; n1 and n0 are the last two nybbles).
        auto operand_addr = [&](uint32_t type, uint64_t& addr) -> bool {
            switch (type) {
                case 0:
                    if (!valid_region(n1)) return false;
                    addr = region_base(cfg, static_cast<uint8_t>(n1)) + ((static_cast<uint64_t>(n0) << 32) | words[pc + 1]);
                    return true;
                case 1:
                    if (!valid_region(n1)) return false;
                    addr = region_base(cfg, static_cast<uint8_t>(n1)) + regs[n0];
                    return true;
                case 2:
                    addr = regs[n1] + ((static_cast<uint64_t>(n0) << 32) | words[pc + 1]);
                    return true;
                case 3:
                    addr = regs[n1] + regs[n0];
                    return true;
                default: return false;
            }
        };

        switch (op) {
            case 0: {   // 0TMR00AA AAAAAAAA VVVVVVVV (VVVVVVVV): store a static value to memory
                const uint32_t width = n6;
                if (!valid_region(n5)) { fault("unknown memory region"); return; }
                const uint64_t off = (static_cast<uint64_t>(w0 & 0xFF) << 32) | words[pc + 1];
                const uint64_t addr = region_base(cfg, static_cast<uint8_t>(n5)) + regs[n4] + off;
                (void)safe_write(addr, width, value_at(2, width), st.warned_unsafe);
                pc += len;
                break;
            }
            case 1: {   // 1TMCXrAA AAAAAAAA VVVVVVVV (VVVVVVVV): begin conditional block
                const uint32_t width = n6;
                if (!valid_region(n5)) { fault("unknown memory region"); return; }
                if (n4 < 1 || n4 > 6) { fault("unknown condition"); return; }
                if (n3 > 1) { fault("unknown operand type"); return; }
                const uint64_t off = (static_cast<uint64_t>(w0 & 0xFF) << 32) | words[pc + 1];
                const uint64_t addr = region_base(cfg, static_cast<uint8_t>(n5)) + (n3 == 1 ? regs[n2] : 0ull) + off;
                uint64_t mem_v = 0;
                const bool ok = safe_read(addr, width, mem_v) && eval_cond(n4, mem_v, value_at(2, width) & width_mask(width));
                pc = ok ? (pc + len) : skip_block(pc + len, true);
                break;
            }
            case 2: {   // 2X000000: end of a conditional block, or else
                if (n6 == 0) {
                    pc += len;
                } else if (n6 == 1) {
                    // An Else reached by running the true branch: the rest of the block is not for this frame.
                    pc = skip_block(pc + len, false);
                } else {
                    fault("unknown end type");
                    return;
                }
                break;
            }
            case 3: {   // 300R0000 VVVVVVVV: start loop, 310R0000: end loop. Register R counts down.
                const uint32_t r = n4;
                if (n6 == 0) {
                    regs[r] = words[pc + 1];
                    if (regs[r] == 0) {
                        // No iterations: on to after this register's end loop.
                        size_t p = pc + len;
                        while (p < n) {
                            const size_t a = instr_words(words, p);
                            if (a == 0 || p + a > n) { p = n; break; }
                            const bool is_end = ((words[p] >> 28) & 0xF) == 3 && ((words[p] >> 24) & 0xF) == 1 && ((words[p] >> 16) & 0xF) == r;
                            p += a;
                            if (is_end) break;
                        }
                        loop_open[r] = false;
                        pc = p;
                    } else {
                        loop_pc[r] = pc + len;
                        loop_open[r] = true;
                        pc += len;
                    }
                } else {
                    if (!loop_open[r]) { fault("end loop without a start"); return; }
                    if (regs[r] != 0) --regs[r];
                    if (regs[r] != 0) {
                        pc = loop_pc[r];
                    } else {
                        loop_open[r] = false;
                        pc += len;
                    }
                }
                break;
            }
            case 4: {   // 400R0000 VVVVVVVV VVVVVVVV: load a register with a static value
                regs[n4] = (static_cast<uint64_t>(words[pc + 1]) << 32) | words[pc + 2];
                pc += len;
                break;
            }
            case 5: {   // 5TMRfSAA AAAAAAAA: load a register from memory; f picks where the address comes from
                const uint32_t width = n6;
                const uint32_t r = n4;
                const uint64_t off = (static_cast<uint64_t>(w0 & 0xFF) << 32) | words[pc + 1];
                if (!valid_width(width)) { fault("unknown width"); return; }
                uint64_t addr = 0;
                switch (n3) {
                    case 0:   // memory region + offset
                    case 3:   // memory region + register S + offset
                        if (!valid_region(n5)) { fault("unknown memory region"); return; }
                        addr = region_base(cfg, static_cast<uint8_t>(n5)) + (n3 == 3 ? regs[n2] : 0ull) + off;
                        break;
                    case 1: addr = regs[r] + off; break;    // register R + offset
                    case 2: addr = regs[n2] + off; break;   // register S + offset
                    default: fault("unknown load form"); return;
                }
                uint64_t val = 0;
                if (!safe_read(addr, width, val)) {
                    return; // broken pointer chain -> abort this cheat safely for this frame
                }
                regs[r] = val;
                pc += len;
                break;
            }
            case 6: {   // 6T0RIor0 VVVVVVVV VVVVVVVV: store a static value to the address in a register
                const uint32_t width = n6;
                const uint32_t r = n4;
                if (!valid_width(width)) { fault("unknown width"); return; }
                const uint64_t val = (static_cast<uint64_t>(words[pc + 1]) << 32) | words[pc + 2];
                const uint64_t addr = regs[r] + (n2 ? regs[n1] : 0ull);
                (void)safe_write(addr, width, val, st.warned_unsafe);
                if (n3) regs[r] += width;
                pc += len;
                break;
            }
            case 7: {   // 7T0RC000 VVVVVVVV: legacy arithmetic (add, subtract, multiply, shift left, shift right)
                if (n3 > 4 || !apply_arith(n3, n6, regs[n4], words[pc + 1], regs[n4])) { fault("unknown arithmetic"); return; }
                pc += len;
                break;
            }
            case 8: {   // 8kkkkkkk: begin keypress conditional block
                const uint64_t mask = static_cast<uint64_t>(w0 & 0x0FFFFFFFull);
                const bool ok = (held_buttons & mask) == mask;
                pc = ok ? (pc + len) : skip_block(pc + len, true);
                break;
            }
            case 9: {   // 9TCRS0s0, or 9TCRS100 VVVVVVVV (VVVVVVVV): arithmetic
                const uint32_t width = n6;
                const uint64_t rhs = n2 ? value_at(1, width) : regs[n1];
                if (!apply_arith(n5, width, regs[n3], rhs, regs[n4])) { fault("unknown arithmetic"); return; }
                pc += len;
                break;
            }
            case 0xA: {   // ATSRIOxa (aaaaaaaa): store a register to memory
                const uint32_t width = n6;
                const uint32_t r = n4;
                if (!valid_width(width)) { fault("unknown width"); return; }
                const bool has_rel = n2 == 2 || n2 == 4 || n2 == 5;
                const uint64_t rel = has_rel ? ((static_cast<uint64_t>(n0) << 32) | words[pc + 1]) : 0ull;
                if (n2 >= 3 && !valid_region(n1)) { fault("unknown memory region"); return; }
                const uint64_t base = n2 >= 3 ? region_base(cfg, static_cast<uint8_t>(n1)) : 0ull;
                uint64_t addr = 0;
                switch (n2) {
                    case 0: addr = regs[r]; break;
                    case 1: addr = regs[r] + regs[n1]; break;
                    case 2: addr = regs[r] + rel; break;
                    case 3: addr = base + regs[r]; break;
                    case 4: addr = base + rel; break;
                    default: addr = base + rel + regs[r]; break;   // 5
                }
                (void)safe_write(addr, width, regs[n5] & width_mask(width), st.warned_unsafe);
                if (n3) regs[r] += width;
                pc += len;
                break;
            }
            default: {
                const uint32_t op2 = (w0 >> 24) & 0xFF;
                const uint32_t op3 = (w0 >> 20) & 0xFFF;
                if (op2 == 0xC0) {   // C0TcSX##: begin register conditional block
                    const uint32_t width = n5;
                    if (!valid_width(width)) { fault("unknown width"); return; }
                    if (n4 < 1 || n4 > 6) { fault("unknown condition"); return; }
                    const uint64_t mask = width_mask(width);
                    uint64_t other = 0;
                    bool have = true;
                    if (n2 <= 3) {
                        uint64_t addr = 0;
                        if (!operand_addr(n2, addr)) { fault("unknown memory region"); return; }
                        have = safe_read(addr, width, other);
                    } else if (n2 == 4) {
                        other = value_at(1, width) & mask;
                    } else {
                        other = regs[n1] & mask;
                    }
                    const bool ok = have && eval_cond(n4, regs[n3] & mask, other);
                    pc = ok ? (pc + len) : skip_block(pc + len, true);
                } else if (op2 == 0xC1) {   // C10D0Sx0: save or restore one register
                    switch (n1) {
                        case 0: regs[n4] = keep.saved[n2]; break;
                        case 1: keep.saved[n4] = regs[n2]; break;
                        case 2: keep.saved[n4] = 0; break;
                        case 3: regs[n4] = 0; break;
                        default: fault("unknown operand type"); return;
                    }
                    pc += len;
                } else if (op2 == 0xC2) {   // C2x0XXXX: the same for every register in a mask
                    if (n5 > 3) { fault("unknown operand type"); return; }
                    for (uint32_t i = 0; i < 16; ++i) {
                        if (!((w0 >> i) & 1)) continue;
                        switch (n5) {
                            case 0: regs[i] = keep.saved[i]; break;
                            case 1: keep.saved[i] = regs[i]; break;
                            case 2: keep.saved[i] = 0; break;
                            default: regs[i] = 0; break;
                        }
                    }
                    pc += len;
                } else if (op2 == 0xC3) {   // C3000XXx: read (00 to 7F) or write (80 to FF) a static register
                    const uint32_t index = (w0 >> 4) & 0xFF;
                    if (index < 0x80) regs[n0] = vm.statics[index];
                    else vm.statics[index] = regs[n0];
                    pc += len;
                } else if (op2 == 0xC4) {   // C4r00000 kkkkkkkk kkkkkkkk: begin extended keypress conditional block
                    if (n5 > 1) { fault("unknown auto-repeat value"); return; }
                    const uint64_t mask = (static_cast<uint64_t>(words[pc + 1]) << 32) | words[pc + 2];
                    const bool match = (held_buttons & mask) == mask;
                    bool ok = match;
                    if (n5 == 0) {
                        // Once per press: the keys must stop matching before the block runs again.
                        ok = match && !keep.key_latched[pc];
                        keep.key_latched[pc] = match ? 1 : 0;
                    }
                    pc = ok ? (pc + len) : skip_block(pc + len, true);
                } else if (op3 == 0xFF0 || op3 == 0xFF1) {
                    // Pause / resume process: the cheats run inside the game's own frame here, there is nothing to pause.
                    pc += len;
                } else if (op3 == 0xFFF) {   // FFFTIX##: debug log
                    const uint32_t width = n4;
                    if (!valid_width(width)) { fault("unknown width"); return; }
                    uint64_t val = 0;
                    bool have = true;
                    if (n2 <= 3) {
                        uint64_t addr = 0;
                        if (!operand_addr(n2, addr)) { fault("unknown memory region"); return; }
                        have = safe_read(addr, width, val);
                    } else {
                        val = regs[n1] & width_mask(width);
                    }
                    if (keep.debug_logs < kMaxDebugLogs) {
                        ++keep.debug_logs;
                        if (have) {
                            NXLOG_I(kTag, "%s / %s: debug log %X = 0x%llx%s", prog.mod_name.c_str(), prog.title.c_str(), n3,
                                    static_cast<unsigned long long>(val), keep.debug_logs == kMaxDebugLogs ? " (last one shown)" : "");
                        } else {
                            NXLOG_I(kTag, "%s / %s: debug log %X: address not readable%s", prog.mod_name.c_str(), prog.title.c_str(), n3,
                                    keep.debug_logs == kMaxDebugLogs ? " (last one shown)" : "");
                        }
                    }
                    pc += len;
                } else {
                    fault("unknown instruction");
                    return;
                }
                break;
            }
        }
    }
}

void load_from_mods_dir(
    const std::filesystem::path& mods_dir,
    const std::string& main_build_id,
    const RuntimeConfig& cfg,
    const std::vector<std::string>& disabled_mods,
    const std::vector<std::string>& pending_rebuild_mods) {
    State& st = state();
    std::lock_guard<std::mutex> lk(st.mu);
    st.cfg = cfg;
    st.programs.clear();
    st.taken_known = false;
    st.initialized = true;

    std::error_code ec;
    if (!std::filesystem::is_directory(mods_dir, ec)) return;
    const auto enabled_map = read_cheats_enabled_tsv(mods_dir);
    if (enabled_map.empty()) return;

    for (const auto& [mod_name, titles] : enabled_map) {
        if (list_has(disabled_mods, mod_name)) continue;
        if (list_has(pending_rebuild_mods, mod_name)) {
            NXLOG_W(kTag, "cheats: %s held off until Set up rebuilds code patches", mod_name.c_str());
            continue;
        }
        const std::filesystem::path mod_dir = mods_dir / mod_name;
        if (!std::filesystem::is_directory(mod_dir, ec)) continue;
        std::set<std::filesystem::path> seen;
        for (const auto& root : cheat_roots_for_mod(mod_dir)) {
            std::vector<std::filesystem::path> files;
            for (const auto& e : std::filesystem::directory_iterator(root, ec)) {
                if (e.is_regular_file(ec) && to_lower(e.path().extension().string()) == ".txt") {
                    files.push_back(e.path());
                }
            }
            std::sort(files.begin(), files.end());
            for (const auto& fp : files) {
                const std::string stem = fp.stem().string();
                if (!cheat_bid_matches(stem, main_build_id)) continue;
                const auto canon = std::filesystem::weakly_canonical(fp, ec);
                if (!seen.insert(canon).second) continue;
                std::ifstream in(fp, std::ios::binary);
                if (!in) continue;
                const std::string content((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
                auto progs = parse_txt_filtered(mod_name, content, cfg.main_text_end, titles);
                st.programs.insert(st.programs.end(), std::make_move_iterator(progs.begin()), std::make_move_iterator(progs.end()));
            }
        }
    }
    if (!st.programs.empty()) {
        NXLOG_I(kTag, "loaded %zu active runtime cheat(s) from %s", st.programs.size(), mods_dir.string().c_str());
    }
}

void register_main_nso(const std::string& build_id, uint64_t text_end) {
    State& st = state();
    std::lock_guard<std::mutex> lk(st.mu);
    st.nso_bid = to_lower(build_id);
    st.nso_text_end = text_end;
}

static void load_from_config_locked(uint64_t main_base) {
    const std::string mods_str = config_get_str("fs", "mods", "mods");
    if (mods_str.empty()) return;
    const std::string exefs_str = config_get_str("fs", "exefs", "");
    State& st = state();
    MainLayout lay{};
    auto [bid, text_end] = exefs_str.empty() ? std::pair<std::string, uint64_t>{"", 0} : read_main_exefs_info(exefs_str, &lay);
    if (lay.text_end) st.layout = lay;
    if (bid.empty()) bid = st.nso_bid;
    if (text_end == 0) text_end = st.nso_text_end;

    RuntimeConfig cfg;
    cfg.main_base = main_base ? main_base : nxrt::mem::kMainBase;
    cfg.heap_base = nxrt::mem::kHeapBase;
    cfg.alias_base = nxrt::mem::alias_base();
    cfg.main_text_end = text_end;

    const auto disabled = split_csv(config_get_str("mods", "disabled", ""));
    const auto pending = split_csv(config_get_str("mods", "pending_rebuild", ""));
    st.cfg = cfg;
    st.programs.clear();
    st.taken_known = false;
    st.initialized = true;
    st.pending_config_load = false;

    std::error_code ec;
    const std::filesystem::path mods_dir(mods_str);
    if (!std::filesystem::is_directory(mods_dir, ec)) return;
    {
        const auto tsv = mods_dir / ".cheats_enabled.tsv";
        st.tsv_time = std::filesystem::last_write_time(tsv, ec);
        st.tsv_known = !ec;
        ec.clear();
    }
    const bool reloading = st.reloading;
    st.reloading = false;
    const auto enabled_map = read_cheats_enabled_tsv(mods_dir);
    if (enabled_map.empty()) {
        if (reloading) NXLOG_I(kTag, "reloaded: no cheat switched on");
        return;
    }

    for (const auto& [mod_name, titles] : enabled_map) {
        if (list_has(disabled, mod_name)) continue;
        if (list_has(pending, mod_name)) {
            NXLOG_W(kTag, "cheats: %s held off until Set up rebuilds code patches", mod_name.c_str());
            continue;
        }
        const std::filesystem::path mod_dir = mods_dir / mod_name;
        if (!std::filesystem::is_directory(mod_dir, ec)) continue;
        std::set<std::filesystem::path> seen;
        for (const auto& root : cheat_roots_for_mod(mod_dir)) {
            std::vector<std::filesystem::path> files;
            for (const auto& e : std::filesystem::directory_iterator(root, ec)) {
                if (e.is_regular_file(ec) && to_lower(e.path().extension().string()) == ".txt") {
                    files.push_back(e.path());
                }
            }
            std::sort(files.begin(), files.end());
            for (const auto& fp : files) {
                const std::string stem = fp.stem().string();
                if (!cheat_bid_matches(stem, bid)) continue;
                const auto canon = std::filesystem::weakly_canonical(fp, ec);
                if (!seen.insert(canon).second) continue;
                std::ifstream in(fp, std::ios::binary);
                if (!in) continue;
                const std::string content((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
                std::vector<CheatProgram> progs, code;
                parse_sections(mod_name, content, layout_for(cfg.main_text_end), titles, progs, &code);
                st.programs.insert(st.programs.end(), std::make_move_iterator(progs.begin()), std::make_move_iterator(progs.end()));
                for (const auto& c : code)
                    NXLOG_I(kTag, "%s: %s rewrites the game's code: the setup builds it in when the game starts, it is not run here",
                            c.mod_name.c_str(), c.title.c_str());
            }
        }
    }
    if (!st.programs.empty() || reloading) {
        NXLOG_I(kTag, "%s %zu active runtime cheat(s) from %s (text_end=0x%llx)", reloading ? "reloaded:" : "loaded",
                st.programs.size(), mods_str.c_str(), static_cast<unsigned long long>(text_end));
    }
}

// Asks for a fresh load before the next frame. The caller holds st.mu.
static void request_reload_locked(State& st) {
    if (!st.started) return;
    st.pending_config_load = true;
    st.initialized = false;
    st.reloading = true;
}

// Once a second: has .cheats_enabled.tsv been written since the last load? The caller holds st.mu.
static void watch_tsv_locked(State& st) {
    if (!st.started || st.pending_config_load) return;
    const uint64_t now = GetTickCount64();
    if (now < st.next_check_ms) return;
    st.next_check_ms = now + 1000;
    const std::string mods_str = config_get_str("fs", "mods", "mods");
    if (mods_str.empty()) return;
    std::error_code ec;
    const auto t = std::filesystem::last_write_time(std::filesystem::path(mods_str) / ".cheats_enabled.tsv", ec);
    const bool known = !ec;
    if (known != st.tsv_known || (known && t != st.tsv_time)) {
        NXLOG_I(kTag, "the list of cheats switched on changed on disk: reloading");
        request_reload_locked(st);
    }
}

void init_from_config(uint64_t main_base) {
    State& st = state();
    std::lock_guard<std::mutex> lk(st.mu);
    st.pending_main_base = main_base;
    st.pending_config_load = true;
    st.initialized = false;
    st.started = true;
    st.reloading = false;
    st.programs.clear();
    st.taken_known = false;
    if (!st.nso_bid.empty() && st.nso_text_end > 0) {
        load_from_config_locked(main_base);
    }
}

void tick_with_buttons(uint64_t held_buttons) {
    State& st = state();
    std::lock_guard<std::mutex> lk(st.mu);
    for (const auto& prog : st.programs) {
        exec_program(prog, st.cfg, held_buttons);
    }
}

void tick() {
    {
        State& st = state();
        std::lock_guard<std::mutex> lk(st.mu);
        watch_tsv_locked(st);
        if (st.pending_config_load && !st.initialized) {
            load_from_config_locked(st.pending_main_base);
        }
    }
    uint64_t held = 0;
    if (auto src = nxrt::hid::input_source()) {
        nxrt::hid::InputSnapshot snap{};
        src->poll(snap);
        for (uint32_t i = 0; i < nxrt::hid::kNpadSlots; ++i) {
            if (snap.npad[i].connected) held |= snap.npad[i].buttons;
        }
    }
    tick_with_buttons(held);
}

size_t loaded_count() {
    State& st = state();
    std::lock_guard<std::mutex> lk(st.mu);
    return st.programs.size();
}

void clear() {
    State& st = state();
    std::lock_guard<std::mutex> lk(st.mu);
    st.programs.clear();
    st.taken_known = false;
    st.initialized = false;
    st.started = false;
    st.pending_config_load = false;
}

void set_own_cheats(std::vector<OwnCheat> list) {
    State& st = state();
    std::lock_guard<std::mutex> lk(st.mu);
    st.own = std::move(list);
    st.taken_known = false;
}

void load_built_in(const std::filesystem::path& exefs_dir) {
    State& st = state();
    std::lock_guard<std::mutex> lk(st.mu);
    st.built.clear();
    st.taken_known = false;
    std::ifstream in(exefs_dir / "patched_code.tsv", std::ios::binary);
    std::string line;
    while (in && std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const size_t a = line.find('\t'), b = a == std::string::npos ? a : line.find('\t', a + 1), c = b == std::string::npos ? b : line.find('\t', b + 1);
        if (c == std::string::npos || line.compare(0, a, "main") != 0) continue;
        State::BuiltIn p;
        p.at = std::strtoull(line.c_str() + a + 1, nullptr, 16);
        p.size = std::strtoull(line.c_str() + b + 1, nullptr, 16);
        // "<mod>:<file>#<title>" for a cheat, "<mod>:<file>" for a patch; a folder's name cannot hold a colon
        const std::string source = line.substr(c + 1);
        const size_t colon = source.find(':'), hash = colon == std::string::npos ? colon : source.find('#', colon);
        if (!p.size || colon == std::string::npos) continue;
        p.by.mod = source.substr(0, colon);
        p.by.kind = hash == std::string::npos ? TakenBy::Kind::Patch : TakenBy::Kind::BuiltIn;
        p.by.title = source.substr((hash == std::string::npos ? colon : hash) + 1);
        st.built.push_back(std::move(p));
    }
}

bool taken_by_mod(const std::string& key, TakenBy* by) {
    State& st = state();
    std::lock_guard<std::mutex> lk(st.mu);
    if (!st.taken_known) {
        st.taken_known = true;
        std::map<std::string, TakenBy> now;
        for (const auto& o : st.own) {
            for (const auto& p : st.built)
                if ((o.code && o.code(p.at, p.size)) || (p.by.kind == TakenBy::Kind::BuiltIn && o.title && o.title(p.by.title))) now.emplace(o.key, p.by);
            for (const auto& p : st.programs)
                if (o.title && o.title(p.title)) now.emplace(o.key, TakenBy{p.mod_name, p.title, TakenBy::Kind::Running});
            const auto was = st.taken.find(o.key), is = now.find(o.key);
            if (is != now.end() && (was == st.taken.end() || was->second.mod != is->second.mod || was->second.title != is->second.title))
                NXLOG_I(kTag, "%s: the mod %s does this already (%s), so the F1 menu's own cheat stays out of it", o.key.c_str(), is->second.mod.c_str(), is->second.title.c_str());
            else if (is == now.end() && was != st.taken.end())
                NXLOG_I(kTag, "%s: no mod does this any more, the F1 menu's own cheat counts again", o.key.c_str());
        }
        st.taken = std::move(now);
    }
    const auto it = st.taken.find(key);
    if (it == st.taken.end()) return false;
    if (by) *by = it->second;
    return true;
}

std::string group_of(const std::string& title) {
    const size_t eq = title.find(" = ");
    if (eq == std::string::npos || eq == 0) return {};
    std::string g = trim(title.substr(0, eq));
    return trim(title.substr(eq + 3)).empty() ? std::string() : g;
}

std::string rewrite_enabled_tsv(const std::string& text, const std::string& mod, const std::string& title, bool on) {
    const std::string group = group_of(title);
    const std::string lmod = to_lower(trim(mod));
    std::string out;
    size_t pos = 0;
    while (pos < text.size()) {
        const size_t nl = text.find('\n', pos);
        std::string line = text.substr(pos, (nl == std::string::npos ? text.size() : nl) - pos);
        pos = nl == std::string::npos ? text.size() : nl + 1;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const size_t tab = line.find('\t');
        if (!line.empty() && line[0] != '#' && tab != std::string::npos && tab != 0) {
            const std::string m = trim(line.substr(0, tab)), t = trim(line.substr(tab + 1));
            // this cheat, or (when switching a choice on) another choice of the same group of the same mod
            if (to_lower(m) == lmod && (t == title || (on && !group.empty() && group_of(t) == group))) continue;
        }
        if (line.empty()) continue;
        out += line;
        out += '\n';
    }
    if (on) out += trim(mod) + "\t" + title + "\n";
    return out;
}

std::vector<CheatEntry> list_available() {
    std::vector<CheatEntry> out;
    const std::string mods_str = config_get_str("fs", "mods", "mods");
    if (mods_str.empty()) return out;
    const std::string exefs_str = config_get_str("fs", "exefs", "");
    MainLayout lay{};
    auto [bid, text_end] = exefs_str.empty() ? std::pair<std::string, uint64_t>{"", 0} : read_main_exefs_info(exefs_str, &lay);
    {
        State& st = state();
        std::lock_guard<std::mutex> lk(st.mu);
        if (bid.empty()) bid = st.nso_bid;
        if (text_end == 0) text_end = st.nso_text_end;
    }
    const auto disabled = split_csv(config_get_str("mods", "disabled", ""));
    const auto pending = split_csv(config_get_str("mods", "pending_rebuild", ""));
    std::error_code ec;
    const std::filesystem::path mods_dir(mods_str);
    if (!std::filesystem::is_directory(mods_dir, ec)) return out;
    const auto enabled_map = read_cheats_enabled_tsv(mods_dir);
    std::vector<std::filesystem::path> dirs;
    for (const auto& e : std::filesystem::directory_iterator(mods_dir, ec))
        if (e.is_directory(ec) && e.path().filename().string().rfind('.', 0) != 0) dirs.push_back(e.path());
    std::sort(dirs.begin(), dirs.end());
    for (const auto& mod_dir : dirs) {
        const std::string mod_name = mod_dir.filename().string();
        if (list_has(disabled, mod_name) || list_has(pending, mod_name)) continue;
        std::vector<std::string> on;
        for (const auto& [m, titles] : enabled_map)
            if (to_lower(m) == to_lower(mod_name)) on.insert(on.end(), titles.begin(), titles.end());
        std::set<std::string> listed;
        std::set<std::filesystem::path> seen;
        for (const auto& root : cheat_roots_for_mod(mod_dir)) {
            std::vector<std::filesystem::path> files;
            for (const auto& e : std::filesystem::directory_iterator(root, ec))
                if (e.is_regular_file(ec) && to_lower(e.path().extension().string()) == ".txt") files.push_back(e.path());
            std::sort(files.begin(), files.end());
            for (const auto& fp : files) {
                if (!cheat_bid_matches(fp.stem().string(), bid)) continue;
                if (!seen.insert(std::filesystem::weakly_canonical(fp, ec)).second) continue;
                std::ifstream in(fp, std::ios::binary);
                if (!in) continue;
                const std::string content((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
                // every section title in file order, then the parser itself decides which ones would run
                std::vector<std::string> titles;
                size_t pos = 0;
                while (pos < content.size()) {
                    const size_t nl = content.find('\n', pos);
                    const std::string line = trim(content.substr(pos, (nl == std::string::npos ? content.size() : nl) - pos));
                    pos = nl == std::string::npos ? content.size() : nl + 1;
                    if (line.size() >= 2 && line.front() == '[' && line.back() == ']') titles.push_back(trim(line.substr(1, line.size() - 2)));
                }
                if (lay.text_end != text_end) lay = layout_for(text_end);
                std::vector<CheatProgram> runnable, code;
                std::vector<std::string> masters;
                parse_sections(mod_name, content, lay, titles, runnable, &code, &masters);
                // file order: a title is listed once, as a code cheat when the setup has to build it in
                for (const auto& t : titles) {
                    if (std::find(masters.begin(), masters.end(), t) != masters.end()) continue;
                    const auto same = [&](const CheatProgram& pr) { return pr.title == t; };
                    const bool is_code = std::any_of(code.begin(), code.end(), same);
                    if (!is_code && !std::any_of(runnable.begin(), runnable.end(), same)) continue;
                    if (!listed.insert(t).second) continue;
                    CheatEntry c;
                    c.mod = mod_name;
                    c.title = t;
                    c.group = group_of(t);
                    c.choice = c.group.empty() ? t : trim(t.substr(t.find(" = ") + 3));
                    c.enabled = list_has(on, t);
                    c.code = is_code;
                    out.push_back(std::move(c));
                }
            }
        }
    }
    return out;
}

bool set_enabled(const std::string& mod, const std::string& title, bool on, std::string* err) {
    const std::string mods_str = config_get_str("fs", "mods", "mods");
    if (mods_str.empty()) {
        if (err) *err = "[fs] mods is not set";
        return false;
    }
    const std::filesystem::path tsv = std::filesystem::path(mods_str) / ".cheats_enabled.tsv";
    std::string text;
    {
        std::ifstream in(tsv, std::ios::binary);
        if (in) text.assign((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    }
    const std::string next = rewrite_enabled_tsv(text, mod, title, on);
    std::filesystem::path tmp = tsv;
    tmp += L".tmp";
    {
        std::ofstream o(tmp, std::ios::binary | std::ios::trunc);
        o << next;
        if (!o.good()) {
            if (err) *err = "could not write " + tmp.string();
            return false;
        }
    }
    if (!MoveFileExW(tmp.c_str(), tsv.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        if (err) *err = "could not replace " + tsv.string();
        std::error_code ec;
        std::filesystem::remove(tmp, ec);
        return false;
    }
    NXLOG_I(kTag, "%s: %s switched %s", mod.c_str(), title.c_str(), on ? "on" : "off");
    State& st = state();
    std::lock_guard<std::mutex> lk(st.mu);
    request_reload_locked(st);
    return true;
}

void reload() {
    State& st = state();
    std::lock_guard<std::mutex> lk(st.mu);
    request_reload_locked(st);
}

}  // namespace nxrt::cheats
