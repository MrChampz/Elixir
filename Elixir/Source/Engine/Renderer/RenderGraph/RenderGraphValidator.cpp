#include "epch.h"
#include "RenderGraphValidator.h"

#include <Engine/Graphics/Buffer.h>
#include <Engine/Graphics/Image.h>
#include <Engine/Graphics/Utils.h>

namespace Elixir::Renderer
{
    namespace
    {
        /**
         * Creation usages that allow one access. Any one of them is enough.
         * @tparam T Usage type, either EImageUsage or EBufferUsage.
         */
        template <typename T>
        struct SAccessRequirement
        {
            EResourceAccess Access;
            T Usages;
        };

        constexpr auto ReadableImageUsages = EImageUsage::Sampled | EImageUsage::Storage;

        constexpr SAccessRequirement<EImageUsage> ImageRequirements[] = {
            { EResourceAccess::ShaderReadGraphics, ReadableImageUsages },
            { EResourceAccess::ShaderReadCompute, ReadableImageUsages },
            { EResourceAccess::ShaderWriteGraphics, EImageUsage::Storage },
            { EResourceAccess::ShaderWriteCompute, EImageUsage::Storage },
            { EResourceAccess::RenderTarget, EImageUsage::RenderTarget },
            { EResourceAccess::DepthStencilRead, EImageUsage::DepthStencil },
            { EResourceAccess::DepthStencilWrite, EImageUsage::DepthStencil },
            { EResourceAccess::TransferSrc, EImageUsage::TransferSrc },
            { EResourceAccess::TransferDst, EImageUsage::TransferDst }
        };

        constexpr auto WritableBufferUsages = EBufferUsage::StorageBuffer |
            EBufferUsage::StorageTexelBuffer |
            EBufferUsage::ShaderDeviceAddress;

        constexpr auto ReadableBufferUsages = WritableBufferUsages |
            EBufferUsage::UniformTexelBuffer;

        constexpr SAccessRequirement<EBufferUsage> BufferRequirements[] = {
            { EResourceAccess::IndirectBuffer, EBufferUsage::IndirectBuffer },
            { EResourceAccess::VertexBuffer, EBufferUsage::VertexBuffer },
            { EResourceAccess::IndexBuffer, EBufferUsage::IndexBuffer },
            { EResourceAccess::ConstantBuffer, EBufferUsage::UniformBuffer },
            { EResourceAccess::ShaderReadGraphics, ReadableBufferUsages },
            { EResourceAccess::ShaderReadCompute, ReadableBufferUsages },
            { EResourceAccess::ShaderWriteGraphics, WritableBufferUsages },
            { EResourceAccess::ShaderWriteCompute, WritableBufferUsages },
            { EResourceAccess::TransferSrc, EBufferUsage::TransferSrc },
            { EResourceAccess::TransferDst, EBufferUsage::TransferDst }
        };

        /**
         * @brief Checks that the creation usages allow every part of an access.
         * @tparam T Usage type, either EImageUsage or EBufferUsage.
         * @param requirements Accesses that the resource type supports.
         * @param access Access declared by a pass.
         * @param usages Usages given when the resource was created.
         */
        template <typename T>
        bool AllowsAccess(
            const std::span<const SAccessRequirement<T>> requirements,
            const EResourceAccess access,
            const T usages
        )
        {
            auto allowed = EResourceAccess::None;
            for (const auto& requirement : requirements)
            {
                if (HasAnyFlags(usages, requirement.Usages))
                    allowed |= requirement.Access;
            }

            return allowed & access;
        }

        /**
         * @brief Checks that rendering to one mip level and layer covers the whole image.
         * @param image Image used as a target.
         */
        bool HasSingleSubresource(const Image& image)
        {
            return image.GetMipLevels() == 1 &&
                image.GetArrayLayers() == 1 &&
                image.GetExtent().Depth == 1;
        }
    }

    ValidationFlag RenderGraphValidator::s_Flag("RenderGraph.Validation");

    void RenderGraphValidator::Enable()
    {
        s_Flag.Enable();
    }

    void RenderGraphValidator::Disable()
    {
        s_Flag.Disable();
    }

    bool RenderGraphValidator::IsEnabled()
    {
        return s_Flag.IsEnabled();
    }

    bool RenderGraphValidator::ValidateBuffer(
        const std::string_view name,
        const Buffer& buffer
    )
    {
        if (!IsEnabled())
            return true;

        if (buffer.GetSize() > 0)
            return true;

        EE_CORE_ERROR("Render graph: Buffer '{}' is empty.", name)
        return false;
    }

    bool RenderGraphValidator::ValidateInitialContents(
        const std::string_view name,
        const ERGInitialContents registered,
        const ERGInitialContents requested
    )
    {
        if (!IsEnabled())
            return true;

        if (registered == requested)
            return true;

        EE_CORE_ERROR(
            "Render graph: Registrations of '{}' must agree on their initial contents.",
            name
        )
        return false;
    }

