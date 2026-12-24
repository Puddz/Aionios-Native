// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
#include <cstring>
#include <map>
#include <vector>

namespace nxrt::nvn {
// [nvn] blur_history: the first pass of Xenoblade Chronicles 3's depth of field makes the half-size picture that is then blurred. For every
// pixel it takes the darkest of four points of the scene, which the game shifts by a part of a pixel each frame, and mixes the result with
// the previous frame's:
//     weight of the new frame = 1 / (difference * 20 + 1)
// so only a large difference is held back. On rock in shade the four points find a dark crack in one frame and miss it in the next: a step
// too small for that formula and, spread by the blur, a spot that flickers. With `frames` in place of the 1 the new frame never weighs more
// than 1 / frames. The rest of the shader stays: it holds the old picture within the range of the pixels around, and drops it where the
// view has moved off the screen, another depth has come up, or the scene was cut.
// Only a fragment shader with exactly that division is changed (2 of 28,785). True if the words were changed.
inline bool blur_history(std::vector<uint32_t>& words, float frames) {
    enum : uint32_t { OpExtInstImportOp = 11, OpExtInstOp = 12, OpEntryPointOp = 15, OpTypeFloatOp = 22, OpConstantOp = 43, OpFunctionOp = 54,
                      OpFDivOp = 136, ModelFragment = 4, GlslFAbs = 4, GlslFma = 50, kOne = 0x3f800000u, kTwenty = 0x41a00000u };
    const std::vector<uint32_t>& in = words;
    if (in.size() < 5 || in[0] != 0x07230203u) return false;
    bool fragment = false;
    uint32_t f32 = 0, glsl = 0;
    size_t first_function_at = 0, hit = 0, divisions = 0;
    std::map<uint32_t, uint32_t> value;         // float constants
    std::map<uint32_t, size_t> sums;            // |x| * 20 + 1, by result
    std::map<uint32_t, bool> absolute;
    auto is = [&](uint32_t id, uint32_t v) { const auto c = value.find(id); return c != value.end() && c->second == v; };
    for (size_t i = 5; i < in.size();) {
        const uint32_t len = in[i] >> 16, op = in[i] & 0xffffu;
        if (!len || len > in.size() - i) return false;
        const uint32_t* w = &in[i];
        if (op == OpEntryPointOp && len >= 3) fragment = w[1] == ModelFragment;
        else if (op == OpExtInstImportOp && len >= 6 && std::memcmp(w + 2, "GLSL.std.450", 13) == 0) glsl = w[1];
        else if (op == OpTypeFloatOp && len >= 3 && w[2] == 32) f32 = w[1];
        else if (op == OpConstantOp && len == 4 && f32 && w[1] == f32) value[w[2]] = w[3];
        else if (op == OpFunctionOp && !first_function_at) first_function_at = i;
        else if (op == OpExtInstOp && len == 6 && w[3] == glsl && w[4] == GlslFAbs) absolute[w[2]] = true;
        else if (op == OpExtInstOp && len == 8 && w[3] == glsl && w[4] == GlslFma && absolute.count(w[5]) && is(w[6], kTwenty) && is(w[7], kOne)) sums[w[2]] = i;
        else if (op == OpFDivOp && len == 5 && is(w[3], kOne) && sums.count(w[4])) { hit = sums[w[4]]; ++divisions; }
        i += len;
    }
    if (!fragment || divisions != 1 || !first_function_at) return false;
    const uint32_t id = in[3];
    uint32_t bits;
    std::memcpy(&bits, &frames, sizeof bits);
    words[hit + 7] = id;
    words[3] = id + 1;
    words.insert(words.begin() + static_cast<std::ptrdiff_t>(first_function_at), {(4u << 16) | OpConstantOp, f32, id, bits});
    return true;
}
}  // namespace nxrt::nvn
