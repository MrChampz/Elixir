#include <gtest/gtest.h>

#include <Engine/Renderer/Pools/BufferPool.h>

#include "../../Graphics/TestGraphicsContext.h"

using namespace Elixir;
using namespace Elixir::Renderer;

namespace
{
    /** @brief Supplies buffer metadata without allocating GPU resources. */
    class PoolBuffer final : public Buffer
    {
      public:
        /**
         * @brief Creates a buffer with the given description.
         * @param info Description reported by the buffer.
         */
        explicit PoolBuffer(const SPooledBufferInfo& info)
            : Buffer(
                nullptr,
                {
                    .Buffer = SBuffer(info.Size),
                    .Usage = info.Usage
                }
            ) {}

        void Fill(const Ref<CommandBuffer>&, uint32_t, size_t, size_t) override {}
        void Barrier(const CommandBuffer*, EPipelineStage, EPipelineAccess) override {}
        void Copy(const CommandBuffer*, const Buffer*, std::span<SBufferCopy>) override {}
        bool IsValid() const override { return true; }

      private:
        void Destroy() override {}
    };

    /** @brief Creates pool buffers without a GPU. */
    class TestBufferPool final : public BufferPool
    {
      public:
        /**
         * @brief Creates an empty pool.
         * @param context Context that outlives the pool.
         */
        explicit TestBufferPool(const GraphicsContext& context) : BufferPool(context) {}

      private:
        /**
         * @brief Creates a buffer that needs no GPU storage.
         * @param info Description reported by the buffer.
         */
        Ref<Buffer> CreateBuffer(const SPooledBufferInfo& info) const override
        {
            return CreateRef<PoolBuffer>(info);
        }
    };

    constexpr SPooledBufferInfo StorageInfo{
        .Size = 16,
        .Usage = EBufferUsage::StorageBuffer
    };
}

TEST(BufferPoolTest, MatchesTheWholeDescription)
{
    const TestGraphicsContext context;
    TestBufferPool pool(context);
    const auto buffer = pool.Acquire(StorageInfo)->Buffer;
    EXPECT_EQ(pool.Acquire(StorageInfo)->Buffer, buffer);

    EXPECT_NE(pool.Acquire({ 32, EBufferUsage::StorageBuffer })->Buffer, buffer);
    EXPECT_NE(pool.Acquire({ 16, EBufferUsage::VertexBuffer })->Buffer, buffer);
    EXPECT_EQ(pool.GetBufferCount(), 3u);
}

TEST(BufferPoolTest, DoesNotShareBuffersInUse)
{
    const TestGraphicsContext context;
    TestBufferPool pool(context);
    auto first = pool.Acquire(StorageInfo);
    const auto second = pool.Acquire(StorageInfo);
    EXPECT_NE(first->Buffer, second->Buffer);

    // Other owners of the buffer, such as shader descriptors, do not keep it in use.
    const auto buffer = first->Buffer;
    first.reset();
    EXPECT_EQ(pool.Acquire(StorageInfo)->Buffer, buffer);
}

TEST(BufferPoolTest, ReleasesBuffersThatRecentFramesDidNotUse)
{
    const TestGraphicsContext context;
    TestBufferPool pool(context);
    auto held = pool.Acquire(StorageInfo);
    pool.Acquire({ 32, EBufferUsage::StorageBuffer });

    for (uint64_t frame = 0; frame < BufferPool::UNUSED_FRAMES; ++frame)
        pool.BeginFrame();
    EXPECT_EQ(pool.GetBufferCount(), 2u);

    pool.BeginFrame();
    EXPECT_EQ(pool.GetBufferCount(), 1u);

    held.reset();
    pool.BeginFrame();
    EXPECT_EQ(pool.GetBufferCount(), 0u);
}

TEST(BufferPoolTest, RejectsInvalidSizes)
{
    const TestGraphicsContext context;
    TestBufferPool pool(context);
    EXPECT_FALSE(pool.Acquire({ 0, EBufferUsage::StorageBuffer }));
    EXPECT_FALSE(pool.Acquire({ 6, EBufferUsage::StorageBuffer }));
    EXPECT_EQ(pool.GetBufferCount(), 0u);
}
