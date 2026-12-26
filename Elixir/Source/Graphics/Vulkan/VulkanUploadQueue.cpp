#include "epch.h"
#include "VulkanUploadQueue.h"

#include <Engine/Graphics/Buffer.h>
#include <Engine/Graphics/Image.h>
#include <Engine/Instrumentation/GraphicsStats.h>
#include <Graphics/Vulkan/Converters.h>
#include <Graphics/Vulkan/Initializers.h>
#include <Graphics/Vulkan/VulkanBuffer.h>
#include <Graphics/Vulkan/VulkanGraphicsContext.h>
#include <Graphics/Vulkan/VulkanImage.h>
#include <Graphics/Vulkan/VulkanStagingPool.h>

namespace Elixir::Vulkan
{
    namespace
    {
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
        m_TransferLane(context, *m_StagingPool),
        m_GraphicsLane(context, *m_StagingPool, m_TransferLane)
    {
        EE_PROFILE_ZONE_SCOPED()

        const bool isReady = m_GraphicsLane.IsValid() && m_TransferLane.IsValid();
        if (isReady)
            m_TransferLane.Start();
    }

    VulkanUploadQueue::~VulkanUploadQueue()
    {
        Shutdown();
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
            return m_GraphicsLane.Upload({ std::move(record), std::move(staging) });
        }

        STransferRequest request;
        request.Kind = ETransferKind::CopyBuffer;
        request.Buffer = destination;
        request.Offset = upload.Offset;
        request.Size = upload.Data.size();
        request.Staging = std::move(staging);

        return m_TransferLane.Publish(std::move(request));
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
            return m_GraphicsLane.Upload({ RecordBufferFill(fill), nullptr });

        STransferRequest request;
        request.Kind = ETransferKind::FillBuffer;
        request.Buffer = destination;
        request.Offset = fill.Offset;
        request.FillValue = fill.Value;

        // A fill to the end of the buffer leaves out an incomplete last value.
        request.Size = size / sizeof(fill.Value) * sizeof(fill.Value);

        return m_TransferLane.Publish(std::move(request));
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
            return m_GraphicsLane.Upload({ std::move(record), std::move(staging) });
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

        return m_TransferLane.Publish(std::move(request));
    }

    bool VulkanUploadQueue::Upload(RecordFunction record)
    {
        EE_PROFILE_ZONE_SCOPED()

        if (!record)
        {
            EE_CORE_ERROR("An upload requires a function that records its commands.")
            return false;
        }

        const auto point = m_GraphicsLane.Upload({ std::move(record), nullptr });
        return Wait(point);
    }

    bool VulkanUploadQueue::IsComplete(const SSyncPoint point) const
    {
        if (!point.IsValid())
            return false;

        const auto& timeline = SelectTimeline(point.Queue);
        return timeline.GetReachedValue() >= point.Value && !timeline.IsFailed(point.Value);
    }

    bool VulkanUploadQueue::Wait(const SSyncPoint point)
    {
        if (!point.IsValid())
            return false;

        {
            std::scoped_lock lock(m_WaiterMutex);
            ++m_WaiterCount;
        }

        const auto& timeline = SelectTimeline(point.Queue);
        bool waited = true;
        const bool isGraphics = point.Queue != EQueueType::Transfer;

        // The rendering thread submits graphics work, so it cannot wait for itself.
        if (isGraphics && m_GraphicsContext.IsRenderThread())
        {
            waited = m_GraphicsLane.EnsureSubmitted(point.Value);
            if (!waited)
                EE_CORE_ERROR("The rendering thread cannot wait for uploads during a frame.")
        }

        if (waited)
        {
            EE_PROFILE_ZONE_SCOPED_NAMED("Wait Upload Timeline")
            const auto start = std::chrono::steady_clock::now();
            waited = timeline.Wait(point.Value);
            GraphicsStats::RecordUploadFenceWait(std::chrono::steady_clock::now() - start);
        }

        {
            std::scoped_lock lock(m_WaiterMutex);
            if (--m_WaiterCount == 0)
                m_WaitersFinished.notify_all();
        }

        return waited && !timeline.IsFailed(point.Value);
    }

    SUploadSyncPoints VulkanUploadQueue::GetLastPublishedSyncPoints() const
    {
        return {
            .Graphics = m_GraphicsLane.GetLastPublishedSyncPoint(),
            .Transfer = m_TransferLane.GetLastPublishedSyncPoint(),
        };
    }

    bool VulkanUploadQueue::IsReached(const SUploadSyncPoints& syncPoints) const
    {
        return m_GraphicsLane.GetTimeline().GetReachedValue() >= syncPoints.Graphics.Value &&
            m_TransferLane.GetTimeline().GetReachedValue() >= syncPoints.Transfer.Value;
    }

    void VulkanUploadQueue::WaitFor(const SUploadSyncPoints& syncPoints)
    {
        EE_PROFILE_ZONE_SCOPED()

        m_TransferLane.GetTimeline().Wait(syncPoints.Transfer.Value);

        // Work published during a frame is submitted after it, so it cannot be waited for.
        if (!m_GraphicsLane.EnsureSubmitted(syncPoints.Graphics.Value))
            return;

        m_GraphicsLane.GetTimeline().Wait(syncPoints.Graphics.Value);
    }

    void VulkanUploadQueue::SubmitPending()
    {
        m_GraphicsLane.SubmitPending();
    }

    SGraphicsSubmitPrefix VulkanUploadQueue::PrepareGraphicsSubmit()
    {
        return m_GraphicsLane.PrepareSubmit();
    }

    void VulkanUploadQueue::RestoreAcquires()
    {
        m_TransferLane.RestoreAcquires();
    }

    bool VulkanUploadQueue::HasPendingAcquire(const VkImage image) const
    {
        return m_TransferLane.HasPendingAcquire(image);
    }

    void VulkanUploadQueue::ForgetImage(const VkImage image)
    {
        m_TransferLane.ForgetImage(image);
    }

    void VulkanUploadQueue::RecycleCommand(Ref<CommandBuffer> command)
    {
        m_GraphicsLane.RecycleCommand(std::move(command));
    }

    VkSemaphore VulkanUploadQueue::GetSemaphore(const EQueueType queue) const
    {
        return SelectTimeline(queue).GetSemaphore();
    }

    void VulkanUploadQueue::Shutdown()
    {
        EE_PROFILE_ZONE_SCOPED()

        m_GraphicsLane.Shutdown();
        m_TransferLane.Shutdown();
    }

    void VulkanUploadQueue::ReleaseAfterIdle()
    {
        {
            std::unique_lock lock(m_WaiterMutex);
            while (m_WaiterCount > 0)
                m_WaitersFinished.wait(lock);
        }

        m_TransferLane.ReleaseAfterIdle();
        m_GraphicsLane.ReleaseAfterIdle();
        m_StagingPool->Clear();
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

    const VulkanUploadTimeline& VulkanUploadQueue::SelectTimeline(const EQueueType queue) const
    {
        return queue == EQueueType::Transfer
            ? m_TransferLane.GetTimeline()
            : m_GraphicsLane.GetTimeline();
    }
}
