#pragma once

#include <Graphics/Vulkan/VulkanImage.h>
#include <Graphics/Vulkan/Converters.h>

namespace Elixir::Vulkan::Initializers
{
    static VmaAllocationCreateInfo AllocationCreateInfo(const SAllocationInfo& info)
    {
        VmaAllocationCreateInfo allocInfo = {};
        allocInfo.requiredFlags = Converters::GetMemoryProperties(info.RequiredFlags);
        allocInfo.preferredFlags = Converters::GetMemoryProperties(info.PreferredFlags);

        return allocInfo;
    }

    static VkBufferCreateInfo BufferCreateInfo(const SBufferCreateInfo& info)
    {
        VkBufferCreateInfo bufferInfo = {};
        bufferInfo.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
        bufferInfo.pNext = nullptr;
        bufferInfo.size = (VkDeviceSize)info.Buffer.Size;
        bufferInfo.usage = Converters::GetBufferUsage(info.Usage);

        return bufferInfo;
    }

    static VkSamplerCreateInfo SamplerCreateInfo(const SSamplerCreateInfo& info)
    {
        VkSamplerCreateInfo samplerInfo = {};
        samplerInfo.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
        samplerInfo.magFilter = Converters::GetSamplerFilter(info.MagFilter);
        samplerInfo.minFilter = Converters::GetSamplerFilter(info.MinFilter);
        samplerInfo.mipmapMode = Converters::GetSamplerMipmapMode(info.MipmapMode);
        samplerInfo.addressModeU = Converters::GetSamplerAddressMode(info.AddressModeU);
        samplerInfo.addressModeV = Converters::GetSamplerAddressMode(info.AddressModeV);
        samplerInfo.addressModeW = Converters::GetSamplerAddressMode(info.AddressModeW);
        samplerInfo.mipLodBias = info.MipLodBias;
        samplerInfo.minLod = info.MinLod;
        samplerInfo.maxLod = info.MaxLod;
        samplerInfo.anisotropyEnable = info.AnisotropyEnable;
        samplerInfo.maxAnisotropy = info.MaxAnisotropy;
        samplerInfo.compareEnable = info.CompareEnable;
        samplerInfo.compareOp = Converters::GetCompareOp(info.CompareOp);
        samplerInfo.borderColor = Converters::GetSamplerBorderColor(info.BorderColor);
        samplerInfo.unnormalizedCoordinates = info.UnnormalizedCoordinates;

        return samplerInfo;
    }

    static VkImageSubresourceRange ImageSubresourceRange(const VkImageAspectFlags aspectMask)
    {
        VkImageSubresourceRange range = {};
        range.aspectMask = aspectMask;
        range.baseMipLevel = 0;
        range.levelCount = VK_REMAINING_MIP_LEVELS;
        range.baseArrayLayer = 0;
        range.layerCount = VK_REMAINING_ARRAY_LAYERS;

        return range;
    }

    static VkImageSubresourceRange ImageSubresourceRange(const EImageAspect aspectMask)
    {
        return ImageSubresourceRange(Converters::GetImageAspect(aspectMask));
    }

    static VkImageCreateInfo ImageCreateInfo(
        const SImageCreateInfo& info,
        const uint32_t& queueFamily
    )
    {
        VkImageCreateInfo imageInfo = {};
        imageInfo.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
        imageInfo.pNext = nullptr;
        imageInfo.imageType = Converters::GetImageType(info.Type);
        imageInfo.format = Converters::GetFormat(info.Format);
        imageInfo.extent = { info.Width, info.Height, info.Depth };
        imageInfo.mipLevels = info.MipLevels;
        imageInfo.arrayLayers = info.ArrayLayers;
        imageInfo.samples = VK_SAMPLE_COUNT_1_BIT;
        imageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
        imageInfo.usage = Converters::GetImageUsage(info.Usage);
        imageInfo.pQueueFamilyIndices = &queueFamily;
        imageInfo.queueFamilyIndexCount = 1;
        imageInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

        return imageInfo;
    }

