// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
#include <map>
#include <set>
#include <utility>
#include <vector>

namespace nxrt::nvn {
// [nvn] quad_slopes: many of Xenoblade Chronicles 3's fragment shaders work out for themselves how much a value differs from the pixel beside
// or below: SHFL.BFLY fetches the neighbour's value in the 2 x 2 block, FSWZADD subtracts. Translated, that is a shuffle over the whole
// subgroup. At the edge of a triangle the neighbour may be a helper pixel, and Vulkan does not say that such a shuffle sees those: NVIDIA's
// driver and Intel's do, AMD's gives something else. The game makes reflections duller where the normal changes quickly, so every edge between two
// triangles of water, eyes and polished armour showed as a line, like a wire frame (GitHub issue #51).
// The driver's own fine derivative is the same difference, and helper pixels exist for it. So each such call becomes one, at the same place.
// Changed only when every shuffle of the shader has this form (6,351 of the 21,998 fragment shaders, and no other one shuffles at all):
//   n = shuffle(v, 1 or 2, 0x1c03);  d = n * X[op] + v * Y[op];  op = (0x66 or 0x5a) >> ((lane & 3) * 2) & 3
// which is right - left (0x66 with 1) or lower - upper (0x5a with 2) in all four pixels. True if the words were changed.
inline bool quad_slopes(std::vector<uint32_t>& words) {
    enum : uint32_t {
        OpEntryPointOp = 15, OpCapabilityOp = 17, OpTypeIntOp = 21, OpTypeFloatOp = 22, OpConstantOp = 43, OpConstantCompositeOp = 44, OpFunctionOp = 54,
        OpFunctionCallOp = 57, OpVariableOp = 59, OpLoadOp = 61, OpStoreOp = 62, OpDecorateOp = 71, OpVectorExtractDynamicOp = 77, OpCopyObjectOp = 83, OpBitcastOp = 124,
        OpFAddOp = 129, OpFMulOp = 133, OpShiftRightLogicalOp = 194, OpShiftLeftLogicalOp = 196, OpBitwiseAndOp = 199, OpDPdxFineOp = 210, OpLabelOp = 248,
        OpGroupNonUniformShuffleOp = 345, ModelFragment = 4, CapabilityDerivativeControl = 51, DecorationBuiltIn = 11, DecorationNoContraction = 42,
        BuiltInSubgroupLane = 41, kFOne = 0x3f800000u, kFMinusOne = 0xbf800000u, kQuadMask = 0x1c03,
    };
    const std::vector<uint32_t>& in = words;
    if (in.size() < 5 || in[0] != 0x07230203u) return false;
    bool fragment = false, has_control = false;
    uint32_t f32 = 0, function = 0, helper = 0, lane = 0, block = 0;
    size_t shuffles = 0, code = 0;                          // code: the first function
    struct Store { uint32_t value = 0, block = 0; int count = 0; };
    std::map<uint32_t, uint32_t> value_of;                  // 32-bit constants
    std::map<uint32_t, std::vector<uint32_t>> parts;        // composite constants
    std::map<uint32_t, size_t> def;                         // where an id of the kinds below is made
    std::map<uint32_t, Store> stores;
    std::map<uint32_t, std::vector<size_t>> loads;          // by pointer
    std::vector<std::pair<size_t, uint32_t>> calls;         // every call, and its block
    std::vector<size_t> adds;
    std::set<uint32_t> int_ty;
    for (size_t i = 5; i < in.size();) {
        const uint32_t len = in[i] >> 16, op = in[i] & 0xffffu;
        if (!len || len > in.size() - i) return false;
        const uint32_t* w = &in[i];
        switch (op) {
        case OpEntryPointOp: if (len >= 3) fragment = w[1] == ModelFragment; break;
        case OpCapabilityOp: if (len == 2 && w[1] == CapabilityDerivativeControl) has_control = true; break;
        case OpDecorateOp: if (len == 4 && w[2] == DecorationBuiltIn && w[3] == BuiltInSubgroupLane) lane = w[1]; break;
        case OpTypeIntOp: if (len == 4 && w[2] == 32) int_ty.insert(w[1]); break;
        case OpTypeFloatOp: if (len == 3 && w[2] == 32) f32 = w[1]; break;
        case OpConstantOp: if (len == 4) value_of[w[2]] = w[3]; break;
        case OpConstantCompositeOp: if (len >= 3) parts[w[2]].assign(w + 3, w + len); break;
        case OpFunctionOp:
            if (len == 5) function = w[2];
            if (!code) code = i;
            break;
        case OpLabelOp: if (len == 2) block = w[1]; break;
        case OpGroupNonUniformShuffleOp:
            if (++shuffles > 1) return false;               // one helper function holds it
            helper = function;
            break;
        case OpFunctionCallOp: if (len >= 4) calls.emplace_back(i, block); break;
        case OpStoreOp:
            if (len >= 3) {
                Store& s = stores[w[1]];
                s = {w[2], block, s.count + 1};
            }
            break;
        case OpLoadOp: if (len >= 4) { def[w[2]] = i; loads[w[3]].push_back(i); } break;
        case OpBitcastOp: if (len == 4) def[w[2]] = i; break;
        case OpFMulOp: case OpVectorExtractDynamicOp: case OpShiftRightLogicalOp: case OpShiftLeftLogicalOp: case OpBitwiseAndOp:
            if (len == 5) def[w[2]] = i;
            break;
        case OpFAddOp: if (len == 5 && w[1] == f32) adds.push_back(i); break;
        default: break;
        }
        i += len;
    }
    if (!fragment || shuffles != 1 || !helper || !f32 || !lane) return false;

    auto made_by = [&](uint32_t id, uint32_t op) -> const uint32_t* {
        const auto it = def.find(id);
        return it != def.end() && (in[it->second] & 0xffffu) == op ? &in[it->second] : nullptr;
    };
    // The value behind loads of variables that are written once, and behind bit casts.
    auto origin = [&](uint32_t id) {
        for (int k = 0; k < 16; ++k) {
            if (const uint32_t* b = made_by(id, OpBitcastOp)) { id = b[3]; continue; }
            const uint32_t* l = made_by(id, OpLoadOp);
            if (!l) return id;
            const auto s = stores.find(l[3]);
            if (s == stores.end() || s->second.count != 1) return id;
            id = s->second.value;
        }
        return uint32_t(0);
    };
    auto constant = [&](uint32_t id, uint32_t want) { const auto c = value_of.find(id); return c != value_of.end() && c->second == want; };
    auto factors = [&](uint32_t id, uint32_t a, uint32_t b, uint32_t c, uint32_t d) {
        const auto p = parts.find(id);
        return p != parts.end() && p->second.size() == 4 && constant(p->second[0], a) && constant(p->second[1], b) && constant(p->second[2], c) &&
               constant(p->second[3], d);
    };
    struct Call { uint32_t value, origin, axis, swizzles = 0; bool kept = false; };
    std::map<uint32_t, Call> slopes;                        // by the call's result
    for (const auto& [i, in_block] : calls) {
        const uint32_t* w = &in[i];
        if (w[3] != helper) continue;
        if ((w[0] >> 16) != 8 || !int_ty.count(w[1])) return false;
        uint32_t arg[3];
        for (int k = 0; k < 3; ++k) {
            const auto s = stores.find(w[4 + k]);
            if (s == stores.end() || s->second.count != 1 || s->second.block != in_block) return false;
            arg[k] = s->second.value;
        }
        const uint32_t axis = constant(arg[1], 1) ? 1 : constant(arg[1], 2) ? 2 : 0;
        if (!axis || !constant(arg[2], kQuadMask) || loads.count(w[7])) return false;   // w[7]: whether the neighbour was there; always so
        slopes.emplace(w[2], Call{arg[0], origin(arg[0]), axis});
    }
    if (slopes.empty()) return false;

    struct Sum { uint32_t call, neighbour, own; };
    std::map<size_t, Sum> sums;                             // the FAdds that make a difference
    std::set<uint32_t> no_longer_sums;
    std::map<uint32_t, uint32_t> carries;                   // the ids that hold a neighbour's value, or its product in a difference: whose
    std::set<uint32_t> products;
    for (const size_t i : adds) {
        const uint32_t *w = &in[i], *n = made_by(w[3], OpFMulOp), *v = made_by(w[4], OpFMulOp);
        if (!n || !v) continue;
        const auto call = slopes.find(origin(n[3]));
        if (call == slopes.end()) continue;
        const uint32_t *x = made_by(n[4], OpVectorExtractDynamicOp), *y = made_by(v[4], OpVectorExtractDynamicOp);
        if (!x || !y || x[4] != y[4] || !factors(x[3], kFOne, kFMinusOne, kFOne, 0) || !factors(y[3], kFOne, kFOne, kFMinusOne, kFOne)) return false;
        const uint32_t *op = made_by(x[4], OpBitwiseAndOp), *right = op ? made_by(op[3], OpShiftRightLogicalOp) : nullptr;
        const uint32_t *left = right ? made_by(right[4], OpShiftLeftLogicalOp) : nullptr, *low = left ? made_by(left[3], OpBitwiseAndOp) : nullptr;
        const uint32_t* where = low ? made_by(low[3], OpLoadOp) : nullptr;
        if (!where || where[3] != lane || !constant(op[4], 3) || !constant(left[4], 1) || !constant(low[4], 3)) return false;
        if (!constant(right[3], call->second.axis == 1 ? 0x66 : 0x5a) || origin(v[3]) != call->second.origin) return false;
        ++call->second.swizzles;
        sums[i] = {call->first, n[3], v[3]};
        no_longer_sums.insert(w[2]);
        carries[w[3]] = call->first;
        products.insert(w[3]);
    }
    for (const auto& [result, c] : slopes) {
        if (!c.swizzles) return false;
        carries[result] = result;
    }
    // Some shaders hand a neighbour's value on as well: there the call stays, and the derivative stands where the difference was made. So every
    // place that names such a value is looked at; a number that happens to look like one only keeps a call that could have gone.
    for (const auto& [id, at] : def) {
        const uint32_t op = in[at] & 0xffffu;
        if (op != OpLoadOp && op != OpBitcastOp) continue;
        if (const uint32_t from = origin(id); slopes.count(from)) carries[id] = from;
    }
    for (const auto& [pointer, st] : stores)
        if (const auto c = carries.find(st.value); st.count == 1 && c != carries.end()) carries[pointer] = c->second;
    for (size_t i = code; i < in.size(); i += in[i] >> 16) {
        const uint32_t len = in[i] >> 16, op = in[i] & 0xffffu;
        const uint32_t* w = &in[i];
        if (op == OpFAddOp && sums.count(i)) continue;
        if ((op == OpLoadOp || op == OpBitcastOp || op == OpFunctionCallOp) && carries.count(w[2])) continue;   // hands it on to an id in the list
        if (op == OpStoreOp && carries.count(w[1])) continue;
        if (op == OpVariableOp) continue;
        for (uint32_t k = op == OpFMulOp && products.count(w[2]) ? 4 : 1; k < len; ++k)
            if (const auto c = carries.find(w[k]); c != carries.end()) slopes.at(c->second).kept = true;
    }

    uint32_t bound = in[3];
    std::vector<uint32_t> out;
    out.reserve(in.size() + 2 + slopes.size() * 4);
    out.insert(out.end(), in.begin(), in.begin() + 5);
    for (size_t i = 5; i < in.size();) {
        const uint32_t len = in[i] >> 16, op = in[i] & 0xffffu;
        const uint32_t* w = &in[i];
        const auto sum = op == OpFAddOp ? sums.find(i) : sums.end();
        const auto call = op == OpFunctionCallOp && w[3] == helper ? slopes.find(w[2]) : slopes.end();
        if (op == OpCapabilityOp && !has_control) {
            out.insert(out.end(), {(2u << 16) | OpCapabilityOp, CapabilityDerivativeControl});
            has_control = true;
            out.insert(out.end(), w, w + len);
        } else if (sum != sums.end()) {
            const Call& c = slopes.at(sum->second.call);
            if (c.kept) out.insert(out.end(), {(4u << 16) | (OpDPdxFineOp + c.axis - 1), w[1], w[2], sum->second.own});
            else out.insert(out.end(), {(4u << 16) | OpCopyObjectOp, w[1], w[2], sum->second.neighbour});
        } else if (call != slopes.end() && !call->second.kept) {
            const uint32_t v = bound++, d = bound++;
            out.insert(out.end(), {(4u << 16) | OpBitcastOp, f32, v, call->second.value});
            out.insert(out.end(), {(4u << 16) | (OpDPdxFineOp + call->second.axis - 1), f32, d, v});
            out.insert(out.end(), {(4u << 16) | OpBitcastOp, w[1], w[2], d});
        } else if (!(op == OpDecorateOp && len == 3 && w[2] == DecorationNoContraction && no_longer_sums.count(w[1]))) {
            out.insert(out.end(), w, w + len);
        }
        i += len;
    }
    out[3] = bound;
    words = std::move(out);
    return true;
}
}  // namespace nxrt::nvn
