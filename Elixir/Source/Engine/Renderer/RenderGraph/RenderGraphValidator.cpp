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
            { EResourceAccess::RenderTarget, EImageUsage::ColorAttachment },
            { EResourceAccess::DepthStencilRead, EImageUsage::DepthStencilAttachment },
            { EResourceAccess::DepthStencilWrite, EImageUsage::DepthStencilAttachment },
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

        std::vector<uint32_t> declared;
        declared.reserve(parameters.Images.size() + parameters.Buffers.size());

        const auto validate = [name, &declared](
            const uint32_t index,
            const EResourceAccess access
        )
        {
            const auto writes = Utils::IsWriteAccess(access);
            if (writes && !std::has_single_bit((uint32_t)access))
            {
                EE_CORE_ERROR(
                    "Render graph: Pass '{}' combines a write with another access.",
                    name
                )
                return false;
            }

            if (std::ranges::find(declared, index) != declared.end())
            {
                EE_CORE_ERROR(
                    "Render graph: Pass '{}' declares a resource more than once. "
                    "Combine its reads, or declare only the write.",
                    name
                )
                return false;
            }

            declared.push_back(index);
            return true;
        };

        for (const auto& access : parameters.Images)
        {
            if (!validate(access.Image.Index, access.Access))
                return false;
        }

        for (const auto& access : parameters.Buffers)
        {
            if (!validate(access.Buffer.Index, access.Access))
                return false;
        }

        return true;
    }

    bool RenderGraphValidator::ValidateImageAccess(
        const std::string_view pass,
        const std::string_view name,
        const Image& image,
        const EResourceAccess access
    )
    {
        if (!IsEnabled())
            return true;

        if (AllowsAccess<EImageUsage>(ImageRequirements, access, image.GetUsage()))
            return true;

        EE_CORE_ERROR(
            "Render graph: Pass '{}' accesses image '{}' in a way its usage does not allow.",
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
