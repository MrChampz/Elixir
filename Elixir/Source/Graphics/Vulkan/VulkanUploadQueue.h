#pragma once

#include <Engine/Core/Core.h>
#include <Engine/Graphics/SyncPoint.h>
#include <Graphics/Vulkan/VulkanGraphicsLane.h>
#include <Graphics/Vulkan/VulkanTransferLane.h>
#include <Graphics/Vulkan/VulkanUploadTimeline.h>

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
     * once and completes before the upload returns. Work that other threads published before
     * it runs first, except during a frame: that work is submitted after the frame.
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
         * @brief Tell whether a graphics submission may still have to acquire an image.
         *
         * An acquire of the last prepared submission counts, because it returns to the queue
         * when that submission fails.
         *
         * @param image Image handle to look up.
         * @return True when the image has a pending or a prepared acquire.
         */
        bool HasPendingAcquire(VkImage image) const;

        /**
         * @brief Drop the pending acquire of an image that is being destroyed.
         *
         * Call after the GPU completes the commands that use the image. Submissions made
         * before this call can still be acquiring it, so wait for them before destroying it.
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
        VkSemaphore GetSemaphore(EQueueType queue) const;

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
         * @brief Get the graphics function that records a buffer copy.
         * @param upload Destination, range, and the state of the next use.
         * @param staging Buffer that holds the data.
         * @return The function that records the copy.
         */
        static RecordFunction RecordBufferUpload(
            const SBufferUpload& upload,
            const Ref<StagingBuffer>& staging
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
            const Ref<StagingBuffer>& staging
        );

        /**
         * @brief Select the timeline of a queue.
         * @param queue Transfer selects the transfer timeline; others select graphics.
         * @return The timeline.
         */
        const VulkanUploadTimeline& SelectTimeline(EQueueType queue) const;

        const VulkanGraphicsContext& m_GraphicsContext;
        Scope<VulkanStagingPool> m_StagingPool;
        VulkanTransferLane m_TransferLane;
        VulkanGraphicsLane m_GraphicsLane;

        /** Number of threads inside Wait, for a safe shutdown. */
        std::mutex m_WaiterMutex;
        std::condition_variable m_WaitersFinished;
        uint32_t m_WaiterCount = 0;
    };
}
