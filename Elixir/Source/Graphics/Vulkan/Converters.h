#pragma once

#include <Engine/Core/CoreTypes.h>
#include <Engine/Graphics/GraphicsTypes.h>
#include <Engine/Graphics/Memory.h>
#include <Engine/Graphics/Image.h>
#include <Engine/Graphics/CommandBuffer.h>
#include <Engine/Graphics/Pipeline/Pipeline.h>

#include <vulkan/vulkan.h>

namespace Elixir::Vulkan::Converters
{
    static VkOffset2D GetOffset2D(const Offset2D& src)
	{
		return { .x = src.X, .y = src.Y };
	}

	static VkOffset3D GetOffset3D(const Offset3D& src)
	{
		return { .x = src.X, .y = src.Y, .z = src.Z };
	}

	static VkExtent2D GetExtent2D(const Extent2D& src)
	{
		return { .width = src.Width, .height = src.Height };
	}

	static VkExtent3D GetExtent3D(const Extent3D& src)
	{
		return { .width = src.Width, .height = src.Height, .depth = src.Depth };
	}

	static VkRect2D GetRect2D(const Rect2D& src)
	{
		return { .offset = GetOffset2D(src.Offset), .extent = GetExtent2D(src.Extent) };
	}

	static VkViewport GetViewport(const Viewport& viewport)
	{
		return {
			.x			= viewport.X,
			.y			= viewport.Y,
			.width		= viewport.Width,
			.height		= viewport.Height,
			.minDepth	= viewport.MinDepth,
			.maxDepth	= viewport.MaxDepth
		};
	}

    static VkMemoryPropertyFlags GetMemoryProperties(const EMemoryProperty properties)
    {
        VkMemoryPropertyFlags flags = 0;

        if (properties & EMemoryProperty::DeviceLocal)
            flags = flags | VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;

        if (properties & EMemoryProperty::HostVisible)
            flags = flags | VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT;

        if (properties & EMemoryProperty::HostCoherent)
            flags = flags | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;

        if (properties & EMemoryProperty::HostCached)
            flags = flags | VK_MEMORY_PROPERTY_HOST_CACHED_BIT;

        if (properties & EMemoryProperty::LazilyAllocated)
            flags = flags | VK_MEMORY_PROPERTY_LAZILY_ALLOCATED_BIT;

        return flags;
    }

    static VkBufferUsageFlags GetBufferUsage(const EBufferUsage usage)
    {
        VkBufferUsageFlags flags = 0;

        if (usage & EBufferUsage::TransferSrc)
            flags |= VK_BUFFER_USAGE_TRANSFER_SRC_BIT;

        if (usage & EBufferUsage::TransferDst)
            flags |= VK_BUFFER_USAGE_TRANSFER_DST_BIT;

        if (usage & EBufferUsage::UniformTexelBuffer)
            flags |= VK_BUFFER_USAGE_UNIFORM_TEXEL_BUFFER_BIT;

        if (usage & EBufferUsage::StorageTexelBuffer)
            flags |= VK_BUFFER_USAGE_STORAGE_TEXEL_BUFFER_BIT;

        if (usage & EBufferUsage::UniformBuffer)
            flags |= VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT;

        if (usage & EBufferUsage::StorageBuffer)
            flags |= VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;

        if (usage & EBufferUsage::IndexBuffer)
            flags |= VK_BUFFER_USAGE_INDEX_BUFFER_BIT;

        if (usage & EBufferUsage::VertexBuffer)
            flags |= VK_BUFFER_USAGE_VERTEX_BUFFER_BIT;

        if (usage & EBufferUsage::IndirectBuffer)
            flags |= VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT;

        if (usage & EBufferUsage::ShaderDeviceAddress)
            flags |= VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;

        return flags;
    }

    static VkIndexType GetIndexType(const EIndexType type)
    {
        switch (type)
        {
            case EIndexType::UInt16:
                return VK_INDEX_TYPE_UINT16;
            case EIndexType::UInt32:
                return VK_INDEX_TYPE_UINT32;
        }

        EE_CORE_ERROR("Unknown index type!")
    }

    static VkFilter GetSamplerFilter(const ESamplerFilter filter)
	{
		switch (filter)
		{
		case ESamplerFilter::Nearest:
			return VK_FILTER_NEAREST;
		case ESamplerFilter::Linear:
			return VK_FILTER_LINEAR;
		default:
		    EE_CORE_ERROR("Unknown sampler filter!")
		}

		return VK_FILTER_MAX_ENUM;
	}

	static VkSamplerMipmapMode GetSamplerMipmapMode(const ESamplerMipmapMode mode)
	{
		switch (mode)
		{
		    case ESamplerMipmapMode::Nearest:
			    return VK_SAMPLER_MIPMAP_MODE_NEAREST;
		    case ESamplerMipmapMode::Linear:
			    return VK_SAMPLER_MIPMAP_MODE_LINEAR;
		    default:
		        EE_CORE_ERROR("Unknown sampler mipmap mode!")
		}

        return VK_SAMPLER_MIPMAP_MODE_MAX_ENUM;
	}

	static VkSamplerAddressMode GetSamplerAddressMode(const ESamplerAddressMode mode)
	{
		switch (mode)
		{
		    case ESamplerAddressMode::Repeat:
			    return VK_SAMPLER_ADDRESS_MODE_REPEAT;
		    case ESamplerAddressMode::MirroredRepeat:
			    return VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT;
		    case ESamplerAddressMode::ClampToEdge:
			    return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
		    case ESamplerAddressMode::ClampToBorder:
			    return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
		    default:
		        EE_CORE_ERROR("Unknown sampler address mode!")
		}

		return VK_SAMPLER_ADDRESS_MODE_MAX_ENUM;
	}

