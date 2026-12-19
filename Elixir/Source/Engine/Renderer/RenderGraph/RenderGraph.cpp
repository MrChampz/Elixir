#include "epch.h"
#include "RenderGraph.h"

#include <Engine/Graphics/Buffer.h>
#include <Engine/Graphics/Image.h>

namespace Elixir::Renderer
{
    namespace
    {
#ifdef EE_DEBUG
        /** Enables checks that detect misuse but are not needed to prevent crashes. */
        constexpr bool FullValidation = true;
#else
        /** Enables checks that detect misuse but are not needed to prevent crashes. */
        constexpr bool FullValidation = false;
#endif
    }

    /* RenderGraphPassContext */

    Ref<Image> RenderGraphPassContext::GetImage(const RGImageHandle handle) const
    {
        const auto* resource = m_Graph.m_Resources.Find(handle);
        if (!resource || !resource->IsValid())
        {
            EE_CORE_ERROR(
                "Render graph: Pass '{}' tried to resolve an invalid image.",
                m_Pass.Name
            )
            return nullptr;
        }

        if constexpr (FullValidation)
        {
            const auto declared = std::ranges::any_of(
                m_Pass.Parameters.Images,
                [handle](const auto& access) { return access.Image.Index == handle.Index; }
            );
            if (!declared)
            {
                EE_CORE_ERROR(
                    "Render graph: Pass '{}' tried to resolve an undeclared image.",
                    m_Pass.Name
                )
                return nullptr;
            }
        }

        return resource->Image;
    }

    Ref<Buffer> RenderGraphPassContext::GetBuffer(const RGBufferHandle handle) const
    {
        const auto* resource = m_Graph.m_Resources.Find(handle);
        if (!resource || !resource->IsValid())
        {
            EE_CORE_ERROR(
                "Render graph: Pass '{}' tried to resolve an invalid buffer.",
                m_Pass.Name
            )
            return nullptr;
        }

        if constexpr (FullValidation)
        {
            const auto declared = std::ranges::any_of(
                m_Pass.Parameters.Buffers,
                [handle](const auto& access) { return access.Buffer.Index == handle.Index; }
            );
            if (!declared)
            {
                EE_CORE_ERROR(
                    "Render graph: Pass '{}' tried to resolve an undeclared buffer.",
                    m_Pass.Name
                )
                return nullptr;
            }
        }

        return resource->Buffer;
    }

    RenderGraphPassContext::RenderGraphPassContext(
        const RenderGraph& graph,
        const SRGPass& pass
    ) : m_Graph(graph),
        m_Pass(pass) {}

    /* RenderGraph */

    void RenderGraph::Execute() const
    {
        for (const auto& pass : m_Passes)
        {
            if (!pass.Culled)
                pass.Execute(RenderGraphPassContext(*this, pass));
        }
    }

    RenderGraph::RenderGraph(SResourceTable resources, std::vector<SRGPass> passes)
      : m_Resources(std::move(resources)),
        m_Passes(std::move(passes)) {}

    /* RenderGraph::SResource */

    bool RenderGraph::SResource::IsValid() const
    {
        return Image ? Image->IsValid() : Buffer->IsValid();
    }

    /* RenderGraph::SResourceTable */

    const RenderGraph::SResource* RenderGraph::SResourceTable::Find(
        const RGImageHandle handle
    ) const
    {
        if (handle.Index >= Entries.size() || !Entries[handle.Index].Image)
            return nullptr;

        if (FullValidation && handle.Generation != Generation)
            return nullptr;

        return &Entries[handle.Index];
    }

    const RenderGraph::SResource* RenderGraph::SResourceTable::Find(
        const RGBufferHandle handle
    ) const
    {
        if (handle.Index >= Entries.size() || !Entries[handle.Index].Buffer)
            return nullptr;

        if (FullValidation && handle.Generation != Generation)
            return nullptr;

        return &Entries[handle.Index];
    }
}
