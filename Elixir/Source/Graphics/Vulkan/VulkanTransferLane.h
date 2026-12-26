#pragma once

#include <Engine/Core/Core.h>
#include <Engine/Graphics/SyncPoint.h>
#include <Graphics/Vulkan/VulkanTransferRecorder.h>
#include <Graphics/Vulkan/VulkanUploadTimeline.h>

#include <vulkan/vulkan.h>

namespace Elixir { class StagingBuffer; }

namespace Elixir::Vulkan
{
    class VulkanGraphicsContext;
    class VulkanStagingPool;

    /**
     * @brief Uploaded image that a graphics submission must acquire before using it.
     *
     * When the queue families differ, the transfer queue releases the image after the copy.
     * The graphics queue must then run a matching barrier, the acquire, to own the image. If
     * the upload failed, the barrier only sets the layout.
     */
    struct SImageAcquire
    {
        /** Transfer timeline value of the batch that uploads the image. */
        uint64_t Value = 0;

        /** Image to acquire. This struct does not own it. */
        VkImage Image = VK_NULL_HANDLE;

        /** Part of the image to acquire; the same part that the transfer queue released. */
        VkImageSubresourceRange Range{};

        /** Layout of the image after the acquire; the same layout that the release set. */
        VkImageLayout FinalLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    };

    /** Transfer work that a graphics submission must wait for and images it must acquire. */
    struct STransferDependencies
    {
        /** Images that need a barrier on the graphics queue. */
        std::vector<SImageAcquire> Acquires;

        /** Transfer timeline value to wait for on the GPU; zero when there is none. */
        uint64_t Value = 0;
    };

    /**
     * @brief Writes destinations that the GPU does not use, on the transfer queue.
     *
     * Any thread publishes work. The lane's own thread records it with Vulkan handles only
     * and submits it. It never reads the state that resources track for barriers.
     *
     * The lane also remembers the images that the transfer queue released, until a graphics
     * submission acquires them.
     */
    class VulkanTransferLane final
    {
      public:
        /**
         * @brief Create the timeline and the command pool. The lane rejects work until Start.
         * @param context Graphics context that owns the queues; must outlive this object.
         * @param stagingPool Pool that receives the used staging buffers; must outlive this
         * object.
         */
        VulkanTransferLane(
            const VulkanGraphicsContext& context,
            VulkanStagingPool& stagingPool
        );

        /**
         * @brief Stop the thread and release the command pool and the timeline.
         * @pre The GPU completed every submission of this lane.
         */
        ~VulkanTransferLane();

        VulkanTransferLane(const VulkanTransferLane&) = delete;
        VulkanTransferLane& operator=(const VulkanTransferLane&) = delete;

        /**
         * @brief Tell whether the Vulkan objects of the lane were created.
         * @return False when the lane cannot start.
         */
        bool IsValid() const;

        /**
         * @brief Start the thread and accept work.
         * @pre The lane is valid, and Start was not called before.
         */
        void Start();

        /**
         * @brief Publish work.
         * @param request Handles, ranges, and staging of the work.
         * @return The point of the work, or an invalid point when it is rejected.
         */
        SSyncPoint Publish(STransferRequest request);

        /**
         * @brief Get the last sync point published so far.
         * @return A point that all work published before this call is at or before.
         */
        SSyncPoint GetLastPublishedSyncPoint() const;

        /**
         * @brief Collect what the next graphics submission depends on.
         *
         * Wait until the thread submitted everything published so far. The returned acquires
         * leave the pending ones, but RestoreAcquires can queue them again.
         *
         * @return The images to acquire and the transfer value to wait for.
         * @pre Call on the rendering thread.
         */
        STransferDependencies PrepareGraphicsSubmit();

        /**
         * @brief Queue the last prepared image acquires again after their submission failed.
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
         * @param image Image handle; a null handle is ignored.
         */
        void ForgetImage(VkImage image);

        /** @brief Stop accepting work, submit what is pending, and stop the thread. */
        void Shutdown();

        /**
         * @brief Release the finished work.
         * @pre Shutdown ran and the GPU is idle.
         */
        void ReleaseAfterIdle();

        /**
         * @brief Get the timeline that the batches signal.
         * @return The transfer timeline.
         */
        const VulkanUploadTimeline& GetTimeline() const { return m_Timeline; }

      private:
        /** Submitted work kept alive until its value is reached. */
        struct SBatch
        {
            uint64_t Value = 0;
            VkCommandBuffer Command = VK_NULL_HANDLE;
            std::vector<Ref<StagingBuffer>> Staging;
        };

        /** @brief Run the thread until Shutdown. */
        void Run();

        /**
         * @brief Record and submit requests as one batch, on the lane's thread.
         * @param requests Work to record in order.
         * @param value Value that the batch signals.
         */
        void Submit(std::vector<STransferRequest> requests, uint64_t value);

        /** @brief Get a command buffer of the pool, on the lane's thread. */
        VkCommandBuffer AcquireCommand();

        /** @brief Release batches that the GPU completed, on the lane's thread. */
        void RecycleBatches();

        const VulkanGraphicsContext& m_GraphicsContext;
        VulkanStagingPool& m_StagingPool;
        VulkanTransferRecorder m_Recorder;
        VulkanUploadTimeline m_Timeline;

        /** Protects the pending batch, the acquires, and the thread state. */
        mutable std::mutex m_Mutex;
        std::condition_variable m_Published;
        std::condition_variable m_Submitted;
        std::vector<STransferRequest> m_Pending;
        std::atomic<uint64_t> m_NextValue{ VulkanUploadTimeline::FIRST_VALUE };
        uint64_t m_PendingValue = 0;
        uint64_t m_SubmittedValue = VulkanUploadTimeline::COMPLETED_VALUE;

        /** Both are true until Start, so the lane rejects work and nothing waits for it. */
        bool m_IsStopping = true;
        bool m_IsThreadStopped = true;

        /** Images that graphics submissions still have to acquire, under m_Mutex. */
        std::vector<SImageAcquire> m_PendingAcquires;

        /** Acquires of the last prepared submission, under m_Mutex. */
        std::vector<SImageAcquire> m_PreparedAcquires;

        /** Used only by the lane's thread. */
        VkCommandPool m_CommandPool = VK_NULL_HANDLE;
        std::vector<SBatch> m_Batches;
        std::vector<VkCommandBuffer> m_AvailableCommands;

        std::thread m_Thread;
    };
}
