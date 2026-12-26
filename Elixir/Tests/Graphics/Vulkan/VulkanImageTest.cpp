#include <gtest/gtest.h>

#include <Engine/Graphics/Texture.h>
#include <Engine/GUI/Renderer/RenderBatch.h>
#include <Engine/Graphics/ImageSet.h>
#include <Engine/Materials/Rendering/Renderer.h>
#include <Engine/Materials/Rendering/TextureRegistry.h>
#include <Graphics/Vulkan/VulkanImage.h>
#include <Graphics/Vulkan/VulkanBuffer.h>
#include <Graphics/Vulkan/VulkanCommandBuffer.h>
#include <Graphics/Vulkan/VulkanGraphicsContext.h>
#include <Graphics/Vulkan/VulkanDescriptorPool.h>
#include "VulkanTestContext.h"

#include <array>

using namespace Elixir;
using namespace Elixir::Vulkan;

class VulkanImageTest : public testing::Test
{
  protected:
    static void SetUpTestSuite()
    {
        Context = VulkanTestContext::Get().GetGraphicsContext();
    }

    static std::vector<uint8_t> ReadMip(const Ref<Image>& image, uint32_t level, uint32_t layer = 0)
    {
        SBufferCreateInfo bufferInfo{};
        bufferInfo.Buffer = SBuffer(image->GetMipSize(level));
        bufferInfo.Usage = EBufferUsage::TransferDst;
        bufferInfo.AllocationInfo.RequiredFlags = EMemoryProperty::HostVisible | EMemoryProperty::HostCoherent;
        const Ref<StagingBuffer> buffer = CreateRef<VulkanStagingBuffer>(Context, bufferInfo);
        const auto uploaded = Context->Upload([&](const Ref<CommandBuffer>& cmd)
        {
            const auto layout = image->GetLayout();
            image->Transition(cmd, EImageLayout::TransferSrc);
            VkBufferImageCopy region{};
            region.imageSubresource = {
                Converters::GetImageAspect(image->GetAspect()), level, layer, 1
            };
            const auto extent = image->GetMipExtent(level);
            region.imageExtent = { extent.Width, extent.Height, extent.Depth };
            vkCmdCopyImageToBuffer(
                static_cast<VulkanCommandBuffer*>(cmd.get())->GetVulkanCommandBuffer(),
                TryToGetVulkanImageHandle(image.get()), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                static_cast<const VulkanStagingBuffer*>(buffer.get())->GetVulkanBuffer(), 1, &region
            );
            VkMemoryBarrier barrier{ VK_STRUCTURE_TYPE_MEMORY_BARRIER };
            barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            barrier.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
            vkCmdPipelineBarrier(
                static_cast<VulkanCommandBuffer*>(cmd.get())->GetVulkanCommandBuffer(),
                VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0,
                1, &barrier, 0, nullptr, 0, nullptr
            );
            image->Transition(cmd, layout);
        });
        EXPECT_TRUE(uploaded);
        const auto* data = static_cast<const uint8_t*>(buffer->Map());
        std::vector<uint8_t> result(data, data + image->GetMipSize(level));
        buffer->Unmap();
        return result;
    }

    static GraphicsContext* Context;
};

GraphicsContext* VulkanImageTest::Context = nullptr;

