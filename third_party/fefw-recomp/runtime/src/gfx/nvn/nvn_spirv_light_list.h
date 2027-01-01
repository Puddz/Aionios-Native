// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
#include <map>
#include <set>
#include <vector>

namespace nxrt::nvn {
// [nvn] light_list_pass: a light shader of Xenoblade Chronicles 3 that reads the light list instead of the mask beside it.
// The game enters its lights one after the other into a list (two words a pixel: four light numbers, four bytes that are 0xff where a number is
// set) and into a mask (one word a pixel, a bit for each light number & 31), both as colour targets with a logical OR. Each light's shader reads the mask
// at one pixel, leaves when its own bit is set or four lights are in, and takes the next free place. The replay rebuilds the mask from
// the list after every light (earlyz_mask_rebuild), so what the shader reads there always follows from the list. The same can be worked out in
// the shader from the list at the same pixel, and no rebuild is needed between two lights:
//   mask = OR over the four places of (flag != 0) ? 1 << (number & 31) : 0
// Only for a fragment shader with exactly one image read of that form (2D, no format, floats, first component only), two bit counts and no image
// write. The image keeps its binding; the replay binds the list there. True if the words were changed.
inline bool light_mask_from_list(std::vector<uint32_t>& words) {
    enum : uint32_t { OpEntryPointOp = 15, OpTypeBoolOp = 20, OpTypeIntOp = 21, OpTypeFloatOp = 22, OpTypeVectorOp = 23, OpTypeImageOp = 25, OpConstantOp = 43,
                      OpFunctionOp = 54, OpImageTexelPointerOp = 60, OpLoadOp = 61, OpCompositeConstructOp = 80, OpCompositeExtractOp = 81, OpImageReadOp = 98,
                      OpImageWriteOp = 99, OpBitcastOp = 124, OpSelectOp = 169, OpINotEqualOp = 171, OpShiftRightLogicalOp = 194, OpShiftLeftLogicalOp = 196,
                      OpBitwiseOrOp = 197, OpBitwiseAndOp = 199, OpBitCountOp = 205, ModelFragment = 4 };
    const std::vector<uint32_t>& in = words;
    if (in.size() < 5 || in[0] != 0x07230203u) return false;
    bool fragment = false;
    int counts = 0;
    uint32_t boolean = 0, u32 = 0, f32 = 0;
    size_t code = 0, read = 0;                              // code: the first function; read: the image read
    std::map<uint32_t, uint32_t> four;                      // vectors of four, by what they hold
    std::set<uint32_t> plain_images;                        // image types of the expected form
    std::map<uint32_t, uint32_t> loaded;                    // what an OpLoad gave: id -> type
    for (size_t i = 5; i < in.size();) {
        const uint32_t len = in[i] >> 16, op = in[i] & 0xffffu;
        if (!len || len > in.size() - i) return false;
        const uint32_t* w = &in[i];
        switch (op) {
        case OpEntryPointOp: if (len >= 3) fragment = w[1] == ModelFragment; break;
        case OpTypeBoolOp: boolean = w[1]; break;
        case OpTypeIntOp: if (len == 4 && w[2] == 32 && !w[3]) u32 = w[1]; break;
        case OpTypeFloatOp: if (len == 3 && w[2] == 32) f32 = w[1]; break;
        case OpTypeVectorOp: if (len == 4 && w[3] == 4) four[w[2]] = w[1]; break;
        // sampled type, 2D, no depth, no array, one sample, a storage image, format unknown
        case OpTypeImageOp: if (len >= 9 && w[2] == f32 && w[3] == 1 && !w[4] && !w[5] && !w[6] && w[7] == 2 && !w[8]) plain_images.insert(w[1]); break;
        case OpFunctionOp: if (!code) code = i; break;
        case OpLoadOp: if (len >= 4) loaded[w[2]] = w[1]; break;
        case OpBitCountOp: ++counts; break;
        case OpImageTexelPointerOp: case OpImageWriteOp: return false;
        case OpImageReadOp: if (read || len < 5) return false; read = i; break;
        default: break;
        }
        i += len;
    }
    if (!fragment || counts < 2 || !read || !code || !u32 || !f32 || !four.count(f32)) return false;
    const uint32_t vec4 = four[f32], result = in[read + 2];
    if (in[read + 1] != vec4 || !loaded.count(in[read + 3]) || !plain_images.count(loaded[in[read + 3]])) return false;
    for (size_t i = code; i < in.size(); i += in[i] >> 16) {   // only the first component may be looked at
        const uint32_t len = in[i] >> 16, op = in[i] & 0xffffu;
        if (i == read) continue;
        for (uint32_t k = 1; k < len; ++k) {
            if (in[i + k] != result) continue;
            if (op == OpCompositeExtractOp && len == 5 && k == 3 && in[i + 4] == 0) continue;
            if (op == OpCompositeExtractOp && k > 3) continue;  // an index that happens to be the same number
            return false;
        }
    }

    uint32_t bound = in[3];
    std::vector<uint32_t> out;
    out.reserve(in.size() + 180);
    out.insert(out.end(), in.begin(), in.begin() + static_cast<std::ptrdiff_t>(code));
    if (!boolean) {
        boolean = bound++;
        out.insert(out.end(), {(2u << 16) | OpTypeBoolOp, boolean});
    }
    const auto constant = [&](uint32_t v) {
        const uint32_t id = bound++;
        out.insert(out.end(), {(4u << 16) | OpConstantOp, u32, id, v});
        return id;
    };
    const uint32_t zero = constant(0), one = constant(1), low5 = constant(31), low8 = constant(255), shift[4] = {0, constant(8), constant(16), constant(24)};
    out.insert(out.end(), in.begin() + static_cast<std::ptrdiff_t>(code), in.begin() + static_cast<std::ptrdiff_t>(read));
    const auto two = [&](uint32_t op, uint32_t type, uint32_t a, uint32_t b) {
        const uint32_t id = bound++;
        out.insert(out.end(), {(5u << 16) | op, type, id, a, b});
        return id;
    };
    const auto one_of = [&](uint32_t op, uint32_t type, uint32_t a) {
        const uint32_t id = bound++;
        out.insert(out.end(), {(4u << 16) | op, type, id, a});
        return id;
    };
    const uint32_t len = in[read] >> 16, texel = bound++;
    out.insert(out.end(), in.begin() + static_cast<std::ptrdiff_t>(read), in.begin() + static_cast<std::ptrdiff_t>(read + len));
    out[out.size() - len + 2] = texel;
    const uint32_t numbers = one_of(OpBitcastOp, u32, two(OpCompositeExtractOp, f32, texel, 0));
    const uint32_t flags = one_of(OpBitcastOp, u32, two(OpCompositeExtractOp, f32, texel, 1));
    uint32_t mask = 0;
    for (int k = 0; k < 4; ++k) {
        const uint32_t number = k ? two(OpShiftRightLogicalOp, u32, numbers, shift[k]) : numbers;
        const uint32_t flag = k ? two(OpShiftRightLogicalOp, u32, flags, shift[k]) : flags;
        const uint32_t bit = two(OpShiftLeftLogicalOp, u32, one, two(OpBitwiseAndOp, u32, number, low5));
        const uint32_t set = two(OpINotEqualOp, boolean, two(OpBitwiseAndOp, u32, flag, low8), zero);
        const uint32_t part = bound++;
        out.insert(out.end(), {(6u << 16) | OpSelectOp, u32, part, set, bit, zero});
        mask = k ? two(OpBitwiseOrOp, u32, mask, part) : part;
    }
    const uint32_t value = one_of(OpBitcastOp, f32, mask);
    out.insert(out.end(), {(7u << 16) | OpCompositeConstructOp, vec4, result, value, value, value, value});
    out.insert(out.end(), in.begin() + static_cast<std::ptrdiff_t>(read + len), in.end());
    out[3] = bound;
    words = std::move(out);
    return true;
}
}  // namespace nxrt::nvn
