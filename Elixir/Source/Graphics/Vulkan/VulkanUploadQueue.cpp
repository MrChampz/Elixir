#include "epch.h"
#include "VulkanUploadQueue.h"

#include <Engine/Graphics/Buffer.h>
#include <Engine/Graphics/Image.h>
#include <Engine/Instrumentation/GraphicsStats.h>
#include <Graphics/Vulkan/Converters.h>
#include <Graphics/Vulkan/Initializers.h>
#include <Graphics/Vulkan/Utils.h>
#include <Graphics/Vulkan/VulkanBuffer.h>
#include <Graphics/Vulkan/VulkanCommandBuffer.h>
#include <Graphics/Vulkan/VulkanGraphicsContext.h>
#include <Graphics/Vulkan/VulkanImage.h>
#include <Graphics/Vulkan/VulkanStagingPool.h>

namespace Elixir::Vulkan
{
    namespace
    {
        /** Time between checks for completed transfer batches while some are in flight. */
        constexpr auto TRANSFER_RECYCLE_INTERVAL = std::chrono::milliseconds(2);

        /** Time between attempts of a call that ran out of memory. */
        constexpr auto OUT_OF_MEMORY_RETRY_INTERVAL = std::chrono::milliseconds(10);

        /**
         * @brief Check whether a call failed only because memory ran out.
         * @param result Result of the call.
         */
        bool IsOutOfMemory(const VkResult result)
        {
            return result == VK_ERROR_OUT_OF_HOST_MEMORY ||
                result == VK_ERROR_OUT_OF_DEVICE_MEMORY;
        }

        /**
         * @brief Repeat a timeline call until it no longer runs out of memory.
         *
         * Giving up would leave the timeline behind and block its waiters forever.
         *
         * @tparam TCall Callable that returns a VkResult.
         * @param call Vulkan call to repeat.
         * @return The first result that is not an out-of-memory error.
         */
        template <typename TCall>
        VkResult RetryWhileOutOfMemory(const TCall& call)
        {
            auto result = call();

            if (IsOutOfMemory(result))
                EE_CORE_ERROR("Upload timeline is out of memory. Retrying.")

            while (IsOutOfMemory(result))
            {
                std::this_thread::sleep_for(OUT_OF_MEMORY_RETRY_INTERVAL);
                result = call();
            }

            return result;
        }

        /**
         * @brief Create a timeline semaphore.
         * @param device Device that owns the semaphore.
         * @param initialValue First value of the timeline.
         * @return The semaphore, or a null handle when creation fails.
         */
        VkSemaphore CreateTimeline(const VkDevice device, const uint64_t initialValue)
        {
            VkSemaphoreTypeCreateInfo typeInfo = {};
            typeInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO;
            typeInfo.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE;
            typeInfo.initialValue = initialValue;

            VkSemaphoreCreateInfo info = {};
            info.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
            info.pNext = &typeInfo;

            VkSemaphore semaphore = VK_NULL_HANDLE;

            VK_CHECK_RESULT(
                vkCreateSemaphore(
                    device,
                    &info,
                    nullptr,
                    &semaphore
                )
            );

            return semaphore;
        }

        /**
         * @brief Tell whether an upload can write the image on the transfer queue.
         * @param upload Destination, data, and final layout.
         * @return True for color data that needs no mip generation and has a final layout.
         */
        bool CanUploadOnTransfer(const SImageUpload& upload)
        {
            const bool hasFinalLayout = upload.FinalLayout != EImageLayout::Undefined &&
                upload.FinalLayout != EImageLayout::PreInitialized;

            // A queue without graphics support cannot copy depth or stencil data.
            const bool hasDepthOrStencil = HasAnyFlags(
                upload.Destination->GetAspect(),
                EImageAspect::Depth | EImageAspect::Stencil
            );

            return !upload.Data.empty() &&
                !upload.GenerateMipmaps &&
                hasFinalLayout &&
                !hasDepthOrStencil;
        }
    }

