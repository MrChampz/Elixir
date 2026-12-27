#pragma once

#include <Graphics/Vulkan/Initializers.h>

#include <vulkan/vulkan.h>

#define VK_CHECK_RESULT(result)                                                             \
{                                                                                           \
    auto res = result;                                                                      \
    EE_CORE_ASSERT(                                                                         \
        res == VK_SUCCESS,                                                                  \
        "VkResult is \"{0}\" in file {1} at line {2}",                                      \
        Elixir::Vulkan::Utils::GetErrorString(res),                                         \
        __FILE__,                                                                           \
        __LINE__                                                                            \
    )                                                                                       \
}

namespace Elixir::Vulkan
{
    using namespace Elixir::Graphics;

    namespace Utils
    {
        static std::string GetErrorString(const VkResult result)
        {
#define STR(r) case VK_##r: return #r
            switch (result)
            {
                STR(NOT_READY);
                STR(TIMEOUT);
                STR(EVENT_SET);
                STR(EVENT_RESET);
                STR(INCOMPLETE);
                STR(ERROR_OUT_OF_HOST_MEMORY);
                STR(ERROR_OUT_OF_DEVICE_MEMORY);
                STR(ERROR_INITIALIZATION_FAILED);
                STR(ERROR_DEVICE_LOST);
                STR(ERROR_MEMORY_MAP_FAILED);
                STR(ERROR_LAYER_NOT_PRESENT);
                STR(ERROR_EXTENSION_NOT_PRESENT);
                STR(ERROR_FEATURE_NOT_PRESENT);
                STR(ERROR_INCOMPATIBLE_DRIVER);
                STR(ERROR_TOO_MANY_OBJECTS);
                STR(ERROR_FORMAT_NOT_SUPPORTED);
                STR(ERROR_SURFACE_LOST_KHR);
                STR(ERROR_NATIVE_WINDOW_IN_USE_KHR);
                STR(SUBOPTIMAL_KHR);
                STR(ERROR_OUT_OF_DATE_KHR);
                STR(ERROR_INCOMPATIBLE_DISPLAY_KHR);
                STR(ERROR_VALIDATION_FAILED_EXT);
                STR(ERROR_INVALID_SHADER_NV);
                default:
                    return "UNKNOWN_ERROR";
            }
#undef STR
        }
    }

    namespace DeviceUtils
    {
        static std::string GetVendorName(const uint32_t vendorId)
		{
			char str[128];

			switch (vendorId)
			{
			    case 0x8086:
			    case 0x8087:
				    snprintf(str, sizeof(str), "Intel [0x%04x]", vendorId);
				    break;
			    case 0x1002:
			    case 0x1022:
				    snprintf(str, sizeof(str), "AMD [0x%04x]", vendorId);
				    break;
			    case 0x10DE:
				    snprintf(str, sizeof(str), "Nvidia [0x%04x]", vendorId);
				    break;
			    case 0x1EB5:
				    snprintf(str, sizeof(str), "ARM [0x%04x]", vendorId);
				    break;
			    case 0x5143:
				    snprintf(str, sizeof(str), "Qualcomm [0x%04x]", vendorId);
				    break;
			    case 0x1099:
			    case 0x10C3:
			    case 0x1249:
			    case 0x4E8:
				    snprintf(str, sizeof(str), "Samsung [0x%04x]", vendorId);
				    break;
                case 0x106b:
                case 0x05AC:
                    snprintf(str, sizeof(str), "Apple Inc. [0x%04x]", vendorId);
                    break;
			    default:
				    snprintf(str, sizeof(str), "Unknown [0x%04x]", vendorId);
				    break;
			}

			return std::string(str);
		}

		static std::string GetApiVersion(const uint32_t apiVersion)
		{
			std::stringstream ss;
			ss << VK_API_VERSION_MAJOR(apiVersion);
			ss << ".";
			ss << VK_API_VERSION_MINOR(apiVersion);
			ss << ".";
			ss << VK_API_VERSION_PATCH(apiVersion);

			return ss.str();
		}

		static VKAPI_ATTR VkBool32 VKAPI_CALL DebugCallback(
			const VkDebugUtilsMessageSeverityFlagBitsEXT severity,
			VkDebugUtilsMessageTypeFlagsEXT type,
			const VkDebugUtilsMessengerCallbackDataEXT* pCallbackData,
			void* pUserData
		)
		{
			switch (severity)
			{
			    case VK_DEBUG_UTILS_MESSAGE_SEVERITY_INFO_BIT_EXT:
				    EE_CORE_INFO("[{0}]: {1}.", type, pCallbackData->pMessage)
				    break;
			    case VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT:
				    EE_CORE_WARN("[{0}]: {1}.", type, pCallbackData->pMessage)
				    break;
			    case VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT:
				    EE_CORE_ERROR("[{0}]: {1}.", type, pCallbackData->pMessage)
				    break;
			    default:
				    EE_CORE_TRACE("[{0}]: {1}.", type, pCallbackData->pMessage)
				    break;
			}

			return VK_FALSE;
		}
    }