TEST_F(VulkanImageTest, MaterialRendererAcceptsIndependentMatchingAttachments)
{
    const auto color = Image::Create(Context, {
        .Width = 96, .Height = 48, .Format = EImageFormat::R16G16B16A16_SFLOAT,
        .Usage = EImageUsage::ColorAttachment | EImageUsage::Sampled,
        .InitialLayout = EImageLayout::General,
    });
    const auto depth = Image::Create(Context, {
        .Width = 96, .Height = 48, .Format = EImageFormat::D32_SFLOAT,
        .Usage = EImageUsage::DepthStencilAttachment,
        .InitialLayout = EImageLayout::DepthAttachment,
    });
    const auto mismatchedDepth = Image::Create(Context, {
        .Width = 48, .Height = 48, .Format = EImageFormat::D32_SFLOAT,
        .Usage = EImageUsage::DepthStencilAttachment,
        .InitialLayout = EImageLayout::DepthAttachment,
    });
    ASSERT_TRUE(color && depth && mismatchedDepth);
    Materials::Rendering::Renderer renderer(Context, 8, color);
    EXPECT_TRUE(renderer.SetRenderTargets(color, depth));
    EXPECT_FALSE(renderer.SetRenderTargets(color, mismatchedDepth));
    EXPECT_FALSE(renderer.SetRenderTargets(color, color));
    EXPECT_FALSE(renderer.SetRenderTargets(nullptr, depth));
    EXPECT_TRUE(renderer.SetRenderTargets(color, depth));
    // Publish the fallback texture as a frame would before releasing the renderer.
    static_cast<VulkanGraphicsContext*>(Context)->GetBindlessDescriptorPool()->FlushDescriptors();
}

TEST_F(VulkanImageTest, VulkanImageCannotBeCopiedOrMoved)
{
    EXPECT_FALSE(std::is_copy_constructible_v<VulkanImage>);
    EXPECT_FALSE(std::is_copy_assignable_v<VulkanImage>);
    EXPECT_FALSE(std::is_move_constructible_v<VulkanImage>);
    EXPECT_FALSE(std::is_move_assignable_v<VulkanImage>);
}

TEST_F(VulkanImageTest, CreatesAndDestroysAnImage)
{
    auto image = Image::Create(Context, EImageFormat::R8G8B8A8_SRGB, 800);
    ASSERT_NE(TryToGetVulkanImageHandle(image.get()), VK_NULL_HANDLE);
    EXPECT_EQ(image->GetWidth(), 800u);
    EXPECT_EQ(image->GetSize(), 800u * 4u);
    EXPECT_EQ(image->GetType(), EImageType::_1D);
    EXPECT_EQ(image->GetFormat(), EImageFormat::R8G8B8A8_SRGB);
    EXPECT_EQ(image->GetMipLevels(), 1u);
    EXPECT_EQ(
        image->GetUsage(),
        EImageUsage::Sampled | EImageUsage::TransferSrc | EImageUsage::TransferDst
    );
    EXPECT_EQ(image->GetLayout(), EImageLayout::Undefined);
    EXPECT_NO_THROW(image.reset());
    EXPECT_EQ(TryToGetVulkanImageHandle(nullptr), VK_NULL_HANDLE);
}

TEST_F(VulkanImageTest, DepthImagesUseTheSameBackend)
{
    for (const auto format : { EImageFormat::D32_SFLOAT, EImageFormat::D32_SFLOAT_S8_UINT })
    {
        const bool stencil = format == EImageFormat::D32_SFLOAT_S8_UINT;
        SImageCreateInfo info{
            .Width = 64, .Height = 32, .Format = format,
            .Usage = EImageUsage::Sampled | EImageUsage::DepthStencilAttachment,
            .InitialLayout = stencil ? EImageLayout::DepthStencilAttachment : EImageLayout::DepthAttachment
        };
        const auto image = Image::Create(Context, info);
        ASSERT_NE(TryToGetVulkanImage(image.get()), nullptr);
        EXPECT_EQ(image->GetHeight(), 32u);
        EXPECT_EQ(image->GetLayout(), info.InitialLayout);
        EXPECT_EQ(image->GetAspect(), stencil ? EImageAspect::Depth | EImageAspect::Stencil : EImageAspect::Depth);
    }
}

