#include "epch.h"
#include "RenderGraph.h"

#include <Engine/Graphics/Buffer.h>
#include <Engine/Graphics/Image.h>
#include <Engine/Renderer/RenderGraph/RenderGraphValidator.h>

namespace Elixir::Renderer
{
    /* RenderGraphPassContext */

    Ref<Image> RenderGraphPassContext::GetImage(const SRGImageHandle handle) const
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

        if (!RenderGraphValidator::ValidateDeclaredImage(m_Pass, handle))
            return nullptr;

        return resource->Image;
    }

    Ref<Buffer> RenderGraphPassContext::GetBuffer(const SRGBufferHandle handle) const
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

        if (!RenderGraphValidator::ValidateDeclaredBuffer(m_Pass, handle))
            return nullptr;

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
        EE_PROFILE_ZONE_SCOPED()

        for (const auto& pass : m_Passes)
        {
            if (!pass.Culled)
            {
                EE_PROFILE_ZONE_SCOPED_TRANSIENT(pass.Name.c_str())
                pass.Execute(RenderGraphPassContext(*this, pass));
            }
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
        const SRGImageHandle handle
    ) const
    {
        if (handle.Index >= Entries.size() || !Entries[handle.Index].Image)
            return nullptr;

        if (handle.Generation != Generation)
            return nullptr;

        return &Entries[handle.Index];
    }

    const RenderGraph::SResource* RenderGraph::SResourceTable::Find(
        const SRGBufferHandle handle
    ) const
    {
        if (handle.Index >= Entries.size() || !Entries[handle.Index].Buffer)
            return nullptr;

        if (handle.Generation != Generation)
            return nullptr;

        return &Entries[handle.Index];
    }
}
