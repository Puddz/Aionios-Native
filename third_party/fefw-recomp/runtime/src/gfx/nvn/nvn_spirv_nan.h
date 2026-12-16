// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
#include <cstring>
#include <vector>

namespace nxrt::nvn {
// Adapted from oakosb/xc3-ns2-recomp cfecfd3. Apply at module load so
// newly translated shaders and old loose/packed entries behave identically.
// The guest's FMNMX selects the numeric operand when the other is NaN.
// Saturation also needs NClamp so a NaN maps to the lower bound.
inline void fix_nan_minmax(std::vector<uint32_t>& words) {
    if (words.size() < 5 || words[0] != 0x07230203u) return;
    constexpr char glsl[] = "GLSL.std.450";
    uint32_t set = 0;
    for (size_t i = 5; i < words.size();) {
        const uint32_t n = words[i] >> 16;
        const uint32_t op = words[i] & 0xffffu;
        if (!n || n > words.size() - i) return;
        if (op == 11 && n >= 2 + (sizeof(glsl) + 3) / 4 &&
            std::memcmp(&words[i + 2], glsl, sizeof(glsl)) == 0) {
            set = words[i + 1];  // OpExtInstImport
        } else if (op == 12 && n >= 7 && set && words[i + 3] == set) {
            auto& inst = words[i + 4];  // OpExtInst, GLSL.std.450 only
            if (inst == 37) inst = 79;                  // FMin -> NMin
            else if (inst == 40) inst = 80;             // FMax -> NMax
            else if (inst == 43 && n >= 8) inst = 81;   // FClamp -> NClamp
        }
        i += n;
    }
}
}  // namespace nxrt::nvn