    static VkImageViewCreateInfo ImageViewCreateInfo(const Image* image)
    {
        const auto vk_Image = TryToGetVulkanImageHandle(image);
        EE_CORE_ASSERT(vk_Image != nullptr, "Image is invalid!");

        VkImageViewCreateInfo info = {};
        info.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        info.pNext = nullptr;
        info.viewType = Converters::GetImageViewType(image);
        info.image = vk_Image;
        info.format = Converters::GetFormat(image->GetFormat());
        info.subresourceRange = ImageSubresourceRange(image->GetAspect());

        return info;
    }

    static VkSemaphoreCreateInfo SemaphoreCreateInfo(VkSemaphoreCreateFlags flags = 0)
    {
        VkSemaphoreCreateInfo info = {};
        info.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
        info.pNext = nullptr;
        info.flags = flags;

        return info;
    }

    static VkRenderingAttachmentInfo AttachmentInfo(
        const Ref<Image>& image,
        const ELoadAction loadAction = ELoadAction::Load,
        const glm::vec4& clearColor = glm::vec4(0.0f),
        const VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED
    )
    {
        const   auto vkImage = TryToGetVulkanImage(image.get());

        VkRenderingAttachmentInfo info = {};
        info.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
        info.pNext = nullptr;
        info.imageView = vkImage->GetVulkanImageView();
        info.imageLayout = layout == VK_IMAGE_LAYOUT_UNDEFINED
            ? Converters::GetImageLayout(image->GetLayout())
            : layout;
        info.loadOp = Converters::GetLoadOp(loadAction);
        info.storeOp = VK_ATTACHMENT_STORE_OP_STORE;

        if (loadAction == ELoadAction::Clear)
            info.clearValue.color = Converters::GetClearColor(clearColor, image->GetFormat());

        return info;
    }

    /**
     * @brief Describes the depth and stencil attachment of a rendering scope.
     * @param image Image with a depth or depth-stencil format.
     * @param loadAction What happens to the existing depth and stencil.
     * @param access What rendering can do with the image.
     * @param clearDepth Depth used only by ELoadAction::Clear.
     * @param layout Layout during rendering, or undefined to use the current image layout.
     */
    static VkRenderingAttachmentInfo DepthStencilAttachmentInfo(
        const Ref<Image>& image,
        const ELoadAction loadAction,
        const EDepthStencilAccess access,
        const float clearDepth,
        const VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED
    )
    {
        const auto vkImage = TryToGetVulkanImage(image.get());

        VkRenderingAttachmentInfo info = {};
        info.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
        info.pNext = nullptr;
        info.imageView = vkImage->GetVulkanImageView();
        info.imageLayout = layout == VK_IMAGE_LAYOUT_UNDEFINED
            ? Converters::GetImageLayout(image->GetLayout())
            : layout;
        info.loadOp = Converters::GetLoadOp(loadAction);

        // Storing counts as a write, which would conflict with shaders that sample the image.
        info.storeOp = access == EDepthStencilAccess::Read
            ? VK_ATTACHMENT_STORE_OP_NONE
            : VK_ATTACHMENT_STORE_OP_STORE;

        info.clearValue.depthStencil = { clearDepth, 0 };

        return info;
    }

    /**
     * @brief Describes a rendering scope.
     * @param extent Area that rendering covers, from the first pixel.
     * @param colorAttachments Color attachments in the order of the shader outputs.
     * @param depthAttachment Optional attachment for depth testing.
     * @param stencilAttachment Optional attachment for stencil testing. When both are present,
     * it must describe the same image as depthAttachment.
     */
    static VkRenderingInfo RenderingInfo(
        const Extent2D& extent,
        const std::span<const VkRenderingAttachmentInfo> colorAttachments,
        const VkRenderingAttachmentInfo* depthAttachment = nullptr,
        const VkRenderingAttachmentInfo* stencilAttachment = nullptr
    )
    {
        VkRenderingInfo info = {};
        info.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
        info.pNext = nullptr;
        info.renderArea.offset = { 0, 0 };
        info.renderArea.extent = Converters::GetExtent2D(extent);
        info.layerCount = 1;
        info.colorAttachmentCount = (uint32_t)colorAttachments.size();
        info.pColorAttachments = colorAttachments.data();
        info.pDepthAttachment = depthAttachment;
        info.pStencilAttachment = stencilAttachment;

        return info;
    }
}