	static VkBorderColor GetSamplerBorderColor(const ESamplerBorderColor color)
	{
		switch (color)
		{
		    case ESamplerBorderColor::FloatTransparentBlack:
			    return VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK;
		    case ESamplerBorderColor::IntTransparentBlack:
			    return VK_BORDER_COLOR_INT_TRANSPARENT_BLACK;
		    case ESamplerBorderColor::FloatOpaqueBlack:
			    return VK_BORDER_COLOR_FLOAT_OPAQUE_BLACK;
		    case ESamplerBorderColor::IntOpaqueBlack:
			    return VK_BORDER_COLOR_INT_OPAQUE_BLACK;
		    case ESamplerBorderColor::FloatOpaqueWhite:
			    return VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE;
		    case ESamplerBorderColor::IntOpaqueWhite:
			    return VK_BORDER_COLOR_INT_OPAQUE_WHITE;
		    default:
		        EE_CORE_ERROR("Unknown sampler border color!")
		}

		return VK_BORDER_COLOR_MAX_ENUM;
	}

    static VkCompareOp GetCompareOp(const ECompareOp op)
    {
        switch (op)
        {
            case ECompareOp::Never:             return VK_COMPARE_OP_NEVER;
            case ECompareOp::Less:              return VK_COMPARE_OP_LESS;
            case ECompareOp::Equal:             return VK_COMPARE_OP_EQUAL;
            case ECompareOp::LessOrEqual:       return VK_COMPARE_OP_LESS_OR_EQUAL;
            case ECompareOp::Greater:           return VK_COMPARE_OP_GREATER;
            case ECompareOp::NotEqual:          return VK_COMPARE_OP_NOT_EQUAL;
            case ECompareOp::GreaterOrEqual:    return VK_COMPARE_OP_GREATER_OR_EQUAL;
            case ECompareOp::Always:            return VK_COMPARE_OP_ALWAYS;
            default:
                EE_CORE_ASSERT(false, "Unknown compare op!")
                break;
        }

        return VK_COMPARE_OP_MAX_ENUM;
    }

    static VkFormat GetFormat(const EDataType type)
    {
        switch (type)
        {
            case EDataType::Float:
                return VK_FORMAT_R32_SFLOAT;
            case EDataType::Float2:
                return VK_FORMAT_R32G32_SFLOAT;
            case EDataType::Float3:
                return VK_FORMAT_R32G32B32_SFLOAT;
            case EDataType::Float4:
                return VK_FORMAT_R32G32B32A32_SFLOAT;
            case EDataType::Int:
                return VK_FORMAT_R32_SINT;
            case EDataType::Int2:
                return VK_FORMAT_R32G32_SINT;
            case EDataType::Int3:
                return VK_FORMAT_R32G32B32_SINT;
            case EDataType::Int4:
                return VK_FORMAT_R32G32B32A32_SINT;
            case EDataType::UInt:
                return VK_FORMAT_R32_UINT;
            case EDataType::UInt2:
                return VK_FORMAT_R32G32_UINT;
            case EDataType::UInt3:
                return VK_FORMAT_R32G32B32_UINT;
            case EDataType::UInt4:
                return VK_FORMAT_R32G32B32A32_UINT;
            default:
                EE_CORE_ASSERT(false, "Unknown data type!")
                break;
        }

        return VK_FORMAT_UNDEFINED;
    }

