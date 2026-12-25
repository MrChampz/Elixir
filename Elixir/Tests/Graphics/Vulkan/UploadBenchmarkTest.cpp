#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <thread>
#include <vector>

#include <gtest/gtest.h>
using namespace testing;

#include <Engine/Graphics/Buffer.h>
#include <Engine/Graphics/GraphicsContext.h>
#include <Engine/Instrumentation/GraphicsStats.h>

#include "VulkanTestContext.h"

/*
 * Measures buffer uploads made from several threads while the main thread renders frames.
 *
 * The test is disabled, so it runs only by hand:
 *
 *   Elixir.UnitTests --gtest_also_run_disabled_tests --gtest_filter='UploadBenchmarkTest.*'
 *
 * Environment variables:
 *   EE_BENCHMARK_PUBLISHERS   Number of publisher threads. Default 4.
 *   EE_BENCHMARK_BUFFERS      Buffers each publisher creates. Default 64.
 *   EE_BENCHMARK_BUFFER_SIZE  Size of each buffer in bytes. Default 65536.
 *   EE_BENCHMARK_WARMUP       Frames rendered before measuring. Default 16.
 *   EE_BENCHMARK_MODE         "direct" (default) creates buffers on the publisher threads,
 *                             through the upload queue. "render-task" creates each buffer
 *                             inside RunRenderTaskAndWait, as the baseline had to.
 *
 * The latency of an upload runs from the start of Create until its sync point completes.
 * The publish time runs until Create returns.
 *   EE_BENCHMARK_OUTPUT       When set, the path of a JSON file for the results.
 */

namespace
{
    using Clock = std::chrono::steady_clock;

    /** Settings of one benchmark run. */
    struct SUploadBenchmarkSettings
    {
        /** Number of threads that create buffers. */
        uint32_t Publishers = 4;

        /** Number of buffers each publisher creates. */
        uint32_t BuffersPerPublisher = 64;

        /** Size of each buffer, in bytes. */
        size_t BufferSize = 64 * 1024;

        /** Frames rendered before measuring, so first-present costs are not counted. */
        uint32_t WarmupFrames = 16;

        /** Create each buffer inside a rendering thread task instead of on the publisher. */
        bool UploadOnRenderThread = false;
    };

    /** Results of one benchmark run. */
    struct SUploadBenchmarkResult
    {
        /** Upload latency percentiles measured by the publishers, in milliseconds. */
        double LatencyP50 = 0.0;
        double LatencyP95 = 0.0;
        double LatencyMax = 0.0;

        /** Percentiles of the time Create takes to return, in milliseconds. */
        double PublishP50 = 0.0;
        double PublishP95 = 0.0;
        double PublishMax = 0.0;

        /** Wall time from the first upload to the last finished frame, in milliseconds. */
        double TotalMilliseconds = 0.0;

        /** Number of RenderFrame calls made by the main thread. */
        uint64_t FramesRequested = 0;

        /** Number of uploads that failed. */
        uint64_t FailedUploads = 0;

        /** Counter changes during the run. MaxRenderQueueDepth is the largest depth seen. */
        SGraphicsStats Stats{};
    };

    /**
     * @brief Read a positive integer from the environment.
     * @param name Name of the environment variable.
     * @param fallback Value used when the variable is missing or invalid.
     * @return The parsed value, or the fallback.
     */
    uint64_t ReadEnvironment(const char* name, const uint64_t fallback)
    {
        const char* text = std::getenv(name);
        if (!text || !*text) return fallback;

        char* end = nullptr;
        const auto value = std::strtoull(text, &end, 10);
        const auto valid = end && *end == '\0' && value > 0;
        return valid ? value : fallback;
    }

    /**
     * @brief Get a percentile from sorted samples.
     * @param sorted Samples in ascending order.
     * @param percentile Percentile between 0 and 1.
     * @return The sample at the percentile, or zero when there are no samples.
     */
    double GetPercentile(const std::vector<double>& sorted, const double percentile)
    {
        if (sorted.empty()) return 0.0;

        const auto last = static_cast<double>(sorted.size() - 1);
        const auto index = static_cast<size_t>(percentile * last + 0.5);
        return sorted[std::min(index, sorted.size() - 1)];
    }

