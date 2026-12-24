// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
#include <cstring>
#include <map>
#include <vector>

namespace nxrt::nvn {
// [nvn] focus_margin: in shots with autofocus Xenoblade Chronicles 3 measures how far the nearest thing at the focus points is, and a pass that
// draws one pixel turns that into where the sharp range starts and ends:
//     focus = -(distance / c[0].x + c[0].y)      c[0].x and .y: the projection's third column, about -1 and -2 * near plane
// so everything up to two near planes behind the measured point counts as in focus and all in front of `focus` is blurred by how far it is.
// With the game's near plane of 10 cm that is 20 cm. [xc3] zoom_near_plane moves the near plane of a zoomed camera out for the depth buffer's
// sake (39 cm at 16 degrees), and the focus went with it: up to 78 cm behind the face it was measured on, which came out blurred (GitHub
// issue #32). Here c[0].y never goes past -`metres`.
// Only a fragment shader with exactly that sum is changed (1 of 28,785). True if the words were changed.
inline bool focus_margin(std::vector<uint32_t>& words, float metres) {
    enum : uint32_t { OpExtInstImportOp = 11, OpExtInstOp = 12, OpEntryPointOp = 15, OpTypeIntOp = 21, OpTypeFloatOp = 22, OpConstantOp = 43,
                      OpFunctionOp = 54, OpLoadOp = 61, OpAccessChainOp = 65, OpFNegateOp = 127, OpFDivOp = 136, ModelFragment = 4, GlslFMax = 40,
                      GlslFma = 50, kOne = 0x3f800000u, kFarthest = 0x47c35000u };   // 100000.0
    const std::vector<uint32_t>& in = words;
    if (in.size() < 5 || in[0] != 0x07230203u) return false;
    bool fragment = false, farthest = false;
    uint32_t f32 = 0, glsl = 0;
    size_t first_function_at = 0, hit = 0, hits = 0;
    struct Row { uint32_t block, part; };         // c[0].part of a uniform block
    std::map<uint32_t, uint32_t> value;           // constants
    std::map<uint32_t, Row> chain, loaded;
    std::map<uint32_t, uint32_t> inverse;         // 1 / c[0].x -> the block
    std::map<uint32_t, size_t> sums;
    auto is = [&](uint32_t id, uint32_t v) { const auto c = value.find(id); return c != value.end() && c->second == v; };
    for (size_t i = 5; i < in.size();) {
        const uint32_t len = in[i] >> 16, op = in[i] & 0xffffu;
        if (!len || len > in.size() - i) return false;
        const uint32_t* w = &in[i];
        if (op == OpEntryPointOp && len >= 3) fragment = w[1] == ModelFragment;
        else if (op == OpExtInstImportOp && len >= 6 && std::memcmp(w + 2, "GLSL.std.450", 13) == 0) glsl = w[1];
        else if (op == OpTypeFloatOp && len >= 3 && w[2] == 32) f32 = w[1];
        else if (op == OpConstantOp && len == 4) {
            value[w[2]] = w[3];
            farthest |= f32 && w[1] == f32 && w[3] == kFarthest;
        } else if (op == OpFunctionOp && !first_function_at) first_function_at = i;
        else if (op == OpAccessChainOp && len == 7 && is(w[4], 0) && is(w[5], 0) && value.count(w[6])) chain[w[2]] = {w[3], value[w[6]]};
        else if (op == OpLoadOp && len >= 4 && w[1] == f32 && chain.count(w[3])) loaded[w[2]] = chain[w[3]];
        else if (op == OpFDivOp && len == 5 && is(w[3], kOne) && loaded.count(w[4]) && loaded[w[4]].part == 0) inverse[w[2]] = loaded[w[4]].block;
        else if (op == OpExtInstOp && len == 8 && w[3] == glsl && w[4] == GlslFma && inverse.count(w[6]) && loaded.count(w[7]) &&
                 loaded[w[7]].part == 1 && loaded[w[7]].block == inverse[w[6]]) sums[w[2]] = i;
        else if (op == OpFNegateOp && len == 4 && sums.count(w[3])) { hit = sums[w[3]]; ++hits; }
        i += len;
    }
    if (!fragment || !farthest || hits != 1 || !first_function_at || hit < first_function_at) return false;
    const uint32_t limit = in[3], held = limit + 1, row = in[hit + 7];
    const float most = -metres;
    uint32_t bits;
    std::memcpy(&bits, &most, sizeof bits);
    words[hit + 7] = held;
    words[3] = held + 1;
    words.insert(words.begin() + static_cast<std::ptrdiff_t>(hit), {(7u << 16) | OpExtInstOp, f32, held, glsl, GlslFMax, row, limit});
    words.insert(words.begin() + static_cast<std::ptrdiff_t>(first_function_at), {(4u << 16) | OpConstantOp, f32, limit, bits});
    return true;
}
}  // namespace nxrt::nvn
