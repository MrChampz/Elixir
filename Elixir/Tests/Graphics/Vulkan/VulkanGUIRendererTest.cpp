#include <gtest/gtest.h>
using namespace testing;

#include <Engine/GUI/Renderer/Renderer.h>
#include <Graphics/Vulkan/VulkanBuffer.h>
#include <Graphics/Vulkan/VulkanCommandBuffer.h>
#include <Graphics/Vulkan/VulkanImage.h>

#include "HostReadback.h"
#include "RenderGraphFrame.h"
#include "VulkanTestContext.h"

using namespace Elixir::Vulkan;
using namespace Elixir::Renderer;

namespace
{
    using Pixel = std::array<uint8_t, 4>;

    /**
     * @brief Creates a small image that a preview renders and the GUI samples.
     * @param context Graphics context that owns the image.
     */
    Ref<Image> CreatePreview(const GraphicsContext* context)
    {
        return Image::Create(context, {
            .Width = 16,
            .Height = 16,
            .Format = EImageFormat::R8G8B8A8_SRGB,
            .Usage = EImageUsage::RenderTarget | EImageUsage::Sampled,
            .InitialLayout = EImageLayout::General
        });
    }

    /**
     * @brief Reads one RGBA8 pixel after the GPU finished the frame.
     * @param context Graphics context that owns the image.
     * @param image Image with TransferSrc usage and General layout.
     * @param x Horizontal position in texels.
     * @param y Vertical position in texels.
     */
    Pixel ReadPixel(
        const VulkanGraphicsContext* context,
        const Ref<Image>& image,
        const int32_t x,
        const int32_t y
    )
    {
        Pixel pixel{};
        auto info = StagingBuffer::CreateBufferInfo(sizeof(pixel), nullptr);
        info.Usage = EBufferUsage::TransferDst;
        const Ref<StagingBuffer> readback = CreateRef<VulkanStagingBuffer>(context, info);

        const auto copy = [&]
        {
            const auto cmd = context->GetPrimaryCommandBuffer();
            cmd->Begin();
            image->Transition(cmd, EImageLayout::General);
            image->Barrier(cmd.get());

            VkBufferImageCopy region{};
            region.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
            region.imageOffset = { x, y, 0 };
            region.imageExtent = { 1, 1, 1 };
            vkCmdCopyImageToBuffer(
                static_cast<VulkanCommandBuffer*>(cmd.get())->GetVulkanCommandBuffer(),
                TryToGetVulkanImageHandle(image.get()),
                VK_IMAGE_LAYOUT_GENERAL,
                static_cast<const VulkanStagingBuffer*>(readback.get())->GetVulkanBuffer(),
                1,
                &region
            );
            MakeCopiesVisibleToHost(cmd);
            cmd->Flush();
        };
        EXPECT_TRUE(context->RunRenderTaskAndWait(copy));

        std::memcpy(pixel.data(), readback->Map(), sizeof(pixel));
        readback->Unmap();
        return pixel;
    }
}

TEST(VulkanGUIRendererTest, DrawsPreviewsOfTheSameGraphAndCullsUnusedOnes)
{
    const auto context = VulkanTestContext::Get().GetGraphicsContext();
    const ShaderLoader loader(context);

    const auto output = context->GetRenderTarget();
    const auto shown = CreatePreview(context);
    const auto hidden = CreatePreview(context);
    ASSERT_TRUE(output && shown && hidden);

    const Extent2D extent = output->GetExtent();
    GUI::Renderer renderer(context, &loader, extent);

    // The preview covers the left half, in GUI units, and appears twice in the batch.
    const auto scale = context->GetDPIScale();
    const SRect rect{
        .Position = { 0.0f, 0.0f },
        .Size = { extent.Width / scale / 2.0f, extent.Height / scale }
    };
    GUI::RenderBatch batch;
    batch.AddImage(shown, rect, { 1.0f, 1.0f, 1.0f, 1.0f });
    batch.AddImage(shown, rect, { 1.0f, 1.0f, 1.0f, 1.0f });
    batch.Sort();

    uint32_t shownCount = 0;
    uint32_t hiddenCount = 0;

    // Images that the GUI registers become visible to shaders in the next frame.
    context->RenderFrame([&] { renderer.Rebuild(batch); });
    ASSERT_TRUE(context->RunRenderTaskAndWait([] {}));

    for (uint32_t frame = 0; frame < 2; ++frame)
    {
        context->RenderFrame([&]
        {
            RecordRenderGraph(context, output, [&](auto& graphBuilder, const auto target)
            {
                const auto addClear = [&graphBuilder](
                    const Ref<Image>& image,
                    const glm::vec4& color,
                    uint32_t& count
                )
                {
                    // The GUI must accept contents that only exist after this pass.
                    const auto handle = graphBuilder.RegisterExternalImage(
                        "Target",
                        image,
                        ERGInitialContents::None
                    );
                    graphBuilder.AddPass(
                        "Clear Target",
                        {
                            .RenderTarget = SRGRenderTarget{
                                handle,
                                ELoadAction::Clear,
                                color
                            }
                        },
                        [&count](const RenderGraphPassContext&) { ++count; }
                    );
                };

                addClear(shown, { 1.0f, 0.0f, 0.0f, 1.0f }, shownCount);
                addClear(hidden, { 0.0f, 1.0f, 0.0f, 1.0f }, hiddenCount);
                graphBuilder.AddPass(
                    "Background",
                    {
                        .RenderTarget = SRGRenderTarget{
                            target,
                            ELoadAction::Clear,
                            { 0.0f, 0.0f, 1.0f, 1.0f }
                        }
                    },
                    [](const RenderGraphPassContext&) {}
                );
                renderer.AddPasses(graphBuilder, target);
            });
        });
        ASSERT_TRUE(context->RunRenderTaskAndWait([] {}));
        context->WaitDeviceIdle();

        SCOPED_TRACE(std::format("Frame {}", frame));
        const auto x = (int32_t)extent.Width;
        const auto y = (int32_t)extent.Height / 2;
        EXPECT_EQ(ReadPixel(context, output, x / 4, y), (Pixel{ 255, 0, 0, 255 }));
        EXPECT_EQ(ReadPixel(context, output, x * 3 / 4, y), (Pixel{ 0, 0, 255, 255 }));
    }

    EXPECT_EQ(shownCount, 2u);
    EXPECT_EQ(hiddenCount, 0u);
}