TEST_F(VulkanImageTest, DepthImagesWithoutAttachmentUsageAreUploadedWithoutValidationErrors)
{
    const auto instance = static_cast<VulkanGraphicsContext*>(Context)->GetInstance();
    const auto createMessenger = (PFN_vkCreateDebugUtilsMessengerEXT)vkGetInstanceProcAddr(
        instance,
        "vkCreateDebugUtilsMessengerEXT"
    );
    const auto destroyMessenger = (PFN_vkDestroyDebugUtilsMessengerEXT)vkGetInstanceProcAddr(
        instance,
        "vkDestroyDebugUtilsMessengerEXT"
    );
    if (!createMessenger || !destroyMessenger)
        GTEST_SKIP() << "Requires Vulkan validation messages.";

    std::vector<std::string> errors;
    VkDebugUtilsMessengerCreateInfoEXT messengerInfo{
        VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT
    };
    messengerInfo.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
    messengerInfo.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT;
    messengerInfo.pUserData = &errors;
    messengerInfo.pfnUserCallback = [](
        VkDebugUtilsMessageSeverityFlagBitsEXT,
        VkDebugUtilsMessageTypeFlagsEXT,
        const VkDebugUtilsMessengerCallbackDataEXT* data,
        void* userData
    ) -> VkBool32
    {
        static_cast<std::vector<std::string>*>(userData)->emplace_back(data->pMessage);
        return VK_FALSE;
    };

    VkDebugUtilsMessengerEXT messenger = VK_NULL_HANDLE;
    ASSERT_EQ(createMessenger(instance, &messengerInfo, nullptr, &messenger), VK_SUCCESS);

    std::array<float, 16> depths;
    for (size_t index = 0; index < depths.size(); ++index)
        depths[index] = static_cast<float>(index) / depths.size();

    const auto depth = Image::Create(
        Context,
        {
            .Width = 4, .Height = 4, .Format = EImageFormat::D32_SFLOAT,
            .Usage = EImageUsage::Sampled,
            .InitialLayout = EImageLayout::ShaderReadOnly,
            .InitialData = depths.data(),
        }
    );
    const auto depthStencil = Image::Create(
        Context,
        {
            .Width = 4, .Height = 4, .Format = EImageFormat::D32_SFLOAT_S8_UINT,
            .Usage = EImageUsage::Sampled,
            .InitialLayout = EImageLayout::ShaderReadOnly,
        }
    );
    const auto pixels = depth ? ReadMip(depth, 0) : std::vector<uint8_t>{};
    destroyMessenger(instance, messenger, nullptr);

    ASSERT_TRUE(depth && depthStencil);
    EXPECT_EQ(depth->GetAspect(), EImageAspect::Depth);
    EXPECT_EQ(depthStencil->GetAspect(), EImageAspect::Depth | EImageAspect::Stencil);
    ASSERT_EQ(pixels.size(), sizeof(depths));
    EXPECT_EQ(std::memcmp(pixels.data(), depths.data(), sizeof(depths)), 0);
    for (const auto& error : errors)
        ADD_FAILURE() << error;
}

TEST_F(VulkanImageTest, ColorFormatsCannotBeDepthStencilAttachments)
{
    const auto image = Image::Create(
        Context,
        {
            .Width = 4, .Height = 4, .Format = EImageFormat::R8G8B8A8_UNORM,
            .Usage = EImageUsage::DepthStencilAttachment,
        }
    );
    EXPECT_FALSE(image);
}

TEST_F(VulkanImageTest, DepthDataIsUploadedOnTheGraphicsQueue)
{
    std::array<float, 16 * 8> depths{};
    for (size_t i = 0; i < depths.size(); ++i)
        depths[i] = (float)i / (float)depths.size();

    const auto image = Image::Create(Context, {
        .Width = 16, .Height = 8, .Format = EImageFormat::D32_SFLOAT,
        .Usage = EImageUsage::Sampled | EImageUsage::DepthStencilAttachment |
            EImageUsage::TransferSrc | EImageUsage::TransferDst,
        .InitialLayout = EImageLayout::ShaderReadOnly,
        .InitialData = depths.data(),
    });
    ASSERT_NE(TryToGetVulkanImage(image.get()), nullptr);

    // A transfer queue without graphics support cannot copy depth data.
    ASSERT_TRUE(image->GetUploadSyncPoint().IsValid());
    EXPECT_EQ(image->GetUploadSyncPoint().Queue, EQueueType::Graphics);

    const auto pixels = ReadMip(image, 0);
    ASSERT_EQ(pixels.size(), sizeof(depths));
    EXPECT_EQ(std::memcmp(pixels.data(), depths.data(), sizeof(depths)), 0);
}