    namespace CommandUtils
    {
        static void BufferBarrier(
            const VkCommandBuffer cmd,
            const VkBuffer buffer,
            const VkPipelineStageFlags2 srcStage,
            const VkAccessFlags2 srcAccess,
            const VkPipelineStageFlags2 dstStage,
            const VkAccessFlags2 dstAccess,
            const VkDeviceSize offset = 0,
            const VkDeviceSize size = VK_WHOLE_SIZE
        )
        {
            EE_PROFILE_ZONE_SCOPED()

            VkBufferMemoryBarrier2 barrier = {};
            barrier.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2;
            barrier.pNext = nullptr;
            barrier.srcStageMask = srcStage;
            barrier.srcAccessMask = srcAccess;
            barrier.dstStageMask = dstStage;
            barrier.dstAccessMask = dstAccess;
            barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            barrier.buffer = buffer;
            barrier.offset = offset;
            barrier.size = size;

            VkDependencyInfo depInfo = {};
            depInfo.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
            depInfo.pNext = nullptr;
            depInfo.bufferMemoryBarrierCount = 1;
            depInfo.pBufferMemoryBarriers = &barrier;

            vkCmdPipelineBarrier2(cmd, &depInfo);
        }

        static void TransitionImage(
            const VkCommandBuffer cmd,
            const VkImage image,
            const VkImageLayout currentLayout,
            const VkImageLayout newLayout,
            const VkImageAspectFlags aspectMask,
            const uint32_t baseMipLevel = 0,
            const uint32_t levelCount = VK_REMAINING_MIP_LEVELS
        )
        {
            EE_PROFILE_ZONE_SCOPED()

            VkImageMemoryBarrier2 barrier = {};
            barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
            barrier.pNext = nullptr;
            barrier.srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
            barrier.srcAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT;
            barrier.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
            barrier.dstAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT | VK_ACCESS_2_MEMORY_READ_BIT;
            barrier.oldLayout = currentLayout;
            barrier.newLayout = newLayout;
            barrier.subresourceRange = Initializers::ImageSubresourceRange(aspectMask);
            barrier.subresourceRange.baseMipLevel = baseMipLevel;
            barrier.subresourceRange.levelCount = levelCount;
            barrier.image = image;

            VkDependencyInfo depInfo = {};
            depInfo.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
            depInfo.pNext = nullptr;
            depInfo.imageMemoryBarrierCount = 1;
            depInfo.pImageMemoryBarriers = &barrier;

            vkCmdPipelineBarrier2(cmd, &depInfo);
        }

        /**
         * @brief Records a scaled copy of one mip level.
         * @param cmd Command buffer that receives the copy.
         * @param src Source image.
         * @param srcLayout Layout of the source: TRANSFER_SRC_OPTIMAL or GENERAL.
         * @param dst Destination image.
         * @param dstLayout Layout of the destination: TRANSFER_DST_OPTIMAL or GENERAL.
         * @param srcExtent Source region, measured from the origin of the level.
         * @param dstExtent Destination region, measured from the origin of the level.
         * @param aspectMask Aspects to copy.
         * @param filter Filter used when the regions have different sizes.
         * @param srcMipLevel Mip level to read.
         * @param dstMipLevel Mip level to write.
         * @param layerCount Number of array layers to copy, from the first one.
         */
        static void CopyImageToImage(
            const VkCommandBuffer cmd,
            const VkImage src,
            const VkImageLayout srcLayout,
            const VkImage dst,
            const VkImageLayout dstLayout,
            const VkExtent3D srcExtent,
            const VkExtent3D dstExtent,
            const VkImageAspectFlags aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
            const VkFilter filter = VK_FILTER_LINEAR,
            const uint32_t srcMipLevel = 0,
            const uint32_t dstMipLevel = 0,
            const uint32_t layerCount = 1
        )
        {
            EE_PROFILE_ZONE_SCOPED()

            VkImageBlit2 blitRegion = {};
            blitRegion.sType = VK_STRUCTURE_TYPE_IMAGE_BLIT_2;
            blitRegion.pNext = nullptr;

            blitRegion.srcOffsets[1].x = (int32_t)srcExtent.width;
            blitRegion.srcOffsets[1].y = (int32_t)srcExtent.height;
            blitRegion.srcOffsets[1].z = (int32_t)srcExtent.depth;

            blitRegion.dstOffsets[1].x = (int32_t)dstExtent.width;
            blitRegion.dstOffsets[1].y = (int32_t)dstExtent.height;
            blitRegion.dstOffsets[1].z = (int32_t)dstExtent.depth;

            blitRegion.srcSubresource.aspectMask = aspectMask;
            blitRegion.srcSubresource.baseArrayLayer = 0;
            blitRegion.srcSubresource.layerCount = layerCount;
            blitRegion.srcSubresource.mipLevel = srcMipLevel;

            blitRegion.dstSubresource.aspectMask = aspectMask;
            blitRegion.dstSubresource.baseArrayLayer = 0;
            blitRegion.dstSubresource.layerCount = layerCount;
            blitRegion.dstSubresource.mipLevel = dstMipLevel;

            VkBlitImageInfo2 blitInfo = {};
            blitInfo.sType = VK_STRUCTURE_TYPE_BLIT_IMAGE_INFO_2;
            blitInfo.pNext = nullptr;
            blitInfo.srcImage = src;
            blitInfo.srcImageLayout = srcLayout;
            blitInfo.dstImage = dst;
            blitInfo.dstImageLayout = dstLayout;
            blitInfo.filter = filter;
            blitInfo.regionCount = 1;
            blitInfo.pRegions = &blitRegion;

            vkCmdBlitImage2(cmd, &blitInfo);
        }
    }
}
