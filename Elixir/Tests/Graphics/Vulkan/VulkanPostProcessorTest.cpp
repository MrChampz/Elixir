#include <gtest/gtest.h>
using namespace testing;

#include <Engine/Graphics/CommandBuffer.h>
#include <Engine/Graphics/PostProcessor.h>
#include <Engine/Graphics/Shader/ShaderLoader.h>
#include <Graphics/Vulkan/VulkanBuffer.h>
#include <Graphics/Vulkan/VulkanCommandBuffer.h>
#include <Graphics/Vulkan/VulkanImage.h>

#include <glm/gtc/packing.hpp>

#include "HostReadback.h"
#include "RenderGraphFrame.h"
#include "VulkanTestContext.h"

using namespace Elixir::Vulkan;

namespace
{
    constexpr uint32_t TargetSize = 16;

    using Pixel = std::array<uint8_t, 4>;

    /** @brief Creates HDR texels with a color gradient and a bright square in the center. */
    std::vector<uint64_t> CreateSceneTexels()
    {
        std::vector<uint64_t> texels;
        texels.reserve(TargetSize * TargetSize);

        for (uint32_t y = 0; y < TargetSize; ++y)
        {
            for (uint32_t x = 0; x < TargetSize; ++x)
            {
                const bool bright = x >= 6 && x < 10 && y >= 6 && y < 10;
                const glm::vec4 color(
                    (float)x / TargetSize,
                    (float)y / TargetSize,
                    bright ? 8.0f : 0.1f,
                    1.0f
                );
                texels.push_back(glm::packHalf4x16(color));
            }
        }

        return texels;
    }

