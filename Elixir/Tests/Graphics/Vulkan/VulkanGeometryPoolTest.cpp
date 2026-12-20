#include <gtest/gtest.h>
#include <Engine/Mesh/GeometryPool.h>
#include "VulkanTestContext.h"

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

    bool HasSameRange(const SGeometry& first, const SGeometry& second)
    {
        return first.VertexOffset == second.VertexOffset &&
            first.IndexOffset == second.IndexOffset &&
            first.VertexCount == second.VertexCount &&
            first.IndexCount == second.IndexCount;
    }

    bool WaitForReleases(const GraphicsContext& context)
    {
        return context.RunRenderTaskAndWait([&]
        {
            context.WaitForSubmittedFrames();
        });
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
    std::atomic<uint32_t> mismatches = 0;
    std::thread reader([&]
    {
        while (!stopped.load())
        {
            const auto geometry = held.Get();
            if (!geometry || !HasSameRange(*geometry, *heldGeometry))
                ++mismatches;
        }
    });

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

        const auto countOverlap = [&](const SGeometry& other)
        {
            const bool verticesOverlap = RangesOverlap(
                geometry->VertexOffset,
                geometry->VertexCount,
                other.VertexOffset,
                other.VertexCount
            );
            const bool indicesOverlap = RangesOverlap(
                geometry->IndexOffset,
                geometry->IndexCount,
                other.IndexOffset,
                other.IndexCount
            );
            if (verticesOverlap || indicesOverlap)
                ++overlaps;
        };

        countOverlap(*heldGeometry);
        for (const auto& other : live)
        {
            if (other.Geometry.VertexCount > 0)
                countOverlap(other.Geometry);
        }

        entry.Allocation = std::move(allocation);
        entry.Geometry = *geometry;
    }

    stopped = true;
    reader.join();

    EXPECT_EQ(failures, 0);
    EXPECT_EQ(overlaps, 0);
    EXPECT_EQ(mismatches.load(), 0);

    live.clear();
    ASSERT_TRUE(WaitForReleases(*context));
    EXPECT_FALSE(pool.Allocate(capacity, capacity).IsValid());

    held.Reset();
    ASSERT_TRUE(WaitForReleases(*context));
    EXPECT_TRUE(pool.Allocate(capacity, capacity).IsValid());
}