TEST_F(VulkanImageTest, TextureOwnsAnInitializedImageAndMetadata)
{
    std::array<uint8_t, 8 * 4 * 4> pixels;
    pixels.fill(128);
    STexture2DCreateInfo info;
    info.InitialData = pixels.data();
    info.Format = EImageFormat::R8G8B8A8_UNORM;
    info.Width = 8;
    info.Height = 4;
    info.MipLevels = 99;
    info.MipmapMode = EImageMipmapMode::SimpleAverage;
    info.Path = "procedural/test";
    info.HDR = true;
    auto texture = Texture2D::Create(Context, info);
    const auto image = texture->GetImage();
    ASSERT_TRUE(texture->IsValid());
    EXPECT_EQ(texture->GetPath(), info.Path);
    EXPECT_TRUE(texture->IsHDR());
    EXPECT_NE(texture->GetUUID(), image->GetUUID());
    EXPECT_EQ(image->GetMipLevels(), 4u);
    EXPECT_EQ(image->GetLayout(), EImageLayout::ShaderReadOnly);
    EXPECT_EQ(image->GetUsage(), EImageUsage::Sampled | EImageUsage::TransferSrc | EImageUsage::TransferDst);
    EXPECT_EQ(ReadMip(image, 3), (std::vector<uint8_t>{128, 128, 128, 128}));
    texture.reset();
    EXPECT_TRUE(image->IsValid());
}

TEST_F(VulkanImageTest, GUICommandRetainsThePreviewImageDirectly)
{
    auto image = Image::Create(Context, {
        .Width = 64, .Height = 32, .Type = EImageType::_2D,
        .Format = EImageFormat::R16G16B16A16_SFLOAT,
        .Usage = EImageUsage::Sampled | EImageUsage::ColorAttachment,
        .InitialLayout = EImageLayout::General,
    });
    ASSERT_TRUE(image);
    const auto handle = TryToGetVulkanImageHandle(image.get());
    const std::weak_ptr<Image> retained = image;
    GUI::RenderBatch batch;
    batch.AddImage(image, {{12, 24}, {64, 32}}, {1, 1, 1, 1}, 3);
    batch.Clip({{12, 24}, {64, 32}});
    ASSERT_EQ(batch.GetCommands().size(), 1u);
    const auto& command = batch.GetCommands().front();
    EXPECT_EQ(command.Image, image);
    EXPECT_EQ(command.TextureMapping, GUI::ETextureMapping::Stretch);
    EXPECT_EQ(command.Geometry.Position, glm::vec2(12, 24));
    EXPECT_EQ(command.RoundedClipRect.Size, glm::vec2(64, 32));
    EXPECT_EQ(command.ZOrder, 3);
    image.reset();
    EXPECT_FALSE(retained.expired());
    EXPECT_EQ(TryToGetVulkanImageHandle(command.Image.get()), handle);
    batch.Clear();
    EXPECT_TRUE(retained.expired());

    batch.AddImage(nullptr, {}, {1, 1, 1, 1});
    batch.AddImage(Image::Create(Context, EImageFormat::R8G8B8A8_UNORM, 4), {}, {1, 1, 1, 1});
    batch.AddImage(Image::Create(Context, {
        .Width = 8, .Height = 8, .Format = EImageFormat::D32_SFLOAT,
        .Usage = EImageUsage::Sampled | EImageUsage::DepthStencilAttachment,
        .InitialLayout = EImageLayout::DepthAttachment,
    }), {}, {1, 1, 1, 1});
    EXPECT_TRUE(batch.GetCommands().empty());
}