    static VkFormat GetFormat(const EImageFormat format)
    {
        switch (format)
        {
            case EImageFormat::R8_UNORM:
                return VK_FORMAT_R8_UNORM;
            case EImageFormat::R8_SNORM:
                return VK_FORMAT_R8_SNORM;
            case EImageFormat::R8_USCALED:
                return VK_FORMAT_R8_USCALED;
            case EImageFormat::R8_SSCALED:
                return VK_FORMAT_R8_SSCALED;
            case EImageFormat::R8_UINT:
                return VK_FORMAT_R8_UINT;
            case EImageFormat::R8_SINT:
                return VK_FORMAT_R8_SINT;
            case EImageFormat::R8_SRGB:
                return VK_FORMAT_R8_SRGB;
            case EImageFormat::R16_SFLOAT:
                return VK_FORMAT_R16_SFLOAT;
            case EImageFormat::R8G8B8_UNORM:
                return VK_FORMAT_R8G8B8_UNORM;
            case EImageFormat::R8G8B8_SNORM:
                return VK_FORMAT_R8G8B8_SNORM;
            case EImageFormat::R8G8B8_USCALED:
                return VK_FORMAT_R8G8B8_USCALED;
            case EImageFormat::R8G8B8_SSCALED:
                return VK_FORMAT_R8G8B8_SSCALED;
            case EImageFormat::R8G8B8_UINT:
                return VK_FORMAT_R8G8B8_UINT;
            case EImageFormat::R8G8B8_SINT:
                return VK_FORMAT_R8G8B8_SINT;
            case EImageFormat::R8G8B8_SRGB:
                return VK_FORMAT_R8G8B8_SRGB;
            case EImageFormat::R16G16B16_UNORM:
                return VK_FORMAT_R16G16B16_UNORM;
            case EImageFormat::R16G16B16_SNORM:
                return VK_FORMAT_R16G16B16_SNORM;
            case EImageFormat::R16G16B16_USCALED:
                return VK_FORMAT_R16G16B16_USCALED;
            case EImageFormat::R16G16B16_SSCALED:
                return VK_FORMAT_R16G16B16_SSCALED;
            case EImageFormat::R16G16B16_UINT:
                return VK_FORMAT_R16G16B16_UINT;
            case EImageFormat::R16G16B16_SINT:
                return VK_FORMAT_R16G16B16_SINT;
            case EImageFormat::R16G16B16_SFLOAT:
                return VK_FORMAT_R16G16B16_SFLOAT;
            case EImageFormat::R32G32B32_UINT:
                return VK_FORMAT_R32G32B32_UINT;
            case EImageFormat::R32G32B32_SINT:
                return VK_FORMAT_R32G32B32_SINT;
            case EImageFormat::R32G32B32_SFLOAT:
                return VK_FORMAT_R32G32B32_SFLOAT;
            case EImageFormat::R64G64B64_UINT:
                return VK_FORMAT_R64G64B64_UINT;
            case EImageFormat::R64G64B64_SINT:
                return VK_FORMAT_R64G64B64_SINT;
            case EImageFormat::R64G64B64_SFLOAT:
                return VK_FORMAT_R64G64B64_SFLOAT;
            case EImageFormat::R8G8B8A8_UNORM:
                return VK_FORMAT_R8G8B8A8_UNORM;
            case EImageFormat::R8G8B8A8_SNORM:
                return VK_FORMAT_R8G8B8A8_SNORM;
            case EImageFormat::R8G8B8A8_USCALED:
                return VK_FORMAT_R8G8B8A8_USCALED;
            case EImageFormat::R8G8B8A8_SSCALED:
                return VK_FORMAT_R8G8B8A8_SSCALED;
            case EImageFormat::R8G8B8A8_UINT:
                return VK_FORMAT_R8G8B8A8_UINT;
            case EImageFormat::R8G8B8A8_SINT:
                return VK_FORMAT_R8G8B8A8_SINT;
            case EImageFormat::R8G8B8A8_SRGB:
                return VK_FORMAT_R8G8B8A8_SRGB;
            case EImageFormat::R16G16B16A16_UNORM:
                return VK_FORMAT_R16G16B16A16_UNORM;
            case EImageFormat::R16G16B16A16_SNORM:
                return VK_FORMAT_R16G16B16A16_SNORM;
            case EImageFormat::R16G16B16A16_USCALED:
                return VK_FORMAT_R16G16B16A16_USCALED;
            case EImageFormat::R16G16B16A16_SSCALED:
                return VK_FORMAT_R16G16B16A16_SSCALED;
            case EImageFormat::R16G16B16A16_UINT:
                return VK_FORMAT_R16G16B16A16_UINT;
            case EImageFormat::R16G16B16A16_SINT:
                return VK_FORMAT_R16G16B16A16_SINT;
            case EImageFormat::R16G16B16A16_SFLOAT:
                return VK_FORMAT_R16G16B16A16_SFLOAT;
            case EImageFormat::R32G32B32A32_UINT:
                return VK_FORMAT_R32G32B32A32_UINT;
            case EImageFormat::R32G32B32A32_SINT:
                return VK_FORMAT_R32G32B32A32_SINT;
            case EImageFormat::R32G32B32A32_SFLOAT:
                return VK_FORMAT_R32G32B32A32_SFLOAT;
            case EImageFormat::R64G64B64A64_UINT:
                return VK_FORMAT_R64G64B64A64_UINT;
            case EImageFormat::R64G64B64A64_SINT:
                return VK_FORMAT_R64G64B64A64_SINT;
            case EImageFormat::R64G64B64A64_SFLOAT:
                return VK_FORMAT_R64G64B64A64_SFLOAT;
            case EImageFormat::BC1_RGB_UNORM_BLOCK:
                return VK_FORMAT_BC1_RGB_UNORM_BLOCK;
            case EImageFormat::BC1_RGB_SRGB_BLOCK:
                return VK_FORMAT_BC1_RGB_SRGB_BLOCK;
            case EImageFormat::BC1_RGBA_UNORM_BLOCK:
                return VK_FORMAT_BC1_RGBA_UNORM_BLOCK;
            case EImageFormat::BC1_RGBA_SRGB_BLOCK:
                return VK_FORMAT_BC1_RGBA_SRGB_BLOCK;
            case EImageFormat::BC2_UNORM_BLOCK:
                return VK_FORMAT_BC2_UNORM_BLOCK;
            case EImageFormat::BC2_SRGB_BLOCK:
                return VK_FORMAT_BC2_SRGB_BLOCK;
            case EImageFormat::BC3_UNORM_BLOCK:
                return VK_FORMAT_BC3_UNORM_BLOCK;
            case EImageFormat::BC3_SRGB_BLOCK:
                return VK_FORMAT_BC3_SRGB_BLOCK;
            case EImageFormat::BC4_UNORM_BLOCK:
                return VK_FORMAT_BC4_UNORM_BLOCK;
            case EImageFormat::BC4_SNORM_BLOCK:
                return VK_FORMAT_BC4_SNORM_BLOCK;
            case EImageFormat::BC5_UNORM_BLOCK:
                return VK_FORMAT_BC5_UNORM_BLOCK;
            case EImageFormat::BC5_SNORM_BLOCK:
                return VK_FORMAT_BC5_SNORM_BLOCK;
            case EImageFormat::BC6H_UFLOAT_BLOCK:
                return VK_FORMAT_BC6H_UFLOAT_BLOCK;
            case EImageFormat::BC6H_SFLOAT_BLOCK:
                return VK_FORMAT_BC6H_SFLOAT_BLOCK;
            case EImageFormat::BC7_UNORM_BLOCK:
                return VK_FORMAT_BC7_UNORM_BLOCK;
            case EImageFormat::BC7_SRGB_BLOCK:
                return VK_FORMAT_BC7_SRGB_BLOCK;
            case EImageFormat::D16_UNORM:
                return VK_FORMAT_D16_UNORM;
            case EImageFormat::D24_UNORM_S8_UINT:
                return VK_FORMAT_D24_UNORM_S8_UINT;
            case EImageFormat::D32_SFLOAT:
                return VK_FORMAT_D32_SFLOAT;
            case EImageFormat::D32_SFLOAT_S8_UINT:
                return VK_FORMAT_D32_SFLOAT_S8_UINT;
            case EImageFormat::X8_D24_UNORM_PACK32:
                return VK_FORMAT_X8_D24_UNORM_PACK32;
            case EImageFormat::Undefined:
                return VK_FORMAT_UNDEFINED;
            default:
                EE_CORE_ASSERT(false, "Unknown ImageFormat!")
                break;
        }

        return VK_FORMAT_UNDEFINED;
    }

    /**
     * @brief Converts a load action to the matching attachment load operation.
     * @param action Load action to convert.
     */
    static VkAttachmentLoadOp GetLoadOp(const ELoadAction action)
    {
        switch (action)
        {
            case ELoadAction::Load:
                return VK_ATTACHMENT_LOAD_OP_LOAD;
            case ELoadAction::Clear:
                return VK_ATTACHMENT_LOAD_OP_CLEAR;
            case ELoadAction::NoAction:
                return VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        }

        EE_CORE_ASSERT(false, "Unknown ELoadAction!")
        return VK_ATTACHMENT_LOAD_OP_LOAD;
    }

