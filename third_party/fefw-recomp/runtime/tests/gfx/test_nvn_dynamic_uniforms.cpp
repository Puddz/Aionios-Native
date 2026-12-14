// SPDX-License-Identifier: GPL-3.0-or-later
#include "nvn_dynamic_uniforms.h"
#include "test_framework.h"

NXTEST_GROUP(gfx_nvn_dynamic_uniforms)

using namespace nxrt::nvn::be::gpu;

namespace {
VkDescriptorSetLayoutBinding uniform(uint32_t binding) {
    return {binding, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_VERTEX_BIT, nullptr};
}
}

NXTEST(dynamic_offsets_follow_binding_numbers_not_stage_order) {
    std::vector<VkDescriptorSetLayoutBinding> bindings{uniform(9), uniform(0), uniform(4), uniform(2)};
    bindings[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    DynamicUniforms plan;
    plan.configure(bindings, 3);
    CHECK_EQ(plan.count, 3u);
    CHECK_EQ(plan.rank[0], 2u);
    CHECK_EQ(plan.rank[2], 1u);
    CHECK_EQ(plan.rank[3], 0u);
    CHECK_EQ(bindings[1].descriptorType, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER);
    CHECK_EQ(bindings[2].descriptorType, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC);
}

NXTEST(ineligible_layouts_keep_all_original_types) {
    for (unsigned scenario = 0; scenario < 4; ++scenario) {
        std::vector<VkDescriptorSetLayoutBinding> bindings{uniform(0), uniform(1)};
        if (scenario == 1) bindings[1].descriptorCount = 2;
        if (scenario == 2) bindings[1].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
        if (scenario == 3) bindings.resize(DynamicUniforms::capacity + 1, uniform(3));
        DynamicUniforms plan;
        plan.configure(bindings, scenario == 0 ? 1 : 32);
        CHECK_EQ(plan.count, 0u);
        CHECK_EQ(bindings[0].descriptorType, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER);
    }
}

NXTEST(large_offsets_and_whole_size_preserve_the_effective_range) {
    const VkDeviceSize address = (5ull << 32) + 768;
    VkDescriptorBufferInfo info{VK_NULL_HANDLE, address, 512};
    auto offset = DynamicUniforms::split(info);
    CHECK_EQ(offset, 768u);
    CHECK_EQ(info.offset + offset, address);
    CHECK_EQ(info.range, 512u);
    info = {VK_NULL_HANDLE, address, VK_WHOLE_SIZE};
    CHECK_EQ(DynamicUniforms::split(info), 0u);
    CHECK_EQ(info.offset, address);
}

NXTEST(rebind_when_only_a_dynamic_offset_changes) {
    BoundUniformOffsets bound;
    uint32_t offsets[] = {256, 512, 0};
    CHECK(bound.update(offsets, 3));
    CHECK(!bound.update(offsets, 3));
    offsets[2] = 1024;
    CHECK(bound.update(offsets, 3));
    CHECK(!bound.update(offsets, 3));
    offsets[2] = 0;
    CHECK(bound.update(offsets, 3));
    CHECK(!bound.update(nullptr, 0));
}
