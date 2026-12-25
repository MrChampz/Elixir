#include "epch.h"
#include "VulkanTransferRecorder.h"

#include <Graphics/Vulkan/VulkanBuffer.h>

namespace Elixir::Vulkan
{
    namespace
    {
        /** Byte ranges of one buffer, from the start of each range to its end. */
        using ByteRanges = std::map<VkDeviceSize, VkDeviceSize>;
    }

    VulkanTransferRecorder::VulkanTransferRecorder(
        const uint32_t transferFamily,
        const uint32_t graphicsFamily
    ) : m_TransferFamily(transferFamily),
        m_GraphicsFamily(graphicsFamily) {}

    void VulkanTransferRecorder::Record(
        const VkCommandBuffer command,
        const std::span<const STransferRequest> requests
    ) const
    {
        // Earlier batches can still be writing the same buffers.
        RecordWriteBarrier(command);

        RecordBufferWrites(command, requests);

        for (const auto& request : requests)
        {
            if (request.Kind == ETransferKind::CopyImage)
                RecordImageCopy(command, request);
        }
    }

    std::vector<SBufferWrite> VulkanTransferRecorder::ResolveBufferWrites(
        const std::span<const STransferRequest> requests
    )
    {
        EE_PROFILE_ZONE_SCOPED()

        std::vector<SBufferWrite> writes;
        writes.reserve(requests.size());

        // Ranges that later requests write, without overlaps.
        std::unordered_map<VkBuffer, ByteRanges> writtenRanges;

        for (size_t index = requests.size(); index-- > 0;)
        {
            const auto& request = requests[index];
            if (request.Buffer == VK_NULL_HANDLE || request.Size == 0)
                continue;

            auto& ranges = writtenRanges[request.Buffer];
            auto start = request.Offset;
            auto end = request.Offset + request.Size;
            auto unwrittenEnd = end;

            // Walk back from the end, and merge every range that this request touches.
            auto next = ranges.upper_bound(end);
            while (next != ranges.begin())
            {
                const auto range = std::prev(next);
                if (range->second < start)
                    break;

                if (range->second < unwrittenEnd)
                {
                    writes.push_back({
                        index,
                        range->second,
                        unwrittenEnd - range->second
                    });
                }

                unwrittenEnd = std::min(unwrittenEnd, range->first);
                start = std::min(start, range->first);
                end = std::max(end, range->second);
                next = ranges.erase(range);
            }

            if (request.Offset < unwrittenEnd)
            {
                writes.push_back({
                    index,
                    request.Offset,
                    unwrittenEnd - request.Offset
                });
            }

            ranges.emplace_hint(next, start, end);
        }

        std::ranges::reverse(writes);
        return writes;
    }

    void VulkanTransferRecorder::RecordBufferWrites(
        const VkCommandBuffer command,
        const std::span<const STransferRequest> requests
    )
    {
        const auto writes = ResolveBufferWrites(requests);

        // Record the fills first because they can cover bytes that the copies replace.
        for (const auto kind : { ETransferKind::FillBuffer, ETransferKind::CopyBuffer })
        {
            for (size_t first = 0; first < writes.size();)
            {
                const auto index = writes[first].Request;

                size_t last = first + 1;
                while (last < writes.size() && writes[last].Request == index)
                    ++last;

                const auto& request = requests[index];
                const auto requestWrites = std::span(writes).subspan(first, last - first);
                first = last;

                if (request.Kind != kind)
                    continue;

                if (kind == ETransferKind::FillBuffer)
                    RecordBufferFill(command, request, requestWrites);
                else
                    RecordBufferCopy(command, request, requestWrites);
            }
        }
    }

    void VulkanTransferRecorder::RecordWriteBarrier(const VkCommandBuffer command)
    {
        VkMemoryBarrier2 barrier = {};
        barrier.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2;
        barrier.srcStageMask = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
        barrier.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
        barrier.dstStageMask = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
        barrier.dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;

        VkDependencyInfo dependency = {};
        dependency.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
        dependency.memoryBarrierCount = 1;
        dependency.pMemoryBarriers = &barrier;

        vkCmdPipelineBarrier2(command, &dependency);
    }

    void VulkanTransferRecorder::RecordBufferCopy(
        const VkCommandBuffer command,
        const STransferRequest& request,
        const std::span<const SBufferWrite> writes
    )
    {
        std::vector<VkBufferCopy> regions;
        regions.reserve(writes.size());

        for (const auto& write : writes)
        {
            VkBufferCopy region = {};
            region.srcOffset = write.Offset - request.Offset;
            region.dstOffset = write.Offset;
            region.size = write.Size;

            regions.push_back(region);
        }

        const auto source = TryToGetVulkanBuffer(request.Staging.get());
        vkCmdCopyBuffer(
            command,
            source,
            request.Buffer,
            (uint32_t)regions.size(),
            regions.data()
        );
    }

    void VulkanTransferRecorder::RecordBufferFill(
        const VkCommandBuffer command,
        const STransferRequest& request,
        const std::span<const SBufferWrite> writes
    )
    {
        // Vulkan fills whole 4-byte values, but a later copy can start or end inside one.
        constexpr VkDeviceSize alignment = 4;
        const auto start = writes.front().Offset / alignment * alignment;
        const auto writtenEnd = writes.back().Offset + writes.back().Size;
        const auto end = (writtenEnd + alignment - 1) / alignment * alignment;

        vkCmdFillBuffer(command, request.Buffer, start, end - start, request.FillValue);

        // One command covers all the ranges, so it can also cover bytes of later requests.
        const bool coversLaterWrites = writes.size() > 1 ||
            start != writes.front().Offset ||
            end != writtenEnd;

        if (coversLaterWrites)
            RecordWriteBarrier(command);
    }

    void VulkanTransferRecorder::RecordImageCopy(
        const VkCommandBuffer command,
        const STransferRequest& request
    ) const
    {
        VkImageMemoryBarrier2 barrier = {};
        barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
        barrier.srcStageMask = VK_PIPELINE_STAGE_2_NONE;
        barrier.srcAccessMask = VK_ACCESS_2_NONE;
        barrier.dstStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
        barrier.dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
        barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.image = request.Image;
        barrier.subresourceRange = request.ImageRange;

        VkDependencyInfo dependency = {};
        dependency.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
        dependency.imageMemoryBarrierCount = 1;
        dependency.pImageMemoryBarriers = &barrier;

        vkCmdPipelineBarrier2(command, &dependency);

        const auto source = TryToGetVulkanBuffer(request.Staging.get());
        vkCmdCopyBufferToImage(
            command,
            source,
            request.Image,
            VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            (uint32_t)request.ImageRegions.size(),
            request.ImageRegions.data()
        );

        barrier.srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
        barrier.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
        barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        barrier.newLayout = request.FinalLayout;

        if (m_TransferFamily == m_GraphicsFamily)
        {
            // The graphics queue waits for this batch, so make the copy visible.
            barrier.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
            barrier.dstAccessMask =
                VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
        }
        else
        {
            // Release the image; the next graphics submission acquires it.
            barrier.dstStageMask = VK_PIPELINE_STAGE_2_NONE;
            barrier.dstAccessMask = VK_ACCESS_2_NONE;
            barrier.srcQueueFamilyIndex = m_TransferFamily;
            barrier.dstQueueFamilyIndex = m_GraphicsFamily;
        }

        vkCmdPipelineBarrier2(command, &dependency);
    }
}