    /**
     * @brief Converts a clear color to the numeric type that an image format stores.
     *
     * Integer formats drop the fraction of each channel.
     *
     * @param color RGBA color, within the range of the format.
     * @param format Format of the image being cleared.
     */
    static VkClearColorValue GetClearColor(const glm::vec4& color, const EImageFormat format)
    {
        VkClearColorValue value{};

        switch (format)
        {
            case EImageFormat::R8_UINT:
            case EImageFormat::R8G8B8_UINT:
            case EImageFormat::R16G16B16_UINT:
            case EImageFormat::R32G32B32_UINT:
            case EImageFormat::R64G64B64_UINT:
            case EImageFormat::R8G8B8A8_UINT:
            case EImageFormat::R16G16B16A16_UINT:
            case EImageFormat::R32G32B32A32_UINT:
            case EImageFormat::R64G64B64A64_UINT:
                for (int i = 0; i < 4; ++i)
                    value.uint32[i] = (uint32_t)color[i];
                break;
            case EImageFormat::R8_SINT:
            case EImageFormat::R8G8B8_SINT:
            case EImageFormat::R16G16B16_SINT:
            case EImageFormat::R32G32B32_SINT:
            case EImageFormat::R64G64B64_SINT:
            case EImageFormat::R8G8B8A8_SINT:
            case EImageFormat::R16G16B16A16_SINT:
            case EImageFormat::R32G32B32A32_SINT:
            case EImageFormat::R64G64B64A64_SINT:
                for (int i = 0; i < 4; ++i)
                    value.int32[i] = (int32_t)color[i];
                break;
            default:
                for (int i = 0; i < 4; ++i)
                    value.float32[i] = color[i];
                break;
        }

        return value;
    }

    static VkImageLayout GetImageLayout(const EImageLayout layout)
    {
        switch (layout)
        {
            case EImageLayout::Undefined:
				return VK_IMAGE_LAYOUT_UNDEFINED;
			case EImageLayout::General:
				return VK_IMAGE_LAYOUT_GENERAL;
			case EImageLayout::ColorAttachment:
				return VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
			case EImageLayout::DepthAttachment:
				return VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
			case EImageLayout::StencilAttachment:
				return VK_IMAGE_LAYOUT_STENCIL_ATTACHMENT_OPTIMAL;
			case EImageLayout::DepthStencilAttachment:
				return VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
			case EImageLayout::DepthReadOnly:
				return VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_OPTIMAL;
			case EImageLayout::StencilReadOnly:
				return VK_IMAGE_LAYOUT_STENCIL_READ_ONLY_OPTIMAL;
			case EImageLayout::DepthStencilReadOnly:
				return VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
			case EImageLayout::ShaderReadOnly:
				return VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
			case EImageLayout::TransferSrc:
				return VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
			case EImageLayout::TransferDst:
				return VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
			case EImageLayout::PreInitialized:
				return VK_IMAGE_LAYOUT_PREINITIALIZED;
			case EImageLayout::PresentSrc:
				return VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
            default:
                EE_CORE_ASSERT(false, "Unknown ImageLayout!")
                break;
        }

        return VK_IMAGE_LAYOUT_UNDEFINED;
    }

    static VkVertexInputRate GetInputRate(const EInputRate rate)
    {
        switch (rate)
        {
            case EInputRate::Vertex:
                return VK_VERTEX_INPUT_RATE_VERTEX;
            case EInputRate::Instance:
                return VK_VERTEX_INPUT_RATE_INSTANCE;
            default:
                EE_CORE_ASSERT(false, "Unknown InputRate!")
                break;
        }

        return VK_VERTEX_INPUT_RATE_MAX_ENUM;
    }

    static VkImageType GetImageType(const EImageType type)
	{
		switch (type)
		{
		case EImageType::_1D:
			return VK_IMAGE_TYPE_1D;
		case EImageType::_2D:
			return VK_IMAGE_TYPE_2D;
		case EImageType::_3D:
			return VK_IMAGE_TYPE_3D;
		default:
			EE_CORE_ASSERT(false, "Unknown ImageType!")
		    break;
		}

        return VK_IMAGE_TYPE_MAX_ENUM;
	}

    static VkImageUsageFlags GetImageUsage(const EImageUsage usage)
	{
		VkImageUsageFlags flags = 0;

		if (usage & EImageUsage::TransferSrc)
			flags = flags | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;

		if (usage & EImageUsage::TransferDst)
			flags = flags | VK_IMAGE_USAGE_TRANSFER_DST_BIT;

		if (usage & EImageUsage::Sampled)
			flags = flags | VK_IMAGE_USAGE_SAMPLED_BIT;

		if (usage & EImageUsage::Storage)
			flags = flags | VK_IMAGE_USAGE_STORAGE_BIT;

		if (usage & EImageUsage::ColorAttachment)
			flags = flags | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;

		if (usage & EImageUsage::DepthStencilAttachment)
			flags = flags | VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;

		if (usage & EImageUsage::TransientAttachment)
			flags = flags | VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT;

		if (usage & EImageUsage::InputAttachment)
			flags = flags | VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT;

		return flags;
	}

    static VkImageAspectFlags GetImageAspect(const EImageAspect aspect)
	{
		VkImageAspectFlags flags = VK_IMAGE_ASPECT_NONE;

		if (aspect & EImageAspect::Color)
			flags = flags | VK_IMAGE_ASPECT_COLOR_BIT;

		if (aspect & EImageAspect::Depth)
			flags = flags | VK_IMAGE_ASPECT_DEPTH_BIT;

		if (aspect & EImageAspect::Stencil)
			flags = flags | VK_IMAGE_ASPECT_STENCIL_BIT;

		if (aspect & EImageAspect::Metadata)
			flags = flags | VK_IMAGE_ASPECT_METADATA_BIT;

		if (aspect & EImageAspect::Plane0)
			flags = flags | VK_IMAGE_ASPECT_PLANE_0_BIT;

		if (aspect & EImageAspect::Plane1)
			flags = flags | VK_IMAGE_ASPECT_PLANE_1_BIT;

		if (aspect & EImageAspect::Plane2)
			flags = flags | VK_IMAGE_ASPECT_PLANE_2_BIT;

		return flags;
	}

