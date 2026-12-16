// SPDX-License-Identifier: GPL-3.0-or-later
// Adapted from oakosb/xc3-ns2-recomp a369095, geometry_xfb_keeps_values_across_emits.
#include "nvn_spirv_patch.h"
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <fstream>
using namespace nxrt::nvn::be::gpu;
int main(int argc, char** argv) {
    auto check_equal = [](uint32_t a, uint32_t b) { assert(a == b); };
    // Two points share a three-component attribute. The second point changes only x.
    const std::vector<uint32_t> in = {
        0x07230203u, 0x00010300u, 0u, 16u, 0u,
        (2u << 16) | 17u, 1u,                                // OpCapability Shader
        (2u << 16) | 17u, 2u,                                // OpCapability Geometry
        (3u << 16) | 14u, 0u, 1u,                             // OpMemoryModel Logical GLSL450
        (6u << 16) | 15u, 3u, 1u, 0x6e69616du, 0u, 8u,        // OpEntryPoint Geometry %1 "main" %8
        (4u << 16) | 16u, 1u, 0u, 1u,                         // Invocations 1
        (3u << 16) | 16u, 1u, 19u,                            // InputPoints
        (3u << 16) | 16u, 1u, 27u,                            // OutputPoints
        (4u << 16) | 16u, 1u, 26u, 2u,                        // OutputVertices 2
        (4u << 16) | 71u, 8u, 30u, 0u,                        // OpDecorate %8 Location 0
        (2u << 16) | 19u, 2u,                                // %2 = OpTypeVoid
        (3u << 16) | 33u, 3u, 2u,                             // %3 = OpTypeFunction %2
        (3u << 16) | 22u, 4u, 32u,                            // %4 = OpTypeFloat 32
        (4u << 16) | 23u, 5u, 4u, 4u,                         // %5 = OpTypeVector %4 4
        (4u << 16) | 32u, 6u, 3u, 5u,                         // %6 = OpTypePointer Output %5
        (4u << 16) | 32u, 7u, 3u, 4u,                         // %7 = OpTypePointer Output %4
        (4u << 16) | 59u, 6u, 8u, 3u,                         // %8 = OpVariable %6 Output
        (4u << 16) | 21u, 9u, 32u, 0u,                        // %9 = OpTypeInt 32 0
        (4u << 16) | 43u, 9u, 10u, 0u,                        // %10 = OpConstant %9 0
        (4u << 16) | 43u, 9u, 11u, 2u,                        // %11 = OpConstant %9 2
        (4u << 16) | 43u, 4u, 12u, 0x3f800000u,               // %12 = OpConstant %4 1.0
        (5u << 16) | 54u, 2u, 1u, 0u, 3u,                     // %1 = OpFunction %2 None %3
        (2u << 16) | 248u, 13u,                               // %13 = OpLabel
        (5u << 16) | 65u, 7u, 14u, 8u, 10u,                   // %14 = OpAccessChain %7 %8 %10
        (5u << 16) | 65u, 7u, 15u, 8u, 11u,                   // %15 = OpAccessChain %7 %8 %11
        (3u << 16) | 62u, 15u, 12u,                           // OpStore %15 %12
        (1u << 16) | 218u,                                   // OpEmitVertex
        (1u << 16) | 219u,                                   // OpEndPrimitive
        (3u << 16) | 62u, 14u, 12u,                           // OpStore %14 %12
        (1u << 16) | 218u,                                   // OpEmitVertex
        (1u << 16) | 219u,                                   // OpEndPrimitive
        (1u << 16) | 253u,                                   // OpReturn
        (1u << 16) | 56u,                                    // OpFunctionEnd
    };
    std::vector<uint32_t> xfb, out;
    uint32_t stride = 0;
    assert(spirv_add_xfb(in, xfb, nullptr, &stride));
    check_equal(stride, 12u);
    assert(spirv_init_outputs(xfb, out));
    uint32_t output = 0;
    for (size_t i = 5; i < out.size(); i += out[i] >> 16)
        if ((out[i] & 0xffffu) == 71 && out[i+2] == 37 && out[i+3] == stride) output = out[i+1];
    assert(output != 0 && output != 8u);

    size_t emits = 0, private_inits = 0;
    for (size_t i = 5; i < out.size(); i += out[i] >> 16) {
        const uint32_t op = out[i] & 0xffffu;
        if (op == 62u && out[i + 1] == 8u) ++private_inits;
        if (op != 218u) continue;
        ++emits;
        assert(i >= 12);
        check_equal(out[i - 7], (4u << 16) | 61u);    // load the retained vector
        check_equal(out[i - 4], 8u);
        check_equal(out[i - 3], (3u << 16) | 62u);    // publish the full vector
        check_equal(out[i - 2], output);
        check_equal(out[i - 1], out[i - 5]);
    }
    check_equal(private_inits, 1u);
    check_equal(emits, 2u);
    if (argc == 2) {
        std::ofstream file(argv[1], std::ios::binary);
        file.write(reinterpret_cast<const char*>(out.data()), out.size() * sizeof(uint32_t));
        if (!file) return 1;
    }
}
