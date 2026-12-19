#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <Engine/Core/DeletionQueue.h>

using namespace Elixir;
using testing::ElementsAre;

TEST(DeletionQueueTest, RunsDeletersOnceInReverseOrder)
{
    SDeletionQueue queue;
    std::vector<int> calls;
    queue.Push([&calls]() { calls.push_back(1); });
    queue.Push([&calls]() { calls.push_back(2); });

    queue.Flush();
    queue.Flush();

    EXPECT_THAT(calls, ElementsAre(2, 1));
}

TEST(DeletionQueueTest, KeepsDeletersPushedByARunningDeleterForTheNextFlush)
{
    SDeletionQueue queue;
    std::vector<int> calls;
    queue.Push([&queue, &calls]()
    {
        calls.push_back(1);
        queue.Push([&calls]() { calls.push_back(2); });
    });

    queue.Flush();
    EXPECT_THAT(calls, ElementsAre(1));

    queue.Flush();
    EXPECT_THAT(calls, ElementsAre(1, 2));
}

TEST(DeletionQueueTest, KeepsDeletersPushedWhileDestroyingADeleterForTheNextFlush)
{
    SDeletionQueue queue;
    std::vector<int> calls;

    // Mimics a deleter that owns the last reference to a resource with deferred release.
    auto resource = std::shared_ptr<int>(new int(0), [&queue, &calls](const int* value)
    {
        delete value;
        queue.Push([&calls]() { calls.push_back(1); });
    });
    queue.Push([resource = std::move(resource)]() {});

    queue.Flush();
    EXPECT_TRUE(calls.empty());

    queue.Flush();
    EXPECT_THAT(calls, ElementsAre(1));
}
