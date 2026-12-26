#include "epch.h"
#include "RenderGraph.h"

#include <Engine/Graphics/Buffer.h>
#include <Engine/Graphics/Image.h>
#include <Engine/Graphics/CommandBuffer.h>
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
        const SRGPass& pass,
        const Ref<CommandBuffer>& cmd
    ) : m_Graph(graph),
        m_Pass(pass),
        m_CommandBuffer(cmd) {}

    /* RenderGraph */

    void RenderGraph::Execute(const Ref<CommandBuffer>& cmd) const
    {
        EE_PROFILE_ZONE_SCOPED()

        if (!cmd)
        {
            EE_CORE_ERROR("Render graph: Execution requires a command buffer.")
            return;
        }

        for (const auto& pass : m_Passes)
        {
            if (!pass.Culled)
            {
                EE_PROFILE_ZONE_SCOPED_TRANSIENT(pass.Name.c_str())
                RecordBarriers(*cmd, pass);
                pass.Execute(RenderGraphPassContext(*this, pass, cmd));
            }
        }
    }

    RenderGraph::RenderGraph(SResourceTable resources, std::vector<SRGPass> passes)
      : m_Resources(std::move(resources)),
        m_Passes(std::move(passes)) {}

    void RenderGraph::RecordBarriers(CommandBuffer& cmd, const SRGPass& pass) const
    {
        std::vector<SBarrier> barriers;
        barriers.reserve(pass.Barriers.size());

        for (const auto& [handle, before, after] : pass.Barriers)
        {
            const auto find = [this](const auto value) { return m_Resources.Find(value); };
            const auto* resource = std::visit(find, handle);

            // The pass gets an error when it resolves a resource that lost its storage.
            if (!resource || !resource->IsValid())
                continue;

            if (resource->Image)
                barriers.push_back({ resource->Image.get(), before, after });
            else
                barriers.push_back({ resource->Buffer.get(), before, after });
        }

        if (!barriers.empty())
            cmd.Barrier(barriers);
    }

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