    VulkanUploadQueue::VulkanUploadQueue(const VulkanGraphicsContext& context)
      : m_GraphicsContext(context),
        m_StagingPool(CreateScope<VulkanStagingPool>(context)),
        m_TransferRecorder(
            context.GetTransferQueueFamily(),
            context.GetGraphicsQueueFamily()
        )
    {
        EE_PROFILE_ZONE_SCOPED()

        const auto device = m_GraphicsContext.GetDevice();
        m_GraphicsTimeline = CreateTimeline(device, COMPLETED_VALUE);
        m_TransferTimeline = CreateTimeline(device, COMPLETED_VALUE);

        VkCommandPoolCreateInfo poolInfo = {};
        poolInfo.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
        poolInfo.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        poolInfo.queueFamilyIndex = m_GraphicsContext.GetTransferQueueFamily();

        VK_CHECK_RESULT(
            vkCreateCommandPool(
                device,
                &poolInfo,
                nullptr,
                &m_TransferPool
            )
        );

        const bool isReady = m_GraphicsTimeline != VK_NULL_HANDLE &&
            m_TransferTimeline != VK_NULL_HANDLE &&
            m_TransferPool != VK_NULL_HANDLE;

        if (!isReady)
        {
            m_IsStopping = true;
            m_IsTransferThreadStopped = true;
            return;
        }

        m_TransferThread = std::thread([this] { RunTransferThread(); });
    }

    VulkanUploadQueue::~VulkanUploadQueue()
    {
        Shutdown();

        // The context waits for the device before it destroys this queue.
        m_GraphicsBatches.clear();
        m_AvailableGraphicsCommands.clear();
        m_TransferBatches.clear();
        m_AvailableTransferCommands.clear();
        m_StagingPool->Clear();

        const auto device = m_GraphicsContext.GetDevice();

        if (m_TransferPool != VK_NULL_HANDLE)
            vkDestroyCommandPool(device, m_TransferPool, nullptr);

        if (m_GraphicsTimeline != VK_NULL_HANDLE)
            vkDestroySemaphore(device, m_GraphicsTimeline, nullptr);

        if (m_TransferTimeline != VK_NULL_HANDLE)
            vkDestroySemaphore(device, m_TransferTimeline, nullptr);
    }

    SSyncPoint VulkanUploadQueue::Upload(const SBufferUpload& upload)
    {
        EE_PROFILE_ZONE_SCOPED()
        EE_PROFILE_ZONE_VALUE((uint64_t)upload.Data.size())

        const auto destination = TryToGetVulkanBuffer(upload.Destination);
        if (destination == VK_NULL_HANDLE || upload.Data.empty())
        {
            EE_CORE_ERROR("A buffer upload needs a valid destination and data.")
            return {};
        }

        if (upload.Offset + upload.Data.size() > upload.Destination->GetSize())
        {
            EE_CORE_ERROR("A buffer upload exceeds the size of its destination.")
            return {};
        }

        auto staging = m_StagingPool->Acquire(upload.Data);
        if (!staging) return {};

        if (!upload.IsDestinationUnusedByGPU)
        {
            auto record = RecordBufferUpload(upload, staging);
            return UploadOnGraphics(std::move(record), std::move(staging));
        }

        STransferRequest request;
        request.Kind = ETransferKind::CopyBuffer;
        request.Buffer = destination;
        request.Offset = upload.Offset;
        request.Size = upload.Data.size();
        request.Staging = std::move(staging);

        return PublishTransfer(std::move(request));
    }

    SSyncPoint VulkanUploadQueue::Upload(const SBufferFill& fill)
    {
        EE_PROFILE_ZONE_SCOPED()

        const auto destination = TryToGetVulkanBuffer(fill.Destination);
        if (destination == VK_NULL_HANDLE)
        {
            EE_CORE_ERROR("A buffer fill needs a valid destination.")
            return {};
        }

        const auto bufferSize = fill.Destination->GetSize();
        const auto remaining = bufferSize - std::min(fill.Offset, bufferSize);
        const auto size = fill.Size == 0 ? remaining : fill.Size;

        if (size == 0 || fill.Offset + size > bufferSize || !fill.IsAligned())
        {
            EE_CORE_ERROR("A buffer fill needs an aligned range inside its destination.")
            return {};
        }

        if (!fill.IsDestinationUnusedByGPU)
            return UploadOnGraphics(RecordBufferFill(fill), nullptr);

        STransferRequest request;
        request.Kind = ETransferKind::FillBuffer;
        request.Buffer = destination;
        request.Offset = fill.Offset;
        request.FillValue = fill.Value;

        // A fill to the end of the buffer leaves out an incomplete last value.
        request.Size = size / sizeof(fill.Value) * sizeof(fill.Value);

        return PublishTransfer(std::move(request));
    }

