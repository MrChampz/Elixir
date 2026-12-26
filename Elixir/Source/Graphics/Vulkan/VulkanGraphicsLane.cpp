#include "epch.h"
#include "VulkanGraphicsLane.h"

#include <Engine/Graphics/Buffer.h>
#include <Engine/Instrumentation/GraphicsStats.h>
#include <Graphics/Vulkan/Utils.h>
#include <Graphics/Vulkan/VulkanCommandBuffer.h>
#include <Graphics/Vulkan/VulkanGraphicsContext.h>
#include <Graphics/Vulkan/VulkanStagingPool.h>
#include <Graphics/Vulkan/VulkanTransferLane.h>

namespace Elixir::Vulkan
{
    VulkanGraphicsLane::VulkanGraphicsLane(
        const VulkanGraphicsContext& context,
        VulkanStagingPool& stagingPool,
        VulkanTransferLane& transferLane
    )
      : m_GraphicsContext(context),
        m_StagingPool(stagingPool),
        m_TransferLane(transferLane),
        m_Timeline(context.GetDevice()) {}

    SSyncPoint VulkanGraphicsLane::Upload(SGraphicsRequest request)
    {
        if (m_GraphicsContext.IsRenderThread())
        {
            const auto point = ExecuteAndWait(request);
            m_StagingPool.Recycle(std::move(request.Staging));
            return point;
        }

        return Publish(std::move(request));
    }

    SSyncPoint VulkanGraphicsLane::GetLastPublishedSyncPoint() const
    {
        return { EQueueType::Graphics, m_NextValue.load() - 1 };
    }

    bool VulkanGraphicsLane::EnsureSubmitted(const uint64_t value)
    {
        if (value <= m_SubmittedValue)
            return true;

        if (m_GraphicsContext.IsFrameRecording())
            return false;

        SubmitPending();
        return true;
    }

    void VulkanGraphicsLane::SubmitPending()
    {
        EE_PROFILE_ZONE_SCOPED()
        EE_CORE_ASSERT(
            m_GraphicsContext.IsRenderThread(),
            "Graphics uploads must be submitted on the rendering thread."
        )

        RecycleBatches();

        std::vector<SGraphicsRequest> requests;
        uint64_t value = 0;
        {
            std::scoped_lock lock(m_Mutex);
            requests.swap(m_Pending);
            value = std::exchange(m_PendingValue, 0);
        }

        if (requests.empty())
            return;

        Submit(std::move(requests), value);
    }

    SGraphicsSubmitPrefix VulkanGraphicsLane::PrepareSubmit()
    {
        EE_PROFILE_ZONE_SCOPED()

        const auto dependencies = m_TransferLane.PrepareGraphicsSubmit();

        SGraphicsSubmitPrefix prefix;
        prefix.TransferValue = dependencies.Value;

        if (!dependencies.Acquires.empty())
            prefix.Acquires = RecordAcquires(dependencies.Acquires);

        return prefix;
    }

    void VulkanGraphicsLane::RecycleCommand(Ref<CommandBuffer> command)
    {
        if (!command) return;

        command->Reset();
        m_AvailableCommands.push_back(std::move(command));
    }

    void VulkanGraphicsLane::Shutdown()
    {
        std::scoped_lock lock(m_Mutex);
        EE_CORE_ASSERT(
            m_Pending.empty(),
            "Graphics uploads remained after the rendering thread stopped."
        )
    }

    void VulkanGraphicsLane::ReleaseAfterIdle()
    {
        RecycleBatches();
    }

    SSyncPoint VulkanGraphicsLane::Publish(SGraphicsRequest request)
    {
        std::scoped_lock lock(m_Mutex);

        // A queued task that has not started yet also submits this request.
        if (!m_IsTaskQueued)
        {
            m_IsTaskQueued = m_GraphicsContext.EnqueueRenderTask([this]
            {
                {
                    std::scoped_lock taskLock(m_Mutex);
                    m_IsTaskQueued = false;
                }

                SubmitPending();
            });

            if (!m_IsTaskQueued)
            {
                EE_CORE_ERROR("Could not upload because the rendering thread stopped.")
                return {};
            }
        }

        if (m_PendingValue == 0)
            m_PendingValue = m_NextValue.fetch_add(1);

        m_Pending.push_back(std::move(request));

        return { EQueueType::Graphics, m_PendingValue };
    }

