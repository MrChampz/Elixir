#include <gtest/gtest.h>
#include <Graphics/Vulkan/VulkanUploadTimeline.h>
#include "VulkanTestContext.h"

using namespace Elixir::Vulkan;

namespace
{
    /** @brief Get the device of the shared test context. */
    VkDevice GetDevice()
    {
        return VulkanTestContext::Get().GetGraphicsContext()->GetDevice();
    }

    /**
     * @brief Signal a value from the host, in place of a batch that completes on the GPU.
     * @param timeline Timeline to advance.
     * @param value Value to signal; greater than the current value.
     * @return Result of the Vulkan call.
     */
    VkResult Signal(const VulkanUploadTimeline& timeline, const uint64_t value)
    {
        VkSemaphoreSignalInfo info{ VK_STRUCTURE_TYPE_SEMAPHORE_SIGNAL_INFO };
        info.semaphore = timeline.GetSemaphore();
        info.value = value;
        return vkSignalSemaphore(GetDevice(), &info);
    }
}

TEST(VulkanUploadTimelineTest, StartsAtTheCompletedValue)
{
    const VulkanUploadTimeline timeline(GetDevice());
    ASSERT_TRUE(timeline.IsValid());

    EXPECT_EQ(timeline.GetReachedValue(), VulkanUploadTimeline::COMPLETED_VALUE);
    EXPECT_TRUE(timeline.Wait(VulkanUploadTimeline::COMPLETED_VALUE));
    EXPECT_FALSE(timeline.IsFailed(VulkanUploadTimeline::COMPLETED_VALUE));
}

TEST(VulkanUploadTimelineTest, FailedValueReleasesItsWaiters)
{
    VulkanUploadTimeline timeline(GetDevice());
    ASSERT_TRUE(timeline.IsValid());

    auto waiter = std::async(std::launch::async, [&] { return timeline.Wait(2); });
    timeline.Fail(2);

    EXPECT_TRUE(waiter.get());
    EXPECT_EQ(timeline.GetReachedValue(), 2u);
    EXPECT_TRUE(timeline.IsFailed(2));
}

TEST(VulkanUploadTimelineTest, FailedValueWaitsForEarlierWork)
{
    VulkanUploadTimeline timeline(GetDevice());
    ASSERT_TRUE(timeline.IsValid());

    auto failure = std::async(std::launch::async, [&] { timeline.Fail(3); });

    // The failure is reported at once, but the timeline must not pass the running value 2.
    while (!timeline.IsFailed(3))
        std::this_thread::yield();

    const auto status = failure.wait_for(std::chrono::milliseconds(50));
    EXPECT_EQ(status, std::future_status::timeout);
    EXPECT_EQ(timeline.GetReachedValue(), VulkanUploadTimeline::COMPLETED_VALUE);

    const auto result = Signal(timeline, 2);
    if (result != VK_SUCCESS)
    {
        // Returning would block forever, because the future waits for the failure to end.
        ADD_FAILURE() << "Could not signal the earlier value: " << result;
        std::abort();
    }

    failure.get();

    EXPECT_EQ(timeline.GetReachedValue(), 3u);
    EXPECT_FALSE(timeline.IsFailed(2));
    EXPECT_TRUE(timeline.IsFailed(3));
}

TEST(VulkanUploadTimelineTest, KeepsFailuresOfEachTimelineApart)
{
    VulkanUploadTimeline graphics(GetDevice());
    const VulkanUploadTimeline transfer(GetDevice());
    ASSERT_TRUE(graphics.IsValid());
    ASSERT_TRUE(transfer.IsValid());

    graphics.Fail(2);

    EXPECT_TRUE(graphics.IsFailed(2));
    EXPECT_FALSE(transfer.IsFailed(2));
    EXPECT_EQ(transfer.GetReachedValue(), VulkanUploadTimeline::COMPLETED_VALUE);
}