    /**
     * @brief Subtract two snapshots, keeping the largest queue depth of the later one.
     * @param after Snapshot taken after the run.
     * @param before Snapshot taken before the run.
     * @return The change of every counter.
     */
    SGraphicsStats Subtract(const SGraphicsStats& after, const SGraphicsStats& before)
    {
        return {
            .FramesPresented = after.FramesPresented - before.FramesPresented,
            .FrameSubmits = after.FrameSubmits - before.FrameSubmits,
            .UploadSubmits = after.UploadSubmits - before.UploadSubmits,
            .StagingBuffers = after.StagingBuffers - before.StagingBuffers,
            .StagingBytes = after.StagingBytes - before.StagingBytes,
            .FrameFenceWaitNanoseconds =
                after.FrameFenceWaitNanoseconds - before.FrameFenceWaitNanoseconds,
            .UploadFenceWaitNanoseconds =
                after.UploadFenceWaitNanoseconds - before.UploadFenceWaitNanoseconds,
            .MaxRenderQueueDepth = after.MaxRenderQueueDepth,
        };
    }

    /**
     * @brief Get the name of the upload mode for the output.
     * @param settings Settings of the run.
     * @return "render-task" or "direct".
     */
    const char* GetModeName(const SUploadBenchmarkSettings& settings)
    {
        return settings.UploadOnRenderThread ? "render-task" : "direct";
    }

    /**
     * @brief Convert a duration to milliseconds.
     * @param duration Duration to convert.
     * @return The duration in milliseconds.
     */
    double ToMilliseconds(const Clock::duration duration)
    {
        return std::chrono::duration<double, std::milli>(duration).count();
    }

    /**
     * @brief Create the buffers of one publisher and measure each upload.
     *
     * By default each publisher creates its buffers directly and waits for the upload queue.
     * With UploadOnRenderThread, each creation runs as a rendering thread task, as on the
     * baseline, where an upload from another thread raced with the frame submits.
     *
     * @param context Graphics context that owns the buffers.
     * @param settings Number and size of the buffers.
     * @param seed Value that makes the data of each publisher different.
     * @param latencies Receives the latency of each upload, in milliseconds.
     * @param publishTimes Receives the time each Create takes, in milliseconds.
     * @param failures Counts uploads that did not create a valid buffer.
     */
    void RunPublisher(
        GraphicsContext* context,
        const SUploadBenchmarkSettings& settings,
        const uint32_t seed,
        std::vector<double>& latencies,
        std::vector<double>& publishTimes,
        std::atomic<uint64_t>& failures
    )
    {
        std::vector<uint8_t> data(settings.BufferSize);
        for (size_t i = 0; i < data.size(); ++i)
            data[i] = static_cast<uint8_t>(i * 31 + seed);

        std::vector<Ref<VertexBuffer>> buffers;
        buffers.reserve(settings.BuffersPerPublisher);
        latencies.reserve(settings.BuffersPerPublisher);
        publishTimes.reserve(settings.BuffersPerPublisher);

        for (uint32_t i = 0; i < settings.BuffersPerPublisher; ++i)
        {
            Ref<VertexBuffer> buffer;
            const auto upload = [&]()
            {
                buffer = VertexBuffer::Create(context, data.size(), data.data());
            };

            const auto start = Clock::now();
            auto completed = true;
            if (settings.UploadOnRenderThread)
                completed = context->RunRenderTaskAndWait(upload);
            else
                upload();
            publishTimes.push_back(ToMilliseconds(Clock::now() - start));

            if (buffer)
                completed = context->Wait(buffer->GetUploadSyncPoint()) && completed;
            latencies.push_back(ToMilliseconds(Clock::now() - start));

            const auto valid = completed && buffer && buffer->IsValid();
            if (!valid)
                failures.fetch_add(1, std::memory_order_relaxed);

            buffers.push_back(std::move(buffer));
        }
    }