    SSyncPoint VulkanUploadQueue::Upload(const SImageUpload& upload)
    {
        EE_PROFILE_ZONE_SCOPED()
        EE_PROFILE_ZONE_VALUE((uint64_t)upload.Data.size())

        auto* image = const_cast<VulkanImage*>(TryToGetVulkanImage(upload.Destination));
        if (!image || !image->IsValid())
        {
            EE_CORE_ERROR("An image upload needs a valid destination.")
            return {};
        }

        Ref<StagingBuffer> staging;
        if (!upload.Data.empty())
        {
            staging = m_StagingPool->Acquire(upload.Data);
            if (!staging) return {};
        }

        if (!CanUploadOnTransfer(upload))
        {
            auto record = RecordImageUpload(upload, staging);
            return UploadOnGraphics(std::move(record), std::move(staging));
        }

        STransferRequest request;
        request.Kind = ETransferKind::CopyImage;
        request.Image = image->GetVulkanImage();
        request.ImageRange = Initializers::ImageSubresourceRange(image->GetAspect());
        request.FinalLayout = Converters::GetImageLayout(upload.FinalLayout);
        request.Staging = std::move(staging);

        if (upload.Regions.empty())
        {
            SBufferImageCopy region{};
            region.ImageSubresource = { image->GetAspect(), 0, 0, image->GetArrayLayers() };
            region.ImageExtent = image->GetExtent();
            request.ImageRegions.push_back(Converters::GetBufferImageCopy(region));
        }
        else
        {
            request.ImageRegions.reserve(upload.Regions.size());
            for (const auto& region : upload.Regions)
                request.ImageRegions.push_back(Converters::GetBufferImageCopy(region));
        }

        // The image is new, so no recorded command reads its tracked layout yet.
        image->m_Layout = upload.FinalLayout;
        image->m_DescriptorInfo.imageLayout = request.FinalLayout;

        return PublishTransfer(std::move(request));
    }

    bool VulkanUploadQueue::Upload(RecordFunction record)
    {
        EE_PROFILE_ZONE_SCOPED()

        if (!record)
        {
            EE_CORE_ERROR("An upload requires a function that records its commands.")
            return false;
        }

        const auto point = UploadOnGraphics(std::move(record), nullptr);
        return Wait(point);
    }

    bool VulkanUploadQueue::IsComplete(const SSyncPoint point) const
    {
        if (!point.IsValid())
            return false;

        return GetReachedValue(point.Queue) >= point.Value && !IsFailed(point);
    }

    bool VulkanUploadQueue::Wait(const SSyncPoint point)
    {
        if (!point.IsValid())
            return false;

        {
            std::scoped_lock lock(m_WaiterMutex);
            ++m_WaiterCount;
        }

        bool waited = true;
        const bool isGraphics = point.Queue != EQueueType::Transfer;

        if (isGraphics &&
            m_GraphicsContext.IsRenderThread() &&
            point.Value > m_SubmittedGraphicsValue)
        {
            // The rendering thread submits graphics work, so it cannot wait for itself.
            if (m_GraphicsContext.IsFrameRecording())
            {
                EE_CORE_ERROR("The rendering thread cannot wait for uploads during a frame.")
                waited = false;
            }
            else
            {
                SubmitPending();
            }
        }

        if (waited)
        {
            EE_PROFILE_ZONE_SCOPED_NAMED("Wait Upload Timeline")
            const auto start = std::chrono::steady_clock::now();
            waited = WaitForValue(point.Queue, point.Value);
            GraphicsStats::RecordUploadFenceWait(std::chrono::steady_clock::now() - start);
        }

        {
            std::scoped_lock lock(m_WaiterMutex);
            if (--m_WaiterCount == 0)
                m_WaitersFinished.notify_all();
        }

        return waited && !IsFailed(point);
    }

