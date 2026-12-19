#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <Engine/Graphics/DeferredReleaseQueue.h>

using namespace Elixir;
using testing::ElementsAre;

TEST(DeferredReleaseQueueTest, RunsImmediatelyWithoutPendingFrames)
{
    DeferredReleaseQueue queue(2);
    uint32_t calls = 0;

    queue.Release([&calls]() { ++calls; });
    EXPECT_EQ(calls, 1u);

    queue.MarkFramePending(0);
    queue.FlushFrame(0);
    queue.Release([&calls]() { ++calls; });
    EXPECT_EQ(calls, 2u);
}

TEST(DeferredReleaseQueueTest, WaitsForEveryPendingFrameInAnyOrder)
{
    for (const uint32_t first : { 0u, 1u })
    {
        DeferredReleaseQueue queue(2);
        uint32_t calls = 0;
        queue.MarkFramePending(0);
        queue.MarkFramePending(1);
        queue.Release([&calls]() { ++calls; });

        queue.FlushFrame(first);
        EXPECT_EQ(calls, 0u);

        queue.FlushFrame(1 - first);
        EXPECT_EQ(calls, 1u);

        queue.FlushAllFrames();
        EXPECT_EQ(calls, 1u);
    }
}

TEST(DeferredReleaseQueueTest, DoesNotWaitForFramesThatBeginLater)
{
    DeferredReleaseQueue queue(2);
    uint32_t calls = 0;
    queue.MarkFramePending(0);
    queue.Release([&calls]() { ++calls; });
    queue.MarkFramePending(1);

    queue.FlushFrame(0);
    EXPECT_EQ(calls, 1u);
}

TEST(DeferredReleaseQueueTest, TracksPendingFrames)
{
    DeferredReleaseQueue queue(2);
    EXPECT_FALSE(queue.IsFramePending(0));

    queue.MarkFramePending(0);
    EXPECT_TRUE(queue.IsFramePending(0));
    EXPECT_FALSE(queue.IsFramePending(1));

    queue.FlushFrame(0);
    EXPECT_FALSE(queue.IsFramePending(0));
}

TEST(DeferredReleaseQueueTest, NestedReleasesWaitOnlyForFramesStillPending)
{
    DeferredReleaseQueue queue(2);
    std::vector<std::string> calls;
    queue.MarkFramePending(0);
    queue.Release([&queue, &calls]()
    {
        calls.emplace_back("Outer");
        queue.Release([&calls]() { calls.emplace_back("Inner"); });
    });
    queue.MarkFramePending(1);

    queue.FlushFrame(0);
    EXPECT_THAT(calls, ElementsAre("Outer"));

    queue.FlushFrame(1);
    EXPECT_THAT(calls, ElementsAre("Outer", "Inner"));
}

TEST(DeferredReleaseQueueTest, FlushingAllFramesRunsNestedReleases)
{
    DeferredReleaseQueue queue(2);
    uint32_t calls = 0;
    queue.MarkFramePending(0);
    queue.MarkFramePending(1);
    queue.Release([&queue, &calls]()
    {
        ++calls;
        queue.Release([&calls]() { ++calls; });
    });

    queue.FlushAllFrames();
    EXPECT_EQ(calls, 2u);
    EXPECT_FALSE(queue.IsFramePending(0));
    EXPECT_FALSE(queue.IsFramePending(1));
}
