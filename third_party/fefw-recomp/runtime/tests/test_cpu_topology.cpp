// SPDX-License-Identifier: GPL-3.0-or-later
// Which hardware threads share a core, on Linux (platform/linux/cpu_topology.h), with made-up machines.
#ifdef __linux__
#include <filesystem>
#include <fstream>
#include <string>

#include <unistd.h>

#include "../platform/linux/cpu_topology.h"
#include "test_framework.h"

NXTEST_GROUP(cpu_topology)

namespace {

namespace fs = std::filesystem;
using nxrt::linux_compat::CpuCore;
using nxrt::linux_compat::parse_cpu_list;
using nxrt::linux_compat::read_cpu_cores;

// A folder with the files the kernel would show, removed at the end.
struct Machine {
    fs::path root = fs::temp_directory_path() / ("nxrt-topology-" + std::to_string(::getpid()));
    Machine() { fs::remove_all(root); fs::create_directories(root); }
    ~Machine() { std::error_code e; fs::remove_all(root, e); }
    void put(const std::string& file, const std::string& text) const {
        const fs::path p = root / file;
        fs::create_directories(p.parent_path());
        std::ofstream(p) << text << "\n";
    }
    void cpu(int n, const std::string& siblings, long max_khz = 0, const char* name = "core_cpus_list") const {
        const std::string d = "system/cpu/cpu" + std::to_string(n) + "/";
        put(d + "topology/" + name, siblings);
        if (max_khz) put(d + "cpufreq/cpuinfo_max_freq", std::to_string(max_khz));
    }
    std::vector<CpuCore> read(uint64_t allowed) const { return read_cpu_cores(allowed, root.string(), (root / "cpuinfo").string()); }
};

std::string pair_list(int a, int b) { return std::to_string(a) + "," + std::to_string(b); }

}  // namespace

NXTEST(lists_of_processors) {
    CHECK_EQ(parse_cpu_list("0"), 1ull);
    CHECK_EQ(parse_cpu_list("0,6"), 0x41ull);
    CHECK_EQ(parse_cpu_list("0-3,8,10-11\n"), 0xD0Full);
    CHECK_EQ(parse_cpu_list("63-70"), 1ull << 63);
    CHECK_EQ(parse_cpu_list("64,128"), 0ull);
    for (const char* bad : {"", "\n", "a", "0-", "0,", "0;1", "-1"}) CHECK_EQ(parse_cpu_list(bad), 0ull);
}

// A Xeon E5 v2 numbers the second hardware threads 6 to 11.
NXTEST(six_cores_twelve_threads) {
    Machine m;
    for (int i = 0; i < 12; ++i) m.cpu(i, pair_list(i % 6, i % 6 + 6), i == 4 ? 3800000 : 3600000);
    const auto c = m.read(0xFFF);
    REQUIRE(c.size() == 6);
    for (int i = 0; i < 6; ++i) {
        CHECK_EQ(c[i].mask, 0x41ull << i);
        CHECK_EQ(c[i].eff, 0);                 // a little more turbo on one core is no other kind of core
    }
}

// Neighbours share a core, under the file's older name.
NXTEST(eight_cores_sixteen_threads) {
    Machine m;
    for (int i = 0; i < 16; ++i) m.cpu(i, pair_list(i & ~1, i | 1), 0, "thread_siblings_list");
    const auto c = m.read(0xFFFF);
    REQUIRE(c.size() == 8);
    for (int i = 0; i < 8; ++i) CHECK_EQ(c[i].mask, 3ull << (2 * i));
}

// Six fast cores with two threads, eight slow ones with one (a Core i5-13600K), known by the kernel's two devices or by the clock alone.
NXTEST(fast_and_slow_cores) {
    for (const bool devices : {true, false}) {
        Machine m;
        for (int i = 0; i < 12; ++i) m.cpu(i, pair_list(i & ~1, i | 1), 5100000);
        for (int i = 12; i < 20; ++i) m.cpu(i, std::to_string(i), 3900000);
        if (devices) {
            m.put("cpu_core/cpus", "0-11");
            m.put("cpu_atom/cpus", "12-19");
        }
        const auto c = m.read(0xFFFFF);
        REQUIRE(c.size() == 14);
        for (size_t i = 0; i < c.size(); ++i) CHECK_EQ(c[i].eff, i < 6 ? 1 : 0);
        for (const CpuCore& k : m.read(0xFFF)) CHECK_EQ(k.eff, 0);     // held to the fast ones: one kind
    }
}

// A kernel that gives each core its own highest clock: AMD's preferred cores lie within 15 %.
NXTEST(preferred_cores_are_one_kind) {
    Machine m;
    const long khz[8] = {4310000, 4440000, 4570000, 5100000, 4840000, 5100000, 4700000, 4970000};
    for (int i = 0; i < 16; ++i) m.cpu(i, pair_list(i % 8, i % 8 + 8), khz[i % 8]);
    for (const CpuCore& c : m.read(0xFFFF)) CHECK_EQ(c.eff, 0);
}

NXTEST(affinity_with_gaps) {
    Machine m;
    for (int i = 0; i < 16; ++i) m.cpu(i, pair_list(i % 8, i % 8 + 8));
    const auto c = m.read(0x0D0A);             // 1, 3, 8, 10, 11: only 3 and 11 share a core here
    REQUIRE(c.size() == 4);
    CHECK_EQ(c[0].mask, 0x0002ull);
    CHECK_EQ(c[1].mask, 0x0808ull);
    CHECK_EQ(c[2].mask, 0x0100ull);
    CHECK_EQ(c[3].mask, 0x0400ull);
}

// 64 cores with 128 threads: the second threads have numbers the Win32 layer does not know.
NXTEST(more_than_64_processors) {
    Machine m;
    for (int i = 0; i < 64; ++i) m.cpu(i, pair_list(i, i + 64));
    const auto c = m.read(~0ull);
    REQUIRE(c.size() == 64);
    for (int i = 0; i < 64; ++i) CHECK_EQ(c[i].mask, 1ull << i);
}

NXTEST(without_sys) {
    Machine m;
    auto c = m.read(0xF0);                     // nothing to read: a core for each processor, by its number
    REQUIRE(c.size() == 4);
    for (int i = 0; i < 4; ++i) CHECK_EQ(c[i].mask, 0x10ull << i);
    std::string info;
    for (int i = 0; i < 8; ++i)
        info += "processor\t: " + std::to_string(i) + "\nphysical id\t: 0\nsiblings\t: 8\ncore id\t\t: " + std::to_string(i / 2) + "\ncpu cores\t: 4\n\n";
    m.put("cpuinfo", info);
    c = m.read(0xFF);                          // four cores with eight threads, from /proc/cpuinfo
    REQUIRE(c.size() == 4);
    for (int i = 0; i < 4; ++i) CHECK_EQ(c[i].mask, 3ull << (2 * i));
}
#endif