TEST_F(VulkanImageTest, TextureAssetsAndDirectImagesShareOneDescriptorRegistration)
{
    const auto texture = Texture2D::Create(Context, EImageFormat::R8G8B8A8_UNORM, 8, 8, nullptr);
    ASSERT_TRUE(texture);
    GUI::RenderBatch batch;
    batch.AddTexture(texture, {{0, 0}, {32, 32}}, {2, 3, 4, 5}, {1, 1, 1, 1});
    batch.AddIcon(texture, {{0, 0}, {16, 16}}, {1, 1, 1, 1});
    ASSERT_EQ(batch.GetCommands().size(), 2u);
    EXPECT_EQ(batch.GetCommands()[0].Image, texture->GetImage());
    EXPECT_EQ(batch.GetCommands()[0].TextureMapping, GUI::ETextureMapping::NineSlice);
    EXPECT_EQ(batch.GetCommands()[0].Border, glm::vec4(2, 3, 4, 5));
    EXPECT_EQ(batch.GetCommands()[1].Image, texture->GetImage());
    EXPECT_EQ(batch.GetCommands()[1].TextureMapping, GUI::ETextureMapping::Stretch);
    const auto first = ImageSet::Create(Context);
    const auto second = ImageSet::Create(Context);
    const auto pool = static_cast<VulkanGraphicsContext*>(Context)->GetBindlessDescriptorPool();
    const auto originalCount = pool->GetImageCount();
    const auto textureHandle = first->AddTexture(texture);
    ASSERT_TRUE(textureHandle.IsValid());
    EXPECT_EQ(first->AddImage(texture->GetImage()), textureHandle);
    EXPECT_EQ(first->GetImageCount(), 1u);
    EXPECT_EQ(second->AddImage(texture->GetImage()), textureHandle);
    EXPECT_EQ(pool->GetImageCount(), originalCount + 1);
    first->RemoveImage(textureHandle);
    EXPECT_EQ(pool->GetImage(textureHandle), texture->GetImage());
    EXPECT_EQ(first->GetImageCount(), 0u);
    first->RemoveImage(textureHandle); // A set cannot release another set's registration.
    EXPECT_EQ(pool->GetImage(textureHandle), texture->GetImage());
    second->Clear();
    EXPECT_EQ(second->GetImageCount(), 0u);
    EXPECT_FALSE(pool->GetImage(textureHandle));
    EXPECT_EQ(pool->GetImageCount(), originalCount);
    pool->FlushDescriptors(); // Removed images must not remain in pending descriptor writes.
    EXPECT_FALSE(first->AddImage(nullptr).IsValid());
    const auto attachmentOnly = Image::Create(Context, {
        .Width = 8, .Height = 8, .Format = EImageFormat::R8G8B8A8_UNORM,
        .Usage = EImageUsage::ColorAttachment,
        .InitialLayout = EImageLayout::General,
    });
    ASSERT_TRUE(attachmentOnly && attachmentOnly->IsValid());
    EXPECT_FALSE(first->AddImage(attachmentOnly).IsValid());
    batch.Clear();
    batch.AddImage(attachmentOnly, {}, {1, 1, 1, 1});
    EXPECT_TRUE(batch.GetCommands().empty());
}

