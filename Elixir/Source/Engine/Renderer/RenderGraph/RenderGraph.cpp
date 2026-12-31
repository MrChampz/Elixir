#include "epch.h"
#include "RenderGraph.h"

#include <Engine/Graphics/Buffer.h>
#include <Engine/Graphics/Image.h>
#include <Engine/Graphics/CommandBuffer.h>
#include <Engine/Instrumentation/GPUProfilerZone.h>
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

        const GPUProfilerZone zone(*cmd, "Render Graph");

        for (const auto& pass : m_Passes)
        {
            if (pass.Culled)
                continue;

            ExecutePass(cmd, pass);
        }
    }

    RenderGraph::RenderGraph(SResourceTable resources, std::vector<SRGPass> passes)
      : m_Resources(std::move(resources)),
        m_Passes(std::move(passes)) {}

    void RenderGraph::ExecutePass(const Ref<CommandBuffer>& cmd, const SRGPass& pass) const
    {
        EE_PROFILE_ZONE_SCOPED_TRANSIENT(pass.Name.c_str())
        const GPUProfilerZone zone(*cmd, pass.Name);

        RecordBarriers(*cmd, pass);

        const auto& parameters = pass.Parameters;
        const auto renders = !parameters.RenderTargets.empty() || parameters.DepthStencil;
        if (renders && !BeginRendering(*cmd, pass))
            return;

        pass.Execute(RenderGraphPassContext(*this, pass, cmd));

        if (renders)
            cmd->EndRendering();
    }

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

    bool RenderGraph::BeginRendering(CommandBuffer& cmd, const SRGPass& pass) const
    {
        const auto& targets = pass.Parameters.RenderTargets;

        SRenderingInfo info;
        info.RenderTargets.reserve(targets.size());

        for (const auto& [handle, loadAction, clearColor] : targets)
        {
            const auto* resource = m_Resources.Find(handle);
            if (!resource || !resource->IsValid())
            {
                EE_CORE_ERROR(
                    "Render graph: Pass '{}' cannot render to an invalid image.",
                    pass.Name
                )
                return false;
            }

            info.RenderTargets.push_back({ resource->Image, loadAction, clearColor });
        }

        if (const auto& target = pass.Parameters.DepthStencil)
        {
            const auto* depth = m_Resources.Find(target->Image);
            if (!depth || !depth->IsValid())
            {
                EE_CORE_ERROR(
                    "Render graph: Pass '{}' cannot test depth in an invalid image.",
                    pass.Name
                )
                return false;
            }

            info.DepthStencil = depth->Image;
            info.DepthLoadAction = target->LoadAction;
            info.ClearDepth = target->ClearDepth;
            info.DepthStencilAccess = target->Access;
        }

        // The targets of a pass have the same size.
        const auto& reference = info.RenderTargets.empty()
            ? info.DepthStencil
            : info.RenderTargets.front().Image;
        const Extent2D extent = reference->GetExtent();
        info.RenderArea = extent;

        cmd.BeginRendering(info);
        cmd.SetViewports({{
            .Width = (float)extent.Width,
            .Height = (float)extent.Height,
            .MaxDepth = 1.0f
        }});
        cmd.SetScissors({{ .Extent = extent }});
        return true;
    }

    /* RenderGraph::SResource */

    bool RenderGraph::SResource::IsValid() const
    {
        if (Image) return Image->IsValid();
        return Buffer && Buffer->IsValid();
    }

    /* RenderGraph::SResourceTable */

    const RenderGraph::SResource* RenderGraph::SResourceTable::Find(
        const SRGImageHandle handle
    ) const
    {
        if (handle.Index >= Entries.size() || handle.Generation != Generation)
            return nullptr;

        const auto& entry = Entries[handle.Index];
        return entry.ImageInfo ? &entry : nullptr;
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
