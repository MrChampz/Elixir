#include <gtest/gtest.h>
#include <Engine/Mesh/GeometryPool.h>
#include "VulkanTestContext.h"

#include <algorithm>
#include <atomic>
#include <thread>

using namespace Elixir;

namespace
{
    struct SLiveAllocation
    {
        GeometryAllocation Allocation;
        SGeometry Geometry;
    };

    /**
     * @brief Check whether two element ranges share at least one element.
     * @param firstOffset First element of the first range.
     * @param firstCount Number of elements in the first range.
     * @param secondOffset First element of the second range.
     * @param secondCount Number of elements in the second range.
     */
    bool RangesOverlap(
        const uint32_t firstOffset,
        const uint32_t firstCount,
        const uint32_t secondOffset,
        const uint32_t secondCount
    )
    {
        return firstOffset < secondOffset + secondCount &&
            secondOffset < firstOffset + firstCount;
    }

    /**
     * @brief Check whether two allocations share vertices or indices.
     * @param first Geometry of the first allocation.
     * @param second Geometry of the second allocation.
     */
    bool GeometryOverlaps(const SGeometry& first, const SGeometry& second)
    {
        const bool verticesOverlap = RangesOverlap(
            first.VertexOffset,
            first.VertexCount,
            second.VertexOffset,
            second.VertexCount
        );
        const bool indicesOverlap = RangesOverlap(
            first.IndexOffset,
            first.IndexCount,
            second.IndexOffset,
            second.IndexCount
        );
        return verticesOverlap || indicesOverlap;
    }

    /**
     * @brief Count the live allocations that share elements with a geometry.
     * @param geometry Geometry to check; it must not belong to a live entry.
     * @param live Allocations to compare; entries without vertices are ignored.
     */
    uint32_t CountOverlaps(
        const SGeometry& geometry,
        const std::vector<SLiveAllocation>& live
    )
    {
        uint32_t overlaps = 0;
        for (const auto& entry : live)
        {
            if (entry.Geometry.VertexCount > 0 && GeometryOverlaps(geometry, entry.Geometry))
                ++overlaps;
        }
        return overlaps;
    }

    /**
     * @brief Check whether two geometries describe the same vertices and indices.
     * @param first First geometry to compare.
     * @param second Second geometry to compare.
     */
    bool HasSameRange(const SGeometry& first, const SGeometry& second)
    {
        return first.VertexOffset == second.VertexOffset &&
            first.IndexOffset == second.IndexOffset &&
            first.VertexCount == second.VertexCount &&
            first.IndexCount == second.IndexCount;
    }

    /**
     * @brief Wait until the rendering thread runs the releases already requested.
     * @param context Graphics context that runs the releases.
     * @return True when the rendering thread accepted the wait.
     */
    bool WaitForReleases(const GraphicsContext& context)
    {
        const bool completed = context.RunRenderTaskAndWait([&]
        {
            context.WaitForSubmittedFrames();
        });
        return completed;
    }
}

TEST(VulkanGeometryPoolTest, GeometryCopySurvivesSlotGrowthAndRelease)
{
    auto* context = VulkanTestContext::Get().GetGraphicsContext();
    GeometryPool pool(*context, {1'024, 1'024, sizeof(SStaticMeshVertex)});
    ASSERT_TRUE(pool.IsValid());

    auto prefix = pool.Allocate(2, 4);
    auto allocation = pool.Allocate(3, 6);
    const auto geometry = allocation.Get();
    ASSERT_TRUE(geometry);

    std::vector<GeometryAllocation> others;
    for (uint32_t i = 0; i < 512; ++i)
        others.push_back(pool.Allocate(1));

    const SGeometry expected{
        .VertexOffset = 2,
        .IndexOffset = 4,
        .VertexCount = 3,
        .IndexCount = 6,
    };
    EXPECT_TRUE(HasSameRange(*geometry, expected));

    const auto handle = allocation.GetHandle();
    allocation.Reset();
    EXPECT_FALSE(allocation.Get());
    ASSERT_TRUE(WaitForReleases(*context));

    EXPECT_FALSE(pool.Get(handle));
    EXPECT_TRUE(HasSameRange(*geometry, expected));
}