    static VkImageViewType GetImageViewType(const Image* image)
	{
        const auto layers = image->GetArrayLayers();

		switch (image->GetType())
		{
		case EImageType::_1D:
			if (layers > 1) return VK_IMAGE_VIEW_TYPE_1D_ARRAY;
			return VK_IMAGE_VIEW_TYPE_1D;
		case EImageType::_2D:
			if (layers > 1) return VK_IMAGE_VIEW_TYPE_2D_ARRAY;
			return VK_IMAGE_VIEW_TYPE_2D;
		case EImageType::_3D:
			return VK_IMAGE_VIEW_TYPE_3D;
		default:
		    EE_CORE_ASSERT(false, "Unknown ImageViewType!")
		    break;
		}

        return VK_IMAGE_VIEW_TYPE_MAX_ENUM;
	}

    static VkBufferCopy GetBufferCopy(const SBufferCopy& copy)
    {
        VkBufferCopy region = {};

        region.srcOffset = copy.SrcOffset;
        region.dstOffset = copy.DstOffset;
        region.size = copy.Size;

        return region;
    }

    static VkBufferImageCopy GetBufferImageCopy(const SBufferImageCopy& copy)
    {
        VkBufferImageCopy region = {};

        region.bufferOffset = copy.BufferOffset;
        region.bufferRowLength = copy.BufferRowLength;
        region.bufferImageHeight = copy.BufferImageHeight;
        region.imageSubresource = {
            .aspectMask = GetImageAspect(copy.ImageSubresource.AspectMask),
            .mipLevel = copy.ImageSubresource.MipLevel,
            .baseArrayLayer = copy.ImageSubresource.BaseArrayLayer,
            .layerCount = copy.ImageSubresource.LayerCount
        };
        region.imageOffset = GetOffset3D(copy.ImageOffset);
        region.imageExtent = GetExtent3D(copy.ImageExtent);

        return region;
    }

    static VkDescriptorType GetDescriptorType(const EResourceType type)
    {
        switch (type)
        {
            case EResourceType::Image:
                return VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
            case EResourceType::SampledImage:
                return VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            case EResourceType::StorageImage:
                return VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
            case EResourceType::Sampler:
                return VK_DESCRIPTOR_TYPE_SAMPLER;
            default:
                EE_CORE_ASSERT(false, "Unknown ResourceType!")
                break;
        }

        return VK_DESCRIPTOR_TYPE_MAX_ENUM;
    }

    static VkPrimitiveTopology GetPrimitiveTopology(const EPrimitiveTopology topology)
    {
        switch (topology)
        {
            case EPrimitiveTopology::PointList:
                return VK_PRIMITIVE_TOPOLOGY_POINT_LIST;
            case EPrimitiveTopology::LineList:
                return VK_PRIMITIVE_TOPOLOGY_LINE_LIST;
            case EPrimitiveTopology::LineStrip:
                return VK_PRIMITIVE_TOPOLOGY_LINE_STRIP;
            case EPrimitiveTopology::TriangleList:
                return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
            case EPrimitiveTopology::TriangleStrip:
                return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP;
            case EPrimitiveTopology::TriangleFan:
                return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_FAN;
            case EPrimitiveTopology::LineListWithAdjacency:
                return VK_PRIMITIVE_TOPOLOGY_LINE_LIST_WITH_ADJACENCY;
            case EPrimitiveTopology::LineStripWithAdjacency:
                return VK_PRIMITIVE_TOPOLOGY_LINE_STRIP_WITH_ADJACENCY;
            case EPrimitiveTopology::TriangleListWithAdjacency:
                return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST_WITH_ADJACENCY;
            case EPrimitiveTopology::TriangleStripWithAdjacency:
                return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP_WITH_ADJACENCY;
            case EPrimitiveTopology::PatchList:
                return VK_PRIMITIVE_TOPOLOGY_PATCH_LIST;
            default:
                EE_CORE_ASSERT(false, "Unknown PrimitiveTopology!")
                break;
        }

        return VK_PRIMITIVE_TOPOLOGY_MAX_ENUM;
    }

    static VkPolygonMode GetPolygonMode(const EPolygonMode mode)
    {
        switch (mode)
        {
            case EPolygonMode::Fill:
                return VK_POLYGON_MODE_FILL;
            case EPolygonMode::Line:
                return VK_POLYGON_MODE_LINE;
            case EPolygonMode::Point:
                return VK_POLYGON_MODE_POINT;
            default:
                EE_CORE_ASSERT(false, "Unknown PolygonMode!")
                break;
        }

        return VK_POLYGON_MODE_MAX_ENUM;
    }

    static VkCullModeFlags GetCullMode(const ECullMode mode)
    {
        VkCullModeFlags flags = VK_CULL_MODE_NONE;

        if (mode & ECullMode::Front)
            flags = flags | VK_CULL_MODE_FRONT_BIT;
        if (mode & ECullMode::Back)
            flags = flags | VK_CULL_MODE_BACK_BIT;
        if (mode & ECullMode::FrontAndBack)
            flags = flags | VK_CULL_MODE_FRONT_AND_BACK;

        return flags;
    }

    static VkFrontFace GetFrontFace(const EFrontFace face)
    {
        switch (face)
        {
            case EFrontFace::CounterClockwise:
                return VK_FRONT_FACE_COUNTER_CLOCKWISE;
            case EFrontFace::Clockwise:
                return VK_FRONT_FACE_CLOCKWISE;
            default:
                EE_CORE_ASSERT(false, "Unknown FrontFace!")
                break;
        }

        return VK_FRONT_FACE_MAX_ENUM;
    }

