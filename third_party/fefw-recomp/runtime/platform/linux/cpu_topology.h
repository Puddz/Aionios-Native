// SPDX-License-Identifier: GPL-3.0-or-later
// The physical cores of the machine for the Win32 layer's GetLogicalProcessorInformationEx: which hardware threads share a core, and
// which cores are of a slower kind. Read from /sys/devices/system/cpu, else /proc/cpuinfo; with neither, every processor counts as a
// core of its own. Only processors 0..63 (processor group 0), and only those in `allowed`, under their real numbers.
// The two paths are arguments so that the tests can use made-up machines.
#pragma once

#include <bit>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace nxrt::linux_compat {

struct CpuCore {
    uint64_t mask = 0;      // its hardware threads
    int eff = 0;            // Windows' EfficiencyClass: 0 the slowest kind, higher is faster; the same for all on an ordinary CPU
};

// "0-5,12,14-15" (the kernel's list format) as a mask of processors 0..63; higher numbers are left out. 0: empty or not such a list.
inline uint64_t parse_cpu_list(const std::string& s) {
    uint64_t mask = 0;
    const char* p = s.c_str();
    for (;;) {
        if (*p < '0' || *p > '9') return 0;
        char* end = nullptr;
        const unsigned long a = std::strtoul(p, &end, 10);
        unsigned long b = a;
        p = end;
        if (*p == '-') {
            if (p[1] < '0' || p[1] > '9') return 0;
            b = std::strtoul(p + 1, &end, 10);
            p = end;
        }
        for (unsigned long c = a; c <= b && c < 64; ++c) mask |= 1ull << c;
        if (*p == ',') { ++p; continue; }
        return *p == '\0' || *p == '\n' ? mask : 0;
    }
}

// The first line of a file, without its end; empty when it cannot be read.
inline std::string first_line(const std::string& path) {
    std::string out;
    if (FILE* f = std::fopen(path.c_str(), "r")) {
        char buf[4096];
        if (std::fgets(buf, sizeof buf, f)) out = buf;
        std::fclose(f);
    }
    while (!out.empty() && (out.back() == '\n' || out.back() == ' ')) out.pop_back();
    return out;
}

// /proc/cpuinfo: processors with the same "physical id" and "core id" share a core.
inline std::map<int, uint64_t> siblings_from_cpuinfo(const std::string& path) {
    std::map<std::pair<long, long>, uint64_t> cores;
    std::map<int, std::pair<long, long>> of;
    FILE* f = std::fopen(path.c_str(), "r");
    if (!f) return {};
    char buf[4096];
    int cpu = -1;
    long pkg = 0;
    while (std::fgets(buf, sizeof buf, f)) {
        const std::string line = buf;
        const size_t colon = line.find(':');
        if (colon == std::string::npos) continue;
        const long v = std::strtol(line.c_str() + colon + 1, nullptr, 10);
        if (line.rfind("processor", 0) == 0) cpu = static_cast<int>(v), pkg = 0;
        else if (line.rfind("physical id", 0) == 0) pkg = v;
        else if (line.rfind("core id", 0) == 0 && cpu >= 0 && cpu < 64) {
            of[cpu] = {pkg, v};
            cores[{pkg, v}] |= 1ull << cpu;
        }
    }
    std::fclose(f);
    std::map<int, uint64_t> out;
    for (const auto& [c, id] : of) out[c] = cores[id];
    return out;
}

inline std::vector<CpuCore> read_cpu_cores(uint64_t allowed, const std::string& sys = "/sys/devices", const std::string& cpuinfo = "/proc/cpuinfo") {
    std::vector<CpuCore> cores;
    std::map<int, uint64_t> info;
    bool info_read = false;
    for (uint64_t left = allowed; left;) {
        const int cpu = std::countr_zero(left);
        const uint64_t bit = 1ull << cpu;
        const std::string topo = sys + "/system/cpu/cpu" + std::to_string(cpu) + "/topology/";
        uint64_t sib = parse_cpu_list(first_line(topo + "core_cpus_list"));
        if (!(sib & bit)) sib = parse_cpu_list(first_line(topo + "thread_siblings_list"));   // its name before Linux 5.x
        if (!(sib & bit)) {
            if (!info_read) info = siblings_from_cpuinfo(cpuinfo), info_read = true;
            const auto it = info.find(cpu);
            sib = it != info.end() ? it->second : bit;
        }
        sib &= left;             // never a processor twice, whatever the files say
        cores.push_back({sib, 0});
        left &= ~sib;
    }
    // The kinds. Intel's hybrid CPUs have a device for each kind. Elsewhere (AMD's compact cores, older kernels) the cores' highest clock or
    // the kernel's capacity value tells them apart: cores of one kind differ by up to 15 % (preferred cores, a die with more cache), the
    // slower kind is under 80 % of the faster one.
    const uint64_t slow = parse_cpu_list(first_line(sys + "/cpu_atom/cpus")) | parse_cpu_list(first_line(sys + "/cpu_lowpower/cpus"));
    const uint64_t fast = parse_cpu_list(first_line(sys + "/cpu_core/cpus"));
    if (fast && slow) {
        for (CpuCore& c : cores) c.eff = c.mask & fast ? 1 : 0;
    } else {
        for (const char* file : {"/cpu_capacity", "/cpufreq/cpuinfo_max_freq"}) {
            std::vector<long> v;
            long best = 0;
            for (const CpuCore& c : cores) {
                v.push_back(std::strtol(first_line(sys + "/system/cpu/cpu" + std::to_string(std::countr_zero(c.mask)) + file).c_str(), nullptr, 10));
                if (v.back() <= 0) { best = 0; break; }      // all or none
                best = v.back() > best ? v.back() : best;
            }
            bool two_kinds = false;
            for (const long x : v) two_kinds |= best && x * 5 < best * 4;
            if (!two_kinds) continue;
            for (size_t i = 0; i < cores.size(); ++i) cores[i].eff = v[i] * 5 < best * 4 ? 0 : 1;
            break;
        }
    }
    bool any_slow = false, any_fast = false;                 // one kind left inside `allowed`: no kinds
    for (const CpuCore& c : cores) (c.eff ? any_fast : any_slow) = true;
    if (!any_slow || !any_fast)
        for (CpuCore& c : cores) c.eff = 0;
    return cores;
}

}  // namespace nxrt::linux_compat
