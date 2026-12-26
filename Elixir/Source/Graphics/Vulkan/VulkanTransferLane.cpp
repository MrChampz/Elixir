#include "epch.h"
#include "VulkanTransferLane.h"

#include <Engine/Graphics/Buffer.h>
#include <Engine/Instrumentation/GraphicsStats.h>
#include <Graphics/Vulkan/Utils.h>
#include <Graphics/Vulkan/VulkanGraphicsContext.h>
#include <Graphics/Vulkan/VulkanStagingPool.h>

namespace Elixir::Vulkan
{
    namespace
    {
        /** Time between checks for completed batches while some are in flight. */
        constexpr auto RECYCLE_INTERVAL = std::chrono::milliseconds(2);
    }

    VulkanTransferLane::VulkanTransferLane(
        const VulkanGraphicsContext& context,
        VulkanStagingPool& stagingPool
    )
      : m_GraphicsContext(context),
        m_StagingPool(stagingPool),
        m_Recorder(context.GetTransferQueueFamily(), context.GetGraphicsQueueFamily()),
        m_Timeline(context.GetDevice())
    {
        EE_PROFILE_ZONE_SCOPED()

        VkCommandPoolCreateInfo poolInfo = {};
        poolInfo.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
        poolInfo.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        poolInfo.queueFamilyIndex = m_GraphicsContext.GetTransferQueueFamily();

        VK_CHECK_RESULT(
            vkCreateCommandPool(
                m_GraphicsContext.GetDevice(),
                &poolInfo,
                nullptr,
                &m_CommandPool
            )
        );
    }

    VulkanTransferLane::~VulkanTransferLane()
    {
        Shutdown();

        if (m_CommandPool != VK_NULL_HANDLE)
            vkDestroyCommandPool(m_GraphicsContext.GetDevice(), m_CommandPool, nullptr);
    }

    bool VulkanTransferLane::IsValid() const
    {
        return m_Timeline.IsValid() && m_CommandPool != VK_NULL_HANDLE;
    }

    void VulkanTransferLane::Start()
    {
        {
            std::scoped_lock lock(m_Mutex);
            m_IsStopping = false;
            m_IsThreadStopped = false;
        }

        m_Thread = std::thread([this] { Run(); });
    }

    SSyncPoint VulkanTransferLane::Publish(STransferRequest request)
    {
        SSyncPoint point;

        {
            std::scoped_lock lock(m_Mutex);
            if (m_IsStopping)
            {
                EE_CORE_ERROR("Could not upload because the upload queue stopped.")
                return {};
            }

            if (m_PendingValue == 0)
                m_PendingValue = m_NextValue.fetch_add(1);

            if (request.Kind == ETransferKind::CopyImage)
            {
                m_PendingAcquires.push_back({
                    .Value = m_PendingValue,
                    .Image = request.Image,
                    .Range = request.ImageRange,
                    .FinalLayout = request.FinalLayout,
                });
            }

            m_Pending.push_back(std::move(request));
            point = { EQueueType::Transfer, m_PendingValue };
        }

        m_Published.notify_one();
        return point;
    }

    SSyncPoint VulkanTransferLane::GetLastPublishedSyncPoint() const
    {
        return { EQueueType::Transfer, m_NextValue.load() - 1 };
    }

    STransferDependencies VulkanTransferLane::PrepareGraphicsSubmit()
    {
        EE_PROFILE_ZONE_SCOPED()

        std::vector<SImageAcquire> acquires;
        uint64_t target = 0;
        {
            std::unique_lock lock(m_Mutex);

            target = m_NextValue.load() - 1;

            acquires.swap(m_PendingAcquires);
            m_PreparedAcquires = acquires;

            // The thread records quickly, so wait for it on the CPU.
            while (m_SubmittedValue < target && !m_IsThreadStopped)
            {
                m_Submitted.wait(lock);
            }
        }

        const bool isSameFamily = m_GraphicsContext.GetTransferQueueFamily() ==
            m_GraphicsContext.GetGraphicsQueueFamily();

        if (isSameFamily)
        {
            // Successful batches already moved their images to the final layout.
            const auto isUploaded = [this](const SImageAcquire& acquire)
            {
                return !m_Timeline.IsFailed(acquire.Value);
            };

            std::erase_if(acquires, isUploaded);
        }

        STransferDependencies dependencies;
        dependencies.Acquires = std::move(acquires);

        if (target > VulkanUploadTimeline::COMPLETED_VALUE)
            dependencies.Value = target;

        return dependencies;
    }

    void VulkanTransferLane::RestoreAcquires()
    {
        std::scoped_lock lock(m_Mutex);
        m_PendingAcquires.insert(
            m_PendingAcquires.begin(),
            m_PreparedAcquires.begin(),
            m_PreparedAcquires.end()
        );
        m_PreparedAcquires.clear();
    }

    bool VulkanTransferLane::HasPendingAcquire(const VkImage image) const
    {
        const auto hasImage = [image](const std::vector<SImageAcquire>& acquires)
        {
            const auto acquire = std::ranges::find(acquires, image, &SImageAcquire::Image);
            return acquire != acquires.end();
        };

        std::scoped_lock lock(m_Mutex);
        return hasImage(m_PendingAcquires) || hasImage(m_PreparedAcquires);
    }