    static VkSampleCountFlagBits GetSampleCount(const ESampleCount count)
    {
        switch (count)
        {
            case ESampleCount::_1:
                return VK_SAMPLE_COUNT_1_BIT;
            case ESampleCount::_2:
                return VK_SAMPLE_COUNT_2_BIT;
            case ESampleCount::_4:
                return VK_SAMPLE_COUNT_4_BIT;
            case ESampleCount::_8:
                return VK_SAMPLE_COUNT_8_BIT;
            case ESampleCount::_16:
                return VK_SAMPLE_COUNT_16_BIT;
            case ESampleCount::_32:
                return VK_SAMPLE_COUNT_32_BIT;
            case ESampleCount::_64:
                return VK_SAMPLE_COUNT_64_BIT;
            default:
                EE_CORE_ASSERT(false, "Unknown SampleCount!")
                break;
        }

        return VK_SAMPLE_COUNT_1_BIT;
    }

    static VkBlendFactor GetBlendFactor(const EBlendFactor factor)
    {
        switch (factor)
        {
            case EBlendFactor::Zero:
                return VK_BLEND_FACTOR_ZERO;
            case EBlendFactor::One:
                return VK_BLEND_FACTOR_ONE;
            case EBlendFactor::SrcColor:
                return VK_BLEND_FACTOR_SRC_COLOR;
            case EBlendFactor::OneMinusSrcColor:
                return VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR;
            case EBlendFactor::DstColor:
                return VK_BLEND_FACTOR_DST_COLOR;
            case EBlendFactor::OneMinusDstColor:
                return VK_BLEND_FACTOR_ONE_MINUS_DST_COLOR;
            case EBlendFactor::SrcAlpha:
                return VK_BLEND_FACTOR_SRC_ALPHA;
            case EBlendFactor::OneMinusSrcAlpha:
                return VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
            case EBlendFactor::DstAlpha:
                return VK_BLEND_FACTOR_DST_ALPHA;
            case EBlendFactor::OneMinusDstAlpha:
                return VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA;
            case EBlendFactor::ConstantColor:
                return VK_BLEND_FACTOR_CONSTANT_COLOR;
            case EBlendFactor::OneMinusConstantColor:
                return VK_BLEND_FACTOR_ONE_MINUS_CONSTANT_COLOR;
            case EBlendFactor::ConstantAlpha:
                return VK_BLEND_FACTOR_CONSTANT_ALPHA;
            case EBlendFactor::OneMinusConstantAlpha:
                return VK_BLEND_FACTOR_ONE_MINUS_CONSTANT_ALPHA;
            case EBlendFactor::SrcAlphaSaturate:
                return VK_BLEND_FACTOR_SRC_ALPHA_SATURATE;
            case EBlendFactor::Src1Color:
                return VK_BLEND_FACTOR_SRC1_COLOR;
            case EBlendFactor::OneMinusSrc1Color:
                return VK_BLEND_FACTOR_ONE_MINUS_SRC1_COLOR;
            case EBlendFactor::Src1Alpha:
                return VK_BLEND_FACTOR_SRC1_ALPHA;
            case EBlendFactor::OneMinusSrc1Alpha:
                return VK_BLEND_FACTOR_ONE_MINUS_SRC1_ALPHA;
            default:
                EE_CORE_ASSERT(false, "Unknown BlendFactor!")
                break;
        }

        return VK_BLEND_FACTOR_MAX_ENUM;
    }

    static VkBlendOp GetBlendOp(const EBlendOp op)
    {
        switch (op)
        {
            case EBlendOp::Add:
                return VK_BLEND_OP_ADD;
            case EBlendOp::Subtract:
                return VK_BLEND_OP_SUBTRACT;
            case EBlendOp::ReverseSubtract:
                return VK_BLEND_OP_REVERSE_SUBTRACT;
            case EBlendOp::Min:
                return VK_BLEND_OP_MIN;
            case EBlendOp::Max:
                return VK_BLEND_OP_MAX;
        }

        EE_CORE_ASSERT(false, "Unknown BlendOp!")
        return VK_BLEND_OP_MAX_ENUM;
    }

    static VkColorComponentFlags GetColorComponents(const EColorComponent components)
    {
        VkColorComponentFlags flags = 0;

        if (components & EColorComponent::R)
            flags = flags | VK_COLOR_COMPONENT_R_BIT;

        if (components & EColorComponent::G)
            flags = flags | VK_COLOR_COMPONENT_G_BIT;

        if (components & EColorComponent::B)
            flags = flags | VK_COLOR_COMPONENT_B_BIT;

        if (components & EColorComponent::A)
            flags = flags | VK_COLOR_COMPONENT_A_BIT;

        return flags;
    }

    static VkLogicOp GetLogicOp(const ELogicOp op)
    {
        switch (op)
        {
            case ELogicOp::Clear:
                return VK_LOGIC_OP_CLEAR;
            case ELogicOp::And:
                return VK_LOGIC_OP_AND;
            case ELogicOp::AndReverse:
                return VK_LOGIC_OP_AND_REVERSE;
            case ELogicOp::Copy:
                return VK_LOGIC_OP_COPY;
            case ELogicOp::AndInverted:
                return VK_LOGIC_OP_AND_INVERTED;
            case ELogicOp::NoOp:
                return VK_LOGIC_OP_NO_OP;
            case ELogicOp::Xor:
                return VK_LOGIC_OP_XOR;
            case ELogicOp::Or:
                return VK_LOGIC_OP_OR;
            case ELogicOp::Nor:
                return VK_LOGIC_OP_NOR;
            case ELogicOp::Equivalent:
                return VK_LOGIC_OP_EQUIVALENT;
            case ELogicOp::Invert:
                return VK_LOGIC_OP_INVERT;
            case ELogicOp::OrReverse:
                return VK_LOGIC_OP_OR_REVERSE;
            case ELogicOp::CopyInverted:
                return VK_LOGIC_OP_COPY_INVERTED;
            case ELogicOp::OrInverted:
                return VK_LOGIC_OP_OR_INVERTED;
            case ELogicOp::Nand:
                return VK_LOGIC_OP_NAND;
            case ELogicOp::Set:
                return VK_LOGIC_OP_SET;
            default:
                EE_CORE_ASSERT(false, "Unknown LogicOp!")
                break;
        }

        return VK_LOGIC_OP_MAX_ENUM;
    }

