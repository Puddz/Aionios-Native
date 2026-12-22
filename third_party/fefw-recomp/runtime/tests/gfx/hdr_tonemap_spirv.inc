// SPDX-License-Identifier: GPL-3.0-or-later
// SPIR-V of tests/gfx/test_hdr_tonemap_scene.cpp, written for that test (not game data): assembled with SPIRV-Tools (spirv-as --target-env
// vulkan1.3) from the assembly in the comment, and checked with spirv-val.
#pragma once
#include <cstdint>

/*
; A clipping LUT tone map in the shape of Xenoblade Chronicles 3's, written for this test (not game data): the scene colour times the exposure
; is clamped to [0, 1] per channel, taken to a power and looked up in one 3D volume.
                  OpCapability Shader
          %glsl = OpExtInstImport "GLSL.std.450"
                  OpMemoryModel Logical GLSL450
                  OpEntryPoint Fragment %main "main" %uv %color %scene %volume
                  OpExecutionMode %main OriginUpperLeft
                  OpDecorate %uv Location 0
                  OpDecorate %color Location 0
                  OpDecorate %scene DescriptorSet 2
                  OpDecorate %scene Binding 128
                  OpDecorate %volume DescriptorSet 2
                  OpDecorate %volume Binding 129
          %void = OpTypeVoid
            %fn = OpTypeFunction %void
           %int = OpTypeInt 32 1
         %float = OpTypeFloat 32
       %v2float = OpTypeVector %float 2
       %v3float = OpTypeVector %float 3
       %v4float = OpTypeVector %float 4
         %int_0 = OpConstant %int 0
         %int_1 = OpConstant %int 1
         %int_2 = OpConstant %int 2
         %int_3 = OpConstant %int 3
       %float_0 = OpConstant %float 0
       %float_1 = OpConstant %float 1
      %exposure = OpConstant %float 1.25
         %power = OpConstant %float 0.5
         %scale = OpConstant %float 0.9375
          %bias = OpConstant %float 0.03125
         %im_2d = OpTypeImage %float 2D 0 0 0 1 Unknown
         %im_3d = OpTypeImage %float 3D 0 0 0 1 Unknown
         %si_2d = OpTypeSampledImage %im_2d
         %si_3d = OpTypeSampledImage %im_3d
       %p_uc_2d = OpTypePointer UniformConstant %si_2d
       %p_uc_3d = OpTypePointer UniformConstant %si_3d
       %p_in_v2 = OpTypePointer Input %v2float
      %p_out_v4 = OpTypePointer Output %v4float
       %p_out_f = OpTypePointer Output %float
         %scene = OpVariable %p_uc_2d UniformConstant
        %volume = OpVariable %p_uc_3d UniformConstant
            %uv = OpVariable %p_in_v2 Input
         %color = OpVariable %p_out_v4 Output
          %main = OpFunction %void None %fn
             %l = OpLabel
            %st = OpLoad %v2float %uv
            %s2 = OpLoad %si_2d %scene
            %sc = OpImageSampleImplicitLod %v4float %s2 %st
            %xr = OpCompositeExtract %float %sc 0
            %er = OpFMul %float %xr %exposure
            %cr = OpExtInst %float %glsl FClamp %er %float_0 %float_1
            %lr = OpExtInst %float %glsl Log2 %cr
            %mr = OpFMul %float %lr %power
            %pr = OpExtInst %float %glsl Exp2 %mr
            %ur = OpExtInst %float %glsl Fma %pr %scale %bias
            %xg = OpCompositeExtract %float %sc 1
            %eg = OpFMul %float %xg %exposure
            %cg = OpExtInst %float %glsl FClamp %eg %float_0 %float_1
            %lg = OpExtInst %float %glsl Log2 %cg
            %mg = OpFMul %float %lg %power
            %pg = OpExtInst %float %glsl Exp2 %mg
            %ug = OpExtInst %float %glsl Fma %pg %scale %bias
            %xb = OpCompositeExtract %float %sc 2
            %eb = OpFMul %float %xb %exposure
            %cb = OpExtInst %float %glsl FClamp %eb %float_0 %float_1
            %lb = OpExtInst %float %glsl Log2 %cb
            %mb = OpFMul %float %lb %power
            %pb = OpExtInst %float %glsl Exp2 %mb
            %ub = OpExtInst %float %glsl Fma %pb %scale %bias
             %u = OpCompositeConstruct %v3float %ur %ug %ub
            %s3 = OpLoad %si_3d %volume
            %gr = OpImageSampleImplicitLod %v4float %s3 %u
            %or = OpCompositeExtract %float %gr 0
            %ar = OpAccessChain %p_out_f %color %int_0
                  OpStore %ar %or
            %og = OpCompositeExtract %float %gr 1
            %ag = OpAccessChain %p_out_f %color %int_1
                  OpStore %ag %og
            %ob = OpCompositeExtract %float %gr 2
            %ab = OpAccessChain %p_out_f %color %int_2
                  OpStore %ab %ob
            %aa = OpAccessChain %p_out_f %color %int_3
                  OpStore %aa %float_1
                  OpReturn
                  OpFunctionEnd
*/
const uint32_t kClippingToneMapSpv[] = {
    0x07230203, 0x00010600, 0x00070000, 0x00000044, 0x00000000, 0x00020011, 0x00000001, 0x0006000b,
    0x00000001, 0x4c534c47, 0x6474732e, 0x3035342e, 0x00000000, 0x0003000e, 0x00000000, 0x00000001,
    0x0009000f, 0x00000004, 0x00000002, 0x6e69616d, 0x00000000, 0x00000003, 0x00000004, 0x00000005,
    0x00000006, 0x00030010, 0x00000002, 0x00000007, 0x00040047, 0x00000003, 0x0000001e, 0x00000000,
    0x00040047, 0x00000004, 0x0000001e, 0x00000000, 0x00040047, 0x00000005, 0x00000022, 0x00000002,
    0x00040047, 0x00000005, 0x00000021, 0x00000080, 0x00040047, 0x00000006, 0x00000022, 0x00000002,
    0x00040047, 0x00000006, 0x00000021, 0x00000081, 0x00020013, 0x00000007, 0x00030021, 0x00000008,
    0x00000007, 0x00040015, 0x00000009, 0x00000020, 0x00000001, 0x00030016, 0x0000000a, 0x00000020,
    0x00040017, 0x0000000b, 0x0000000a, 0x00000002, 0x00040017, 0x0000000c, 0x0000000a, 0x00000003,
    0x00040017, 0x0000000d, 0x0000000a, 0x00000004, 0x0004002b, 0x00000009, 0x0000000e, 0x00000000,
    0x0004002b, 0x00000009, 0x0000000f, 0x00000001, 0x0004002b, 0x00000009, 0x00000010, 0x00000002,
    0x0004002b, 0x00000009, 0x00000011, 0x00000003, 0x0004002b, 0x0000000a, 0x00000012, 0x00000000,
    0x0004002b, 0x0000000a, 0x00000013, 0x3f800000, 0x0004002b, 0x0000000a, 0x00000014, 0x3fa00000,
    0x0004002b, 0x0000000a, 0x00000015, 0x3f000000, 0x0004002b, 0x0000000a, 0x00000016, 0x3f700000,
    0x0004002b, 0x0000000a, 0x00000017, 0x3d000000, 0x00090019, 0x00000018, 0x0000000a, 0x00000001,
    0x00000000, 0x00000000, 0x00000000, 0x00000001, 0x00000000, 0x00090019, 0x00000019, 0x0000000a,
    0x00000002, 0x00000000, 0x00000000, 0x00000000, 0x00000001, 0x00000000, 0x0003001b, 0x0000001a,
    0x00000018, 0x0003001b, 0x0000001b, 0x00000019, 0x00040020, 0x0000001c, 0x00000000, 0x0000001a,
    0x00040020, 0x0000001d, 0x00000000, 0x0000001b, 0x00040020, 0x0000001e, 0x00000001, 0x0000000b,
    0x00040020, 0x0000001f, 0x00000003, 0x0000000d, 0x00040020, 0x00000020, 0x00000003, 0x0000000a,
    0x0004003b, 0x0000001c, 0x00000005, 0x00000000, 0x0004003b, 0x0000001d, 0x00000006, 0x00000000,
    0x0004003b, 0x0000001e, 0x00000003, 0x00000001, 0x0004003b, 0x0000001f, 0x00000004, 0x00000003,
    0x00050036, 0x00000007, 0x00000002, 0x00000000, 0x00000008, 0x000200f8, 0x00000021, 0x0004003d,
    0x0000000b, 0x00000022, 0x00000003, 0x0004003d, 0x0000001a, 0x00000023, 0x00000005, 0x00050057,
    0x0000000d, 0x00000024, 0x00000023, 0x00000022, 0x00050051, 0x0000000a, 0x00000025, 0x00000024,
    0x00000000, 0x00050085, 0x0000000a, 0x00000026, 0x00000025, 0x00000014, 0x0008000c, 0x0000000a,
    0x00000027, 0x00000001, 0x0000002b, 0x00000026, 0x00000012, 0x00000013, 0x0006000c, 0x0000000a,
    0x00000028, 0x00000001, 0x0000001e, 0x00000027, 0x00050085, 0x0000000a, 0x00000029, 0x00000028,
    0x00000015, 0x0006000c, 0x0000000a, 0x0000002a, 0x00000001, 0x0000001d, 0x00000029, 0x0008000c,
    0x0000000a, 0x0000002b, 0x00000001, 0x00000032, 0x0000002a, 0x00000016, 0x00000017, 0x00050051,
    0x0000000a, 0x0000002c, 0x00000024, 0x00000001, 0x00050085, 0x0000000a, 0x0000002d, 0x0000002c,
    0x00000014, 0x0008000c, 0x0000000a, 0x0000002e, 0x00000001, 0x0000002b, 0x0000002d, 0x00000012,
    0x00000013, 0x0006000c, 0x0000000a, 0x0000002f, 0x00000001, 0x0000001e, 0x0000002e, 0x00050085,
    0x0000000a, 0x00000030, 0x0000002f, 0x00000015, 0x0006000c, 0x0000000a, 0x00000031, 0x00000001,
    0x0000001d, 0x00000030, 0x0008000c, 0x0000000a, 0x00000032, 0x00000001, 0x00000032, 0x00000031,
    0x00000016, 0x00000017, 0x00050051, 0x0000000a, 0x00000033, 0x00000024, 0x00000002, 0x00050085,
    0x0000000a, 0x00000034, 0x00000033, 0x00000014, 0x0008000c, 0x0000000a, 0x00000035, 0x00000001,
    0x0000002b, 0x00000034, 0x00000012, 0x00000013, 0x0006000c, 0x0000000a, 0x00000036, 0x00000001,
    0x0000001e, 0x00000035, 0x00050085, 0x0000000a, 0x00000037, 0x00000036, 0x00000015, 0x0006000c,
    0x0000000a, 0x00000038, 0x00000001, 0x0000001d, 0x00000037, 0x0008000c, 0x0000000a, 0x00000039,
    0x00000001, 0x00000032, 0x00000038, 0x00000016, 0x00000017, 0x00060050, 0x0000000c, 0x0000003a,
    0x0000002b, 0x00000032, 0x00000039, 0x0004003d, 0x0000001b, 0x0000003b, 0x00000006, 0x00050057,
    0x0000000d, 0x0000003c, 0x0000003b, 0x0000003a, 0x00050051, 0x0000000a, 0x0000003d, 0x0000003c,
    0x00000000, 0x00050041, 0x00000020, 0x0000003e, 0x00000004, 0x0000000e, 0x0003003e, 0x0000003e,
    0x0000003d, 0x00050051, 0x0000000a, 0x0000003f, 0x0000003c, 0x00000001, 0x00050041, 0x00000020,
    0x00000040, 0x00000004, 0x0000000f, 0x0003003e, 0x00000040, 0x0000003f, 0x00050051, 0x0000000a,
    0x00000041, 0x0000003c, 0x00000002, 0x00050041, 0x00000020, 0x00000042, 0x00000004, 0x00000010,
    0x0003003e, 0x00000042, 0x00000041, 0x00050041, 0x00000020, 0x00000043, 0x00000004, 0x00000011,
    0x0003003e, 0x00000043, 0x00000013, 0x000100fd, 0x00010038,
};
