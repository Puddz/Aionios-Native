// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
#include <cstring>
#include <map>
#include <set>
#include <vector>

namespace nxrt::nvn {
// [nvn] dither_per_pixel: Xenoblade Chronicles 3 swaps the detail models of its scenery through a dither. The fragment shader discards by a
// pattern texture of 64 tiles, 4 x 8 dots each, looked up at
//     p = position on the screen (0..1) * c3[23].xy;  uv = (fract(p.x) * c3[23].z + floor(level * c3[23].w) * c3[23].z, fract(p.y))
// with c3[23].xy = the console's picture size / (4, 8), so one dot covers one of the console's pixels. At a higher render scale a dot covers
// several pixels: clumps of holes instead of a fine screen, which the half-size passes after it (ambient occlusion, shadow mask) no longer
// average away. Both products are multiplied by render_scale[0] of the support buffer, which makes a dot one pixel at every scale.
// Only shaders that show the whole pattern are touched: a discard, factors .x, .y, .z and .w of c3[23], and every .x and .y product going
// into a floor(). Returns true if the words were changed; the support buffer is then used by the shader. Same result at scale 1.
inline bool dither_per_pixel(std::vector<uint32_t>& words) {
    enum : uint32_t {
        OpExtInstImportOp = 11, OpExtInstOp = 12, OpEntryPointOp = 15, OpTypeIntOp = 21, OpTypeFloatOp = 22, OpTypeArrayOp = 28,
        OpTypeStructOp = 30, OpTypePointerOp = 32, OpConstantOp = 43, OpFunctionOp = 54, OpVariableOp = 59, OpLoadOp = 61, OpStoreOp = 62,
        OpAccessChainOp = 65, OpDecorateOp = 71, OpFMulOp = 133, OpKillOp = 252,
        ModelFragment = 4, DecorationBinding = 33, DecorationDescriptorSet = 34, GlslFloor = 8,
        kCommonBinding = 22, kPatternSize = 23, kRenderScaleMember = 5,   // uniform block c3; its member [23]; SupportBuffer::render_scale
    };
    const std::vector<uint32_t>& in = words;
    if (in.size() < 5 || in[0] != 0x07230203u) return false;
    bool fragment = false, discards = false;
    uint32_t f32 = 0, glsl = 0;
    size_t first_function_at = 0;
    std::map<uint32_t, uint32_t> set_of, binding_of, int_const, int_ty_of, load_of, var_ty, pointee, array_elem;
    std::map<uint32_t, std::vector<uint32_t>> members, stored;
    struct Chain { uint32_t type; const uint32_t* w; uint32_t n; };          // base and indices
    std::map<uint32_t, Chain> chain;
    std::set<uint32_t> int_ty, floored;
    std::vector<size_t> products;
    for (size_t i = 5; i < in.size();) {
        const uint32_t len = in[i] >> 16, op = in[i] & 0xffffu;
        if (!len || len > in.size() - i) return false;
        const uint32_t* w = &in[i];
        if (op == OpEntryPointOp && len >= 3) {
            if (w[1] != ModelFragment) return false;
            fragment = true;
        } else if (op == OpExtInstImportOp && len >= 6 && std::memcmp(w + 2, "GLSL.std.450", 13) == 0) glsl = w[1];
        else if (op == OpDecorateOp && len >= 4) {
            if (w[2] == DecorationDescriptorSet) set_of[w[1]] = w[3];
            else if (w[2] == DecorationBinding) binding_of[w[1]] = w[3];
        } else if (op == OpTypeIntOp && len >= 4 && w[2] == 32) int_ty.insert(w[1]);
        else if (op == OpTypeFloatOp && len >= 3 && w[2] == 32) f32 = w[1];
        else if (op == OpTypeArrayOp && len == 4) array_elem[w[1]] = w[2];
        else if (op == OpTypeStructOp) members[w[1]].assign(w + 2, w + len);
        else if (op == OpTypePointerOp && len == 4) pointee[w[1]] = w[3];
        else if (op == OpConstantOp && len == 4 && int_ty.count(w[1])) { int_const[w[2]] = w[3]; int_ty_of[w[2]] = w[1]; }
        else if (op == OpVariableOp && len >= 4) var_ty[w[2]] = w[1];
        else if (op == OpFunctionOp && !first_function_at) first_function_at = i;
        else if (op == OpAccessChainOp && len >= 5) chain[w[2]] = {w[1], w + 3, len - 3};
        else if (op == OpLoadOp && len >= 4) load_of[w[2]] = w[3];
        else if (op == OpStoreOp && len >= 3) stored[w[1]].push_back(w[2]);
        else if (op == OpFMulOp && len == 5 && f32 && w[1] == f32) products.push_back(i);
        else if (op == OpExtInstOp && len == 6 && glsl && w[3] == glsl && w[4] == GlslFloor) floored.insert(w[5]);
        else if (op == OpKillOp) discards = true;
        i += len;
    }
    if (!fragment || !discards || floored.empty() || !first_function_at) return false;
    auto at_binding = [&](uint32_t var, uint32_t binding) {   // set 0
        const auto s = set_of.find(var), b = binding_of.find(var);
        return s != set_of.end() && b != binding_of.end() && s->second == 0 && b->second == binding;
    };
    auto value_is = [&](uint32_t id, uint32_t v) { const auto c = int_const.find(id); return c != int_const.end() && c->second == v; };
    auto pattern_factor = [&](uint32_t id) -> const Chain* {  // a load of c3[23].x, .y, .z or .w
        const auto l = load_of.find(id);
        const auto c = l == load_of.end() ? chain.end() : chain.find(l->second);
        if (c == chain.end() || c->second.n != 4) return nullptr;
        const uint32_t* w = c->second.w;
        return at_binding(w[0], kCommonBinding) && value_is(w[1], 0) && value_is(w[2], kPatternSize) && int_const.count(w[3]) ? &c->second : nullptr;
    };
    for (const uint32_t id : std::vector<uint32_t>(floored.begin(), floored.end())) {   // through a local variable
        const auto l = load_of.find(id);
        const auto s = l == load_of.end() ? stored.end() : stored.find(l->second);
        if (s != stored.end()) floored.insert(s->second.begin(), s->second.end());
    }
    uint32_t seen = 0;
    struct Hit { int operand; const Chain* c; };
    std::map<size_t, Hit> hits;
    for (const size_t at : products)
        for (int k = 3; k <= 4; ++k) {
            const Chain* c = pattern_factor(in[at + k]);
            if (!c) continue;
            const uint32_t comp = int_const[c->w[3]];
            if (comp > 3) return false;
            seen |= 1u << comp;
            if (comp > 1) continue;
            if (!floored.count(in[at + 2])) return false;
            hits[at] = {k, c};
        }
    if (seen != 15u) return false;
    uint32_t support = 0;                                     // the support buffer, with render_scale as an array of floats
    for (const auto& [var, type] : var_ty)
        if (at_binding(var, 0)) {
            const auto m = members.find(pointee[type]);
            if (m != members.end() && m->second.size() > kRenderScaleMember && array_elem[m->second[kRenderScaleMember]] == f32) support = var;
        }
    if (!support) return false;

    const uint32_t zero = hits.begin()->second.c->w[1];
    uint32_t bound = in[3], five = 0;
    for (const auto& [id, v] : int_const)
        if (v == kRenderScaleMember && !five) five = id;
    const bool add_five = five == 0;
    if (add_five) five = bound++;
    std::vector<uint32_t> out;
    out.reserve(in.size() + 4 + hits.size() * 16);
    out.insert(out.end(), in.begin(), in.begin() + 5);
    for (size_t i = 5; i < in.size();) {
        const uint32_t len = in[i] >> 16;
        if (add_five && i == first_function_at) out.insert(out.end(), {(4u << 16) | OpConstantOp, int_ty_of[zero], five, uint32_t(kRenderScaleMember)});
        const auto h = hits.find(i);
        const size_t start = out.size();
        if (h != hits.end()) {
            const uint32_t ptr = bound++, scale = bound++, factor = bound++;
            out.insert(out.end(), {(6u << 16) | OpAccessChainOp, h->second.c->type, ptr, support, five, zero});
            out.insert(out.end(), {(4u << 16) | OpLoadOp, f32, scale, ptr});
            out.insert(out.end(), {(5u << 16) | OpFMulOp, f32, factor, in[i + h->second.operand], scale});
            out.insert(out.end(), in.begin() + static_cast<std::ptrdiff_t>(i), in.begin() + static_cast<std::ptrdiff_t>(i + len));
            out[start + 15 + h->second.operand] = factor;
        } else {
            out.insert(out.end(), in.begin() + static_cast<std::ptrdiff_t>(i), in.begin() + static_cast<std::ptrdiff_t>(i + len));
        }
        i += len;
    }
    out[3] = bound;
    words = std::move(out);
    return true;
}
}  // namespace nxrt::nvn