    static VkStencilOp GetStencilOp(const EStencilOp op)
    {
        switch (op)
        {
            case EStencilOp::Keep:
                return VK_STENCIL_OP_KEEP;
            case EStencilOp::Zero:
                return VK_STENCIL_OP_ZERO;
            case EStencilOp::Replace:
                return VK_STENCIL_OP_REPLACE;
            case EStencilOp::IncrementAndClamp:
                return VK_STENCIL_OP_INCREMENT_AND_CLAMP;
            case EStencilOp::DecrementAndClamp:
                return VK_STENCIL_OP_DECREMENT_AND_CLAMP;
            case EStencilOp::Invert:
                return VK_STENCIL_OP_INVERT;
            case EStencilOp::IncrementAndWrap:
                return VK_STENCIL_OP_INCREMENT_AND_WRAP;
            case EStencilOp::DecrementAndWrap:
                return VK_STENCIL_OP_DECREMENT_AND_WRAP;
            default:
                EE_CORE_ASSERT(false, "Unknown StencilOp!")
                break;
        }

        return VK_STENCIL_OP_MAX_ENUM;
    }

    static VkStencilOpState GetStencilOpState(const SStencilOpState& state)
    {
        VkStencilOpState op = {};
        op.failOp = GetStencilOp(state.FailOp);
        op.passOp = GetStencilOp(state.PassOp);
        op.depthFailOp = GetStencilOp(state.DepthFailOp);
        op.compareOp = GetCompareOp(state.CompareOp);
        op.compareMask = state.CompareMask;
        op.writeMask = state.WriteMask;
        op.reference = state.Reference;

        return op;
    }

    static VkShaderStageFlagBits GetShaderStage(const EShaderStage stage)
    {
        if (stage == EShaderStage::Vertex)
            return VK_SHADER_STAGE_VERTEX_BIT;

        if (stage == EShaderStage::Hull)
            return VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT;

        if (stage == EShaderStage::Domain)
            return VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT;

        if (stage == EShaderStage::Geometry)
            return VK_SHADER_STAGE_GEOMETRY_BIT;

        if (stage == EShaderStage::Pixel)
            return VK_SHADER_STAGE_FRAGMENT_BIT;

        if (stage == EShaderStage::Compute)
            return VK_SHADER_STAGE_COMPUTE_BIT;

        EE_CORE_ASSERT(false, "Unknown ShaderStage!")
        return VK_SHADER_STAGE_ALL;
    }

    static VkShaderStageFlags GetShaderStages(const EShaderStage stage)
    {
        VkShaderStageFlags flags = 0;

        if (stage & EShaderStage::All)
            return VK_SHADER_STAGE_ALL;

        if (stage & EShaderStage::Graphics)
            return VK_SHADER_STAGE_ALL_GRAPHICS;

        if (stage & EShaderStage::Vertex)
            flags = flags | VK_SHADER_STAGE_VERTEX_BIT;

        if (stage & EShaderStage::Hull)
            flags = flags | VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT;

        if (stage & EShaderStage::Domain)
            flags = flags | VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT;

        if (stage & EShaderStage::Geometry)
            flags = flags | VK_SHADER_STAGE_GEOMETRY_BIT;

        if (stage & EShaderStage::Pixel)
            flags = flags | VK_SHADER_STAGE_FRAGMENT_BIT;

        if (stage & EShaderStage::Compute)
            flags = flags | VK_SHADER_STAGE_COMPUTE_BIT;

        return flags;
    }

    static VkPipelineStageFlags2 GetPipelineStageFlags(const EPipelineStage& stage)
    {
        VkPipelineStageFlags2 flags = 0;

        if (stage & EPipelineStage::TopOfPipe)
            flags = flags | VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT;

        if (stage & EPipelineStage::DrawIndirect)
            flags = flags | VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT;

        if (stage & EPipelineStage::VertexInput)
            flags = flags | VK_PIPELINE_STAGE_2_VERTEX_INPUT_BIT;

        if (stage & EPipelineStage::VertexShader)
            flags = flags | VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT;

        if (stage & EPipelineStage::HullShader)
            flags = flags | VK_PIPELINE_STAGE_2_TESSELLATION_CONTROL_SHADER_BIT;

        if (stage & EPipelineStage::DomainShader)
            flags = flags | VK_PIPELINE_STAGE_2_TESSELLATION_EVALUATION_SHADER_BIT;

        if (stage & EPipelineStage::GeometryShader)
            flags = flags | VK_PIPELINE_STAGE_2_GEOMETRY_SHADER_BIT;

        if (stage & EPipelineStage::PixelShader)
            flags = flags | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;

        if (stage & EPipelineStage::ComputeShader)
            flags = flags | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;

        if (stage & EPipelineStage::AllTransfer)
            flags = flags | VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;

        if (stage & EPipelineStage::Transfer)
            flags = flags | VK_PIPELINE_STAGE_2_TRANSFER_BIT;

        if (stage & EPipelineStage::BottomOfPipe)
            flags = flags | VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT;

        return flags;
    }

