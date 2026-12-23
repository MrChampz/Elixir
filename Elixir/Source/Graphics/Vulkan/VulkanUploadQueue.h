#pragma once

#include <Engine/Core/Core.h>
#include <Engine/Graphics/SyncPoint.h>

#include <vulkan/vulkan.h>

namespace Elixir
{
    class CommandBuffer;
    class StagingBuffer;
    struct SBufferUpload;
    struct SBufferFill;
    struct SImageUpload;
}

namespace Elixir::Vulkan
{
    class VulkanGraphicsContext;
    class VulkanStagingPool;

    /** Last sync point published on each upload timeline at one moment. */
    struct SUploadSyncPoints
    {
        /** Point on the graphics timeline; already reached when nothing was published. */
        SSyncPoint Graphics = { EQueueType::Graphics, 0 };

        /** Point on the transfer timeline; already reached when nothing was published. */
        SSyncPoint Transfer = { EQueueType::Transfer, 0 };
    };

    /** Work that a graphics submission must run or wait for before its own commands. */
    struct SGraphicsSubmitPrefix
    {
        /**
         * Commands that acquire images from the transfer queue; null when there are none.
         * The caller keeps them alive until the submission completes.
         */
        Ref<CommandBuffer> Acquires;

        /** Transfer timeline value to wait for on the GPU; zero when there is none. */
        uint64_t TransferValue = 0;
    };

    /**
     * @brief Uploads data from any thread on two lanes, each with its own timeline.
     *
     * The transfer lane writes destinations that the GPU does not use. Its own thread
     * records the copies with Vulkan handles only and submits them to the transfer queue. It
     * never reads the state that resources track for barriers.
     *
     * The graphics lane records with the resources' own commands, so only the rendering
     * thread records it. Work published by other threads is submitted between frames and
     * signals the graphics timeline. Work published by the rendering thread is submitted at
     * once and completes before the upload returns.
     *
     * Every graphics submission first waits for the transfer work published before it and
     * acquires the images that the transfer queue released, so later commands can use them.
     */
    class VulkanUploadQueue final
    {
      public:
        using RecordFunction = std::function<void(const Ref<CommandBuffer>&)>;

        /**
         * @brief Create the timelines and start the transfer thread.
         * @param context Graphics context that owns the queues; must outlive this object.
         */
        explicit VulkanUploadQueue(const VulkanGraphicsContext& context);

        /** @brief Stop the transfer thread and release the timelines. */
        ~VulkanUploadQueue();

        VulkanUploadQueue(const VulkanUploadQueue&) = delete;
        VulkanUploadQueue& operator=(const VulkanUploadQueue&) = delete;

        /**
         * @brief Publish a buffer upload.
         * @param upload Destination, data, and the state of the next use.
         * @return The point to wait for, or an invalid point when the upload is rejected.
         */
        SSyncPoint Upload(const SBufferUpload& upload);

        /**
         * @brief Publish a buffer fill.
         * @param fill Destination, range, value, and the state of the next use.
         * @return The point to wait for, or an invalid point when the fill is rejected.
         */
        SSyncPoint Upload(const SBufferFill& fill);

        /**
         * @brief Publish the upload of a new image.
         * @param upload Destination, data, regions, and final layout.
         * @return The point to wait for, or an invalid point when the upload is rejected.
         */
        SSyncPoint Upload(const SImageUpload& upload);

        /**
         * @brief Record commands on the graphics lane and wait until the GPU completes them.
         * @param record Function that records the commands on the rendering thread.
         * @return False when the work is rejected or fails.
         */
        bool Upload(RecordFunction record);

        /**
         * @brief Tell whether the work of a point completed successfully.
         * @param point Point returned by an upload.
         * @return False while the work runs, after it failed, and for an invalid point.
         */
        bool IsComplete(SSyncPoint point) const;

        /**
         * @brief Block until the work of a point completes.
         * @param point Point returned by an upload.
         * @return True when the work completed successfully.
         */
        bool Wait(SSyncPoint point);

        /**
         * @brief Get the last sync point published so far on each timeline.
         * @return Points that every upload published before this call is at or before.
         */
        SUploadSyncPoints GetLastPublishedSyncPoints() const;