    void VulkanTransferLane::ForgetImage(const VkImage image)
    {
        if (image == VK_NULL_HANDLE) return;

        const auto isSameImage = [image](const SImageAcquire& acquire)
        {
            return acquire.Image == image;
        };

        std::scoped_lock lock(m_Mutex);
        std::erase_if(m_PendingAcquires, isSameImage);
        std::erase_if(m_PreparedAcquires, isSameImage);
    }

    void VulkanTransferLane::Shutdown()
    {
        {
            std::scoped_lock lock(m_Mutex);
            m_IsStopping = true;
        }

        m_Published.notify_all();

        if (m_Thread.joinable())
            m_Thread.join();
    }

    void VulkanTransferLane::ReleaseAfterIdle()
    {
        // Releasing staging buffers queues their destruction with the context.
        for (auto& batch : m_Batches)
        {
            for (auto& staging : batch.Staging)
                m_StagingPool.Recycle(std::move(staging));
        }

        m_Batches.clear();
    }

    void VulkanTransferLane::Run()
    {
        EE_PROFILE_SET_THREAD_NAME("Upload Thread")

        std::unique_lock lock(m_Mutex);
        while (true)
        {
            const auto hasWork = [this]
            {
                return m_IsStopping || !m_Pending.empty();
            };

            if (m_Batches.empty())
                m_Published.wait(lock, hasWork);
            else
                m_Published.wait_for(lock, RECYCLE_INTERVAL, hasWork);

            if (m_Pending.empty())
            {
                if (m_IsStopping)
                    break;

                lock.unlock();
                RecycleBatches();
                lock.lock();

                continue;
            }

            std::vector<STransferRequest> requests;
            requests.swap(m_Pending);

            const auto value = std::exchange(m_PendingValue, 0);
            lock.unlock();

            RecycleBatches();
            Submit(std::move(requests), value);

            lock.lock();
            m_SubmittedValue = value;
            m_Submitted.notify_all();
        }

        m_IsThreadStopped = true;
        m_Submitted.notify_all();
    }

    void VulkanTransferLane::Submit(
        std::vector<STransferRequest> requests,
        const uint64_t value
    )
    {
        EE_PROFILE_ZONE_SCOPED()
        EE_PROFILE_ZONE_VALUE((uint64_t)requests.size())

        SBatch batch;
        batch.Value = value;
        batch.Command = AcquireCommand();

        if (batch.Command == VK_NULL_HANDLE)
        {
            m_Timeline.Fail(value);
            return;
        }

        VkCommandBufferBeginInfo beginInfo = {};
        beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;

        auto result = vkBeginCommandBuffer(batch.Command, &beginInfo);
        if (result == VK_SUCCESS)
        {
            m_Recorder.Record(batch.Command, requests);
            result = vkEndCommandBuffer(batch.Command);
        }

        for (auto& request : requests)
        {
            if (request.Staging)
                batch.Staging.push_back(std::move(request.Staging));
        }

        VkCommandBufferSubmitInfo commandInfo = {};
        commandInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO;
        commandInfo.commandBuffer = batch.Command;

        VkSemaphoreSubmitInfo signal = {};
        signal.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO;
        signal.semaphore = m_Timeline.GetSemaphore();
        signal.value = value;
        signal.stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;

        VkSubmitInfo2 submitInfo = {};
        submitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2;
        submitInfo.commandBufferInfoCount = 1;
        submitInfo.pCommandBufferInfos = &commandInfo;
        submitInfo.signalSemaphoreInfoCount = 1;
        submitInfo.pSignalSemaphoreInfos = &signal;

        if (result == VK_SUCCESS)
        {
            EE_PROFILE_ZONE_SCOPED_NAMED("Transfer Queue Submit")
            std::scoped_lock queueLock(m_GraphicsContext.GetQueueMutex(EQueueType::Transfer));
            result = vkQueueSubmit2(
                m_GraphicsContext.GetTransferQueue(),
                1,
                &submitInfo,
                VK_NULL_HANDLE
            );
        }

        if (result != VK_SUCCESS)
        {
            EE_CORE_ERROR("Transfer upload failed: {0}.", Utils::GetErrorString(result))
            m_Timeline.Fail(value);
        }
        else
        {
            GraphicsStats::RecordUploadSubmit();
        }

        m_Batches.push_back(std::move(batch));
    }

    VkCommandBuffer VulkanTransferLane::AcquireCommand()
    {
        if (!m_AvailableCommands.empty())
        {
            const auto command = m_AvailableCommands.back();
            m_AvailableCommands.pop_back();
            return command;
        }

        VkCommandBufferAllocateInfo allocInfo = {};
        allocInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
        allocInfo.commandPool = m_CommandPool;
        allocInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        allocInfo.commandBufferCount = 1;

        VkCommandBuffer command = VK_NULL_HANDLE;
        const auto result = vkAllocateCommandBuffers(
            m_GraphicsContext.GetDevice(),
            &allocInfo,
            &command
        );

        if (result != VK_SUCCESS)
        {
            EE_CORE_ERROR("Upload command buffer failed: {0}.", Utils::GetErrorString(result))
            return VK_NULL_HANDLE;
        }

        return command;
    }

    void VulkanTransferLane::RecycleBatches()
    {
        const auto reached = m_Timeline.GetReachedValue();
        std::erase_if(m_Batches, [this, reached](SBatch& batch)
        {
            if (batch.Value > reached)
                return false;

            vkResetCommandBuffer(batch.Command, 0);
            m_AvailableCommands.push_back(batch.Command);

            for (auto& staging : batch.Staging)
                m_StagingPool.Recycle(std::move(staging));

            return true;
        });
    }
}