    SUploadSyncPoints VulkanUploadQueue::GetLastPublishedSyncPoints() const
    {
        return {
            .Graphics = { EQueueType::Graphics, m_NextGraphicsValue.load() - 1 },
            .Transfer = { EQueueType::Transfer, m_NextTransferValue.load() - 1 },
        };
    }

    bool VulkanUploadQueue::IsReached(const SUploadSyncPoints& syncPoints) const
    {
        return GetReachedValue(EQueueType::Graphics) >= syncPoints.Graphics.Value &&
            GetReachedValue(EQueueType::Transfer) >= syncPoints.Transfer.Value;
    }

    void VulkanUploadQueue::WaitFor(const SUploadSyncPoints& syncPoints)
    {
        EE_PROFILE_ZONE_SCOPED()

        WaitForValue(EQueueType::Transfer, syncPoints.Transfer.Value);

        // Work published during a frame is submitted after it, so it cannot be waited for.
        if (syncPoints.Graphics.Value > m_SubmittedGraphicsValue)
        {
            if (m_GraphicsContext.IsFrameRecording())
                return;

            SubmitPending();
        }

        WaitForValue(EQueueType::Graphics, syncPoints.Graphics.Value);
    }

    void VulkanUploadQueue::SubmitPending()
    {
        EE_PROFILE_ZONE_SCOPED()
        EE_CORE_ASSERT(
            m_GraphicsContext.IsRenderThread(),
            "Graphics uploads must be submitted on the rendering thread."
        )

        RecycleGraphicsBatches();

        std::vector<SGraphicsRequest> requests;
        uint64_t value = 0;
        {
            std::scoped_lock lock(m_GraphicsMutex);
            requests.swap(m_PendingGraphics);
            value = std::exchange(m_PendingGraphicsBatchValue, 0);
        }

        if (requests.empty())
            return;

        SubmitGraphics(std::move(requests), value);
    }

    SGraphicsSubmitPrefix VulkanUploadQueue::PrepareGraphicsSubmit()
    {
        EE_PROFILE_ZONE_SCOPED()

        std::vector<SImageAcquire> acquires;
        uint64_t target = 0;
        {
            std::unique_lock lock(m_TransferMutex);

            target = m_NextTransferValue.load() - 1;

            acquires.swap(m_PendingAcquires);
            m_PreparedAcquires = acquires;

            // The transfer thread records quickly, so wait for it on the CPU.
            while (m_SubmittedTransferValue < target && !m_IsTransferThreadStopped)
            {
                m_TransferSubmitted.wait(lock);
            }
        }

        SGraphicsSubmitPrefix prefix;
        if (target > COMPLETED_VALUE)
            prefix.TransferValue = target;

        const bool isSameFamily = m_GraphicsContext.GetTransferQueueFamily() ==
            m_GraphicsContext.GetGraphicsQueueFamily();

        if (isSameFamily)
        {
            // Successful batches already moved their images to the final layout.
            const auto isUploaded = [this](const SImageAcquire& acquire)
            {
                return !IsFailed({ EQueueType::Transfer, acquire.Value });
            };

            std::erase_if(acquires, isUploaded);
        }

        if (!acquires.empty())
            prefix.Acquires = RecordAcquires(acquires);

        return prefix;
    }

    void VulkanUploadQueue::RestoreAcquires()
    {
        std::scoped_lock lock(m_TransferMutex);
        m_PendingAcquires.insert(
            m_PendingAcquires.begin(),
            m_PreparedAcquires.begin(),
            m_PreparedAcquires.end()
        );
        m_PreparedAcquires.clear();
    }

    bool VulkanUploadQueue::HasPendingAcquire(const VkImage image) const
    {
        const auto hasImage = [image](const std::vector<SImageAcquire>& acquires)
        {
            const auto acquire = std::ranges::find(acquires, image, &SImageAcquire::Image);
            return acquire != acquires.end();
        };

        std::scoped_lock lock(m_TransferMutex);
        return hasImage(m_PendingAcquires) || hasImage(m_PreparedAcquires);
    }