    /**
     * @brief Run publishers while the calling thread renders frames.
     * @param context Graphics context to upload to and render with.
     * @param settings Number of publishers, buffers, and buffer size.
     * @return Latencies, timings, and counter changes of the run.
     */
    SUploadBenchmarkResult RunBenchmark(
        GraphicsContext* context,
        const SUploadBenchmarkSettings& settings
    )
    {
        SUploadBenchmarkResult result{};
        std::vector<std::vector<double>> latencies(settings.Publishers);
        std::vector<std::vector<double>> publishTimes(settings.Publishers);
        std::atomic<uint64_t> failures{0};
        std::atomic<uint32_t> running{settings.Publishers};

        // The first presents of a new window are slow. Render them before measuring.
        for (uint32_t i = 0; i < settings.WarmupFrames; ++i)
            context->RenderFrame(nullptr);

        // Let earlier frames finish so they do not count in this run.
        context->RunRenderTaskAndWait([context]() { context->WaitForSubmittedFrames(); });
        GraphicsStats::ResetMaxRenderQueueDepth();
        const auto before = GraphicsStats::GetSnapshot();
        const auto start = Clock::now();

        std::vector<std::thread> publishers;
        publishers.reserve(settings.Publishers);
        for (uint32_t i = 0; i < settings.Publishers; ++i)
        {
            publishers.emplace_back([&, i]()
            {
                RunPublisher(context, settings, i, latencies[i], publishTimes[i], failures);
                running.fetch_sub(1, std::memory_order_release);
            });
        }

        while (running.load(std::memory_order_acquire) > 0)
        {
            context->RenderFrame(nullptr);
            ++result.FramesRequested;
        }

        for (auto& publisher : publishers)
            publisher.join();

        context->RunRenderTaskAndWait([context]() { context->WaitForSubmittedFrames(); });
        result.TotalMilliseconds = ToMilliseconds(Clock::now() - start);
        result.Stats = Subtract(GraphicsStats::GetSnapshot(), before);
        result.FailedUploads = failures.load(std::memory_order_relaxed);

        std::vector<double> all;
        for (const auto& samples : latencies)
            all.insert(all.end(), samples.begin(), samples.end());
        std::ranges::sort(all);

        result.LatencyP50 = GetPercentile(all, 0.50);
        result.LatencyP95 = GetPercentile(all, 0.95);
        result.LatencyMax = all.empty() ? 0.0 : all.back();

        all.clear();
        for (const auto& samples : publishTimes)
            all.insert(all.end(), samples.begin(), samples.end());
        std::ranges::sort(all);

        result.PublishP50 = GetPercentile(all, 0.50);
        result.PublishP95 = GetPercentile(all, 0.95);
        result.PublishMax = all.empty() ? 0.0 : all.back();
        return result;
    }

    /**
     * @brief Get the build configuration of this test binary.
     * @return "Debug", "Release", "Dist", or "Unknown".
     */
    const char* GetBuildConfiguration()
    {
#if defined(EE_DEBUG)
        return "Debug";
#elif defined(EE_RELEASE)
        return "Release";
#elif defined(EE_DIST)
        return "Dist";
#else
        return "Unknown";
#endif
    }

    /**
     * @brief Check whether this test binary was built with profiling.
     * @return True when EE_PROFILE is defined.
     */
    bool IsProfilingBuild()
    {
#ifdef EE_PROFILE
        return true;
#else
        return false;
#endif
    }

    /**
     * @brief Write the results as JSON.
     * @param path File to write.
     * @param settings Settings of the run.
     * @param result Results of the run.
     * @return True when the file was written.
     */
    bool WriteJson(
        const std::string& path,
        const SUploadBenchmarkSettings& settings,
        const SUploadBenchmarkResult& result
    )
    {
        std::ofstream file(path);
        if (!file.is_open()) return false;

        const auto& stats = result.Stats;
        const auto frames = std::max<uint64_t>(stats.FramesPresented, 1);
        const auto uploads = uint64_t(settings.Publishers) * settings.BuffersPerPublisher;

        file << std::format(
            "{{\n"
            "  \"benchmark\": \"UploadBenchmarkTest.PublishersUploadWhileRendering\",\n"
            "  \"configuration\": \"{}\",\n"
            "  \"mode\": \"{}\",\n"
            "  \"profiling\": {},\n"
            "  \"publishers\": {},\n"
            "  \"buffersPerPublisher\": {},\n"
            "  \"bufferSize\": {},\n"
            "  \"warmupFrames\": {},\n"
            "  \"uploads\": {},\n"
            "  \"failedUploads\": {},\n"
            "  \"latencyMs\": {{ \"p50\": {:.4f}, \"p95\": {:.4f}, \"max\": {:.4f} }},\n"
            "  \"publishMs\": {{ \"p50\": {:.4f}, \"p95\": {:.4f}, \"max\": {:.4f} }},\n"
            "  \"totalMs\": {:.3f},\n"
            "  \"framesRequested\": {},\n"
            "  \"framesPresented\": {},\n"
            "  \"averageFrameIntervalMs\": {:.4f},\n"
            "  \"frameSubmits\": {},\n"
            "  \"uploadSubmits\": {},\n"
            "  \"submitsPerFrame\": {:.4f},\n"
            "  \"stagingBuffers\": {},\n"
            "  \"stagingBytes\": {},\n"
            "  \"frameFenceWaitMs\": {:.4f},\n"
            "  \"uploadFenceWaitMs\": {:.4f},\n"
            "  \"maxRenderQueueDepth\": {}\n"
            "}}\n",
            GetBuildConfiguration(),
            GetModeName(settings),
            IsProfilingBuild() ? "true" : "false",
            settings.Publishers,
            settings.BuffersPerPublisher,
            settings.BufferSize,
            settings.WarmupFrames,
            uploads,
            result.FailedUploads,
            result.LatencyP50,
            result.LatencyP95,
            result.LatencyMax,
            result.PublishP50,
            result.PublishP95,
            result.PublishMax,
            result.TotalMilliseconds,
            result.FramesRequested,
            stats.FramesPresented,
            result.TotalMilliseconds / static_cast<double>(frames),
            stats.FrameSubmits,
            stats.UploadSubmits,
            static_cast<double>(stats.FrameSubmits + stats.UploadSubmits) / frames,
            stats.StagingBuffers,
            stats.StagingBytes,
            static_cast<double>(stats.FrameFenceWaitNanoseconds) / 1'000'000.0,
            static_cast<double>(stats.UploadFenceWaitNanoseconds) / 1'000'000.0,
            stats.MaxRenderQueueDepth
        );

        return file.good();
    }
}

