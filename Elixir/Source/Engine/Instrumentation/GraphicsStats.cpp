#include "epch.h"
#include "GraphicsStats.h"

#include <atomic>

namespace Elixir
{
    namespace
    {
        constexpr auto RELAXED = std::memory_order_relaxed;

        std::atomic<uint64_t> s_FramesPresented{0};
        std::atomic<uint64_t> s_FrameSubmits{0};
        std::atomic<uint64_t> s_UploadSubmits{0};
        std::atomic<uint64_t> s_StagingBuffers{0};
        std::atomic<uint64_t> s_StagingBytes{0};
        std::atomic<uint64_t> s_FrameFenceWaitNanoseconds{0};
        std::atomic<uint64_t> s_UploadFenceWaitNanoseconds{0};
        std::atomic<uint32_t> s_MaxRenderQueueDepth{0};

#ifdef EE_PROFILE
        constexpr auto PLOT_FRAME_SUBMITS = "Graphics/Frame Submits";
        constexpr auto PLOT_UPLOAD_SUBMITS = "Graphics/Upload Submits";
        constexpr auto PLOT_STAGING_BUFFERS = "Graphics/Staging Buffers";
        constexpr auto PLOT_STAGING_BYTES = "Graphics/Staging Bytes";
        constexpr auto PLOT_FRAME_FENCE_WAIT = "Graphics/Frame Fence Wait (ms)";
        constexpr auto PLOT_UPLOAD_FENCE_WAIT = "Graphics/Upload Fence Wait (ms)";
        constexpr auto PLOT_RENDER_QUEUE_DEPTH = "Graphics/Render Queue Depth";

        /** Totals at the previous PublishFrame. Only PublishFrame reads or writes them. */
        SGraphicsStats s_LastPublished{};
        bool s_PlotsConfigured = false;

        /**
         * @brief Convert a nanosecond count to milliseconds.
         * @param nanoseconds Duration in nanoseconds.
         * @return Duration in milliseconds.
         */
        double ToMilliseconds(const uint64_t nanoseconds)
        {
            return static_cast<double>(nanoseconds) / 1'000'000.0;
        }

        /** @brief Set the display format of every plot once. */
        void ConfigurePlots()
        {
            if (s_PlotsConfigured) return;

            EE_PROFILE_PLOT_NUMBER(PLOT_FRAME_SUBMITS)
            EE_PROFILE_PLOT_NUMBER(PLOT_UPLOAD_SUBMITS)
            EE_PROFILE_PLOT_NUMBER(PLOT_STAGING_BUFFERS)
            EE_PROFILE_PLOT_MEMORY(PLOT_STAGING_BYTES)
            EE_PROFILE_PLOT_NUMBER(PLOT_FRAME_FENCE_WAIT)
            EE_PROFILE_PLOT_NUMBER(PLOT_UPLOAD_FENCE_WAIT)
            EE_PROFILE_PLOT_NUMBER(PLOT_RENDER_QUEUE_DEPTH)
            s_PlotsConfigured = true;
        }

        /**
         * @brief Plot the work recorded between two snapshots.
         * @param current Totals now.
         * @param previous Totals at the previous frame.
         * @param renderQueueDepth Render queue depth at present time.
         */
        void PlotFrame(
            const SGraphicsStats& current,
            const SGraphicsStats& previous,
            const uint32_t renderQueueDepth
        )
        {
            const auto frameSubmits = current.FrameSubmits - previous.FrameSubmits;
            const auto uploadSubmits = current.UploadSubmits - previous.UploadSubmits;
            const auto stagingBuffers = current.StagingBuffers - previous.StagingBuffers;
            const auto stagingBytes = current.StagingBytes - previous.StagingBytes;
            const auto frameWait =
                current.FrameFenceWaitNanoseconds - previous.FrameFenceWaitNanoseconds;
            const auto uploadWait =
                current.UploadFenceWaitNanoseconds - previous.UploadFenceWaitNanoseconds;

            EE_PROFILE_PLOT(PLOT_FRAME_SUBMITS, static_cast<int64_t>(frameSubmits))
            EE_PROFILE_PLOT(PLOT_UPLOAD_SUBMITS, static_cast<int64_t>(uploadSubmits))
            EE_PROFILE_PLOT(PLOT_STAGING_BUFFERS, static_cast<int64_t>(stagingBuffers))
            EE_PROFILE_PLOT(PLOT_STAGING_BYTES, static_cast<int64_t>(stagingBytes))
            EE_PROFILE_PLOT(PLOT_FRAME_FENCE_WAIT, ToMilliseconds(frameWait))
            EE_PROFILE_PLOT(PLOT_UPLOAD_FENCE_WAIT, ToMilliseconds(uploadWait))
            EE_PROFILE_PLOT(PLOT_RENDER_QUEUE_DEPTH, static_cast<int64_t>(renderQueueDepth))
        }
#endif
    }

    void GraphicsStats::RecordFrameSubmit()
    {
        s_FrameSubmits.fetch_add(1, RELAXED);
    }

    void GraphicsStats::RecordUploadSubmit()
    {
        s_UploadSubmits.fetch_add(1, RELAXED);
    }

    void GraphicsStats::RecordStagingBuffer(const size_t size)
    {
        s_StagingBuffers.fetch_add(1, RELAXED);
        s_StagingBytes.fetch_add(static_cast<uint64_t>(size), RELAXED);
    }

    void GraphicsStats::RecordFrameFenceWait(const std::chrono::nanoseconds duration)
    {
        const auto nanoseconds = static_cast<uint64_t>(duration.count());
        s_FrameFenceWaitNanoseconds.fetch_add(nanoseconds, RELAXED);
    }

    void GraphicsStats::RecordUploadFenceWait(const std::chrono::nanoseconds duration)
    {
        const auto nanoseconds = static_cast<uint64_t>(duration.count());
        s_UploadFenceWaitNanoseconds.fetch_add(nanoseconds, RELAXED);
    }

    void GraphicsStats::RecordRenderQueueDepth(const uint32_t depth)
    {
        auto current = s_MaxRenderQueueDepth.load(RELAXED);
        while (depth > current)
        {
            // On failure, current receives the latest value and the loop compares again.
            if (s_MaxRenderQueueDepth.compare_exchange_weak(current, depth, RELAXED))
                return;
        }
    }

    void GraphicsStats::PublishFrame(const uint32_t renderQueueDepth)
    {
        s_FramesPresented.fetch_add(1, RELAXED);

#ifdef EE_PROFILE
        ConfigurePlots();

        const auto current = GetSnapshot();
        PlotFrame(current, s_LastPublished, renderQueueDepth);
        s_LastPublished = current;
#else
        (void)renderQueueDepth;
#endif
    }

    SGraphicsStats GraphicsStats::GetSnapshot()
    {
        return {
            .FramesPresented = s_FramesPresented.load(RELAXED),
            .FrameSubmits = s_FrameSubmits.load(RELAXED),
            .UploadSubmits = s_UploadSubmits.load(RELAXED),
            .StagingBuffers = s_StagingBuffers.load(RELAXED),
            .StagingBytes = s_StagingBytes.load(RELAXED),
            .FrameFenceWaitNanoseconds = s_FrameFenceWaitNanoseconds.load(RELAXED),
            .UploadFenceWaitNanoseconds = s_UploadFenceWaitNanoseconds.load(RELAXED),
            .MaxRenderQueueDepth = s_MaxRenderQueueDepth.load(RELAXED),
        };
    }

    void GraphicsStats::ResetMaxRenderQueueDepth()
    {
        s_MaxRenderQueueDepth.store(0, RELAXED);
    }
}
