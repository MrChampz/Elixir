#pragma once

#include <Engine/Core/Core.h>
#include <Engine/Graphics/SyncPoint.h>
#include <Graphics/Vulkan/VulkanUploadTimeline.h>

#include <vulkan/vulkan.h>

namespace Elixir
{
    class CommandBuffer;
    class StagingBuffer;
}

namespace Elixir::Vulkan
{
    class VulkanGraphicsContext;
    class VulkanStagingPool;
    class VulkanTransferLane;
    struct SImageAcquire;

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

    /** Graphics work recorded with the resources' own commands. */
    struct SGraphicsRequest
    {
        /** Function that records the commands on the rendering thread. */
        std::function<void(const Ref<CommandBuffer>&)> Record;

        /** Staging buffer that the commands read; null when they read none. */
        Ref<StagingBuffer> Staging;
    };

    /**
     * @brief Writes destinations that the GPU may use, on the graphics queue.
     *
     * The work records with the resources' own commands, so only the rendering thread
     * records it. Work published by other threads is submitted between frames and signals
     * the timeline. Work of the rendering thread is submitted at once.
     *
     * Every submission first waits for the transfer work published before it and acquires
     * the images that the transfer queue released.
     */
    class VulkanGraphicsLane final
    {
      public:
        /**
         * @brief Create the timeline.
         * @param context Graphics context that owns the queues; must outlive this object.
         * @param stagingPool Pool that receives the used staging buffers; must outlive this
         * object.
         * @param transferLane Lane whose work the submissions wait for; must outlive this
         * object.
         */
        VulkanGraphicsLane(
            const VulkanGraphicsContext& context,
            VulkanStagingPool& stagingPool,
            VulkanTransferLane& transferLane
        );

        /**
         * @brief Release the command buffers and the timeline.
         * @pre The GPU completed every submission of this lane.
         */
        ~VulkanGraphicsLane() = default;

        VulkanGraphicsLane(const VulkanGraphicsLane&) = delete;
        VulkanGraphicsLane& operator=(const VulkanGraphicsLane&) = delete;

        /**
         * @brief Tell whether the timeline was created.
         * @return False when the lane cannot be used.
         */
        bool IsValid() const { return m_Timeline.IsValid(); }

        /**
         * @brief Run work at once on the rendering thread, or publish it from other threads.
         * @param request Commands to record and the staging they read.
         * @return The point of the work, or an invalid point when it is rejected.
         */
        SSyncPoint Upload(SGraphicsRequest request);

        /**
         * @brief Get the last sync point published so far.
         * @return A point that all work published before this call is at or before.
         */
        SSyncPoint GetLastPublishedSyncPoint() const;

        /**
         * @brief Submit pending work until a value is submitted.
         *
         * Work published during a frame is submitted after it, so this fails during a frame
         * when the value is still pending.
         *
         * @param value Value that the caller is about to wait for.
         * @return False when the value cannot be submitted yet.
         * @pre Call on the rendering thread.
         */
        bool EnsureSubmitted(uint64_t value);

        /**
         * @brief Submit the pending work.
         * @pre Call on the rendering thread while no frame records.
         */
        void SubmitPending();

        /**
         * @brief Collect the work that the next graphics submission must run first.
         *
         * Wait until the transfer lane submitted everything published so far, then record
         * the image acquires.
         *
         * @return The acquire commands and the transfer value to wait for.
         * @pre Call on the rendering thread.
         */
        SGraphicsSubmitPrefix PrepareSubmit();

        /**
         * @brief Reuse a command buffer whose submission completed.
         * @param command Command buffer from this lane; null is ignored.
         * @pre Call on the rendering thread.
         */
        void RecycleCommand(Ref<CommandBuffer> command);

        /**
         * @brief Check that no work is pending.
         * @pre The rendering thread has completed its queue.
         */
        void Shutdown();

        /**
         * @brief Release the finished work.
         * @pre Shutdown ran and the GPU is idle, so every submitted value is signaled.
         */
        void ReleaseAfterIdle();

        /**
         * @brief Get the timeline that the batches signal.
         * @return The graphics timeline.
         */
        const VulkanUploadTimeline& GetTimeline() const { return m_Timeline; }

      private:
        /** Submitted work kept alive until its value is reached. */
        struct SBatch
        {
            uint64_t Value = 0;
            std::vector<Ref<CommandBuffer>> Commands;
            std::vector<Ref<StagingBuffer>> Staging;
        };

        /**
         * @brief Publish work for the rendering thread.
         * @param request Commands to record and the staging they read.
         * @return The point of the work, or an invalid point when it is rejected.
         */
        SSyncPoint Publish(SGraphicsRequest request);

        /**
         * @brief Record work and submit it at once, then wait for the GPU.
         *
         * Outside a frame, submit the pending work first to keep the publication order.
         *
         * @param request Commands to record and the staging they read.
         * @return A completed point, or an invalid point when the submission fails.
         * @pre Call on the rendering thread.
         */
        SSyncPoint ExecuteAndWait(const SGraphicsRequest& request);

        /**
         * @brief Record and submit requests as one batch.
         * @param requests Work to record in order.
         * @param value Value that the batch signals.
         */
        void Submit(std::vector<SGraphicsRequest> requests, uint64_t value);

        /**
         * @brief Record the acquire barriers of released images.
         * @param acquires Images to acquire on the graphics queue.
         * @return The recorded command buffer.
         */
        Ref<CommandBuffer> RecordAcquires(std::span<const SImageAcquire> acquires);

        /** @brief Get a reusable primary command buffer on the rendering thread. */
        Ref<CommandBuffer> AcquireCommand();

        /** @brief Release batches that the GPU completed, on the rendering thread. */
        void RecycleBatches();

        const VulkanGraphicsContext& m_GraphicsContext;
        VulkanStagingPool& m_StagingPool;
        VulkanTransferLane& m_TransferLane;
        VulkanUploadTimeline m_Timeline;

        /** Protects the pending batch and the task flag. */
        std::mutex m_Mutex;
        std::vector<SGraphicsRequest> m_Pending;
        std::atomic<uint64_t> m_NextValue{ VulkanUploadTimeline::FIRST_VALUE };
        uint64_t m_PendingValue = 0;
        bool m_IsTaskQueued = false;

        /** Highest value submitted; used only by the rendering thread. */
        uint64_t m_SubmittedValue = VulkanUploadTimeline::COMPLETED_VALUE;

        /** True while a published batch records; used only by the rendering thread. */
        bool m_IsRecordingBatch = false;

        /** Used only by the rendering thread. */
        std::vector<SBatch> m_Batches;
        std::vector<Ref<CommandBuffer>> m_AvailableCommands;
    };
}