TEST(UploadBenchmarkTest, DISABLED_PublishersUploadWhileRendering)
{
    const auto context = VulkanTestContext::Get().GetGraphicsContext();
    ASSERT_NE(context, nullptr);

    SUploadBenchmarkSettings settings;
    settings.Publishers = static_cast<uint32_t>(
        ReadEnvironment("EE_BENCHMARK_PUBLISHERS", settings.Publishers)
    );
    settings.BuffersPerPublisher = static_cast<uint32_t>(
        ReadEnvironment("EE_BENCHMARK_BUFFERS", settings.BuffersPerPublisher)
    );
    settings.BufferSize = ReadEnvironment("EE_BENCHMARK_BUFFER_SIZE", settings.BufferSize);
    settings.WarmupFrames = static_cast<uint32_t>(
        ReadEnvironment("EE_BENCHMARK_WARMUP", settings.WarmupFrames)
    );
    const char* mode = std::getenv("EE_BENCHMARK_MODE");
    settings.UploadOnRenderThread = mode && std::string_view(mode) == "render-task";

    const auto result = RunBenchmark(context, settings);
    const auto& stats = result.Stats;
    const auto frames = std::max<uint64_t>(stats.FramesPresented, 1);

    std::cout << std::format(
        "[UploadBenchmark] config={} mode={} profile={} publishers={} buffers={} size={} "
        "latency_ms p50={:.3f} p95={:.3f} max={:.3f} "
        "publish_ms p50={:.3f} p95={:.3f} max={:.3f} total_ms={:.1f} frames={} "
        "frame_interval_ms={:.3f} submits_per_frame={:.3f} upload_submits={} "
        "staging_bytes={} frame_fence_wait_ms={:.3f} upload_fence_wait_ms={:.3f} "
        "max_queue_depth={} failed={}\n",
        GetBuildConfiguration(),
        GetModeName(settings),
        IsProfilingBuild() ? "on" : "off",
        settings.Publishers,
        settings.BuffersPerPublisher,
        settings.BufferSize,
        result.LatencyP50,
        result.LatencyP95,
        result.LatencyMax,
        result.PublishP50,
        result.PublishP95,
        result.PublishMax,
        result.TotalMilliseconds,
        stats.FramesPresented,
        result.TotalMilliseconds / static_cast<double>(frames),
        static_cast<double>(stats.FrameSubmits + stats.UploadSubmits) / frames,
        stats.UploadSubmits,
        stats.StagingBytes,
        static_cast<double>(stats.FrameFenceWaitNanoseconds) / 1'000'000.0,
        static_cast<double>(stats.UploadFenceWaitNanoseconds) / 1'000'000.0,
        stats.MaxRenderQueueDepth,
        result.FailedUploads
    );

    if (const char* output = std::getenv("EE_BENCHMARK_OUTPUT"); output && *output)
    {
        const auto written = WriteJson(output, settings, result);
        EXPECT_TRUE(written) << "Could not write " << output;
    }

    const auto uploads = uint64_t(settings.Publishers) * settings.BuffersPerPublisher;
    EXPECT_EQ(result.FailedUploads, 0u);
    // The upload queue sends several pending uploads in one submit.
    EXPECT_GE(stats.UploadSubmits, 1u);
    EXPECT_LE(stats.UploadSubmits, uploads);
    // The staging pool reuses buffers, so uploads create at most one buffer each, or none
    // after an earlier run. The pool rounds sizes up to a power of two of at least 64 KiB.
    constexpr size_t minCapacity = 64 * 1024;
    const auto maxCapacity = std::max(minCapacity, std::bit_ceil(settings.BufferSize));
    EXPECT_LE(stats.StagingBytes, uploads * maxCapacity);
}