TEST(VulkanGeometryPoolTest, AllocationsStayDisjointWhileTheRenderThreadReleases)
{
    constexpr uint32_t iterations = 20'000;
    constexpr uint32_t maxCount = 16;
    constexpr uint32_t liveCount = 32;
    constexpr uint32_t capacity = (iterations + 1) * maxCount;

    auto* context = VulkanTestContext::Get().GetGraphicsContext();
    GeometryPool pool(*context, {capacity, capacity, sizeof(SStaticMeshVertex)});
    ASSERT_TRUE(pool.IsValid());

    // Return the whole capacity to the free ranges, so the last check can reserve it again.
    pool.Allocate(capacity, capacity).Reset();
    ASSERT_TRUE(WaitForReleases(*context));

    auto held = pool.Allocate(maxCount, maxCount);
    const auto heldGeometry = held.Get();
    ASSERT_TRUE(heldGeometry);

    std::atomic<bool> stopped = false;
    std::atomic<uint32_t> samples = 0;
    std::atomic<uint32_t> mismatches = 0;
    std::thread reader([&]
    {
        while (!stopped.load())
        {
            const auto geometry = held.Get();
            if (!geometry || !HasSameRange(*geometry, *heldGeometry))
                ++mismatches;
            ++samples;
        }
    });

    // Start allocating only after the reader runs, so both threads use the pool together.
    while (samples.load() == 0)
        std::this_thread::yield();

    std::vector<SLiveAllocation> live(liveCount);
    uint32_t failures = 0;
    uint32_t overlaps = 0;

    for (uint32_t i = 0; i < iterations; ++i)
    {
        auto& entry = live[i % liveCount];
        entry.Allocation.Reset();
        entry.Geometry = {};

        const uint32_t count = i % maxCount + 1;
        auto allocation = pool.Allocate(count, count);
        const auto geometry = allocation.Get();
        if (!geometry)
        {
            ++failures;
            continue;
        }

        if (GeometryOverlaps(*geometry, *heldGeometry))
            ++overlaps;
        overlaps += CountOverlaps(*geometry, live);

        entry.Allocation = std::move(allocation);
        entry.Geometry = *geometry;
    }

    stopped = true;
    reader.join();

    EXPECT_EQ(failures, 0);
    EXPECT_EQ(overlaps, 0);
    EXPECT_EQ(mismatches.load(), 0);

    // The loop reuses ranges only when a release runs in time. Wait here to guarantee reuse.
    uint32_t occupiedEnd = 0;
    for (const auto& entry : live)
    {
        const uint32_t end = entry.Geometry.VertexOffset + entry.Geometry.VertexCount;
        occupiedEnd = std::max(occupiedEnd, end);
    }

    for (uint32_t i = 0; i < liveCount; i += 2)
    {
        live[i].Allocation.Reset();
        live[i].Geometry.VertexCount = 0;
    }
    ASSERT_TRUE(WaitForReleases(*context));

    uint32_t reused = 0;
    for (uint32_t i = 0; i < liveCount; i += 2)
    {
        const uint32_t count = live[i].Geometry.IndexCount;
        auto allocation = pool.Allocate(count, count);
        const auto geometry = allocation.Get();
        ASSERT_TRUE(geometry);

        if (geometry->VertexOffset < occupiedEnd)
            ++reused;
        EXPECT_FALSE(GeometryOverlaps(*geometry, *heldGeometry));
        EXPECT_EQ(CountOverlaps(*geometry, live), 0);

        live[i] = { std::move(allocation), *geometry };
    }
    EXPECT_GT(reused, 0);

    live.clear();
    ASSERT_TRUE(WaitForReleases(*context));
    EXPECT_FALSE(pool.Allocate(capacity, capacity).IsValid());

    held.Reset();
    ASSERT_TRUE(WaitForReleases(*context));
    EXPECT_TRUE(pool.Allocate(capacity, capacity).IsValid());
}
