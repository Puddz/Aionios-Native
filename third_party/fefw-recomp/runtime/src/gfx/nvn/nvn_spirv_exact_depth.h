// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <bit>
#include <cstdint>
#include <cstring>
#include <map>
#include <vector>

namespace nxrt::nvn {
// [nvn] exact_depth: what a perspective camera sees far away has a depth of almost 1, and only the small difference between gl_Position.z and
// .w says how far it is: 0.2 for a near plane of 10 cm, against values of 1,200 and more. A vertex shader takes z and w from two rows of a
// matrix, each rounded in its own way, so at 1,200 m every corner of a triangle is off by a metre or more, and by another amount as soon
// as the camera moves. Two rocks that lie that close to each other change places from frame to frame.
// Both rows describe the same camera, and there z = w * (far + near) / (far - near) - 2 * far * near / (far - near) holds exactly. At the end of
// the vertex shader z is worked out from w that way, with one rounding instead of many. Only a z that is the same but for the rounding is
// replaced (`tolerance`, a share of w), so another camera, a shadow map or the HUD keeps its own, and nothing on the screen moves.
// `planes`: the near and far planes of the cameras, 1 to 4 pairs. Every vertex shader that writes gl_Position.z and .w has to be given to this, as passes that draw the
// same model twice compare for equal depth. True if the words were changed.
struct DepthPlanes { float near_plane, far_plane; };

inline bool exact_depth(std::vector<uint32_t>& words, const DepthPlanes* planes, size_t count, float tolerance) {
    enum : uint32_t {
        OpExtInstImportOp = 11, OpExtInstOp = 12, OpEntryPointOp = 15, OpTypeVoidOp = 19, OpTypeIntOp = 21, OpTypeFloatOp = 22,
        OpTypeForwardPointerOp = 39, OpConstantOp = 43, OpFunctionOp = 54, OpFunctionEndOp = 56, OpLoadOp = 61, OpStoreOp = 62, OpAccessChainOp = 65,
        OpDecorateOp = 71, OpMemberDecorateOp = 72, OpTypeStructOp = 30, OpTypePointerOp = 32, OpVariableOp = 59, OpFAddOp = 129, OpFSubOp = 131,
        OpFMulOp = 133, OpReturnOp = 253,
        ModelVertex = 0, StorageOutput = 3, DecorationBuiltIn = 11, DecorationNoContraction = 42, BuiltInPosition = 0,
        GlslFAbs = 4, GlslStep = 48, GlslFma = 50,
    };
    const std::vector<uint32_t>& in = words;
    if (in.size() < 5 || in[0] != 0x07230203u || !planes || count < 1 || count > 4) return false;
    uint32_t entry = 0, f32 = 0, glsl = 0, function = 0, position_struct = 0, position_var = 0;
    size_t first_type_at = 0, first_function_at = 0;
    std::map<uint32_t, uint32_t> int_const, pointee;
    const uint32_t *z_chain = nullptr, *w_chain = nullptr;
    bool z_written = false, w_written = false;
    std::vector<size_t> returns;
    std::map<uint32_t, uint32_t> int_ty, chain_part;
    for (size_t i = 5; i < in.size();) {
        const uint32_t len = in[i] >> 16, op = in[i] & 0xffffu;
        if (!len || len > in.size() - i) return false;
        const uint32_t* w = &in[i];
        if (op >= OpTypeVoidOp && op <= OpTypeForwardPointerOp && !first_type_at) first_type_at = i;
        if (op == OpEntryPointOp && len >= 3) {
            if (w[1] != ModelVertex || entry) return false;
            entry = w[2];
        } else if (op == OpExtInstImportOp && len >= 6 && std::memcmp(w + 2, "GLSL.std.450", 13) == 0) glsl = w[1];
        else if (op == OpMemberDecorateOp && len == 5 && w[2] == 0 && w[3] == DecorationBuiltIn && w[4] == BuiltInPosition) position_struct = w[1];
        else if (op == OpTypeIntOp && len == 4 && w[2] == 32) int_ty[w[1]] = 1;
        else if (op == OpTypeFloatOp && len >= 3 && w[2] == 32) f32 = w[1];
        else if (op == OpTypePointerOp && len == 4 && w[2] == StorageOutput) pointee[w[1]] = w[3];
        else if (op == OpConstantOp && len == 4 && int_ty.count(w[1])) int_const[w[2]] = w[3];
        else if (op == OpVariableOp && len >= 4 && w[3] == StorageOutput) {
            const auto p = pointee.find(w[1]);
            if (position_struct && p != pointee.end() && p->second == position_struct) position_var = w[2];
        } else if (op == OpFunctionOp && len == 5) {
            if (!first_function_at) first_function_at = i;
            function = w[2];
        } else if (op == OpFunctionEndOp) function = 0;
        else if (op == OpAccessChainOp && len == 6 && position_var && w[3] == position_var) {
            const auto member = int_const.find(w[4]), part = int_const.find(w[5]);
            if (member == int_const.end() || part == int_const.end()) return false;
            if (member->second == 0) {
                chain_part[w[2]] = part->second;
                if (part->second == 2) z_chain = w;
                if (part->second == 3) w_chain = w;
            }
        } else if (op == OpStoreOp && len >= 3) {
            const auto c = chain_part.find(w[1]);
            if (c != chain_part.end() && c->second == 2) z_written = true;
            if (c != chain_part.end() && c->second == 3) w_written = true;
        } else if (op == OpReturnOp && function && function == entry) returns.push_back(i);
        i += len;
    }
    if (!entry || !f32 || !glsl || !first_type_at || !first_function_at || !z_chain || !w_chain || !z_written || !w_written || returns.empty()) return false;

    uint32_t bound = in[3];
    std::vector<uint32_t> constants, decorations;
    auto constant = [&](float v) {
        const uint32_t id = bound++;
        constants.insert(constants.end(), {(4u << 16) | OpConstantOp, f32, id, std::bit_cast<uint32_t>(v)});
        return id;
    };
    struct Row { uint32_t a, b; } row[4];
    for (size_t k = 0; k < count; ++k) {
        const double n = planes[k].near_plane, f = planes[k].far_plane;
        if (!(n > 0 && f > n)) return false;
        row[k] = {constant(static_cast<float>(2 * n / (f - n))), constant(static_cast<float>(-2 * f * n / (f - n)))};   // z = w + (w * a + b)
    }
    const uint32_t tol = constant(tolerance);

    std::vector<uint32_t> out;
    out.reserve(in.size() + 64 + returns.size() * 200);
    std::map<size_t, std::vector<uint32_t>> tail;
    for (const size_t at : returns) {
        std::vector<uint32_t>& t = tail[at];
        auto exact = [&](uint32_t id) { decorations.insert(decorations.end(), {(3u << 16) | OpDecorateOp, id, uint32_t(DecorationNoContraction)}); return id; };
        auto op2 = [&](uint32_t op, uint32_t a, uint32_t b) { const uint32_t id = exact(bound++); t.insert(t.end(), {(5u << 16) | op, f32, id, a, b}); return id; };
        auto ext = [&](uint32_t fn, std::initializer_list<uint32_t> args) {
            const uint32_t id = exact(bound++);
            t.insert(t.end(), {(uint32_t(5 + args.size()) << 16) | OpExtInstOp, f32, id, glsl, fn});
            t.insert(t.end(), args);
            return id;
        };
        auto part = [&](const uint32_t* chain) { const uint32_t id = bound++; t.insert(t.end(), {(6u << 16) | OpAccessChainOp, chain[1], id, chain[3], chain[4], chain[5]}); return id; };
        auto load = [&](uint32_t ptr) { const uint32_t id = bound++; t.insert(t.end(), {(4u << 16) | OpLoadOp, f32, id, ptr}); return id; };
        const uint32_t pz = part(z_chain), pw = part(w_chain), z = load(pz), w = load(pw);
        uint32_t off = 0;                                      // the smallest difference between an exact z and the shader's
        for (size_t k = 0; k < count; ++k) {
            const uint32_t d = op2(OpFSubOp, op2(OpFAddOp, w, ext(GlslFma, {w, row[k].a, row[k].b})), z);
            if (!off) { off = d; continue; }
            const uint32_t nearer = ext(GlslStep, {ext(GlslFAbs, {d}), ext(GlslFAbs, {off})});        // 1 if |d| <= |off|
            off = op2(OpFAddOp, off, op2(OpFMulOp, op2(OpFSubOp, d, off), nearer));
        }
        const uint32_t same = ext(GlslStep, {ext(GlslFAbs, {off}), op2(OpFMulOp, w, tol)});           // 1 if |off| <= w * tolerance
        const uint32_t result = op2(OpFAddOp, z, op2(OpFMulOp, off, same));
        t.insert(t.end(), {(3u << 16) | OpStoreOp, pz, result});
    }
    out.insert(out.end(), in.begin(), in.begin() + 5);
    for (size_t i = 5; i < in.size();) {
        const uint32_t len = in[i] >> 16;
        if (i == first_type_at) out.insert(out.end(), decorations.begin(), decorations.end());
        if (i == first_function_at) out.insert(out.end(), constants.begin(), constants.end());
        const auto t = tail.find(i);
        if (t != tail.end()) out.insert(out.end(), t->second.begin(), t->second.end());
        out.insert(out.end(), in.begin() + static_cast<std::ptrdiff_t>(i), in.begin() + static_cast<std::ptrdiff_t>(i + len));
        i += len;
    }
    out[3] = bound;
    words = std::move(out);
    return true;
}
}  // namespace nxrt::nvn
