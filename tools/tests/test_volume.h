// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "nvn_view_range.h"

// Use the Vulkan probe's validation-enabled graphics queue and 512-byte coherent readback buffer.
static bool test_volume(VkDevice dev, VkQueue queue, VkCommandPool cp, VkCommandBuffer cb, VkBuffer buf, void *mapped) {
    using namespace nxrt::nvn::be::gpu;
    static_assert(target_layers(false, 1, 4, 2) == 4);
    static_assert(target_layers(true, 4, 1, 1) == 2);
    static_assert(!valid_layer_range(2, 1, 2) && !valid_layer_range(2, UINT32_MAX, 2));
    VkImageCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ci.flags = VK_IMAGE_CREATE_2D_ARRAY_COMPATIBLE_BIT;
    ci.imageType = VK_IMAGE_TYPE_3D;
    ci.format = VK_FORMAT_R8G8B8A8_UINT;
    ci.extent = {4, 4, 4};
    ci.mipLevels = 2;
    ci.arrayLayers = 1;
    ci.samples = VK_SAMPLE_COUNT_1_BIT;
    ci.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    VkImage img;
    OK(vkCreateImage(dev, &ci, nullptr, &img));
    VkMemoryRequirements mr;
    vkGetImageMemoryRequirements(dev, img, &mr);
    VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    ai.allocationSize = mr.size;
    while (!(mr.memoryTypeBits & (1u << ai.memoryTypeIndex)))
        ++ai.memoryTypeIndex;
    VkDeviceMemory memory;
    OK(vkAllocateMemory(dev, &ai, nullptr, &memory));
    OK(vkBindImageMemory(dev, img, memory, 0));
    auto view = [&](uint32_t mip, uint32_t first, uint32_t count) {
        if (!valid_layer_range(target_layers(true, ci.extent.depth, 1, mip), first, count))
            std::abort();
        VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        vi.image = img;
        vi.format = ci.format;
        vi.viewType = count == 1 ? VK_IMAGE_VIEW_TYPE_2D : VK_IMAGE_VIEW_TYPE_2D_ARRAY;
        vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, mip, 1, first, count};
        VkImageView result;
        OK(vkCreateImageView(dev, &vi, nullptr, &result));
        return result;
    };
    VkImageView base = view(0, 0, 4), mip = view(1, 0, 2), slice = view(1, 1, 1);
    VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
    auto transition = [&](VkImageLayout next) {
        VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        barrier.image = img;
        barrier.oldLayout = layout;
        barrier.newLayout = next;
        barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.srcAccessMask =
            layout == VK_IMAGE_LAYOUT_UNDEFINED ? 0 : VK_ACCESS_MEMORY_WRITE_BIT | VK_ACCESS_MEMORY_READ_BIT;
        barrier.dstAccessMask = VK_ACCESS_MEMORY_WRITE_BIT | VK_ACCESS_MEMORY_READ_BIT;
        barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 2, 0, VK_REMAINING_ARRAY_LAYERS};
        vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr,
                             0, nullptr, 1, &barrier);
        layout = next;
    };
    auto clear = [&](VkImageView v, uint32_t level, uint32_t layers, uint32_t value) {
        transition(VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
        VkRenderingAttachmentInfo color{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
        color.imageView = v;
        color.imageLayout = layout;
        color.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        VkRenderingInfo ri{VK_STRUCTURE_TYPE_RENDERING_INFO};
        ri.renderArea.extent = {mip_size(4, level), mip_size(4, level)};
        ri.layerCount = layers;
        ri.colorAttachmentCount = 1;
        ri.pColorAttachments = &color;
        vkCmdBeginRendering(cb, &ri);
        VkClearAttachment att{VK_IMAGE_ASPECT_COLOR_BIT};
        att.clearValue.color.uint32[0] = value;
        VkClearRect rect{ri.renderArea, 0, layers};
        vkCmdClearAttachments(cb, 1, &att, 1, &rect);
        vkCmdEndRendering(cb);
    };
    bool pass = true;
    for (unsigned frame = 0; frame < 2; ++frame) {
        VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        OK(vkBeginCommandBuffer(cb, &begin));
        if (!frame) {
            clear(base, 0, 4, 11);
            clear(mip, 1, 2, 22);
        }
        clear(slice, 1, 1, 33 + frame);
        transition(VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
        VkBufferImageCopy copy[2]{};
        for (unsigned i = 0; i < 2; ++i) {
            copy[i].bufferOffset = i * 256;
            copy[i].imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, i, 0, 1};
            const auto size = mip_size(4, i);
            copy[i].imageExtent = {size, size, size};
        }
        vkCmdCopyImageToBuffer(cb, img, layout, buf, 2, copy);
        VkMemoryBarrier mb{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        mb.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        mb.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
        vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &mb, 0, nullptr, 0,
                             nullptr);
        OK(vkEndCommandBuffer(cb));
        VkSubmitInfo sub{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        sub.commandBufferCount = 1;
        sub.pCommandBuffers = &cb;
        OK(vkQueueSubmit(queue, 1, &sub, VK_NULL_HANDLE));
        OK(vkQueueWaitIdle(queue));
        for (unsigned i = 0; i < 72; ++i)
            pass &= static_cast<unsigned char *>(mapped)[4 * i] == (i < 64 ? 11 : i < 68 ? 22 : 33 + frame);
        OK(vkResetCommandPool(dev, cp, 0));
    }
    for (auto v : {base, mip, slice})
        vkDestroyImageView(dev, v, nullptr);
    vkDestroyImage(dev, img, nullptr);
    vkFreeMemory(dev, memory, nullptr);
    puts(pass ? "volume PASS" : "volume FAIL");
    return pass;
}
