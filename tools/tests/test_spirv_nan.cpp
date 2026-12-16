// SPDX-License-Identifier: GPL-3.0-or-later
// clang++ -std=c++17 tools/tests/test_spirv_nan.cpp -o test_spirv_nan
// Optional arguments: original.spv rewritten.spv (use spirv-val on the output).
#include "../../third_party/fefw-recomp/runtime/src/gfx/nvn/nvn_spirv_nan.h"
#include <cassert>
#include <fstream>

int main(int argc, char** argv) {
    using nxrt::nvn::fix_nan_minmax;
    using Words = std::vector<uint32_t>;
    Words module{0x07230203, 0x10000, 0, 100, 0, (6u << 16) | 11, 42, 0, 0, 0, 0};
    std::memcpy(&module[7], "GLSL.std.450", 13);
    for (uint32_t set : {41, 42}) {
        for (uint32_t op : {37, 38, 40, 43, 79, 80, 81}) {
            Words w = module;
            w.insert(w.end(), {(7u << 16) | 12, 1, 2, set, op, 3, 4});
            if (op == 43 || op == 81) { w[11] += 1u << 16; w.push_back(5); }
            Words expected = w;
            if (set == 42) expected[15] = op == 37 ? 79 : op == 40 ? 80 : op == 43 ? 81 : op;
            fix_nan_minmax(w);
            assert(w == expected);
            fix_nan_minmax(w);
            assert(w == expected);
        }
    }
    for (uint32_t n : {0, 5, 200}) {
        Words w = module;
        w.insert(w.end(), {(n << 16) | 12, 1, 2, 42, 37});
        const Words original = w;
        fix_nan_minmax(w);
        assert(w == original);
    }
    if (argc == 1) return 0;
    if (argc != 3) return 1;
    std::ifstream in(argv[1], std::ios::binary | std::ios::ate);
    if (!in || in.tellg() < 20 || in.tellg() % 4) return 2;
    Words w(static_cast<size_t>(in.tellg()) / 4);
    if (!in.seekg(0).read(reinterpret_cast<char*>(w.data()), w.size() * 4)) return 3;
    fix_nan_minmax(w);
    std::ofstream out(argv[2], std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(w.data()), w.size() * 4);
    out.close();
    return out ? 0 : 4;
}