        /**
         * @brief Tell whether both timelines reached the given sync points.
         * @param syncPoints Points to compare with the timelines.
         * @return True when both points were signaled, even for failed work.
         */
        bool IsReached(const SUploadSyncPoints& syncPoints) const;

        /**
         * @brief Block the rendering thread until both timelines reach the given points.
         *
         * During a frame, graphics work that is not submitted yet is not waited for.
         *
         * @param syncPoints Points to wait for.
         * @pre Call on the rendering thread.
         */
        void WaitFor(const SUploadSyncPoints& syncPoints);

        /**
         * @brief Submit the pending graphics work.
         * @pre Call on the rendering thread while no frame records.
         */
        void SubmitPending();

        /**
         * @brief Collect the work that the next graphics submission must run first.
         *
         * Wait until the transfer thread submitted everything published so far, then record
         * the image acquires.
         *
         * @return The acquire commands and the transfer value to wait for.
         * @pre Call on the rendering thread.
         */
        SGraphicsSubmitPrefix PrepareGraphicsSubmit();

        /**
         * @brief Queue the last prepared image acquires again after their submission failed.
         *
         * The next graphics submission then acquires those images.
         *
         * @pre Call on the rendering thread, before preparing another submission.
         */
        void RestoreAcquires();

        /**
         * @brief Drop the pending acquire of an image that is being destroyed.
         *
         * Call before the image's release is deferred. An acquire that a submission already
         * recorded is covered by that release.
         *
         * @param image Image handle; a null handle is ignored.
         */
        void ForgetImage(VkImage image);

        /**
         * @brief Reuse a command buffer whose submission completed.
         * @param command Command buffer from this queue; null is ignored.
         * @pre Call on the rendering thread.
         */
        void RecycleCommand(Ref<CommandBuffer> command);

        /**
         * @brief Get the timeline semaphore of a queue.
         * @param queue Graphics or transfer.
         * @return The timeline semaphore.
         */
        VkSemaphore GetTimeline(EQueueType queue) const;

        /**
         * @brief Stop accepting work, submit what is pending, and stop the transfer thread.
         * @pre The rendering thread has completed its queue.
         */
        void Shutdown();

        /**
         * @brief Wait until no thread waits for a point, then release the finished work.
         * @pre Shutdown ran and the GPU is idle, so every submitted point is signaled.
         */
        void ReleaseAfterIdle();

      private:
        /**
         * Timelines start at value 1, so a point with that value is always complete. Uploads
         * that complete before they return use it.
         */
        static constexpr uint64_t COMPLETED_VALUE = 1;
        static constexpr uint64_t FIRST_VALUE = 2;

        /** Kind of work on the transfer lane. */
        enum class ETransferKind : uint8_t
        {
            CopyBuffer,
            FillBuffer,
            CopyImage,
        };

        /** Transfer work described with Vulkan handles only. */
        struct STransferRequest
        {
            ETransferKind Kind = ETransferKind::CopyBuffer;
            VkBuffer Buffer = VK_NULL_HANDLE;
            VkDeviceSize Offset = 0;
            VkDeviceSize Size = 0;
            uint32_t FillValue = 0;
            VkImage Image = VK_NULL_HANDLE;
            VkImageSubresourceRange ImageRange{};
            VkImageLayout FinalLayout = VK_IMAGE_LAYOUT_UNDEFINED;
            std::vector<VkBufferImageCopy> ImageRegions;
            Ref<StagingBuffer> Staging;
        };

        /** Image released by the transfer queue that a graphics submission must acquire. */
        struct SImageAcquire
        {
            VkImage Image = VK_NULL_HANDLE;
            VkImageSubresourceRange Range{};
            VkImageLayout FinalLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        };

        /** Submitted transfer work kept alive until its value is reached. */
        struct STransferBatch
        {
            uint64_t Value = 0;
            VkCommandBuffer Command = VK_NULL_HANDLE;
            std::vector<Ref<StagingBuffer>> Staging;
        };

        /** Graphics work recorded with the resources' own commands. */
        struct SGraphicsRequest
        {
            RecordFunction Record;
            Ref<StagingBuffer> Staging;
        };

        /** Submitted graphics work kept alive until its value is reached. */
        struct SGraphicsBatch
        {
            uint64_t Value = 0;
            std::vector<Ref<CommandBuffer>> Commands;
            std::vector<Ref<StagingBuffer>> Staging;
        };