TEST_F(VulkanImageTest, MaterialBindingsRetainSharedImagesUntilTheirLastTextureIsUnused)
{
    class SharedImageTexture final : public Texture
    {
    public:
        explicit SharedImageTexture(Ref<Image> image) : Texture(std::move(image), {}) {}
    };

    ASSERT_TRUE(Context->RunRenderTaskAndWait([&]
    {
        Materials::Rendering::TextureRegistry registry(Context);
        const auto pool = static_cast<VulkanGraphicsContext*>(Context)->GetBindlessDescriptorPool();
        const auto source = Texture2D::Create(Context, EImageFormat::R8G8B8A8_UNORM, 1, 1);
        ASSERT_TRUE(source);
        auto first = CreateRef<SharedImageTexture>(source->GetImage());
        const auto second = CreateRef<SharedImageTexture>(source->GetImage());
        EXPECT_NE(first->GetUUID(), second->GetUUID());
        const auto fallback = registry.GetFallbackIndex();
        ASSERT_NE(fallback, UINT32_MAX);

        registry.BeginFrame(1);
        EXPECT_EQ(registry.Resolve(first), fallback);
        registry.EndFrame();
        const auto handle = pool->GetImageHandle(source->GetImage());
        ASSERT_TRUE(handle.IsValid());

        // A new asset sharing an already published image must not wait another submission.
        registry.BeginFrame(2);
        EXPECT_EQ(registry.Resolve(second), handle.Index);
        EXPECT_EQ(registry.Find(first), handle.Index);
        registry.EndFrame();
        EXPECT_EQ(pool->GetImage(handle), source->GetImage());
        EXPECT_EQ(registry.GetImageSet()->GetImageCount(), 2u);

        first.reset();
        registry.BeginFrame(3);
        EXPECT_EQ(registry.Resolve(second), handle.Index);
        registry.EndFrame();
        EXPECT_EQ(pool->GetImage(handle), source->GetImage());

        registry.BeginFrame(4);
        registry.EndFrame();
        Context->WaitForSubmittedFrames();
        EXPECT_FALSE(pool->GetImage(handle));
        EXPECT_EQ(registry.GetImageSet()->GetImageCount(), 1u);

        registry.BeginFrame(5);
        EXPECT_EQ(registry.Resolve(second), fallback);
        registry.EndFrame();
        registry.BeginFrame(6);
        const auto rebound = registry.Resolve(second);
        ASSERT_TRUE(rebound);
        EXPECT_NE(*rebound, fallback);
        EXPECT_NE(*rebound, UINT32_MAX);
        registry.EndFrame();
        EXPECT_EQ(registry.GetImageSet()->GetImageCount(), 2u);
    }));
}

TEST_F(VulkanImageTest, MaterialTextureRegistrationFailureIsReportedAcrossSubmissions)
{
    class MissingImageTexture final : public Texture
    {
    public:
        MissingImageTexture() : Texture(nullptr, {}) {}
    };

    ASSERT_TRUE(Context->RunRenderTaskAndWait([&]
    {
        Materials::Rendering::TextureRegistry registry(Context);
        const auto fallback = registry.GetFallbackIndex();
        ASSERT_NE(fallback, UINT32_MAX);
        const auto rejected = CreateRef<MissingImageTexture>();
        const auto valid = Texture2D::Create(Context, EImageFormat::R8G8B8A8_UNORM, 1, 1);
        ASSERT_TRUE(valid);

        for (uint64_t submission = 1; submission <= 3; ++submission)
        {
            registry.BeginFrame(submission);
            EXPECT_FALSE(registry.Resolve(rejected));
            EXPECT_FALSE(registry.Resolve(rejected));
            EXPECT_EQ(registry.Find(rejected), fallback);
            EXPECT_EQ(registry.Resolve(nullptr), fallback);
            const auto index = registry.Resolve(valid);
            ASSERT_TRUE(index);
            if (submission == 1)
                EXPECT_EQ(*index, fallback);
            else
            {
                EXPECT_NE(*index, fallback);
                EXPECT_NE(*index, UINT32_MAX);
            }
            registry.EndFrame();
        }
        EXPECT_EQ(registry.GetImageSet()->GetImageCount(), 2u);
    }));
}

