// SPDX-License-Identifier: GPL-3.0-or-later
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <vector>
#include <vulkan/vulkan.h>
#define OK(expr)                                                                                                       \
    do {                                                                                                               \
        VkResult r = (expr);                                                                                           \
        if (r != VK_SUCCESS) {                                                                                         \
            fprintf(stderr, "%s: %d\n", #expr, r);                                                                     \
            exit(1);                                                                                                   \
        }                                                                                                              \
    } while (0)
#include "test_volume.h"

// Requires Vulkan 1.3, the validation layer, stream queries and generated queries under discard.
// Uses test_geometry_xfb's output and an empty vertex stage. Run from a scratch directory.
int main(int argc, char **argv) {
    const bool stats = argc == 2 && !std::strcmp(argv[1], "--statistics");
    VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    app.apiVersion = VK_API_VERSION_1_3;
    const char *layer = "VK_LAYER_KHRONOS_validation";
    VkInstanceCreateInfo ci{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    ci.pApplicationInfo = &app;
    ci.enabledLayerCount = 1;
    ci.ppEnabledLayerNames = &layer;
    VkInstance inst;
    OK(vkCreateInstance(&ci, nullptr, &inst));
    VkPhysicalDevice list[16];
    uint32_t count = 16;
    OK(vkEnumeratePhysicalDevices(inst, &count, list));
    if (!count)
        return 1;
    auto gpu = list[0];
    VkPhysicalDeviceProperties props;
    vkGetPhysicalDeviceProperties(gpu, &props);
    puts(props.deviceName);
    uint32_t family = 0;
    uint32_t nq = 32;
    VkQueueFamilyProperties queues[32];
    vkGetPhysicalDeviceQueueFamilyProperties(gpu, &nq, queues);
    while (family < nq && !(queues[family].queueFlags & VK_QUEUE_GRAPHICS_BIT))
        ++family;
    float priority = 1;
    VkDeviceQueueCreateInfo qci{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    qci.queueFamilyIndex = family;
    qci.queueCount = 1;
    qci.pQueuePriorities = &priority;
    VkPhysicalDevicePrimitivesGeneratedQueryFeaturesEXT gen{
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRIMITIVES_GENERATED_QUERY_FEATURES_EXT};
    gen.primitivesGeneratedQuery = gen.primitivesGeneratedQueryWithRasterizerDiscard = 1;
    VkPhysicalDeviceTransformFeedbackFeaturesEXT tf{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TRANSFORM_FEEDBACK_FEATURES_EXT,
                                                    &gen};
    if (stats)
        tf.pNext = nullptr;
    tf.transformFeedback = 1;
    VkPhysicalDeviceDynamicRenderingFeatures rendering{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DYNAMIC_RENDERING_FEATURES,
                                                       &tf, 1};
    const char *ext[] = {"VK_EXT_transform_feedback", "VK_EXT_primitives_generated_query"};
    VkDeviceCreateInfo dc{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, &rendering};
    dc.pQueueCreateInfos = &qci;
    dc.queueCreateInfoCount = 1;
    dc.ppEnabledExtensionNames = ext;
    dc.enabledExtensionCount = stats ? 1 : 2;
    VkPhysicalDeviceFeatures enabled{};
    enabled.geometryShader = 1;
    enabled.pipelineStatisticsQuery = stats;
    dc.pEnabledFeatures = &enabled;
    VkDevice dev;
    OK(vkCreateDevice(gpu, &dc, nullptr, &dev));
    VkQueue queue;
    vkGetDeviceQueue(dev, family, 0, &queue);
#define LOAD(f) auto f = (PFN_##f)vkGetDeviceProcAddr(dev, #f)
    LOAD(vkCmdBeginTransformFeedbackEXT);
    LOAD(vkCmdEndTransformFeedbackEXT);
    LOAD(vkCmdBindTransformFeedbackBuffersEXT);
    LOAD(vkCmdBeginQueryIndexedEXT);
    LOAD(vkCmdEndQueryIndexedEXT);
    VkBufferCreateInfo bc{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bc.size = 512;
    bc.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT |
               VK_BUFFER_USAGE_TRANSFORM_FEEDBACK_BUFFER_BIT_EXT | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT |
               VK_BUFFER_USAGE_TRANSFORM_FEEDBACK_COUNTER_BUFFER_BIT_EXT;
    VkBuffer buf;
    OK(vkCreateBuffer(dev, &bc, nullptr, &buf));
    VkMemoryRequirements mr;
    vkGetBufferMemoryRequirements(dev, buf, &mr);
    VkPhysicalDeviceMemoryProperties mem;
    vkGetPhysicalDeviceMemoryProperties(gpu, &mem);
    VkMemoryAllocateInfo alloc{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    alloc.allocationSize = mr.size;
    uint32_t flags = VK_MEMORY_PROPERTY_HOST_COHERENT_BIT | VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT;
    for (; alloc.memoryTypeIndex < mem.memoryTypeCount; ++alloc.memoryTypeIndex)
        if ((mr.memoryTypeBits & (1u << alloc.memoryTypeIndex)) &&
            (mem.memoryTypes[alloc.memoryTypeIndex].propertyFlags & flags) == flags)
            break;
    VkDeviceMemory memory;
    OK(vkAllocateMemory(dev, &alloc, nullptr, &memory));
    OK(vkBindBufferMemory(dev, buf, memory, 0));
    void *data;
    OK(vkMapMemory(dev, memory, 0, VK_WHOLE_SIZE, 0, &data));
    memset(data, 0xff, 512);
    VkDrawIndirectCommand indirect{2, 1, 0, 0};
    memcpy((char *)data + 384, &indirect, sizeof indirect);
    auto shader = [&](const char *path) {
        std::ifstream in(path, std::ios::binary | std::ios::ate);
        if (!in)
            exit(1);
        std::vector<uint32_t> words(in.tellg() / 4);
        in.seekg(0).read((char *)words.data(), words.size() * 4);
        VkShaderModuleCreateInfo sm{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        sm.codeSize = words.size() * 4;
        sm.pCode = words.data();
        VkShaderModule m;
        OK(vkCreateShaderModule(dev, &sm, nullptr, &m));
        return m;
    };
    VkPipelineShaderStageCreateInfo stages[] = {{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0,
                                                 VK_SHADER_STAGE_VERTEX_BIT, shader("point.spv"), "main"},
                                                {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0,
                                                 VK_SHADER_STAGE_GEOMETRY_BIT, shader("geom.spv"), "main"}};
    VkPipelineLayoutCreateInfo lc{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    VkPipelineLayout layout;
    OK(vkCreatePipelineLayout(dev, &lc, nullptr, &layout));
    VkPipelineVertexInputStateCreateInfo vi{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    VkPipelineInputAssemblyStateCreateInfo ia{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    ia.topology = VK_PRIMITIVE_TOPOLOGY_POINT_LIST;
    VkPipelineRasterizationStateCreateInfo rs{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    rs.rasterizerDiscardEnable = 1;
    rs.lineWidth = 1;
    VkPipelineRenderingCreateInfo pr{VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
    VkGraphicsPipelineCreateInfo pc{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, &pr};
    pc.pStages = stages;
    pc.stageCount = 2;
    pc.pVertexInputState = &vi;
    pc.pInputAssemblyState = &ia;
    pc.pRasterizationState = &rs;
    pc.layout = layout;
    VkPipeline pipe;
    OK(vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &pc, nullptr, &pipe));
    auto pool = [&](VkQueryType type) {
        VkQueryPoolCreateInfo qc{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
        qc.queryCount = 1;
        qc.queryType = type;
        if (type == VK_QUERY_TYPE_PIPELINE_STATISTICS)
            qc.pipelineStatistics = VK_QUERY_PIPELINE_STATISTIC_GEOMETRY_SHADER_PRIMITIVES_BIT;
        VkQueryPool q;
        OK(vkCreateQueryPool(dev, &qc, nullptr, &q));
        return q;
    };
    auto generated = pool(stats ? VK_QUERY_TYPE_PIPELINE_STATISTICS : VK_QUERY_TYPE_PRIMITIVES_GENERATED_EXT),
         stream = pool(VK_QUERY_TYPE_TRANSFORM_FEEDBACK_STREAM_EXT);
    VkCommandPoolCreateInfo cc{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    cc.queueFamilyIndex = family;
    VkCommandPool cp;
    OK(vkCreateCommandPool(dev, &cc, nullptr, &cp));
    VkCommandBufferAllocateInfo ca{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    ca.commandPool = cp;
    ca.commandBufferCount = 1;
    VkCommandBuffer cb;
    OK(vkAllocateCommandBuffers(dev, &ca, &cb));
    bool pass = true;
    for (unsigned frame = 0; frame < 4; ++frame) {
        VkDeviceSize offset = (frame % 2) * 128, size = frame < 2 ? 36 : 48, counter = 320;
        VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        OK(vkBeginCommandBuffer(cb, &begin));
        vkCmdResetQueryPool(cb, generated, 0, 1);
        vkCmdResetQueryPool(cb, stream, 0, 1);
        VkRenderingInfo ri{VK_STRUCTURE_TYPE_RENDERING_INFO};
        ri.renderArea.extent = {1, 1};
        ri.layerCount = 1;
        // A generated window includes one draw outside feedback. For the last two
        // submissions also break rendering, save the byte count, and resume from it.
        const bool split = frame >= 2;
        indirect.vertexCount = split ? 1 : 2;
        memcpy(static_cast<char *>(data) + 384, &indirect, sizeof indirect);
        vkCmdBeginQuery(cb, generated, 0, 0);
        vkCmdBeginRendering(cb, &ri);
        vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
        vkCmdDraw(cb, 1, 1, 0, 0);
        vkCmdEndRendering(cb);
        vkCmdBeginQueryIndexedEXT(cb, stream, 0, 0, 0);
        auto barrier = [&] {
            VkMemoryBarrier dep{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
            dep.srcAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
            dep.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
            vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1, &dep,
                                 0, nullptr, 0, nullptr);
        };
        for (unsigned part = 0; part < (split ? 2u : 1u); ++part) {
            if (part) {
                VkBufferCopy copy{counter, counter + 16, 4};
                barrier();
                vkCmdCopyBuffer(cb, buf, buf, 1, &copy);
                barrier();
                vkCmdFillBuffer(cb, buf, counter, 4, 0);
                barrier();
                std::swap(copy.srcOffset, copy.dstOffset);
                vkCmdCopyBuffer(cb, buf, buf, 1, &copy);
                barrier();
            }
            vkCmdBeginRendering(cb, &ri);
            vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
            vkCmdBindTransformFeedbackBuffersEXT(cb, 0, 1, &buf, &offset, &size);
            if (part)
                vkCmdBeginTransformFeedbackEXT(cb, 0, 1, &buf, &counter);
            else
                vkCmdBeginTransformFeedbackEXT(cb, 0, 0, nullptr, nullptr);
            vkCmdDrawIndirect(cb, buf, 384, 1, sizeof indirect);
            vkCmdEndTransformFeedbackEXT(cb, 0, 1, &buf, &counter);
            vkCmdEndRendering(cb);
        }
        vkCmdEndQueryIndexedEXT(cb, stream, 0, 0);
        vkCmdEndQuery(cb, generated, 0);
        VkMemoryBarrier mb{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        mb.srcAccessMask =
            VK_ACCESS_TRANSFORM_FEEDBACK_WRITE_BIT_EXT | VK_ACCESS_TRANSFORM_FEEDBACK_COUNTER_WRITE_BIT_EXT;
        mb.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
        vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFORM_FEEDBACK_BIT_EXT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &mb, 0,
                             nullptr, 0, nullptr);
        OK(vkEndCommandBuffer(cb));
        VkSubmitInfo sub{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        sub.commandBufferCount = 1;
        sub.pCommandBuffers = &cb;
        OK(vkQueueSubmit(queue, 1, &sub, VK_NULL_HANDLE));
        OK(vkQueueWaitIdle(queue));
        uint64_t g = 0, s[2] = {};
        OK(vkGetQueryPoolResults(dev, generated, 0, 1, 8, &g, 8, VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT));
        OK(vkGetQueryPoolResults(dev, stream, 0, 1, 16, s, 16, VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT));
        uint32_t bytes;
        memcpy(&bytes, (char *)data + counter, 4);
        printf("frame %u generated %llu written %llu needed %llu bytes %u\n", frame, (unsigned long long)g,
               (unsigned long long)s[0], (unsigned long long)s[1], bytes);
        pass &= g == 6 && s[0] == size / 12 && s[1] == 4 && bytes == size;
        float *captured = (float *)((char *)data + offset);
        for (unsigned i = 0; i < size / 12; ++i)
            pass &= captured[3 * i] == float(i % 2) && captured[3 * i + 1] == 0 && captured[3 * i + 2] == 1;
        pass &= ((unsigned char *)data)[offset + size] == 255;
        if (frame > 0)
            pass &= ((float *)((char *)data + 128 - offset))[1] == 42;
        captured[1] = 42;
        OK(vkResetCommandPool(dev, cp, 0));
    }
    pass &= test_volume(dev, queue, cp, cb, buf, data);
    vkDestroyCommandPool(dev, cp, nullptr);
    vkDestroyQueryPool(dev, generated, nullptr);
    vkDestroyQueryPool(dev, stream, nullptr);
    vkDestroyPipeline(dev, pipe, nullptr);
    vkDestroyPipelineLayout(dev, layout, nullptr);
    for (auto &stage : stages)
        vkDestroyShaderModule(dev, stage.module, nullptr);
    vkUnmapMemory(dev, memory);
    vkDestroyBuffer(dev, buf, nullptr);
    vkFreeMemory(dev, memory, nullptr);
    vkDestroyDevice(dev, nullptr);
    vkDestroyInstance(inst, nullptr);
    puts(pass ? "PASS" : "FAIL");
    return !pass;
}