    void VulkanUploadQueue::ForgetImage(const VkImage image)
    {
        if (image == VK_NULL_HANDLE) return;

        const auto isSameImage = [image](const SImageAcquire& acquire)
        {
            return acquire.Image == image;
        };

        std::scoped_lock lock(m_TransferMutex);
        std::erase_if(m_PendingAcquires, isSameImage);
        std::erase_if(m_PreparedAcquires, isSameImage);
    }

    void VulkanUploadQueue::RecycleCommand(Ref<CommandBuffer> command)
    {
        if (!command) return;

        command->Reset();
        m_AvailableGraphicsCommands.push_back(std::move(command));
    }

    VkSemaphore VulkanUploadQueue::GetTimeline(const EQueueType queue) const
    {
        return queue == EQueueType::Transfer
            ? m_TransferTimeline
            : m_GraphicsTimeline;
    }

    void VulkanUploadQueue::Shutdown()
    {
        EE_PROFILE_ZONE_SCOPED()

        {
            std::scoped_lock lock(m_GraphicsMutex);
            EE_CORE_ASSERT(
                m_PendingGraphics.empty(),
                "Graphics uploads remained after the rendering thread stopped."
            )
        }

        {
            std::scoped_lock lock(m_TransferMutex);
            m_IsStopping = true;
        }

        m_TransferPublished.notify_all();

        if (m_TransferThread.joinable())
            m_TransferThread.join();
    }

    void VulkanUploadQueue::ReleaseAfterIdle()
    {
        {
            std::unique_lock lock(m_WaiterMutex);
            while (m_WaiterCount > 0)
                m_WaitersFinished.wait(lock);
        }

        // Releasing staging buffers queues their destruction with the context.
        for (auto& batch : m_TransferBatches)
        {
            for (auto& staging : batch.Staging)
                m_StagingPool->Recycle(std::move(staging));
        }

        m_TransferBatches.clear();

        RecycleGraphicsBatches();
        m_StagingPool->Clear();
    }

    SSyncPoint VulkanUploadQueue::PublishGraphics(SGraphicsRequest request)
    {
        std::scoped_lock lock(m_GraphicsMutex);

        // A queued task that has not started yet also submits this request.
        if (!m_IsGraphicsTaskQueued)
        {
            m_IsGraphicsTaskQueued = m_GraphicsContext.EnqueueRenderTask([this]
            {
                {
                    std::scoped_lock taskLock(m_GraphicsMutex);
                    m_IsGraphicsTaskQueued = false;
                }

                SubmitPending();
            });

            if (!m_IsGraphicsTaskQueued)
            {
                EE_CORE_ERROR("Could not upload because the rendering thread stopped.")
                return {};
            }
        }

        if (m_PendingGraphicsBatchValue == 0)
            m_PendingGraphicsBatchValue = m_NextGraphicsValue.fetch_add(1);

        m_PendingGraphics.push_back(std::move(request));

        return { EQueueType::Graphics, m_PendingGraphicsBatchValue };
    }

    SSyncPoint VulkanUploadQueue::PublishTransfer(STransferRequest request)
    {
        SSyncPoint point;

        {
            std::scoped_lock lock(m_TransferMutex);
            if (m_IsStopping)
            {
                EE_CORE_ERROR("Could not upload because the upload queue stopped.")
                return {};
            }

            if (m_PendingTransferBatchValue == 0)
                m_PendingTransferBatchValue = m_NextTransferValue.fetch_add(1);

            if (request.Kind == ETransferKind::CopyImage)
            {
                m_PendingAcquires.push_back({
                    .Value = m_PendingTransferBatchValue,
                    .Image = request.Image,
                    .Range = request.ImageRange,
                    .FinalLayout = request.FinalLayout,
                });
            }

            m_PendingTransfer.push_back(std::move(request));
            point = { EQueueType::Transfer, m_PendingTransferBatchValue };
        }

        m_TransferPublished.notify_one();
        return point;
    }

