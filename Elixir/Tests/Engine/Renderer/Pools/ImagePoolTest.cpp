#include <gtest/gtest.h>

#include <Engine/Renderer/Pools/ImagePool.h>

#include "../../Graphics/TestGraphicsContext.h"

using namespace Elixir;
using namespace Elixir::Renderer;

namespace
{
    /** @brief Supplies image metadata without allocating GPU resources. */
    class PoolImage final : public Image
    {
      public:
        /**
         * @brief Creates a valid image with the given description.
         * @param info Description reported by the image.
         */
        explicit PoolImage(const SImageCreateInfo& info) : Image(nullptr, info) {}

        void Transition(const CommandBuffer*, EImageLayout) override {}
        void Barrier(const CommandBuffer*) override {}
        void CopyFrom(
            const CommandBuffer*,
            const Buffer*,
            std::span<SBufferImageCopy>
        ) override {}
        bool IsValid() const override { return true; }

      private:
        void Destroy() override {}
        void CreateResource(const SImageCreateInfo&) override {}
        void GenerateMipmaps(const CommandBuffer*, EImageLayout) override {}
        void CopyMip(
            const CommandBuffer*,
            Image*,
            const Extent3D&,
            const Extent3D&,
            uint32_t
        ) override {}
    };

    /** @brief Creates pool images without a GPU. */
    class TestImagePool final : public ImagePool
    {
      public:
        /**
         * @brief Creates an empty pool.
         * @param context Context that outlives the pool.
         */
        explicit TestImagePool(const GraphicsContext& context) : ImagePool(context) {}

      private:
        /**
         * @brief Creates an image that needs no GPU storage.
         * @param info Description reported by the image.
         */
        Ref<Image> CreateImage(const SImageCreateInfo& info) const override
        {
            return CreateRef<PoolImage>(info);
        }
    };

    /** @brief Describes a small color image. */
    SImageCreateInfo CreateColorInfo()
    {
        return { .Width = 4, .Height = 4, .Format = EImageFormat::R8G8B8A8_UNORM };
    }
}

TEST(ImagePoolTest, MatchesTheWholeDescription)
{
    const TestGraphicsContext context;
    TestImagePool pool(context);
    const auto image = pool.Acquire(CreateColorInfo())->Image;
    EXPECT_EQ(pool.Acquire(CreateColorInfo())->Image, image);

    std::vector<SImageCreateInfo> others(9, CreateColorInfo());
    others[0].Width = 8;
    others[1].Height = 8;
    others[2].Depth = 2;
    others[3].Type = EImageType::_3D;
    others[4].Format = EImageFormat::R16G16B16A16_SFLOAT;
    others[5].MipLevels = 2;
    others[6].ArrayLayers = 2;
    others[7].Usage = EImageUsage::Storage;
    others[8].InitialLayout = EImageLayout::General;

    for (size_t index = 0; index < others.size(); ++index)
    {
        EXPECT_NE(pool.Acquire(others[index])->Image, image) << index;
        EXPECT_EQ(pool.GetImageCount(), index + 2);
    }
}

TEST(ImagePoolTest, DoesNotShareImagesInUse)
{
    const TestGraphicsContext context;
    TestImagePool pool(context);
    auto first = pool.Acquire(CreateColorInfo());
    const auto second = pool.Acquire(CreateColorInfo());
    EXPECT_NE(first->Image, second->Image);

    // Other owners of the image, such as shader descriptors, do not keep it in use.
    const auto image = first->Image;
    first.reset();
    EXPECT_EQ(pool.Acquire(CreateColorInfo())->Image, image);
}

TEST(ImagePoolTest, ReleasesImagesThatRecentFramesDidNotUse)
{
    const TestGraphicsContext context;
    TestImagePool pool(context);
    auto storageInfo = CreateColorInfo();
    storageInfo.Usage = EImageUsage::Storage;

    auto held = pool.Acquire(CreateColorInfo());
    pool.Acquire(storageInfo);

    for (uint64_t frame = 0; frame < ImagePool::UNUSED_FRAMES; ++frame)
        pool.BeginFrame();
    EXPECT_EQ(pool.GetImageCount(), 2u);

    pool.BeginFrame();
    EXPECT_EQ(pool.GetImageCount(), 1u);

    held.reset();
    pool.BeginFrame();
    EXPECT_EQ(pool.GetImageCount(), 0u);
}

TEST(ImagePoolTest, RejectsInitialPixels)
{
    const TestGraphicsContext context;
    TestImagePool pool(context);
    constexpr uint32_t pixel = 0;

    auto baseLevel = CreateColorInfo();
    baseLevel.InitialData = &pixel;
    EXPECT_FALSE(pool.Acquire(baseLevel));

    const std::array mips{ SImageMipData{ .Data = &pixel, .Size = sizeof(pixel) } };
    auto mipChain = CreateColorInfo();
    mipChain.InitialMipData = mips;
    EXPECT_FALSE(pool.Acquire(mipChain));
    EXPECT_EQ(pool.GetImageCount(), 0u);
}
