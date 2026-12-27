#pragma once

#include <Graphics/Vulkan/VulkanCommandBuffer.h>

/**
 * @brief Makes completed transfer writes visible to a mapped readback buffer.
 * @param cmd Command buffer that recorded the readback copies.
 */
inline void MakeCopiesVisibleToHost(const Elixir::Ref<Elixir::CommandBuffer>& cmd)
{
    VkMemoryBarrier barrier{ VK_STRUCTURE_TYPE_MEMORY_BARRIER };
    barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
    vkCmdPipelineBarrier(
        static_cast<Elixir::Vulkan::VulkanCommandBuffer*>(cmd.get())->GetVulkanCommandBuffer(),
        VK_PIPELINE_STAGE_TRANSFER_BIT,
        VK_PIPELINE_STAGE_HOST_BIT,
        0,
        1,
        &barrier,
        0,
        nullptr,
        0,
        nullptr
    );
}