    void VulkanUploadQueue::SubmitGraphics(
        std::vector<SGraphicsRequest> requests,
        const uint64_t value
    )
    {
        EE_PROFILE_ZONE_SCOPED()
        EE_PROFILE_ZONE_VALUE((uint64_t)requests.size())

        SGraphicsBatch batch;
        batch.Value = value;

        const auto command = AcquireGraphicsCommand();
        command->Begin();

        m_IsRecordingGraphicsBatch = true;

        for (auto& request : requests)
        {
            request.Record(command);
            if (request.Staging)
                batch.Staging.push_back(std::move(request.Staging));
        }

        m_IsRecordingGraphicsBatch = false;
        command->End();

        auto prefix = PrepareGraphicsSubmit();
        if (prefix.Acquires)
            batch.Commands.push_back(prefix.Acquires);

        batch.Commands.push_back(command);

        VkSemaphoreSubmitInfo signal = {};
        signal.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO;
        signal.semaphore = m_GraphicsTimeline;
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

        m_SubmittedGraphicsValue = value;

        if (result != VK_SUCCESS)
        {
            EE_CORE_ERROR("Graphics upload submit failed: {0}.", Utils::GetErrorString(result))
            FailValue(EQueueType::Graphics, value);
        }
        else
        {
            GraphicsStats::RecordUploadSubmit();
        }

        m_GraphicsBatches.push_back(std::move(batch));
    }

    SSyncPoint VulkanUploadQueue::ExecuteGraphicsAndWait(const RecordFunction& record)
    {
        EE_PROFILE_ZONE_SCOPED()

        // Keep the publication order. During a frame, the pending uploads would record the
        // resource states of frame commands that are not submitted yet. While a batch
        // records, a later batch would signal the timeline before it.
        if (!m_GraphicsContext.IsFrameRecording() && !m_IsRecordingGraphicsBatch)
            SubmitPending();

        const auto command = AcquireGraphicsCommand();

        command->Begin();
        record(command);
        command->End();

        const auto vulkanCommand = std::static_pointer_cast<VulkanCommandBuffer>(command)
            ->GetVulkanCommandBuffer();
        const bool submitted = m_GraphicsContext.SubmitGraphicsAndWait(vulkanCommand);
        RecycleCommand(command);

        if (!submitted)
            return {};

        return { EQueueType::Graphics, COMPLETED_VALUE };
    }

    VulkanUploadQueue::RecordFunction VulkanUploadQueue::RecordBufferUpload(
        const SBufferUpload& upload,
        Ref<StagingBuffer> staging
    )
    {
        auto record = [upload, staging](const Ref<CommandBuffer>& cmd)
        {
            SBufferCopy region{};
            region.DstOffset = upload.Offset;
            region.Size = upload.Data.size();

            auto* destination = upload.Destination;
            destination->Barrier(
                cmd,
                EPipelineStage::Transfer,
                EPipelineAccess::TransferWrite
            );
            cmd->CopyBuffer(staging, destination, { &region, 1 });

            if (upload.FinalStage != EPipelineStage::None)
                destination->Barrier(cmd, upload.FinalStage, upload.FinalAccess);
        };

        return record;
    }

    VulkanUploadQueue::RecordFunction VulkanUploadQueue::RecordBufferFill(
        const SBufferFill& fill
    )
    {
        auto record = [fill](const Ref<CommandBuffer>& cmd)
        {
            auto* destination = fill.Destination;
            destination->Barrier(
                cmd,
                EPipelineStage::Transfer,
                EPipelineAccess::TransferWrite
            );

            destination->Fill(cmd, fill.Value, fill.Offset, fill.Size);

            if (fill.FinalStage != EPipelineStage::None)
                destination->Barrier(cmd, fill.FinalStage, fill.FinalAccess);
        };

        return record;
    }

    VulkanUploadQueue::RecordFunction VulkanUploadQueue::RecordImageUpload(
        const SImageUpload& upload,
        Ref<StagingBuffer> staging
    )
    {
        std::vector regions(upload.Regions.begin(), upload.Regions.end());
        auto* image = const_cast<VulkanImage*>(TryToGetVulkanImage(upload.Destination));
        const auto finalLayout = upload.FinalLayout;
        const bool generateMipmaps = upload.GenerateMipmaps && image->GetMipLevels() > 1;

        auto record = [image, staging, regions, finalLayout, generateMipmaps](
            const Ref<CommandBuffer>& cmd
        ) mutable
        {
            if (staging)
            {
                image->Transition(cmd.get(), EImageLayout::TransferDst);
                image->CopyFrom(cmd.get(), staging.get(), regions);
            }

            if (generateMipmaps)
                image->GenerateMipmaps(cmd.get(), finalLayout);
            else
                image->Transition(cmd.get(), finalLayout);
        };

        return record;
    }