    SSyncPoint VulkanGraphicsLane::ExecuteAndWait(const SGraphicsRequest& request)
    {
        EE_PROFILE_ZONE_SCOPED()

        // Keep the publication order. During a frame, the pending uploads would record the
        // resource states of frame commands that are not submitted yet. While a batch
        // records, a later batch would signal the timeline before it.
        if (!m_GraphicsContext.IsFrameRecording() && !m_IsRecordingBatch)
            SubmitPending();

        const auto command = AcquireCommand();

        command->Begin();
        request.Record(command);
        command->End();

        const auto vulkanCommand = std::static_pointer_cast<VulkanCommandBuffer>(command)
            ->GetVulkanCommandBuffer();
        const bool submitted = m_GraphicsContext.SubmitGraphicsAndWait(vulkanCommand);
        RecycleCommand(command);

        if (!submitted)
            return {};

        return { EQueueType::Graphics, VulkanUploadTimeline::COMPLETED_VALUE };
    }

    void VulkanGraphicsLane::Submit(
        std::vector<SGraphicsRequest> requests,
        const uint64_t value
    )
    {
        EE_PROFILE_ZONE_SCOPED()
        EE_PROFILE_ZONE_VALUE((uint64_t)requests.size())

        SBatch batch;
        batch.Value = value;

        const auto command = AcquireCommand();
        command->Begin();

        m_IsRecordingBatch = true;

        for (auto& request : requests)
        {
            request.Record(command);
            if (request.Staging)
                batch.Staging.push_back(std::move(request.Staging));
        }

        m_IsRecordingBatch = false;
        command->End();

        auto prefix = PrepareSubmit();
        if (prefix.Acquires)
            batch.Commands.push_back(prefix.Acquires);

        batch.Commands.push_back(command);

        VkSemaphoreSubmitInfo signal = {};
        signal.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO;
        signal.semaphore = m_Timeline.GetSemaphore();
        signal.value = value;
        signal.stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;

        const auto vulkanCommand = std::static_pointer_cast<VulkanCommandBuffer>(command)
            ->GetVulkanCommandBuffer();
        const auto result = m_GraphicsContext.SubmitToGraphicsQueue(
            prefix,
            { &vulkanCommand, 1 },
            {},
            { &signal, 1 },
            VK_NULL_HANDLE
        );

        m_SubmittedValue = value;

        if (result != VK_SUCCESS)
        {
            EE_CORE_ERROR("Graphics upload submit failed: {0}.", Utils::GetErrorString(result))
            m_Timeline.Fail(value);
        }
        else
        {
            GraphicsStats::RecordUploadSubmit();
        }

        m_Batches.push_back(std::move(batch));
    }

    Ref<CommandBuffer> VulkanGraphicsLane::RecordAcquires(
        const std::span<const SImageAcquire> acquires
    )
    {
        EE_PROFILE_ZONE_SCOPED()

        std::vector<VkImageMemoryBarrier2> barriers;
        barriers.reserve(acquires.size());

        for (const auto& acquire : acquires)
        {
            VkImageMemoryBarrier2 barrier = {};
            barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
            barrier.srcStageMask = VK_PIPELINE_STAGE_2_NONE;
            barrier.srcAccessMask = VK_ACCESS_2_NONE;
            barrier.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
            barrier.dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
            barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
            barrier.newLayout = acquire.FinalLayout;
            barrier.srcQueueFamilyIndex = m_GraphicsContext.GetTransferQueueFamily();
            barrier.dstQueueFamilyIndex = m_GraphicsContext.GetGraphicsQueueFamily();
            barrier.image = acquire.Image;
            barrier.subresourceRange = acquire.Range;

            if (m_TransferLane.GetTimeline().IsFailed(acquire.Value))
            {
                // The transfer queue never owned the image, so only set its layout.
                barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
                barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            }

            barriers.push_back(barrier);
        }

        VkDependencyInfo dependency = {};
        dependency.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
        dependency.imageMemoryBarrierCount = (uint32_t)barriers.size();
        dependency.pImageMemoryBarriers = barriers.data();

        const auto command = AcquireCommand();
        command->Begin();

        const auto vulkanCommand = std::static_pointer_cast<VulkanCommandBuffer>(command)
            ->GetVulkanCommandBuffer();

        vkCmdPipelineBarrier2(vulkanCommand, &dependency);
        command->End();

        return command;
    }

    Ref<CommandBuffer> VulkanGraphicsLane::AcquireCommand()
    {
        if (m_AvailableCommands.empty())
            return m_GraphicsContext.GetPrimaryCommandBuffer();

        auto command = std::move(m_AvailableCommands.back());
        m_AvailableCommands.pop_back();
        return command;
    }

    void VulkanGraphicsLane::RecycleBatches()
    {
        const auto reached = m_Timeline.GetReachedValue();
        std::erase_if(m_Batches, [this, reached](SBatch& batch)
        {
            if (batch.Value > reached)
                return false;

            for (auto& command : batch.Commands)
                RecycleCommand(std::move(command));

            for (auto& staging : batch.Staging)
                m_StagingPool.Recycle(std::move(staging));

            return true;
        });
    }
}
