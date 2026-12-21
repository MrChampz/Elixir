#pragma once

#include <Engine/Core/Core.h>

#include <chrono>
#include <cstddef>
#include <cstdint>

namespace Elixir
{
    /**
     * Totals of graphics work recorded since the process started.
     *
     * Every counter only grows, except MaxRenderQueueDepth. Compare two snapshots to measure
     * an interval.
     */
    struct SGraphicsStats
    {
        /** Number of frames that reached the swapchain. */
        uint64_t FramesPresented = 0;

        /** Number of frame command buffers submitted to the graphics queue. */
        uint64_t FrameSubmits = 0;

        /** Number of upload command buffers submitted and waited for. */
        uint64_t UploadSubmits = 0;

        /** Number of staging buffers created. */
        uint64_t StagingBuffers = 0;

        /** Total size of the staging buffers created, in bytes. */
        uint64_t StagingBytes = 0;

        /** Total time the rendering thread waited on frame fences, in nanoseconds. */
        uint64_t FrameFenceWaitNanoseconds = 0;

        /** Total time callers waited on upload fences, in nanoseconds. */
        uint64_t UploadFenceWaitNanoseconds = 0;

        /** Largest render queue depth seen since the last reset. */
        uint32_t MaxRenderQueueDepth = 0;
    };

    /**
     * Counters for uploads, submits, fence waits, and frames.
     *
     * The counters are always compiled, so tests and benchmarks can read them in every build.
     * All functions are thread-safe. When profiling is enabled, PublishFrame also sends the
     * values of each frame to the profiler as plots.
     */
    class ELIXIR_API GraphicsStats final
    {
      public:
        GraphicsStats() = delete;

        /** @brief Count one frame command buffer submitted to the graphics queue. */
        static void RecordFrameSubmit();

        /** @brief Count one upload command buffer submitted to the graphics queue. */
        static void RecordUploadSubmit();

        /**
         * @brief Count one staging buffer and its size.
         * @param size Size of the staging buffer, in bytes.
         */
        static void RecordStagingBuffer(size_t size);

        /**
         * @brief Add time spent waiting on a frame fence.
         * @param duration Time spent waiting.
         */
        static void RecordFrameFenceWait(std::chrono::nanoseconds duration);

        /**
         * @brief Add time spent waiting on an upload fence.
         * @param duration Time spent waiting.
         */
        static void RecordUploadFenceWait(std::chrono::nanoseconds duration);

        /**
         * @brief Record a render queue depth and keep the largest one.
         * @param depth Number of render tasks that are queued and have not started.
         */
        static void RecordRenderQueueDepth(uint32_t depth);

        /**
         * @brief Count one presented frame.
         *
         * When profiling is enabled, also plot the work recorded since the previous call:
         * submits, uploads, staging buffers and bytes, fence waits in milliseconds, and the
         * render queue depth.
         *
         * @param renderQueueDepth Number of render tasks queued when the frame was presented.
         * @pre Calls do not overlap. The rendering thread is the only caller.
         */
        static void PublishFrame(uint32_t renderQueueDepth);

        /**
         * @brief Read the current totals.
         *
         * Each counter is read on its own, so a snapshot taken while other threads record can
         * mix values from slightly different moments.
         *
         * @return The totals recorded so far.
         */
        static SGraphicsStats GetSnapshot();

        /** @brief Set the largest render queue depth back to zero. */
        static void ResetMaxRenderQueueDepth();
    };
}