        /**
         * @brief Publish work on the graphics lane.
         * @param request Commands to record and the staging they read.
         * @return The point of the work, or an invalid point when it is rejected.
         */
        SSyncPoint PublishGraphics(SGraphicsRequest request);

        /**
         * @brief Publish work on the transfer lane.
         * @param request Handles, ranges, and staging of the work.
         * @return The point of the work, or an invalid point when it is rejected.
         */
        SSyncPoint PublishTransfer(STransferRequest request);

        /**
         * @brief Record and submit graphics requests as one batch.
         * @param requests Work to record in order.
         * @param value Graphics value that the batch signals.
         */
        void SubmitGraphics(std::vector<SGraphicsRequest> requests, uint64_t value);

        /**
         * @brief Record graphics work and submit it at once, then wait for the GPU.
         * @param record Function that records the commands.
         * @return A completed point, or an invalid point when the submission fails.
         * @pre Call on the rendering thread.
         */
        SSyncPoint ExecuteGraphicsAndWait(const RecordFunction& record);

        /**
         * @brief Get the graphics function that records a buffer copy.
         * @param upload Destination, range, and the state of the next use.
         * @param staging Buffer that holds the data.
         * @return The function that records the copy.
         */
        static RecordFunction RecordBufferUpload(
            const SBufferUpload& upload,
            Ref<StagingBuffer> staging
        );

        /**
         * @brief Get the graphics function that records a buffer fill.
         * @param fill Destination, range, value, and the state of the next use.
         * @return The function that records the fill.
         */
        static RecordFunction RecordBufferFill(const SBufferFill& fill);

        /**
         * @brief Get the graphics function that records an image upload.
         * @param upload Destination, regions, and final layout.
         * @param staging Buffer that holds the data, or null to only change the layout.
         * @return The function that records the upload.
         */
        static RecordFunction RecordImageUpload(
            const SImageUpload& upload,
            Ref<StagingBuffer> staging
        );

        /**
         * @brief Run graphics work at once on the rendering thread, or publish it.
         * @param record Function that records the commands.
         * @param staging Staging buffer that the commands read; may be null.
         * @return The point of the work, or an invalid point when it is rejected.
         */
        SSyncPoint UploadOnGraphics(RecordFunction record, Ref<StagingBuffer> staging);

        /**
         * @brief Record the acquire barriers of released images.
         * @param acquires Images to acquire on the graphics queue.
         * @return The recorded command buffer.
         */
        Ref<CommandBuffer> RecordAcquires(std::span<const SImageAcquire> acquires);

        /**
         * @brief Run the transfer thread until Shutdown.
         */
        void RunTransferThread();

        /**
         * @brief Record and submit transfer requests as one batch on the transfer thread.
         * @param requests Work to record in order.
         * @param value Transfer value that the batch signals.
         */
        void SubmitTransfer(std::vector<STransferRequest> requests, uint64_t value);

        /**
         * @brief Tell whether two requests write the same bytes of a buffer.
         * @param first First request to compare.
         * @param second Second request to compare.
         * @return True when both write the same buffer and their ranges overlap.
         */
        static bool WritesOverlap(
            const STransferRequest& first,
            const STransferRequest& second
        );

        /**
         * @brief Make later transfer writes wait for the earlier ones on the same queue.
         * @param command Recording command buffer of the transfer family.
         */
        static void RecordTransferWriteBarrier(VkCommandBuffer command);

        /**
         * @brief Record one transfer request.
         * @param command Recording command buffer of the transfer family.
         * @param request Work to record.
         */
        void RecordTransfer(VkCommandBuffer command, const STransferRequest& request) const;

        /**
         * @brief Record a copy from staging memory to a buffer.
         * @param command Recording command buffer of the transfer family.
         * @param request Buffer copy to record.
         */
        static void RecordTransferBufferCopy(
            VkCommandBuffer command,
            const STransferRequest& request
        );

        /**
         * @brief Record a fill of a buffer range.
         * @param command Recording command buffer of the transfer family.
         * @param request Buffer fill to record.
         */
        static void RecordTransferBufferFill(
            VkCommandBuffer command,
            const STransferRequest& request
        );

