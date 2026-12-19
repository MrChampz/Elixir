#include "epch.h"
#include "RenderGraphValidator.h"

#include <Engine/Graphics/Buffer.h>

namespace Elixir::Renderer
{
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

        const auto validate = [name, &declared](const uint32_t index, const ERGAccess access)
        {
            if (access != ERGAccess::Read &&
                access != ERGAccess::Write &&
                access != ERGAccess::ReadWrite)
            {
                EE_CORE_ERROR("Render graph: Pass '{}' has an invalid access mode.", name)
                return false;
            }

            if (std::ranges::find(declared, index) != declared.end())
            {
                EE_CORE_ERROR(
                    "Render graph: Pass '{}' declares a resource more than once. "
                    "Use ReadWrite for combined access.",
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

    bool RenderGraphValidator::ValidateDeclaredImage(
        const SRGPass& pass,
        const RGImageHandle handle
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
        const RGBufferHandle handle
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