    SSyncPoint VulkanUploadQueue::UploadOnGraphics(
        RecordFunction record,
        Ref<StagingBuffer> staging
    )
    {
        if (m_GraphicsContext.IsRenderThread())
        {
            const auto point = ExecuteGraphicsAndWait(record);
            m_StagingPool->Recycle(std::move(staging));
            return point;
        }

        return PublishGraphics({
            std::move(record),
            std::move(staging)
        });
    }

    Ref<CommandBuffer> VulkanUploadQueue::RecordAcquires(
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

            if (IsFailed({ EQueueType::Transfer, acquire.Value }))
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

        const auto command = AcquireGraphicsCommand();
        command->Begin();

        const auto vulkanCommand = std::static_pointer_cast<VulkanCommandBuffer>(command)
            ->GetVulkanCommandBuffer();

        vkCmdPipelineBarrier2(vulkanCommand, &dependency);
        command->End();

        return command;
    }

    void VulkanUploadQueue::RunTransferThread()
    {
        EE_PROFILE_SET_THREAD_NAME("Upload Thread")

        std::unique_lock lock(m_TransferMutex);
        while (true)
        {
            const auto hasWork = [this]
            {
                return m_IsStopping || !m_PendingTransfer.empty();
            };

            if (m_TransferBatches.empty())
                m_TransferPublished.wait(lock, hasWork);
            else
                m_TransferPublished.wait_for(lock, TRANSFER_RECYCLE_INTERVAL, hasWork);

            if (m_PendingTransfer.empty())
            {
                if (m_IsStopping)
                    break;

                lock.unlock();
                RecycleTransferBatches();
                lock.lock();

                continue;
            }

            std::vector<STransferRequest> requests;
            requests.swap(m_PendingTransfer);

            const auto value = std::exchange(m_PendingTransferBatchValue, 0);
            lock.unlock();

            RecycleTransferBatches();
            SubmitTransfer(std::move(requests), value);

            lock.lock();
            m_SubmittedTransferValue = value;
            m_TransferSubmitted.notify_all();
        }

        m_IsTransferThreadStopped = true;
        m_TransferSubmitted.notify_all();
    }

    void VulkanUploadQueue::SubmitTransfer(
        std::vector<STransferRequest> requests,
        const uint64_t value
    )
    {
        EE_PROFILE_ZONE_SCOPED()
        EE_PROFILE_ZONE_VALUE((uint64_t)requests.size())

        STransferBatch batch;
        batch.Value = value;
        batch.Command = AcquireTransferCommand();

        if (batch.Command == VK_NULL_HANDLE)
        {
            FailValue(EQueueType::Transfer, value);
            return;
        }

        VkCommandBufferBeginInfo beginInfo = {};
        beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;

        auto result = vkBeginCommandBuffer(batch.Command, &beginInfo);
        if (result == VK_SUCCESS)
        {
            m_TransferRecorder.Record(batch.Command, requests);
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
        signal.semaphore = m_TransferTimeline;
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
            FailValue(EQueueType::Transfer, value);
        }
        else
        {
            GraphicsStats::RecordUploadSubmit();
        }

        m_TransferBatches.push_back(std::move(batch));
    }