TEST_F(VulkanImageTest, NormalMapMipsAreGeneratedByImageAndUploaded)
{
    const std::array<uint8_t, 16> pixels{
        255, 128, 128, 20, 0, 127, 128, 40,
        128, 255, 128, 60, 127, 0, 255, 80
    };
    SImageCreateInfo info{
        .Width = 2, .Height = 2,
        .Format = EImageFormat::R8G8B8A8_UNORM,
        .MipmapMode = EImageMipmapMode::NormalMap,
        .MipLevels = 99,
        .Usage = EImageUsage::Sampled | EImageUsage::TransferSrc,
        .InitialLayout = EImageLayout::ShaderReadOnly,
        .InitialData = pixels.data(),
    };
    const auto image = Image::Create(Context, info);
    EXPECT_EQ(image->GetMipLevels(), 2u);
    EXPECT_EQ(ReadMip(image, 0), (std::vector<uint8_t>(pixels.begin(), pixels.end())));
    EXPECT_EQ(ReadMip(image, 1), (std::vector<uint8_t>{128, 128, 255, 50}));
    const auto description = image->GetCreateInfo();
    EXPECT_EQ(description.MipmapMode, EImageMipmapMode::LeaveExistingMips);
    EXPECT_EQ(description.InitialData, nullptr);
    EXPECT_TRUE(description.InitialMipData.empty());
    EXPECT_NO_THROW(Image::Create(Context, description));
}

TEST_F(VulkanImageTest, LeaveExistingMipsUploadsEveryLevelAndLayerWithoutRegeneration)
{
    std::array<uint8_t, 16> base;
    base.fill(10);
    const std::array<uint8_t, 4> lower{20, 40, 60, 80};
    const std::array<SImageMipData, 4> mips{{
        { base.data(), base.size(), 0, 0 },
        { lower.data(), lower.size(), 1, 0 },
        { base.data(), base.size(), 0, 1 },
        { lower.data(), lower.size(), 1, 1 },
    }};
    SImageCreateInfo info{
        .Width = 2, .Height = 2,
        .Format = EImageFormat::R8G8B8A8_UNORM,
        .MipmapMode = EImageMipmapMode::LeaveExistingMips,
        .MipLevels = 2, .ArrayLayers = 2,
        .Usage = EImageUsage::Sampled | EImageUsage::TransferSrc,
        .InitialLayout = EImageLayout::ShaderReadOnly,
        .InitialMipData = mips,
    };
    const auto image = Image::Create(Context, info);
    EXPECT_EQ(ReadMip(image, 0), (std::vector<uint8_t>(base.begin(), base.end())));
    EXPECT_EQ(ReadMip(image, 1), (std::vector<uint8_t>(lower.begin(), lower.end())));
    EXPECT_EQ(ReadMip(image, 1, 1), (std::vector<uint8_t>(lower.begin(), lower.end())));
}

TEST_F(VulkanImageTest, SimpleAverageHandlesEveryArrayLayer)
{
    std::array<uint8_t, 32> pixels;
    std::fill_n(pixels.begin(), 16, 40);
    std::fill_n(pixels.begin() + 16, 16, 80);
    const auto image = Image::Create(Context, {
        .Width = 2, .Height = 2,
        .Format = EImageFormat::R8G8B8A8_UNORM,
        .MipmapMode = EImageMipmapMode::SimpleAverage,
        .ArrayLayers = 2,
        .InitialLayout = EImageLayout::ShaderReadOnly,
        .InitialData = pixels.data(),
    });
    EXPECT_EQ(ReadMip(image, 1, 0), (std::vector<uint8_t>(4, 40)));
    EXPECT_EQ(ReadMip(image, 1, 1), (std::vector<uint8_t>(4, 80)));
}

