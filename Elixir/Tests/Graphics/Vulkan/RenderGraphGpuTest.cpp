#include <gtest/gtest.h>

#include "VulkanTestContext.h"
#include <Engine/Graphics/PostProcessor.h>
#include <Engine/Graphics/Shader/ShaderLoader.h>
#include <Graphics/Vulkan/VulkanBuffer.h>
#include <Graphics/Vulkan/VulkanCommandBuffer.h>
#include <Graphics/Vulkan/VulkanImage.h>
#include <cmath>

using namespace Elixir;
using namespace Elixir::Vulkan;

TEST(VulkanShaderTest, PostProcessRenderGraphProducesExpectedBloomAndToneMappedPixels)
{
    const auto context = VulkanTestContext::Get().GetGraphicsContext();
    ShaderLoader loader(context);
    const Extent3D extent{16, 16, 1};
    const auto scene = Image::Create(context, {
        .Width = extent.Width,
        .Height = extent.Height,
        .Format = EImageFormat::R16G16B16A16_SFLOAT,
        .Usage = EImageUsage::Sampled | EImageUsage::TransferDst,
        .InitialLayout = EImageLayout::General,
    });
    const auto output = Image::Create(context, {
        .Width = extent.Width,
        .Height = extent.Height,
        .Format = EImageFormat::R8G8B8A8_SRGB,
        .Usage = EImageUsage::ColorAttachment | EImageUsage::TransferSrc,
        .InitialLayout = EImageLayout::General,
    });
    ASSERT_TRUE(scene && output);
    PostProcessor postProcess(context, &loader, extent);
    {
        const auto command = context->GetUploadCommandBuffer();
        command->Begin();
        scene->Transition(command, EImageLayout::TransferDst);
        const VkClearColorValue color{{0.125f, 0.5f, 2.0f, 1.0f}};
        const VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        vkCmdClearColorImage(
            static_cast<VulkanCommandBuffer*>(command.get())->GetVulkanCommandBuffer(),
            TryToGetVulkanImageHandle(scene.get()),
            VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            &color,
            1,
            &range
        );
        scene->Transition(command, EImageLayout::General);
        command->Flush();
    }
    auto info = StagingBuffer::CreateBufferInfo(16 * 16 * 4, nullptr);
    info.Usage = EBufferUsage::TransferDst;
    const Ref<StagingBuffer> readback = CreateRef<VulkanStagingBuffer>(context, info);
    ASSERT_TRUE(readback);
    for (const auto settings : {glm::vec2(0, 0), glm::vec2(0.25f, 0), glm::vec2(0.25f, -1)})
    {
        SCOPED_TRACE(settings.x);
        postProcess.GetSettings().BloomIntensity = settings.x;
        postProcess.GetSettings().Exposure = settings.y;
        bool applied = false;
        context->RenderFrame([&]()
        {
            postProcess.Apply(scene, output);
            applied = true;
        });
        ASSERT_TRUE(context->RunRenderTaskAndWait([] {}));
        context->WaitDeviceIdle();
        ASSERT_TRUE(applied);
        const auto command = context->GetUploadCommandBuffer();
        command->Begin();
        output->Transition(command, EImageLayout::TransferSrc);
        VkBufferImageCopy region{};
        region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        region.imageExtent = {16, 16, 1};
        vkCmdCopyImageToBuffer(
            static_cast<VulkanCommandBuffer*>(command.get())->GetVulkanCommandBuffer(),
            TryToGetVulkanImageHandle(output.get()),
            VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            static_cast<const VulkanStagingBuffer*>(readback.get())->GetVulkanBuffer(),
            1,
            &region
        );
        VkMemoryBarrier hostBarrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        hostBarrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        hostBarrier.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
        vkCmdPipelineBarrier(
            static_cast<VulkanCommandBuffer*>(command.get())->GetVulkanCommandBuffer(),
            VK_PIPELINE_STAGE_TRANSFER_BIT,
            VK_PIPELINE_STAGE_HOST_BIT,
            0,
            1,
            &hostBarrier,
            0,
            nullptr,
            0,
            nullptr
        );
        output->Transition(command, EImageLayout::General);
        command->Flush();
        const auto* bytes = static_cast<const uint8_t*>(readback->Map());
        const std::array<float, 3> input{0.125f, 0.5f, 2.0f};
        for (uint32_t channel = 0; channel < input.size(); ++channel)
        {
            // Constant input makes the bloom kernel equal to its thresholded source.
            const float hdr = input[channel] * (1 + 0.5f * settings.x) * std::exp2(settings.y);
            const float mapped = std::clamp(
                hdr * (2.51f * hdr + 0.03f) / (hdr * (2.43f * hdr + 0.59f) + 0.14f),
                0.0f,
                1.0f
            );
            const float srgb = mapped <= 0.0031308f ? 12.92f * mapped
                : 1.055f * std::pow(mapped, 1.0f / 2.4f) - 0.055f;
            const int expected = int(std::lround(srgb * 255));
            for (uint32_t pixel = 0; pixel < 16 * 16; ++pixel)
                EXPECT_NEAR(int(bytes[pixel * 4 + channel]), expected, 2);
        }
        for (uint32_t pixel = 0; pixel < 16 * 16; ++pixel)
            EXPECT_EQ(bytes[pixel * 4 + 3], 255);
        readback->Unmap();
    }
}