    VkCommandBuffer VulkanUploadQueue::AcquireTransferCommand()
    {
        if (!m_AvailableTransferCommands.empty())
        {
            const auto command = m_AvailableTransferCommands.back();
            m_AvailableTransferCommands.pop_back();
            return command;
        }

        VkCommandBufferAllocateInfo allocInfo = {};
        allocInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
        allocInfo.commandPool = m_TransferPool;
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

    void VulkanUploadQueue::FailValue(const EQueueType queue, const uint64_t value)
    {
        {
            std::scoped_lock lock(m_FailedMutex);
            m_FailedPoints.push_back({ queue, value });
        }

        // Earlier batches still run, and reaching this value would mark them as complete.
        if (!WaitForValue(queue, value - 1))
        {
            // Without the earlier batches, the timeline cannot advance safely.
            EE_CORE_ERROR("Could not skip a failed upload on its timeline.")
            return;
        }

        // Signal from the host so waiters and later submissions do not wait forever.
        VkSemaphoreSignalInfo signalInfo = {};
        signalInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SIGNAL_INFO;
        signalInfo.semaphore = GetTimeline(queue);
        signalInfo.value = value;

        const auto device = m_GraphicsContext.GetDevice();
        const auto result = RetryWhileOutOfMemory([device, &signalInfo]
        {
            return vkSignalSemaphore(device, &signalInfo);
        });

        if (result != VK_SUCCESS)
            EE_CORE_ERROR("Upload timeline signal failed: {0}.", Utils::GetErrorString(result))
    }

    bool VulkanUploadQueue::IsFailed(const SSyncPoint point) const
    {
        const auto timeline = point.Queue == EQueueType::Transfer
            ? EQueueType::Transfer
            : EQueueType::Graphics;

        std::scoped_lock lock(m_FailedMutex);
        for (const auto& failed : m_FailedPoints)
        {
            if (failed.Queue == timeline && failed.Value == point.Value)
                return true;
        }

        return false;
    }

    uint64_t VulkanUploadQueue::GetReachedValue(const EQueueType queue) const
    {
        uint64_t value = 0;
        const auto result = vkGetSemaphoreCounterValue(
            m_GraphicsContext.GetDevice(),
            GetTimeline(queue),
            &value
        );

        if (result != VK_SUCCESS)
        {
            EE_CORE_ERROR("Upload timeline read failed: {0}.", Utils::GetErrorString(result))
            return 0;
        }

        return value;
    }

    bool VulkanUploadQueue::WaitForValue(const EQueueType queue, const uint64_t value) const
    {
        if (value <= COMPLETED_VALUE)
            return true;

        const auto timeline = GetTimeline(queue);

        VkSemaphoreWaitInfo waitInfo = {};
        waitInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO;
        waitInfo.semaphoreCount = 1;
        waitInfo.pSemaphores = &timeline;
        waitInfo.pValues = &value;

        const auto device = m_GraphicsContext.GetDevice();
        const auto result = RetryWhileOutOfMemory([device, &waitInfo]
        {
            return vkWaitSemaphores(device, &waitInfo, UINT64_MAX);
        });

        if (result != VK_SUCCESS)
        {
            EE_CORE_ERROR("Upload wait failed: {0}.", Utils::GetErrorString(result))
            return false;
        }

        return true;
    }

    Ref<CommandBuffer> VulkanUploadQueue::AcquireGraphicsCommand()
    {
        if (m_AvailableGraphicsCommands.empty())
            return m_GraphicsContext.GetUploadCommandBuffer();

        auto command = std::move(m_AvailableGraphicsCommands.back());
        m_AvailableGraphicsCommands.pop_back();
        return command;
    }

    void VulkanUploadQueue::RecycleGraphicsBatches()
    {
        const auto reached = GetReachedValue(EQueueType::Graphics);
        std::erase_if(m_GraphicsBatches, [this, reached](SGraphicsBatch& batch)
        {
            if (batch.Value > reached)
                return false;

            for (auto& command : batch.Commands)
                RecycleCommand(std::move(command));

            for (auto& staging : batch.Staging)
                m_StagingPool->Recycle(std::move(staging));

            return true;
        });
    }

    void VulkanUploadQueue::RecycleTransferBatches()
    {
        const auto reached = GetReachedValue(EQueueType::Transfer);
        std::erase_if(m_TransferBatches, [this, reached](STransferBatch& batch)
        {
            if (batch.Value > reached)
                return false;

            vkResetCommandBuffer(batch.Command, 0);
            m_AvailableTransferCommands.push_back(batch.Command);

            for (auto& staging : batch.Staging)
                m_StagingPool->Recycle(std::move(staging));

            return true;
        });
    }
}
