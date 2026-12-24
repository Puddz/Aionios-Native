// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
#include <cstring>
#include <map>
#include <set>
#include <vector>

namespace nxrt::nvn {
// [nvn] smooth_menu_blur: behind some screens (Heroes' Vault: "Choose an upgrade", the results) Xenoblade Chronicles 3 shows a blurred copy
// of the picture. Its first pass shrinks the 3840 x 2160 picture to 256 x 256 and blurs it sideways at once, but its five points are laid
// out for the large picture: they span 7 of the 15 pixels that one pixel of the small one stands for. The rest is never looked at, so thin
// bright things land in one column and miss the next, and the later passes let that through: fine stripes, up and down as well.
// Here each of the five points becomes the mean of 4 x 4, at -3/4, -1/4, 1/4 and 3/4 of a small pixel. That cancels exactly what changes from
// one small pixel to the next; the blur itself is several pixels wide and looks the same.
// Only a fragment shader that samples five times and reads the rows 3 to 8 of c3 (the size, the five points) and no others is changed (1 of
// 28,869). True if the words were changed.
inline bool smooth_menu_blur(std::vector<uint32_t>& words) {
    enum : uint32_t {
        OpExtInstImportOp = 11, OpExtInstOp = 12, OpEntryPointOp = 15, OpTypeIntOp = 21, OpTypeFloatOp = 22, OpConstantOp = 43,
        OpConstantCompositeOp = 44, OpFunctionOp = 54, OpLoadOp = 61, OpAccessChainOp = 65, OpDecorateOp = 71,
        OpCompositeConstructOp = 80, OpImageSampleOp = 87, OpFAddOp = 129, OpFMulOp = 133, OpVectorTimesScalarOp = 142, OpFwidthOp = 209, OpLabelOp = 248,
        ModelFragment = 4, DecorationBinding = 33, DecorationDescriptorSet = 34, GlslNClamp = 81, kCommonBinding = 22, kSizeRow = 3,
        kRows = 0x1f8,   // 3 to 8
    };
    const std::vector<uint32_t>& in = words;
    if (in.size() < 5 || in[0] != 0x07230203u) return false;
    bool fragment = false;
    uint32_t f32 = 0, glsl = 0, labels = 0, rows = 0, size_x = 0, size_y = 0;
    size_t first_function_at = 0;
    std::map<uint32_t, uint32_t> set_of, binding_of, int_const, pair_type;   // pair_type: CompositeConstruct of two, its type
    std::set<uint32_t> int_ty;
    std::map<uint32_t, uint32_t> element;                                     // access chain into c3: row * 4 + component
    std::vector<size_t> samples;
    for (size_t i = 5; i < in.size();) {
        const uint32_t len = in[i] >> 16, op = in[i] & 0xffffu;
        if (!len || len > in.size() - i) return false;
        const uint32_t* w = &in[i];
        if (op == OpEntryPointOp && len >= 3) fragment = w[1] == ModelFragment;
        else if (op == OpExtInstImportOp && len >= 6 && std::memcmp(w + 2, "GLSL.std.450", 13) == 0) glsl = w[1];
        else if (op == OpDecorateOp && len >= 4) {
            if (w[2] == DecorationDescriptorSet) set_of[w[1]] = w[3];
            else if (w[2] == DecorationBinding) binding_of[w[1]] = w[3];
        } else if (op == OpTypeIntOp && len >= 4 && w[2] == 32) int_ty.insert(w[1]);
        else if (op == OpTypeFloatOp && len >= 3 && w[2] == 32) f32 = w[1];
        else if (op == OpConstantOp && len == 4 && int_ty.count(w[1])) int_const[w[2]] = w[3];
        else if (op == OpFunctionOp && !first_function_at) first_function_at = i;
        else if (op == OpLabelOp) ++labels;
        else if (op == OpAccessChainOp && len == 7) {
            const auto s = set_of.find(w[3]), b = binding_of.find(w[3]);
            if (s == set_of.end() || b == binding_of.end() || s->second != 0 || b->second != kCommonBinding) { i += len; continue; }
            const auto row = int_const.find(w[5]), comp = int_const.find(w[6]);
            if (row == int_const.end() || comp == int_const.end() || row->second > 31 || comp->second > 3) return false;   // indexed
            rows |= 1u << row->second;
            element[w[2]] = row->second * 4 + comp->second;
        } else if (op == OpLoadOp && len >= 4 && samples.empty()) {           // read before the first sample, so it may be used at every one
            const auto e = element.find(w[3]);
            if (e != element.end() && e->second == kSizeRow * 4) size_x = w[2];
            if (e != element.end() && e->second == kSizeRow * 4 + 1) size_y = w[2];
        } else if (op == OpCompositeConstructOp && len == 5) pair_type[w[2]] = w[1];
        else if (op == OpImageSampleOp) {
            if (len != 5 && !(len == 6 && w[5] == 0)) return false;           // no offset, bias or the like
            if (!pair_type.count(w[4])) return false;
            samples.push_back(i);
        }
        i += len;
    }
    if (!fragment || !f32 || !glsl || labels != 1 || rows != kRows || samples.size() != 5 || !size_x || !size_y) return false;

    uint32_t bound = in[3];
    const uint32_t vec2 = pair_type[in[samples[0] + 4]], vec4 = in[samples[0] + 1];
    std::vector<uint32_t> out;
    out.reserve(in.size() + 1600);
    uint32_t at[4], place[16], zero = 0, zero2 = 0, sixteenth = 0, step = 0, size = 0;
    auto scalar = [&](float v) {
        uint32_t bits;
        std::memcpy(&bits, &v, sizeof bits);
        const uint32_t id = bound++;
        out.insert(out.end(), {(4u << 16) | OpConstantOp, f32, id, bits});
        return id;
    };
    out.insert(out.end(), in.begin(), in.begin() + 5);
    size_t next = 0;
    for (size_t i = 5; i < in.size();) {
        const uint32_t len = in[i] >> 16;
        const uint32_t* w = &in[i];
        if (i == first_function_at) {
            for (int k = 0; k < 4; ++k) at[k] = scalar(-0.75f + 0.5f * float(k));
            zero = scalar(0.0f);
            sixteenth = scalar(1.0f / 16.0f);
            for (int k = 0; k < 16; ++k) out.insert(out.end(), {(5u << 16) | OpConstantCompositeOp, vec2, place[k] = bound++, at[k % 4], at[k / 4]});
            out.insert(out.end(), {(5u << 16) | OpConstantCompositeOp, vec2, zero2 = bound++, zero, zero});
        }
        if (next < samples.size() && i == samples[next]) {
            if (!next) {   // the size of a small pixel in the large picture, and the part of it that holds the picture
                out.insert(out.end(), {(4u << 16) | OpFwidthOp, vec2, step = bound++, w[4]});
                out.insert(out.end(), {(5u << 16) | OpCompositeConstructOp, vec2, size = bound++, size_x, size_y});
            }
            uint32_t sum = 0;
            for (const uint32_t p : place) {
                const uint32_t away = bound++, there = bound++, inside = bound++, texel = bound++;
                out.insert(out.end(), {(5u << 16) | OpFMulOp, vec2, away, step, p});
                out.insert(out.end(), {(5u << 16) | OpFAddOp, vec2, there, w[4], away});
                out.insert(out.end(), {(8u << 16) | OpExtInstOp, vec2, inside, glsl, GlslNClamp, there, zero2, size});
                out.insert(out.end(), {(5u << 16) | OpImageSampleOp, vec4, texel, w[3], inside});
                if (sum) out.insert(out.end(), {(5u << 16) | OpFAddOp, vec4, bound, sum, texel});
                sum = sum ? bound++ : texel;
            }
            out.insert(out.end(), {(5u << 16) | OpVectorTimesScalarOp, vec4, w[2], sum, sixteenth});
            ++next;
        } else {
            out.insert(out.end(), w, w + len);
        }
        i += len;
    }
    out[3] = bound;
    words = std::move(out);
    return true;
}
}  // namespace nxrt::nvn