    static VkAccessFlags2 GetPipelineAccessFlags(const EPipelineAccess& access)
    {
        VkAccessFlags2 flags = 0;

        if (access & EPipelineAccess::IndirectCommandRead)
            flags = flags | VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT;

        if (access & EPipelineAccess::IndexRead)
            flags = flags | VK_ACCESS_2_INDEX_READ_BIT;

        if (access & EPipelineAccess::VertexAttributeRead)
            flags = flags | VK_ACCESS_2_VERTEX_ATTRIBUTE_READ_BIT;

        if (access & EPipelineAccess::UniformRead)
            flags = flags | VK_ACCESS_2_UNIFORM_READ_BIT;

        if (access & EPipelineAccess::InputAttachmentRead)
            flags = flags | VK_ACCESS_2_INPUT_ATTACHMENT_READ_BIT;

        if (access & EPipelineAccess::ShaderRead)
            flags = flags | VK_ACCESS_2_SHADER_READ_BIT;

        if (access & EPipelineAccess::ShaderWrite)
            flags = flags | VK_ACCESS_2_SHADER_WRITE_BIT;

        if (access & EPipelineAccess::ColorAttachmentRead)
            flags = flags | VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT;

        if (access & EPipelineAccess::ColorAttachmentWrite)
            flags = flags | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;

        if (access & EPipelineAccess::DepthStencilAttachmentRead)
            flags = flags | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT;

        if (access & EPipelineAccess::DepthStencilAttachmentWrite)
            flags = flags | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;

        if (access & EPipelineAccess::TransferRead)
            flags = flags | VK_ACCESS_2_TRANSFER_READ_BIT;

        if (access & EPipelineAccess::TransferWrite)
            flags = flags | VK_ACCESS_2_TRANSFER_WRITE_BIT;

        if (access & EPipelineAccess::HostRead)
            flags = flags | VK_ACCESS_2_HOST_READ_BIT;

        if (access & EPipelineAccess::HostWrite)
            flags = flags | VK_ACCESS_2_HOST_WRITE_BIT;

        if (access & EPipelineAccess::MemoryRead)
            flags = flags | VK_ACCESS_2_MEMORY_READ_BIT;

        if (access & EPipelineAccess::MemoryWrite)
            flags = flags | VK_ACCESS_2_MEMORY_WRITE_BIT;

        if (access & EPipelineAccess::ShaderSampledRead)
            flags = flags | VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;

        if (access & EPipelineAccess::ShaderStorageRead)
            flags = flags | VK_ACCESS_2_SHADER_STORAGE_READ_BIT;

        if (access & EPipelineAccess::ShaderStorageWrite)
            flags = flags | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;

        return flags;
    }

    /**
     * @brief Converts resource accesses to the pipeline stages that make them.
     *
     * Graphics shaders use all graphics stages, because naming the stages of optional shader
     * types is invalid on devices that do not support them.
     *
     * @param access Accesses to convert.
     * @return The stages of every access, or zero for None.
     */
    static VkPipelineStageFlags2 GetResourceStageFlags(const EResourceAccess access)
    {
        VkPipelineStageFlags2 flags = 0;

        if (access & EResourceAccess::Unknown)
            flags |= VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;

        if (access & EResourceAccess::IndirectBuffer)
            flags |= VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT;

        if (HasAnyFlags(access, EResourceAccess::VertexBuffer | EResourceAccess::IndexBuffer))
            flags |= VK_PIPELINE_STAGE_2_VERTEX_INPUT_BIT;

        constexpr auto graphics = EResourceAccess::ConstantBuffer |
            EResourceAccess::ShaderReadGraphics |
            EResourceAccess::ShaderWriteGraphics;

        if (HasAnyFlags(access, graphics))
            flags |= VK_PIPELINE_STAGE_2_ALL_GRAPHICS_BIT;

        constexpr auto compute = EResourceAccess::ConstantBuffer |
            EResourceAccess::ShaderReadCompute |
            EResourceAccess::ShaderWriteCompute;

        if (HasAnyFlags(access, compute))
            flags |= VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;

        if (access & EResourceAccess::RenderTarget)
            flags |= VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;

        constexpr auto depthStencil = EResourceAccess::DepthStencilRead |
            EResourceAccess::DepthStencilWrite;

        if (HasAnyFlags(access, depthStencil))
        {
            flags |= VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT |
                VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;
        }

        if (HasAnyFlags(access, EResourceAccess::TransferSrc | EResourceAccess::TransferDst))
            flags |= VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;

        return flags;
    }

    /**
     * @brief Converts resource accesses to memory accesses.
     * @param access Accesses to convert.
     * @return Every memory access, or zero for None. Unknown converts to any earlier write.
     */
    static VkAccessFlags2 GetResourceAccessFlags(const EResourceAccess access)
    {
        VkAccessFlags2 flags = 0;

        if (access & EResourceAccess::Unknown)
            flags |= VK_ACCESS_2_MEMORY_WRITE_BIT;

        if (access & EResourceAccess::IndirectBuffer)
            flags |= VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT;

        if (access & EResourceAccess::VertexBuffer)
            flags |= VK_ACCESS_2_VERTEX_ATTRIBUTE_READ_BIT;

        if (access & EResourceAccess::IndexBuffer)
            flags |= VK_ACCESS_2_INDEX_READ_BIT;

        if (access & EResourceAccess::ConstantBuffer)
            flags |= VK_ACCESS_2_UNIFORM_READ_BIT;

        constexpr auto shaderReads = EResourceAccess::ShaderReadGraphics |
            EResourceAccess::ShaderReadCompute;

        if (HasAnyFlags(access, shaderReads))
            flags |= VK_ACCESS_2_SHADER_READ_BIT;

        constexpr auto shaderWrites = EResourceAccess::ShaderWriteGraphics |
            EResourceAccess::ShaderWriteCompute;

        if (HasAnyFlags(access, shaderWrites))
            flags |= VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_WRITE_BIT;

        if (access & EResourceAccess::RenderTarget)
        {
            flags |= VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT |
                VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
        }

        if (access & EResourceAccess::DepthStencilRead)
            flags |= VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT;

        if (access & EResourceAccess::DepthStencilWrite)
        {
            flags |= VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
                VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        }

        if (access & EResourceAccess::TransferSrc)
            flags |= VK_ACCESS_2_TRANSFER_READ_BIT;

        if (access & EResourceAccess::TransferDst)
            flags |= VK_ACCESS_2_TRANSFER_WRITE_BIT;

        return flags;
    }

    static VkCommandBufferLevel GetCommandBufferLevel(const ECommandBufferLevel level)
    {
        switch (level)
        {
            case ECommandBufferLevel::Primary:
                return VK_COMMAND_BUFFER_LEVEL_PRIMARY;
            case ECommandBufferLevel::Secondary:
                return VK_COMMAND_BUFFER_LEVEL_SECONDARY;
            default:
                EE_CORE_ASSERT(false, "Unknown CommandBufferLevel!")
                return VK_COMMAND_BUFFER_LEVEL_MAX_ENUM;
        }
    }
}