    bool RenderGraphValidator::ValidatePassParameters(
        const std::string_view name,
        const SRGPassParameters& parameters
    )
    {
        if (!IsEnabled())
            return true;

        const auto validate = [name](const EResourceAccess access)
        {
            const auto writes = Utils::IsWriteAccess(access);
            if (!writes || std::has_single_bit((uint32_t)access))
                return true;

            EE_CORE_ERROR(
                "Render graph: Pass '{}' combines a write with another access.",
                name
            )
            return false;
        };

        for (const auto& access : parameters.Images)
        {
            if (!validate(access.Access))
                return false;
        }

        for (const auto& access : parameters.Buffers)
        {
            if (!validate(access.Access))
                return false;
        }

        return true;
    }

    bool RenderGraphValidator::ValidateImageAccess(
        const std::string_view pass,
        const std::string_view name,
        const EImageUsage usage,
        const EResourceAccess access
    )
    {
        if (!IsEnabled())
            return true;

        if (AllowsAccess<EImageUsage>(ImageRequirements, access, usage))
            return true;

        EE_CORE_ERROR(
            "Render graph: Pass '{}' accesses image '{}' in a way its usage does not allow.",
            pass,
            name
        )
        return false;
    }

    bool RenderGraphValidator::ValidateRenderTarget(
        const std::string_view pass,
        const std::string_view name,
        const Image& image
    )
    {
        if (!IsEnabled())
            return true;

        const auto usage = image.GetUsage();
        if (!ValidateImageAccess(pass, name, usage, EResourceAccess::RenderTarget))
            return false;

        if (HasSingleSubresource(image))
            return true;

        EE_CORE_ERROR(
            "Render graph: Pass '{}' renders to image '{}', which has several mip levels, "
            "array layers, or depth slices.",
            pass,
            name
        )
        return false;
    }

    bool RenderGraphValidator::ValidateDepthStencil(
        const std::string_view pass,
        const std::string_view name,
        const Image& image
    )
    {
        if (!IsEnabled())
            return true;

        const auto usage = image.GetUsage();
        if (!ValidateImageAccess(pass, name, usage, EResourceAccess::DepthStencilWrite))
            return false;

        if (HasSingleSubresource(image))
            return true;

        EE_CORE_ERROR(
            "Render graph: Pass '{}' tests depth in image '{}', which has several mip "
            "levels, array layers, or depth slices.",
            pass,
            name
        )
        return false;
    }

    bool RenderGraphValidator::ValidateTargetExtent(
        const std::string_view pass,
        const std::string_view name,
        const Extent2D& extent,
        const Extent2D& referenceExtent
    )
    {
        if (!IsEnabled())
            return true;

        if (extent == referenceExtent)
            return true;

        EE_CORE_ERROR(
            "Render graph: Pass '{}' uses target '{}', whose size differs from the reference "
            "render target.",
            pass,
            name
        )
        return false;
    }

    bool RenderGraphValidator::ValidateBufferAccess(
        const std::string_view pass,
        const std::string_view name,
        const Buffer& buffer,
        const EResourceAccess access
    )
    {
        if (!IsEnabled())
            return true;

        if (AllowsAccess<EBufferUsage>(BufferRequirements, access, buffer.GetUsage()))
            return true;

        EE_CORE_ERROR(
            "Render graph: Pass '{}' accesses buffer '{}' in a way its usage does not allow.",
            pass,
            name
        )
        return false;
    }

    bool RenderGraphValidator::ValidateExternalAccess(
        const std::string_view name,
        const Buffer& buffer,
        const EResourceAccess access
    )
    {
        if (!IsEnabled())
            return true;

        if (AllowsAccess<EBufferUsage>(BufferRequirements, access, buffer.GetUsage()))
            return true;

        EE_CORE_ERROR(
            "Render graph: The usage of buffer '{}' does not allow its external access.",
            name
        )
        return false;
    }

    bool RenderGraphValidator::ValidateDeclaredImage(
        const SRGPass& pass,
        const SRGImageHandle handle
    )
    {
        if (!IsEnabled())
            return true;

        for (const auto& access : pass.Parameters.Images)
        {
            if (access.Image.Index == handle.Index)
                return true;
        }

        for (const auto& target : pass.Parameters.RenderTargets)
        {
            if (target.Image.Index == handle.Index)
                return true;
        }

        const auto& depth = pass.Parameters.DepthStencil;
        if (depth && depth->Image.Index == handle.Index)
            return true;

        EE_CORE_ERROR(
            "Render graph: Pass '{}' tried to resolve an undeclared image.",
            pass.Name
        )
        return false;
    }

    bool RenderGraphValidator::ValidateDeclaredBuffer(
        const SRGPass& pass,
        const SRGBufferHandle handle
    )
    {
        if (!IsEnabled())
            return true;

        for (const auto& access : pass.Parameters.Buffers)
        {
            if (access.Buffer.Index == handle.Index)
                return true;
        }

        EE_CORE_ERROR(
            "Render graph: Pass '{}' tried to resolve an undeclared buffer.",
            pass.Name
        )
        return false;
    }
}