TEST_F(VulkanImageTest, NoMipmapsIgnoresRequestedCount)
{
    auto image = Image::Create(Context, {
        .Width = 8, .Height = 4,
        .Format = EImageFormat::R8G8B8A8_UNORM,
        .MipLevels = 99,
    });
    EXPECT_EQ(image->GetMipLevels(), 1u);
}

TEST_F(VulkanImageTest, TransferOnlyImagesDoNotRequireAView)
{
    const auto image = Image::Create(Context, {
        .Width = 4, .Height = 4, .Format = EImageFormat::R8G8B8A8_UNORM,
        .Usage = EImageUsage::TransferSrc | EImageUsage::TransferDst
    });
    ASSERT_TRUE(image->IsValid());
    EXPECT_EQ(TryToGetVulkanImage(image.get())->GetVulkanImageView(), VK_NULL_HANDLE);
}

TEST_F(VulkanImageTest, TransitionUpdatesTheDescriptorLayout)
{
    auto info = Image::CreateImageInfo(EImageFormat::R8G8B8A8_UNORM, 64);
    info.Usage |= EImageUsage::TransferDst;
    info.InitialLayout = EImageLayout::TransferDst;
    const auto image = Image::Create(Context, info);
    const auto uploaded = Context->Upload([&](const Ref<CommandBuffer>& cmd)
    {
        image->Transition(cmd, EImageLayout::ShaderReadOnly);
    });
    ASSERT_TRUE(uploaded);
    EXPECT_EQ(image->GetLayout(), EImageLayout::ShaderReadOnly);
    EXPECT_EQ(TryToGetVulkanImage(image.get())->GetVulkanDescriptorInfo().imageLayout,
              VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
}

TEST_F(VulkanImageTest, ResizePreservesContentAndClampsTheAllocatedMipCount)
{
    std::array<uint8_t, 64> pixels;
    pixels.fill(80);
    const auto image = Image::Create(Context, {
        .Width = 4, .Height = 4,
        .Format = EImageFormat::R8G8B8A8_UNORM,
        .MipmapMode = EImageMipmapMode::SimpleAverage,
        .InitialLayout = EImageLayout::ShaderReadOnly,
        .InitialData = pixels.data(),
    });
    ASSERT_TRUE(Context->RunRenderTaskAndWait([image]() { image->Resize({ 2, 2, 1 }); }));
    EXPECT_EQ(image->GetWidth(), 2u);
    EXPECT_EQ(image->GetMipLevels(), 2u);
    EXPECT_EQ(image->GetSize(), 16u);
    EXPECT_EQ(image->GetLayout(), EImageLayout::ShaderReadOnly);
    EXPECT_EQ(ReadMip(image, 0), (std::vector<uint8_t>(16, 80)));
    EXPECT_EQ(ReadMip(image, 1), (std::vector<uint8_t>(4, 80)));
}

TEST_F(VulkanImageTest, CopyDoesNotChangeDestinationExtent)
{
    std::array<uint8_t, 64> pixels{};
    const auto source = Image::Create(Context, {
        .Width = 4, .Height = 4,
        .Format = EImageFormat::R8G8B8A8_UNORM,
        .Usage = EImageUsage::Sampled | EImageUsage::TransferSrc,
        .InitialLayout = EImageLayout::TransferSrc,
        .InitialData = pixels.data(),
    });
    const auto target = Image::Create(Context, {
        .Width = 4, .Height = 4, .Format = EImageFormat::R8G8B8A8_UNORM,
        .Usage = EImageUsage::Sampled | EImageUsage::TransferDst,
        .InitialLayout = EImageLayout::TransferDst,
    });
    const auto uploaded = Context->Upload([&](const Ref<CommandBuffer>& cmd)
    {
        source->Copy(cmd, target, { 4, 4, 1 }, { 2, 2, 1 });
    });
    ASSERT_TRUE(uploaded);
    EXPECT_EQ(target->GetWidth(), 4u);
    EXPECT_EQ(target->GetHeight(), 4u);
}