    /**
     * @brief Copies an RGBA8 image to the CPU.
     * @param context Graphics context that owns the image.
     * @param image Image with TransferSrc usage.
     */
    std::vector<Pixel> ReadPixels(
        const VulkanGraphicsContext* context,
        const Ref<Image>& image
    )
    {
        std::vector<Pixel> pixels(TargetSize * TargetSize);
        const auto size = pixels.size() * sizeof(Pixel);

        auto info = StagingBuffer::CreateBufferInfo(size, nullptr);
        info.Usage = EBufferUsage::TransferDst;
        const Ref<StagingBuffer> readback = CreateRef<VulkanStagingBuffer>(context, info);

        const auto copy = [&]
        {
            const auto cmd = context->GetPrimaryCommandBuffer();
            cmd->Begin();
            image->Barrier(cmd.get());

            VkBufferImageCopy region{};
            region.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
            region.imageExtent = { TargetSize, TargetSize, 1 };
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

        std::memcpy(pixels.data(), readback->Map(), size);
        readback->Unmap();
        return pixels;
    }
}

TEST(VulkanPostProcessorTest, AppliesBloomAndToneMapping)
{
    const auto context = VulkanTestContext::Get().GetGraphicsContext();
    const ShaderLoader loader(context);

    const auto texels = CreateSceneTexels();
    const auto scene = Image::Create(context, {
        .Width = TargetSize,
        .Height = TargetSize,
        .Format = EImageFormat::R16G16B16A16_SFLOAT,
        .Usage = EImageUsage::Sampled,
        .InitialLayout = EImageLayout::General,
        .InitialData = texels.data()
    });
    const auto target = Image::Create(context, {
        .Width = TargetSize,
        .Height = TargetSize,
        .Format = EImageFormat::R8G8B8A8_SRGB,
        .Usage = EImageUsage::RenderTarget | EImageUsage::TransferSrc,
        .InitialLayout = EImageLayout::General
    });
    ASSERT_TRUE(scene && target);

    PostProcessor postProcessor(context, &loader, scene->GetExtent());
    postProcessor.GetSettings().BloomIntensity = 0.5f;

    struct SExpectedPixel
    {
        uint32_t X;
        uint32_t Y;
        std::array<int, 4> Color;
    };

    // The bright square spreads by the bloom radius: (0, 0) receives bloom, (0, 4) does not.
    constexpr std::array expectedPixels{
        SExpectedPixel{ 0, 0, { 13, 13, 181, 255 } },
        SExpectedPixel{ 0, 4, { 0, 165, 99, 255 } },
        SExpectedPixel{ 7, 7, { 205, 205, 255, 255 } },
        SExpectedPixel{ 12, 12, { 224, 224, 181, 255 } },
        SExpectedPixel{ 15, 15, { 231, 231, 182, 255 } }
    };

    // The second frame checks that nothing depends on the initial contents of the targets.
    for (int frame = 0; frame < 2; ++frame)
    {
        context->RenderFrame([&]
        {
            RecordRenderGraph(context, target, [&](auto& graphBuilder, const auto output)
            {
                const auto sceneColor = graphBuilder.RegisterExternalImage("Scene", scene);
                postProcessor.AddPasses(graphBuilder, sceneColor, output);
            });
        });
        ASSERT_TRUE(context->RunRenderTaskAndWait([] {}));
        context->WaitDeviceIdle();

        const auto pixels = ReadPixels(context, target);
        for (const auto& [x, y, color] : expectedPixels)
        {
            SCOPED_TRACE(std::format("Frame {}, pixel ({}, {})", frame, x, y));
            for (size_t channel = 0; channel < color.size(); ++channel)
                EXPECT_NEAR(pixels[y * TargetSize + x][channel], color[channel], 2);
        }
    }
}

TEST(VulkanPostProcessorTest, IgnoresMissingTargets)
{
    const auto context = VulkanTestContext::Get().GetGraphicsContext();
    const ShaderLoader loader(context);

    const auto image = Image::Create(context, {
        .Width = TargetSize,
        .Height = TargetSize,
        .Format = EImageFormat::R8G8B8A8_SRGB,
        .Usage = EImageUsage::RenderTarget | EImageUsage::Sampled,
        .InitialLayout = EImageLayout::General
    });
    ASSERT_TRUE(image);

    PostProcessor postProcessor(context, &loader, image->GetExtent());

    context->RenderFrame([&]
    {
        // The errors must not fail the graph that other systems share.
        RecordRenderGraph(context, image, [&](auto& graphBuilder, const auto target)
        {
            postProcessor.AddPasses(graphBuilder, {}, target);
            postProcessor.AddPasses(graphBuilder, target, {});
        });
    });
    EXPECT_TRUE(context->RunRenderTaskAndWait([] {}));
    context->WaitDeviceIdle();
}

TEST(VulkanPostProcessorTest, SeveralProcessorsShareOneGraph)
{
    const auto context = VulkanTestContext::Get().GetGraphicsContext();
    const ShaderLoader loader(context);

    const auto texels = CreateSceneTexels();
    const auto scene = Image::Create(context, {
        .Width = TargetSize,
        .Height = TargetSize,
        .Format = EImageFormat::R16G16B16A16_SFLOAT,
        .Usage = EImageUsage::Sampled,
        .InitialLayout = EImageLayout::General,
        .InitialData = texels.data()
    });
    const auto createTarget = [context]
    {
        return Image::Create(context, {
            .Width = TargetSize,
            .Height = TargetSize,
            .Format = EImageFormat::R8G8B8A8_SRGB,
            .Usage = EImageUsage::RenderTarget | EImageUsage::TransferSrc,
            .InitialLayout = EImageLayout::General
        });
    };
    const auto normal = createTarget();
    const auto dark = createTarget();
    ASSERT_TRUE(scene && normal && dark);

    PostProcessor normalProcessor(context, &loader, scene->GetExtent());
    PostProcessor darkProcessor(context, &loader, scene->GetExtent());
    darkProcessor.GetSettings().Exposure = -20.0f;

    context->RenderFrame([&]
    {
        RecordRenderGraph(context, dark, [&](auto& graphBuilder, const auto darkOutput)
        {
            const auto sceneColor = graphBuilder.RegisterExternalImage("Scene", scene);
            const auto normalOutput = graphBuilder.RegisterExternalImage("Normal", normal);
            normalProcessor.AddPasses(graphBuilder, sceneColor, normalOutput);
            graphBuilder.MarkOutput(normalOutput);
            darkProcessor.AddPasses(graphBuilder, sceneColor, darkOutput);
        });
    });
    ASSERT_TRUE(context->RunRenderTaskAndWait([] {}));
    context->WaitDeviceIdle();

    // Passes execute after both processors added theirs, each with its own settings.
    constexpr auto center = 7 * TargetSize + 7;
    EXPECT_GT(ReadPixels(context, normal)[center][2], 200);
    EXPECT_LT(ReadPixels(context, dark)[center][2], 10);
}
