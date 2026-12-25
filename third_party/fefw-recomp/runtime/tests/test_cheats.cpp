// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "nxrt/cheats.h"
#include "nxrt/input_source.h"
#include "test_framework.h"

NXTEST_GROUP(cheats)

namespace {

struct MemArena {
    uint8_t* base = nullptr;
    size_t size = 0;
    explicit MemArena(size_t sz) : size(sz) {
        base = static_cast<uint8_t*>(VirtualAlloc(nullptr, sz, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
    }
    ~MemArena() {
        if (base) VirtualFree(base, 0, MEM_RELEASE);
    }
    uint64_t addr() const { return reinterpret_cast<uint64_t>(base); }
    template <typename T>
    void write(size_t off, T v) {
        std::memcpy(base + off, &v, sizeof(T));
    }
    template <typename T>
    T read(size_t off) const {
        T v{};
        std::memcpy(&v, base + off, sizeof(T));
        return v;
    }
};

struct TempDir {
    std::filesystem::path root;
    explicit TempDir(const char* name) {
        root = std::filesystem::temp_directory_path() / name;
        std::error_code ec;
        std::filesystem::remove_all(root, ec);
        std::filesystem::create_directories(root, ec);
    }
    ~TempDir() {
        std::error_code ec;
        std::filesystem::remove_all(root, ec);
    }
};

}  // namespace

NXTEST(cheats_dmnt_opcodes_pointer_chain_loop_and_keypress) {
    MemArena main_mem(0x4000);
    MemArena heap_mem(0x4000);
    REQUIRE(main_mem.base != nullptr);
    REQUIRE(heap_mem.base != nullptr);

    // Point main+0x100 -> heap_mem + 0x200
    main_mem.write<uint64_t>(0x100, heap_mem.addr() + 0x200);
    // Conditional trigger value at heap+0x40
    heap_mem.write<uint32_t>(0x40, 1);

    nxrt::cheats::RuntimeConfig cfg;
    cfg.main_base = main_mem.addr();
    cfg.heap_base = heap_mem.addr();
    cfg.alias_base = heap_mem.addr();
    cfg.main_text_end = 0x50;

    // 1) Static Heap write + Conditional (== 1) + Else
    nxrt::cheats::CheatProgram static_and_cond{
        "M", "CondWrite",
        {
            0x04100000, 0x00000010, 0x12345678,             // Heap+0x10 = 0x12345678
            0x14150000, 0x00000040, 0x00000001,             // If u32 [Heap+0x40] == 1
            0x04100000, 0x00000014, 0x000000AA,             //   Heap+0x14 = 0xAA
            0x21000000,                                     // Else
            0x04100000, 0x00000014, 0x000000BB,             //   Heap+0x14 = 0xBB
            0x20000000,                                     // EndIf
        }};
    nxrt::cheats::exec_program(static_and_cond, cfg, 0);
    CHECK_EQ(heap_mem.read<uint32_t>(0x10), 0x12345678u);
    CHECK_EQ(heap_mem.read<uint32_t>(0x14), 0xAAu);

    heap_mem.write<uint32_t>(0x40, 2);
    nxrt::cheats::exec_program(static_and_cond, cfg, 0);
    CHECK_EQ(heap_mem.read<uint32_t>(0x14), 0xBBu);

    // 2) Pointer chain: r0 = *(u64*)(main + 0x100); r0 += 0x10; *(u32*)r0 = 99999999 (0x05F5E0FF)
    nxrt::cheats::CheatProgram ptr_chain{
        "M", "PtrChain",
        {
            0x58000000, 0x00000100,                         // r0 = *(u64*)(Main + 0x100)
            0x78000000, 0x00000010,                         // r0 += 0x10 (legacy add: T=8, R=0, C=0)
            0x64000000, 0x00000000, 0x05F5E0FF,             // *(u32*)r0 = 99999999
        }};
    nxrt::cheats::exec_program(ptr_chain, cfg, 0);
    CHECK_EQ(heap_mem.read<uint32_t>(0x210), 0x05F5E0FFu);

    // 3) Loop + Type 4 load static address + Type 6 post-increment array fill (3 x u32 = 42)
    nxrt::cheats::CheatProgram loop_fill{
        "M", "LoopFill",
        {
            0x40020000, static_cast<uint32_t>((heap_mem.addr() + 0x300) >> 32), static_cast<uint32_t>(heap_mem.addr() + 0x300),
            0x30010000, 0x00000003,                         // Loop 3 times (loop id 1)
            0x64021000, 0x00000000, 0x0000002A,             // *(u32*)r2 = 42, r2 += 4
            0x31010000,                                     // EndLoop 1
        }};
    nxrt::cheats::exec_program(loop_fill, cfg, 0);
    CHECK_EQ(heap_mem.read<uint32_t>(0x300), 42u);
    CHECK_EQ(heap_mem.read<uint32_t>(0x304), 42u);
    CHECK_EQ(heap_mem.read<uint32_t>(0x308), 42u);
    CHECK_EQ(heap_mem.read<uint32_t>(0x30C), 0u);

    // 4) Keypress conditional (Type 8) + Type 9 arithmetic (r1 = r2 | 0x20 = 0x25) + Type 6 reg offset (r3 + r1)
    const uint32_t kBtnL = static_cast<uint32_t>(nxrt::hid::btn(nxrt::hid::kBtnL)); // 0x40
    const uint64_t dst_base = heap_mem.addr() + 0x380 - 0x25;
    nxrt::cheats::CheatProgram keypress{
        "M", "KeyJump",
        {
            0x80000000u | kBtnL,                            // While holding L
            0x40020000, 0x00000000, 0x00000005,             // r2 = 5
            0x94612100, 0x00000020,                         // r1 = u32(r2) | 0x20 -> 0x25
            0x40030000, static_cast<uint32_t>(dst_base >> 32), static_cast<uint32_t>(dst_base),
            0x64030110, 0x00000000, 0xCAFEBABE,             // *(u32*)(r3 + r1) = 0xCAFEBABE -> heap+0x380
            0x20000000,
        }};
    nxrt::cheats::exec_program(keypress, cfg, 0);
    CHECK_EQ(heap_mem.read<uint32_t>(0x380), 0u);
    nxrt::cheats::exec_program(keypress, cfg, kBtnL);
    CHECK_EQ(heap_mem.read<uint32_t>(0x380), 0xCAFEBABEu);

    // 5) Broken/null pointer chain must be safely skipped without faulting
    main_mem.write<uint64_t>(0x180, 0x100ull); // unmapped low address
    nxrt::cheats::CheatProgram null_ptr{
        "M", "NullSafe",
        {
            0x58000000, 0x00000180,
            0x58001000, 0x00000008,
            0x64000000, 0x00000000, 0x11111111,
        }};
    nxrt::cheats::exec_program(null_ptr, cfg, 0);
}

NXTEST(cheats_load_filters_code_patches_and_pending_rebuild) {
    TempDir t("xc2-cheats-load");
    const auto mods = t.root / "mods";
    std::filesystem::create_directories(mods / "GoodMod" / "cheats");
    std::filesystem::create_directories(mods / "HoldMod" / "cheats");

    const std::string txt =
        "[Runtime Mem]\n"
        "04100000 00000020 00000777\n\n"
        "[Static Code]\n"
        "04000000 00000010 14000001\n";

    { std::ofstream(mods / "GoodMod" / "cheats" / "8BEF68ED1EEBC24B.txt", std::ios::binary) << txt; }
    { std::ofstream(mods / "HoldMod" / "cheats" / "8BEF68ED1EEBC24B.txt", std::ios::binary) << txt; }
    {
        std::ofstream tsv(mods / ".cheats_enabled.tsv", std::ios::binary);
        tsv << "GoodMod\tRuntime Mem\n";
        tsv << "GoodMod\tStatic Code\n";
        tsv << "HoldMod\tRuntime Mem\n";
    }

    MemArena main_mem(0x2000), heap_mem(0x2000);
    nxrt::cheats::RuntimeConfig cfg{main_mem.addr(), heap_mem.addr(), heap_mem.addr(), 0x100};
    const std::string bid64 = "8bef68ed1eebc24b" + std::string(48, '0');

    nxrt::cheats::load_from_mods_dir(mods, bid64, cfg, {}, {"HoldMod"});
    CHECK_EQ(nxrt::cheats::loaded_count(), 1u); // Static Code excluded + HoldMod held off

    nxrt::cheats::tick_with_buttons(0);
    CHECK_EQ(heap_mem.read<uint32_t>(0x20), 0x777u);
    nxrt::cheats::clear();
}

NXTEST(cheats_of_a_mod_take_the_place_of_our_own) {
    using nxrt::cheats::TakenBy;
    TempDir t("xc2-cheats-taken");
    const auto mods = t.root / "mods", exefs = t.root / "exefs";
    std::filesystem::create_directories(mods / "Rates" / "cheats");
    std::filesystem::create_directories(exefs);
    { std::ofstream(mods / "Rates" / "cheats" / "8BEF68ED1EEBC24B.txt", std::ios::binary) << "[Gold = 2x]\n04100000 00000020 00000002\n"; }
    { std::ofstream(mods / ".cheats_enabled.tsv", std::ios::binary) << "Rates\tGold = 2x\n"; }
    {
        std::ofstream(exefs / "patched_code.tsv", std::ios::binary)
            << "main\t10\t4\tPack: one:8BEF.txt#Reach 27x\nmain\t1000\t20\tOther:code.ips\nsdk\t2000\t4\tOther:sdk.ips\nmain\tbroken\n\nmain\t2000\t0\tOther:x\n";
    }
    const auto at = [](uint64_t want) { return [want](uint64_t a, uint64_t n) { return a <= want && want < a + n; }; };
    const auto word = [](const char* w) { return [w](const std::string& s) { return s.find(w) != std::string::npos; }; };
    nxrt::cheats::set_own_cheats({{"gold", at(0x9000), word("Gold")}, {"reach", at(0x12), nullptr}, {"named", nullptr, word("Reach")},
                                  {"patch", at(0x101f), word("code.ips")}, {"sdk", at(0x2000), word("sdk")}, {"end", at(0x1020), nullptr}});
    TakenBy by;
    CHECK(!nxrt::cheats::taken_by_mod("reach"));
    nxrt::cheats::load_built_in(exefs);
    CHECK(nxrt::cheats::taken_by_mod("reach", &by));
    CHECK(by.mod == "Pack" && by.title == "Reach 27x" && by.kind == TakenBy::Kind::BuiltIn);
    CHECK(nxrt::cheats::taken_by_mod("named"));
    CHECK(nxrt::cheats::taken_by_mod("patch", &by));
    CHECK(by.mod == "Other" && by.title == "code.ips" && by.kind == TakenBy::Kind::Patch);
    CHECK(!nxrt::cheats::taken_by_mod("sdk") && !nxrt::cheats::taken_by_mod("end") && !nxrt::cheats::taken_by_mod("gold") && !nxrt::cheats::taken_by_mod("other"));

    // one that runs beside the game counts while it is switched on
    MemArena main_mem(0x2000), heap_mem(0x2000);
    nxrt::cheats::RuntimeConfig cfg{main_mem.addr(), heap_mem.addr(), heap_mem.addr(), 0x100};
    const std::string bid64 = "8bef68ed1eebc24b" + std::string(48, '0');
    nxrt::cheats::load_from_mods_dir(mods, bid64, cfg, {}, {});
    CHECK(nxrt::cheats::taken_by_mod("gold", &by));
    CHECK(by.mod == "Rates" && by.title == "Gold = 2x" && by.kind == TakenBy::Kind::Running);
    { std::ofstream(mods / ".cheats_enabled.tsv", std::ios::binary) << "# none\n"; }
    nxrt::cheats::load_from_mods_dir(mods, bid64, cfg, {}, {});
    CHECK(!nxrt::cheats::taken_by_mod("gold") && nxrt::cheats::taken_by_mod("reach"));

    nxrt::cheats::load_built_in(t.root / "nowhere");
    CHECK(!nxrt::cheats::taken_by_mod("reach"));
    nxrt::cheats::set_own_cheats({});
    nxrt::cheats::clear();
}

NXTEST(cheats_code_sections_and_master_codes) {
    const std::string txt =
        "{Master}\n"
        "04100000 00000030 00000001\n"
        "[Code, offset register field set]\n"       // the "E" is not a region: still a write into main's code
        "040E0000 00000010 14000001\n"
        "[Code and data]\n"                         // touches .data too: the interpreter runs it
        "04000000 00000010 14000001\n"
        "04000000 00000200 00000005\n"
        "[Not asked for]\n"
        "04100000 00000040 00000002\n";
    // nothing switched on: the master code stays off too
    CHECK(nxrt::cheats::parse_txt_filtered("M", txt, 0x100, {}).empty());
    const auto progs = nxrt::cheats::parse_txt_filtered("M", txt, 0x100, {"Code, offset register field set", "Code and data"});
    REQUIRE(progs.size() == 2u);
    CHECK(progs[0].title == "Master");
    CHECK(progs[1].title == "Code and data");
}

NXTEST(cheats_groups_and_enabled_list_rewrite) {
    using nxrt::cheats::group_of;
    using nxrt::cheats::rewrite_enabled_tsv;
    CHECK(group_of("EXP = 2x") == "EXP");
    CHECK(group_of("Class EXP = 0.5x") == "Class EXP");
    CHECK(group_of("Infinite HP").empty());
    CHECK(group_of(" = 2x").empty());
    CHECK(group_of("EXP = ").empty());

    const std::string start = "# switched on\nOther\tEXP = 3x\nRewards\tEXP = 1x\r\nRewards\tGold = 2x\nRewards\tInfinite HP\n";
    // a choice switched on replaces the other choices of its group in the same mod, nothing else
    CHECK(rewrite_enabled_tsv(start, "Rewards", "EXP = 2x", true) ==
            "# switched on\nOther\tEXP = 3x\nRewards\tGold = 2x\nRewards\tInfinite HP\nRewards\tEXP = 2x\n");
    // switching a choice off drops only that line
    CHECK(rewrite_enabled_tsv(start, "Rewards", "Gold = 2x", false) ==
            "# switched on\nOther\tEXP = 3x\nRewards\tEXP = 1x\nRewards\tInfinite HP\n");
    // a plain cheat; switching on twice keeps one line
    CHECK(rewrite_enabled_tsv(start, "Rewards", "Infinite HP", true) ==
            "# switched on\nOther\tEXP = 3x\nRewards\tEXP = 1x\nRewards\tGold = 2x\nRewards\tInfinite HP\n");
    CHECK(rewrite_enabled_tsv("", "Rewards", "EXP = 2x", true) == "Rewards\tEXP = 2x\n");
    CHECK(rewrite_enabled_tsv("", "Rewards", "EXP = 2x", false).empty());
}

// ---- The cheat virtual machine, one code type at a time (format: Atmosphere's docs/features/cheats.md) ----

namespace {

struct VmRig {
    MemArena main_mem{0x4000}, heap{0x4000}, alias{0x4000}, aslr{0x4000};
    nxrt::cheats::RuntimeConfig cfg;
    VmRig() {
        cfg.main_base = main_mem.addr();
        cfg.heap_base = heap.addr();
        cfg.alias_base = alias.addr();
        cfg.aslr_base = aslr.addr();
    }
    bool ok() const { return main_mem.base && heap.base && alias.base && aslr.base; }
    // Every program gets its own title: what the VM keeps between frames goes by mod name, title and words.
    void run(const std::string& title, std::vector<uint32_t> words, uint64_t held = 0) const {
        nxrt::cheats::exec_program(nxrt::cheats::CheatProgram{"VM", title, std::move(words)}, cfg, held);
    }
};

constexpr uint32_t hi32(uint64_t v) { return static_cast<uint32_t>(v >> 32); }
constexpr uint32_t lo32(uint64_t v) { return static_cast<uint32_t>(v); }

}  // namespace

NXTEST(cheats_vm_type0_store_static_all_regions_and_offset_register) {
    VmRig v;
    REQUIRE(v.ok());
    const uint64_t abs_addr = v.heap.addr() + 0x200;
    v.run("t0", {
        0x40010000, 0x00000000, 0x00000020,                 // r1 = 0x20
        0x04010000, 0x00000100, 0x11111111,                 // u32 [main + r1 + 0x100]
        0x02100000, 0x00000010, 0x0000BEEF,                 // u16 [heap + 0x10]
        0x01200000, 0x00000011, 0x000000AB,                 // u8  [alias + 0x11]
        0x08300000, 0x00000040, 0x01234567, 0x89ABCDEF,     // u64 [aslr + 0x40]
        0x40020000, hi32(abs_addr), lo32(abs_addr),         // r2 = an absolute address
        0x04420000, 0x00000004, 0x44444444,                 // u32 [non-relative: r2 + 4]
        0x04500000, 0x00000300, 0x00000055,                 // region 5 does not exist: the cheat stops here
        0x04100000, 0x00000304, 0x00000066,
    });
    CHECK_EQ(v.main_mem.read<uint32_t>(0x120), 0x11111111u);
    CHECK_EQ(v.heap.read<uint32_t>(0x10), 0x0000BEEFu);     // the two bytes after a u16 write stay
    CHECK_EQ(v.alias.read<uint32_t>(0x10), 0x0000AB00u);
    CHECK_EQ(v.aslr.read<uint64_t>(0x40), 0x0123456789ABCDEFull);
    CHECK_EQ(v.heap.read<uint32_t>(0x204), 0x44444444u);
    CHECK_EQ(v.heap.read<uint32_t>(0x300), 0u);
    CHECK_EQ(v.heap.read<uint32_t>(0x304), 0u);
}

NXTEST(cheats_vm_type1_conditions_and_offset_register) {
    VmRig v;
    REQUIRE(v.ok());
    v.heap.write<uint32_t>(0x40, 5);
    struct Case { uint32_t cond, cmp; bool expect; };
    const Case cases[] = {
        {1, 4, true}, {1, 5, false}, {2, 5, true}, {2, 6, false}, {3, 6, true}, {3, 5, false},
        {4, 5, true}, {4, 4, false}, {5, 5, true}, {5, 4, false}, {6, 4, true}, {6, 5, false},
    };
    int i = 0;
    for (const Case& c : cases) {
        v.heap.write<uint32_t>(0x60, 0);
        v.run("t1-" + std::to_string(i++), {
            0x14100000 | (c.cond << 16), 0x00000040, c.cmp, // if u32 [heap + 0x40] <cond> cmp
            0x04100000, 0x00000060, 0x00000001,
            0x21000000,                                     // else
            0x04100000, 0x00000060, 0x00000002,
            0x20000000,
        });
        CHECK_EQ(v.heap.read<uint32_t>(0x60), c.expect ? 1u : 2u);
    }
    // operand type 1: memory base + offset register + relative offset
    v.run("t1-reg", {
        0x40030000, 0x00000000, 0x00000030,                 // r3 = 0x30
        0x14151300, 0x00000010, 0x00000005,                 // if u32 [heap + r3 + 0x10] == 5
        0x04100000, 0x00000064, 0x00000001,
        0x20000000,
        0x14150300, 0x00000010, 0x00000005,                 // operand type 0 ignores r3: [heap + 0x10] is 0
        0x04100000, 0x00000068, 0x00000001,
        0x20000000,
        0x18151300, 0x00000010, 0x00000000, 0x00000005,     // 8 bytes wide: four words
        0x04100000, 0x0000006C, 0x00000001,
        0x20000000,
    });
    CHECK_EQ(v.heap.read<uint32_t>(0x64), 1u);
    CHECK_EQ(v.heap.read<uint32_t>(0x68), 0u);
    CHECK_EQ(v.heap.read<uint32_t>(0x6C), 1u);
    // condition 0 and operand type 2 do not exist; unreadable memory counts as not met
    v.run("t1-badcond", {0x14100000, 0x00000040, 0x00000005, 0x20000000, 0x04100000, 0x00000070, 0x00000001});
    v.run("t1-badoperand", {0x14152000, 0x00000040, 0x00000005, 0x20000000, 0x04100000, 0x00000070, 0x00000001});
    CHECK_EQ(v.heap.read<uint32_t>(0x70), 0u);
    v.run("t1-unreadable", {
        0x14460000, 0x00000100, 0x00000005,                 // if u32 [non-relative 0x100] != 5: not readable
        0x04100000, 0x00000074, 0x00000001,
        0x20000000,
        0x04100000, 0x00000078, 0x00000001,
    });
    CHECK_EQ(v.heap.read<uint32_t>(0x74), 0u);
    CHECK_EQ(v.heap.read<uint32_t>(0x78), 1u);
}

NXTEST(cheats_vm_type2_nested_blocks_skip_every_conditional_type) {
    VmRig v;
    REQUIRE(v.ok());
    v.heap.write<uint32_t>(0x40, 5);
    // The inner C0 and C4 carry words that look like End and Else: a skip must walk by instruction length.
    const std::vector<uint32_t> prog = {
        0x80000001,                                         // if A held
        0x14150000, 0x00000040, 0x00000005,                 //   if u32 [heap + 0x40] == 5
        0x04100000, 0x00000070, 0x00000001,
        0x21000000,                                         //   else
        0x04100000, 0x00000070, 0x00000002,
        0x20000000,
        0xC0850400, 0x20000000, 0x21000000,                 //   if u64 r0 == 0x2000000021000000
        0x04100000, 0x00000074, 0x00000001,
        0x20000000,
        0xC4100000, 0x21000000, 0x20000000,                 //   if keys 0x2100000020000000 held
        0x04100000, 0x00000078, 0x00000001,
        0x20000000,
        0x04100000, 0x0000007C, 0x00000001,
        0x21000000,                                         // else
        0x04100000, 0x00000080, 0x00000007,
        0x20000000,
        0x04100000, 0x00000084, 0x00000009,
    };
    v.run("t2", prog, 0);
    CHECK_EQ(v.heap.read<uint32_t>(0x70), 0u);
    CHECK_EQ(v.heap.read<uint32_t>(0x74), 0u);
    CHECK_EQ(v.heap.read<uint32_t>(0x78), 0u);
    CHECK_EQ(v.heap.read<uint32_t>(0x7C), 0u);
    CHECK_EQ(v.heap.read<uint32_t>(0x80), 7u);
    CHECK_EQ(v.heap.read<uint32_t>(0x84), 9u);
    v.heap.write<uint32_t>(0x80, 0);
    v.heap.write<uint32_t>(0x84, 0);
    v.run("t2", prog, 1);
    CHECK_EQ(v.heap.read<uint32_t>(0x70), 1u);
    CHECK_EQ(v.heap.read<uint32_t>(0x74), 0u);
    CHECK_EQ(v.heap.read<uint32_t>(0x78), 0u);
    CHECK_EQ(v.heap.read<uint32_t>(0x7C), 1u);
    CHECK_EQ(v.heap.read<uint32_t>(0x80), 0u);
    CHECK_EQ(v.heap.read<uint32_t>(0x84), 9u);
    // an end type other than 0 or 1 stops the cheat
    v.run("t2-bad", {0x22000000, 0x04100000, 0x00000088, 0x00000001});
    CHECK_EQ(v.heap.read<uint32_t>(0x88), 0u);
}

NXTEST(cheats_vm_type3_loop_counts_in_its_register) {
    VmRig v;
    REQUIRE(v.ok());
    const uint64_t dst = v.heap.addr() + 0x300;
    v.heap.write<uint32_t>(0x30C, 0xFFFFFFFFu);
    v.run("t3", {
        0x40020000, hi32(dst), lo32(dst),                   // r2 = heap + 0x300
        0x30010000, 0x00000003,                             // loop 3 times, counter r1
        0xA4121000,                                         //   u32 [r2] = r1, r2 += 4
        0x31010000,
        0xA4100410, 0x0000030C,                             // u32 [heap + 0x30C] = r1 (0 after the loop)
    });
    CHECK_EQ(v.heap.read<uint32_t>(0x300), 3u);
    CHECK_EQ(v.heap.read<uint32_t>(0x304), 2u);
    CHECK_EQ(v.heap.read<uint32_t>(0x308), 1u);
    CHECK_EQ(v.heap.read<uint32_t>(0x30C), 0u);
    v.run("t3-zero", {
        0x30010000, 0x00000000,                             // no iterations
        0x04100000, 0x00000320, 0x00000001,
        0x31010000,
        0x04100000, 0x00000324, 0x00000002,
    });
    CHECK_EQ(v.heap.read<uint32_t>(0x320), 0u);
    CHECK_EQ(v.heap.read<uint32_t>(0x324), 2u);
    v.run("t3-noend", {0x31010000, 0x04100000, 0x00000328, 0x00000001});
    CHECK_EQ(v.heap.read<uint32_t>(0x328), 0u);
    // far more iterations than the step limit: the cheat is cut off, nothing after the loop runs
    v.run("t3-long", {0x30010000, 0xFFFFFFFF, 0x31010000, 0x04100000, 0x0000032C, 0x00000001});
    CHECK_EQ(v.heap.read<uint32_t>(0x32C), 0u);
}

NXTEST(cheats_vm_type5_load_register_forms) {
    VmRig v;
    REQUIRE(v.ok());
    v.main_mem.write<uint64_t>(0x100, v.heap.addr() + 0x200);
    v.heap.write<uint32_t>(0x208, 0xAABBCCDDu);
    v.heap.write<uint16_t>(0x210, 0x1234);
    v.heap.write<uint32_t>(0x420, 0xFFFFFFFFu);
    v.run("t5", {
        0x58000000, 0x00000100,                             // r0 = u64 [main + 0x100]
        0x54001000, 0x00000008,                             // r0 = u32 [r0 + 8]
        0xA8000410, 0x00000400,                             // u64 [heap + 0x400] = r0
        0x58010000, 0x00000100,                             // r1 = u64 [main + 0x100]
        0x52022100, 0x00000010,                             // r2 = u16 [r1 + 0x10]
        0xA8200410, 0x00000408,
        0x40030000, 0x00000000, 0x00000008,                 // r3 = 8
        0x54143300, 0x00000200,                             // r4 = u32 [heap + r3 + 0x200]
        0xA8400410, 0x00000410,
        0x54144000, 0x00000200,                             // load form 4 does not exist: stop
        0x04100000, 0x00000420, 0x00000000,
    });
    CHECK_EQ(v.heap.read<uint64_t>(0x400), 0xAABBCCDDull);
    CHECK_EQ(v.heap.read<uint64_t>(0x408), 0x1234ull);
    CHECK_EQ(v.heap.read<uint64_t>(0x410), 0xAABBCCDDull);
    CHECK_EQ(v.heap.read<uint32_t>(0x420), 0xFFFFFFFFu);
}

NXTEST(cheats_vm_type6_store_static_to_register_address) {
    VmRig v;
    REQUIRE(v.ok());
    const uint64_t dst = v.heap.addr() + 0x500;
    v.run("t6", {
        0x40010000, hi32(dst), lo32(dst),                   // r1 = heap + 0x500
        0x40020000, 0x00000000, 0x00000020,                 // r2 = 0x20
        0x68011000, 0x11223344, 0x55667788,                 // u64 [r1] = ..., r1 += 8
        0x62010000, 0x00000000, 0x0000ABCD,                 // u16 [r1], no increment
        0x61010120, 0x00000000, 0x000000EE,                 // u8 [r1 + r2]
        0xA8100410, 0x00000540,                             // u64 [heap + 0x540] = r1
    });
    CHECK_EQ(v.heap.read<uint64_t>(0x500), 0x1122334455667788ull);
    CHECK_EQ(v.heap.read<uint32_t>(0x508), 0x0000ABCDu);
    CHECK_EQ(v.heap.read<uint32_t>(0x528), 0x000000EEu);
    CHECK_EQ(v.heap.read<uint64_t>(0x540), dst + 8);
}

NXTEST(cheats_vm_type7_and_type9_arithmetic) {
    VmRig v;
    REQUIRE(v.ok());
    auto f32 = [](float f) { uint32_t u; std::memcpy(&u, &f, 4); return static_cast<uint64_t>(u); };
    auto f64 = [](double d) { uint64_t u; std::memcpy(&u, &d, 8); return u; };
    const uint64_t kUntouched = 0x5A5A5A5A5A5A5A5Aull;      // left in place when the cheat stops instead
    struct Case { uint32_t op, width; uint64_t lhs, rhs, expect; };
    const Case cases[] = {
        {0, 4, 0xFFFFFFFFull, 2, 1},                                        // add wraps at the width
        {1, 8, 5, 7, 0xFFFFFFFFFFFFFFFEull},
        {2, 2, 0x100, 0x100, 0},
        {2, 8, 0x100000000ull, 3, 0x300000000ull},
        {3, 1, 0x81, 1, 0x02},
        {3, 8, 1, 64, 0},
        {4, 4, 0x80000000ull, 4, 0x08000000ull},
        {5, 4, 0xFF00FF00ull, 0x0FF00FF0ull, 0x0F000F00ull},
        {6, 4, 0xFF00FF00ull, 0x0FF00FF0ull, 0xFFF0FFF0ull},
        {7, 2, 0x00FF, 0x1234, 0xFF00},
        {8, 4, 0xFF00FF00ull, 0x0FF00FF0ull, 0xF0F0F0F0ull},
        {9, 8, 0x1122334455667788ull, 0x99, 0x1122334455667788ull},
        {9, 2, 0x1122334455667788ull, 0x99, 0x7788},
        {10, 4, f32(1.5f), f32(2.25f), f32(3.75f)},
        {11, 8, f64(10.0), f64(0.5), f64(9.5)},
        {12, 4, f32(3.0f), f32(-2.0f), f32(-6.0f)},
        {13, 8, f64(1.0), f64(4.0), f64(0.25)},
        {10, 8, f64(1.5), f64(2.25), f64(3.75)},
        {13, 4, f32(1.0f), f32(4.0f), f32(0.25f)},
        {10, 2, 1, 2, kUntouched},                                          // floats are 4 or 8 bytes wide
        {14, 4, 1, 2, kUntouched},                                          // no such operation
    };
    int i = 0;
    for (const Case& c : cases) {
        // right-hand operand in a register
        v.heap.write<uint64_t>(0x600, kUntouched);
        v.run("t9-reg-" + std::to_string(i), {
            0x40010000, hi32(c.lhs), lo32(c.lhs),
            0x40020000, hi32(c.rhs), lo32(c.rhs),
            0x90031020 | (c.width << 24) | (c.op << 20),    // r3 = r1 <op> r2
            0xA8300410, 0x00000600,
        });
        CHECK_EQ(v.heap.read<uint64_t>(0x600), c.expect);
        // right-hand operand as an immediate: one word, two at width 8
        v.heap.write<uint64_t>(0x600, kUntouched);
        std::vector<uint32_t> w = {0x40010000, hi32(c.lhs), lo32(c.lhs), 0x90031100 | (c.width << 24) | (c.op << 20)};
        if (c.width == 8) w.push_back(hi32(c.rhs));
        w.push_back(lo32(c.rhs));
        w.push_back(0xA8300410);
        w.push_back(0x00000600);
        v.run("t9-imm-" + std::to_string(i), w);
        CHECK_EQ(v.heap.read<uint64_t>(0x600), c.expect);
        ++i;
    }
    // legacy arithmetic: operations 0 to 4 on one register
    struct Legacy { uint32_t op, width; uint64_t lhs; uint32_t rhs; uint64_t expect; };
    const Legacy legacy[] = {
        {0, 8, 0xFFFFFFFFull, 1, 0x100000000ull}, {1, 4, 0, 1, 0xFFFFFFFFull}, {2, 4, 6, 7, 42},
        {3, 2, 0x8001, 4, 0x0010},                {4, 8, 0x100, 4, 0x10},      {5, 4, 6, 3, kUntouched},
    };
    i = 0;
    for (const Legacy& c : legacy) {
        v.heap.write<uint64_t>(0x600, kUntouched);
        v.run("t7-" + std::to_string(i++), {
            0x40010000, hi32(c.lhs), lo32(c.lhs),
            0x70010000 | (c.width << 24) | (c.op << 12), c.rhs,
            0xA8100410, 0x00000600,
        });
        CHECK_EQ(v.heap.read<uint64_t>(0x600), c.expect);
    }
}

NXTEST(cheats_vm_typeA_store_register_offset_types) {
    VmRig v;
    REQUIRE(v.ok());
    const uint64_t dst = v.heap.addr() + 0x600;
    v.run("tA", {
        0x40010000, hi32(dst), lo32(dst),                   // r1 = heap + 0x600
        0x40020000, 0x00000000, 0x00000008,                 // r2 = 8
        0x40050000, 0x11223344, 0x55667788,                 // r5 = the value
        0xA4511000,                                         // 0: u32 [r1] = r5, r1 += 4
        0xA2510120,                                         // 1: u16 [r1 + r2]
        0xA1510200, 0x00000010,                             // 2: u8 [r1 + 0x10]
        0xA8520310,                                         // 3: u64 [heap + r2]
        0xA4500400, 0x00000020,                             // 4: u32 [main + 0x20]
        0xA4520520, 0x00000030,                             // 5: u32 [alias + 0x30 + r2]
        0xA8100410, 0x00000700,                             // u64 [heap + 0x700] = r1
        0xA4510600,                                         // offset type 6 does not exist: stop
        0x04100000, 0x00000704, 0x00000001,
    });
    CHECK_EQ(v.heap.read<uint64_t>(0x600), 0x55667788ull);  // four bytes written, the next four untouched
    CHECK_EQ(v.heap.read<uint32_t>(0x60C), 0x00007788u);
    CHECK_EQ(v.heap.read<uint32_t>(0x614), 0x00000088u);
    CHECK_EQ(v.heap.read<uint64_t>(0x008), 0x1122334455667788ull);
    CHECK_EQ(v.main_mem.read<uint32_t>(0x20), 0x55667788u);
    CHECK_EQ(v.alias.read<uint32_t>(0x38), 0x55667788u);
    CHECK_EQ(v.heap.read<uint64_t>(0x700), dst + 4);
}

NXTEST(cheats_vm_typeC0_register_conditional_operands) {
    VmRig v;
    REQUIRE(v.ok());
    v.heap.write<uint32_t>(0x40, 10);
    const uint64_t heap_addr = v.heap.addr();
    v.run("tC0", {
        0x40010000, 0x00000000, 0x0000000A,                 // r1 = 10
        0x40020000, 0x00000000, 0x00000040,                 // r2 = 0x40
        0x40030000, hi32(heap_addr), lo32(heap_addr),       // r3 = heap
        0x40040000, 0x00000010, 0x0000000A,                 // r4 = 0x100000000A
        0x40050000, 0x00000000, 0x0000000B,                 // r5 = 11
        0xC0451010, 0x00000040,                             // 0: u32 r1 == [heap + 0x40]
        0x04100000, 0x00000800, 0x00000001,
        0x20000000,
        0xC0451112,                                         // 1: u32 r1 == [heap + r2]
        0x04100000, 0x00000804, 0x00000001,
        0x20000000,
        0xC0451230, 0x00000040,                             // 2: u32 r1 == [r3 + 0x40]
        0x04100000, 0x00000808, 0x00000001,
        0x20000000,
        0xC0451332,                                         // 3: u32 r1 == [r3 + r2]
        0x04100000, 0x0000080C, 0x00000001,
        0x20000000,
        0xC0451400, 0x0000000A,                             // 4: u32 r1 == 10
        0x04100000, 0x00000810, 0x00000001,
        0x20000000,
        0xC0854400, 0x00000010, 0x0000000A,                 // 4: u64 r4 == 0x100000000A (two value words)
        0x04100000, 0x00000814, 0x00000001,
        0x20000000,
        0xC0154400, 0x0000000A,                             // 4: u8 r4 == 10 (only the low byte counts)
        0x04100000, 0x00000818, 0x00000001,
        0x20000000,
        0xC0431550,                                         // 5: u32 r1 < r5
        0x04100000, 0x0000081C, 0x00000001,
        0x20000000,
        0xC0411550,                                         // 5: u32 r1 > r5, with an else
        0x04100000, 0x00000820, 0x00000001,
        0x21000000,
        0x04100000, 0x00000820, 0x00000002,
        0x20000000,
        0xC0461260, 0x00000000,                             // 2: u32 r1 != [r6 + 0]: not readable, so not met
        0x04100000, 0x00000824, 0x00000001,
        0x20000000,
        0x04100000, 0x00000828, 0x00000001,
        0xC0451600,                                         // operand type 6 does not exist: stop
        0x20000000,
        0x04100000, 0x0000082C, 0x00000001,
    });
    for (size_t off = 0x800; off <= 0x81C; off += 4) CHECK_EQ(v.heap.read<uint32_t>(off), 1u);
    CHECK_EQ(v.heap.read<uint32_t>(0x820), 2u);
    CHECK_EQ(v.heap.read<uint32_t>(0x824), 0u);
    CHECK_EQ(v.heap.read<uint32_t>(0x828), 1u);
    CHECK_EQ(v.heap.read<uint32_t>(0x82C), 0u);
}

NXTEST(cheats_vm_typeC1_C2_saved_registers_persist_between_frames) {
    VmRig v;
    REQUIRE(v.ok());
    const std::vector<uint32_t> counter = {
        0xC1010200,                                         // r1 = saved[2]
        0xA8100410, 0x00000900,                             // u64 [heap + 0x900] = r1
        0x78010000, 0x00000001,                             // r1 += 1
        0xC1020110,                                         // saved[2] = r1
        0x40030000, 0x00000000, 0x00000005,                 // r3 = 5
        0xC1030030,                                         // clear r3
        0xA8300410, 0x00000908,
        0x80000002,                                         // if B held
        0xC1020020,                                         //   clear saved[2]
        0x20000000,
    };
    v.heap.write<uint64_t>(0x908, 0xFF);
    v.run("tC1", counter);
    CHECK_EQ(v.heap.read<uint64_t>(0x900), 0ull);
    CHECK_EQ(v.heap.read<uint64_t>(0x908), 0ull);
    v.run("tC1", counter);
    CHECK_EQ(v.heap.read<uint64_t>(0x900), 1ull);
    v.run("tC1", counter, 2);
    CHECK_EQ(v.heap.read<uint64_t>(0x900), 2ull);
    v.run("tC1", counter);
    CHECK_EQ(v.heap.read<uint64_t>(0x900), 0ull);           // cleared by the frame with B held
    v.run("tC1", counter);
    CHECK_EQ(v.heap.read<uint64_t>(0x900), 1ull);
    // another cheat has its own saved registers, and so has the same title with other words
    v.run("tC1-other", {0xC1010200, 0xA8100410, 0x00000900});
    CHECK_EQ(v.heap.read<uint64_t>(0x900), 0ull);
    v.run("tC1", {0xC1010200, 0xA8100410, 0x00000900});
    CHECK_EQ(v.heap.read<uint64_t>(0x900), 0ull);

    v.run("tC2", {
        0x40000000, 0x00000000, 0x00000001,                 // r0 = 1
        0x40010000, 0x00000000, 0x00000002,                 // r1 = 2
        0x40040000, 0x00000000, 0x00000003,                 // r4 = 3
        0xC2100013,                                         // save r0, r1, r4
        0xC2300013,                                         // clear r0, r1, r4
        0xA8100410, 0x00000920,                             // r1 is 0 now
        0xC2000012,                                         // restore r1, r4
        0xA8000410, 0x00000928,                             // r0 stays 0
        0xA8100410, 0x00000930,                             // r1 = 2
        0xA8400410, 0x00000938,                             // r4 = 3
        0xC2200002,                                         // clear saved r1
        0xC2000012,                                         // restore r1, r4
        0xA8100410, 0x00000940,                             // r1 = 0
        0xA8400410, 0x00000948,                             // r4 = 3
    });
    CHECK_EQ(v.heap.read<uint64_t>(0x920), 0ull);
    CHECK_EQ(v.heap.read<uint64_t>(0x928), 0ull);
    CHECK_EQ(v.heap.read<uint64_t>(0x930), 2ull);
    CHECK_EQ(v.heap.read<uint64_t>(0x938), 3ull);
    CHECK_EQ(v.heap.read<uint64_t>(0x940), 0ull);
    CHECK_EQ(v.heap.read<uint64_t>(0x948), 3ull);
    // unknown operand types stop the cheat
    v.run("tC1-bad", {0xC1010040, 0x04100000, 0x00000950, 0x00000001});
    v.run("tC2-bad", {0xC2400001, 0x04100000, 0x00000950, 0x00000001});
    CHECK_EQ(v.heap.read<uint32_t>(0x950), 0u);
}

NXTEST(cheats_vm_typeC3_static_registers) {
    VmRig v;
    REQUIRE(v.ok());
    const uint64_t before_r = nxrt::cheats::static_register(0x05), before_w = nxrt::cheats::static_register(0x85);
    nxrt::cheats::set_static_register(0x05, 0x1234);
    const std::vector<uint32_t> prog = {
        0xC3000051,                                         // r1 = static[0x05]
        0x78010000, 0x00000001,                             // r1 += 1
        0xC3000851,                                         // static[0x85] = r1
        0xC3000FF1,                                         // static[0xFF] = r1
    };
    v.run("tC3", prog);
    CHECK_EQ(nxrt::cheats::static_register(0x85), 0x1235ull);
    CHECK_EQ(nxrt::cheats::static_register(0xFF), 0x1235ull);
    CHECK_EQ(nxrt::cheats::static_register(0x05), 0x1234ull);
    // shared by every cheat and kept between frames
    nxrt::cheats::set_static_register(0x7F, 0x77);
    v.run("tC3-b", {0xC30007F2, 0xA8200410, 0x00000A80});
    CHECK_EQ(v.heap.read<uint64_t>(0xA80), 0x77ull);
    CHECK_EQ(nxrt::cheats::static_register(0x85), 0x1235ull);
    nxrt::cheats::set_static_register(0x05, before_r);
    nxrt::cheats::set_static_register(0x85, before_w);
    nxrt::cheats::set_static_register(0xFF, 0);
    nxrt::cheats::set_static_register(0x7F, 0);
}

NXTEST(cheats_vm_typeC4_extended_keypress_once_and_auto_repeat) {
    VmRig v;
    REQUIRE(v.ok());
    const uint64_t kL = nxrt::hid::btn(nxrt::hid::kBtnL);
    auto counter = [](uint32_t first, uint32_t mask_hi, uint32_t mask_lo, uint32_t off) {
        return std::vector<uint32_t>{
            first, mask_hi, mask_lo,                        // if the keys are held
            0x54110000, off,                                //   r1 = u32 [heap + off]
            0x78010000, 0x00000001,                         //   r1 += 1
            0xA4100410, off,                                //   u32 [heap + off] = r1
            0x20000000,
        };
    };
    const auto once = counter(0xC4000000, 0, static_cast<uint32_t>(kL), 0xA00);
    v.run("tC4-once", once, 0);
    CHECK_EQ(v.heap.read<uint32_t>(0xA00), 0u);
    v.run("tC4-once", once, kL);
    CHECK_EQ(v.heap.read<uint32_t>(0xA00), 1u);
    v.run("tC4-once", once, kL | 1);                        // still held: not again
    CHECK_EQ(v.heap.read<uint32_t>(0xA00), 1u);
    v.run("tC4-once", once, 0);                             // released
    CHECK_EQ(v.heap.read<uint32_t>(0xA00), 1u);
    v.run("tC4-once", once, kL);
    CHECK_EQ(v.heap.read<uint32_t>(0xA00), 2u);

    const auto repeat = counter(0xC4100000, 0, static_cast<uint32_t>(kL), 0xA04);
    v.run("tC4-repeat", repeat, kL);
    v.run("tC4-repeat", repeat, kL);
    v.run("tC4-repeat", repeat, 0);
    CHECK_EQ(v.heap.read<uint32_t>(0xA04), 2u);

    // a key above bit 31 (first mask word), together with one below
    const auto wide = counter(0xC4100000, 0x00000001, 0x00000001, 0xA08);
    v.run("tC4-wide", wide, 1);
    CHECK_EQ(v.heap.read<uint32_t>(0xA08), 0u);
    v.run("tC4-wide", wide, (1ull << 32) | 1);
    CHECK_EQ(v.heap.read<uint32_t>(0xA08), 1u);

    v.run("tC4-bad", {0xC4200000, 0x00000000, 0x00000000, 0x20000000, 0x04100000, 0x00000A0C, 0x00000001});
    CHECK_EQ(v.heap.read<uint32_t>(0xA0C), 0u);
}

NXTEST(cheats_vm_type8_key_mask_matches_npad_bits) {
    // The format's keypad values are the bits the runtime's input source reports: no mapping in between.
    using namespace nxrt::hid;
    CHECK_EQ(btn(kBtnA), 0x0000001ull);
    CHECK_EQ(btn(kBtnB), 0x0000002ull);
    CHECK_EQ(btn(kBtnX), 0x0000004ull);
    CHECK_EQ(btn(kBtnY), 0x0000008ull);
    CHECK_EQ(btn(kBtnStickL), 0x0000010ull);
    CHECK_EQ(btn(kBtnStickR), 0x0000020ull);
    CHECK_EQ(btn(kBtnL), 0x0000040ull);
    CHECK_EQ(btn(kBtnR), 0x0000080ull);
    CHECK_EQ(btn(kBtnZL), 0x0000100ull);
    CHECK_EQ(btn(kBtnZR), 0x0000200ull);
    CHECK_EQ(btn(kBtnPlus), 0x0000400ull);
    CHECK_EQ(btn(kBtnMinus), 0x0000800ull);
    CHECK_EQ(btn(kBtnLeft), 0x0001000ull);
    CHECK_EQ(btn(kBtnUp), 0x0002000ull);
    CHECK_EQ(btn(kBtnRight), 0x0004000ull);
    CHECK_EQ(btn(kBtnDown), 0x0008000ull);
    CHECK_EQ(btn(kBtnStickLLeft), 0x0010000ull);
    CHECK_EQ(btn(kBtnStickLUp), 0x0020000ull);
    CHECK_EQ(btn(kBtnStickLRight), 0x0040000ull);
    CHECK_EQ(btn(kBtnStickLDown), 0x0080000ull);
    CHECK_EQ(btn(kBtnStickRLeft), 0x0100000ull);
    CHECK_EQ(btn(kBtnStickRUp), 0x0200000ull);
    CHECK_EQ(btn(kBtnStickRRight), 0x0400000ull);
    CHECK_EQ(btn(kBtnStickRDown), 0x0800000ull);
    CHECK_EQ(btn(kBtnLeftSL), 0x1000000ull);
    CHECK_EQ(btn(kBtnLeftSR), 0x2000000ull);
    CHECK_EQ(btn(kBtnRightSL), 0x4000000ull);
    CHECK_EQ(btn(kBtnRightSR), 0x8000000ull);

    VmRig v;
    REQUIRE(v.ok());
    // every key of the mask must be held
    const std::vector<uint32_t> prog = {0x80000440, 0x04100000, 0x00000A40, 0x00000001, 0x20000000};   // L + Plus
    v.run("t8", prog, btn(kBtnL));
    CHECK_EQ(v.heap.read<uint32_t>(0xA40), 0u);
    v.run("t8", prog, btn(kBtnL) | btn(kBtnPlus) | btn(kBtnA));
    CHECK_EQ(v.heap.read<uint32_t>(0xA40), 1u);
}

NXTEST(cheats_vm_typeFF_pause_resume_and_debug_log_lengths) {
    VmRig v;
    REQUIRE(v.ok());
    v.heap.write<uint32_t>(0x40, 0xC0FFEE);
    const uint64_t heap_addr = v.heap.addr();
    const std::vector<uint32_t> prog = {
        0x40020000, 0x00000000, 0x00000040,                 // r2 = 0x40
        0x40030000, hi32(heap_addr), lo32(heap_addr),       // r3 = heap
        0xFF012345,                                         // pause process: skipped
        0xFFF41010, 0x00000040,                             // log 1: u32 [heap + 0x40]
        0xFFF41112,                                         // log 1: u32 [heap + r2]
        0xFFF41230, 0x00000040,                             // log 1: u32 [r3 + 0x40]
        0xFFF41332,                                         // log 1: u32 [r3 + r2]
        0xFFF82420,                                         // log 2: u64 r2
        0xFFF41240, 0x20000000,                             // log 1: u32 [r4 + 0x20000000]: not readable
        0xFF1FFFFF,                                         // resume process: skipped
        0x54110000, 0x00000B00,                             // r1 = u32 [heap + 0xB00]
        0x78010000, 0x00000001,
        0xA4100410, 0x00000B00,                             // count the frames that got this far
    };
    for (int i = 0; i < 40; ++i) v.run("tFFF", prog);       // the log lines stop after a few, the cheat goes on
    CHECK_EQ(v.heap.read<uint32_t>(0xB00), 40u);
    v.run("tFFF-bad", {0xFFF41500, 0x04100000, 0x00000B04, 0x00000001});   // operand type 5 does not exist
    v.run("tFFF-width", {0xFFF31410, 0x04100000, 0x00000B04, 0x00000001}); // nor does a width of 3
    CHECK_EQ(v.heap.read<uint32_t>(0xB04), 0u);
}

NXTEST(cheats_vm_unknown_and_cut_off_instructions_stop_the_cheat) {
    VmRig v;
    REQUIRE(v.ok());
    const std::vector<uint32_t> tail = {0x04100000, 0x00000C00, 0x00000001};
    const std::vector<std::vector<uint32_t>> heads = {
        {0xB0000000},                                       // reserved
        {0xC5000000}, {0xCF000000}, {0xD0000000}, {0xE1234567},
        {0xF0000000}, {0xFF200000}, {0xFFE00000},           // no such F0 types
        {0x03100000, 0x00000C00, 0x00000001},               // width 3
        {0x32010000},                                       // loop type 2
        {0x94012200, 0x00000001},                           // arithmetic: immediate flag 2
    };
    int i = 0;
    for (const auto& head : heads) {
        std::vector<uint32_t> w = head;
        w.insert(w.end(), tail.begin(), tail.end());
        v.run("bad-" + std::to_string(i++), w);
        CHECK_EQ(v.heap.read<uint32_t>(0xC00), 0u);
    }
    // cut off in the middle of an instruction, also behind a block that is skipped, and blocks never closed
    const std::vector<std::vector<uint32_t>> cut = {
        {0x04100000}, {0x04100000, 0x00000C00}, {0x08100000, 0x00000C00, 0x00000001},
        {0x40010000, 0x00000000}, {0x58000000}, {0x64010000, 0x00000000}, {0x74010000}, {0x94011100},
        {0x98011100, 0x00000000}, {0xA4100410}, {0xC0451010}, {0xC0851400, 0x00000000}, {0xC4100000, 0x00000000},
        {0xFFF41010}, {0x30010000},
        {0x80000001, 0x04100000, 0x00000C00},
        {0x80000001, 0xB0000000, 0x20000000, 0x04100000, 0x00000C00, 0x00000001},
        {0x80000001, 0x04100000, 0x00000C00, 0x00000001},
        {0x80000001, 0x80000002, 0x20000000},
        {0x30010000, 0x00000000, 0x04100000, 0x00000C00, 0x00000001},   // empty loop that never ends
        {},
    };
    for (const auto& w : cut) {
        v.run("cut-" + std::to_string(i++), w);
        CHECK_EQ(v.heap.read<uint32_t>(0xC00), 0u);
    }
}