        /**
         * @brief Record an image copy and hand the image over to the graphics queue.
         * @param command Recording command buffer of the transfer family.
         * @param request Image copy to record.
         */
        void RecordTransferImageCopy(
            VkCommandBuffer command,
            const STransferRequest& request
        ) const;

        /** @brief Get a command buffer of the transfer pool, on the transfer thread. */
        VkCommandBuffer AcquireTransferCommand();

        /**
         * @brief Signal a value from the host after its submission failed.
         *
         * Blocks until the GPU completes the batches submitted before it, so the timeline
         * never passes work that is still running.
         *
         * @param queue Timeline of the value.
         * @param value Value that no submission will signal.
         */
        void FailValue(EQueueType queue, uint64_t value);

        /**
         * @brief Tell whether the work of a point failed.
         * @param point Point to look up.
         * @return True when its submission failed.
         */
        bool IsFailed(SSyncPoint point) const;

        /**
         * @brief Read the current value of a timeline.
         * @param queue Graphics or transfer.
         * @return The last value that the GPU or the host signaled.
         */
        uint64_t GetReachedValue(EQueueType queue) const;

        /**
         * @brief Block until a timeline reaches a value.
         * @param queue Graphics or transfer.
         * @param value Value to wait for.
         * @return True when the wait succeeded.
         */
        bool WaitForValue(EQueueType queue, uint64_t value) const;

        /** @brief Get a reusable primary command buffer on the rendering thread. */
        Ref<CommandBuffer> AcquireGraphicsCommand();

        /** @brief Release graphics batches that the GPU completed, on the rendering thread. */
        void RecycleGraphicsBatches();

        /** @brief Release transfer batches that the GPU completed, on the transfer thread. */
        void RecycleTransferBatches();

        const VulkanGraphicsContext& m_GraphicsContext;
        Scope<VulkanStagingPool> m_StagingPool;

        VkSemaphore m_GraphicsTimeline = VK_NULL_HANDLE;
        VkSemaphore m_TransferTimeline = VK_NULL_HANDLE;

        /** Protects the graphics lane's pending work, open value, and task flag. */
        std::mutex m_GraphicsMutex;
        std::vector<SGraphicsRequest> m_PendingGraphics;
        std::atomic<uint64_t> m_NextGraphicsValue{ FIRST_VALUE };
        uint64_t m_OpenGraphicsValue = 0;
        bool m_IsGraphicsTaskQueued = false;

        /** Highest graphics value submitted; used only by the rendering thread. */
        uint64_t m_SubmittedGraphicsValue = 1;

        /** Used only by the rendering thread. */
        std::vector<SGraphicsBatch> m_GraphicsBatches;
        std::vector<Ref<CommandBuffer>> m_AvailableGraphicsCommands;

        /** Protects the transfer lane's pending work, open value, and thread state. */
        std::mutex m_TransferMutex;
        std::condition_variable m_TransferPublished;
        std::condition_variable m_TransferSubmitted;
        std::vector<STransferRequest> m_PendingTransfer;
        std::atomic<uint64_t> m_NextTransferValue{FIRST_VALUE};
        uint64_t m_OpenTransferValue = 0;
        uint64_t m_SubmittedTransferValue = 1;
        bool m_IsStopping = false;
        bool m_IsTransferThreadStopped = false;

        /** Images that graphics submissions still have to acquire, under m_TransferMutex. */
        std::vector<SImageAcquire> m_PendingAcquires;

        /** Acquires of the last prepared submission, under m_TransferMutex. */
        std::vector<SImageAcquire> m_PreparedAcquires;

        /** Used only by the transfer thread. */
        VkCommandPool m_TransferPool = VK_NULL_HANDLE;
        std::vector<STransferBatch> m_TransferBatches;
        std::vector<VkCommandBuffer> m_AvailableTransferCommands;

        /** Protects the values whose submission failed. */
        mutable std::mutex m_FailedMutex;
        std::vector<SSyncPoint> m_FailedPoints;

        /** Number of threads inside Wait, for a safe shutdown. */
        std::mutex m_WaiterMutex;
        std::condition_variable m_WaitersFinished;
        uint32_t m_WaiterCount = 0;

        std::thread m_TransferThread;
    };
}
