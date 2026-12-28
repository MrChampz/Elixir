#include "epch.h"
#include "Renderer.h"

#include "glm/gtc/matrix_transform.hpp"

#include <Engine/Core/Color.h>
#include <Engine/GUI/Widget.h>
#include <Engine/GUI/Renderer/QuadRenderPass.h>
#include <Engine/GUI/Renderer/TextRenderPass.h>
#include <Engine/GUI/Renderer/DebugRenderPass.h>
#include <Engine/Graphics/Pipeline/PipelineBuilder.h>
#include <Engine/Renderer/RenderGraph/RenderGraphBuilder.h>

namespace Elixir::GUI
{
    using Elixir::Renderer::RenderGraphBuilder;
    using Elixir::Renderer::RenderGraphPassContext;
    using Elixir::Renderer::SRGImageHandle;
    using Elixir::Renderer::SRGPassParameters;
    using Elixir::Renderer::SRGRenderTarget;

    Renderer::Renderer(
        const GraphicsContext* context,
        const ShaderLoader* shaderLoader,
        const Extent2D& extent
    ) : m_DPIScale(context->GetDPIScale()),
        m_RenderExtent(extent),
        m_GraphicsContext(context)
    {
        EE_CORE_ASSERT(extent.Width > 0 && extent.Height > 0, "Render extent must be greater than zero!")
        EE_CORE_INFO("Initializing GUI Renderer {}.", extent)

        InitPerFrameData();
        InitRenderPasses(shaderLoader);
    }

    void Renderer::Resize(const Extent2D& extent)
    {
        if (!m_GraphicsContext->IsRenderThread() || m_GraphicsContext->IsFrameRecording())
        {
            m_GraphicsContext->EnqueueRenderTask([this, extent]()
            {
                Resize(extent);
            });
            return;
        }

        EE_CORE_ASSERT(extent.Width > 0 && extent.Height > 0, "Render extent must be greater than zero!")
        EE_CORE_INFO("Resizing GUI Renderer {}.", extent)

        m_RenderExtent = extent;
        CalculateProjectionMatrix();
        m_PerFrameConstantBuffer->UpdateData(&m_PerFrameData, sizeof(SPerFrameData));
    }

    void Renderer::Rebuild(const RenderBatch& batch)
    {
        EE_PROFILE_ZONE_SCOPED_NAMED("GUI::Renderer::Rebuild")
        for (const auto& pass : m_RenderPasses)
            pass->BeginFrame();

        m_DrawItems.clear();

        for (const auto& run : batch.GetRuns())
        {
            const auto it = m_PassesByType.find(run.Type);
            if (it == m_PassesByType.end()) continue;

            const auto pass = it->second;
            const std::span range(batch.GetCommands().data() + run.First, run.Count);

            const auto firstInstance = pass->AppendRange(range);
            const auto instanceCount = pass->GetInstanceCount() - firstInstance;

            if (instanceCount > 0)
                m_DrawItems.push_back({ pass, firstInstance, instanceCount });
        }

        for (const auto& pass : m_RenderPasses)
            pass->EndFrame();

        m_SampledTargets.clear();

        for (const auto& command : batch.GetCommands())
        {
            // Other images only receive uploads, which the graph does not track.
            const auto& image = command.Image;
            if (!image || !(image->GetUsage() & EImageUsage::RenderTarget)) continue;

            if (std::ranges::find(m_SampledTargets, image) == m_SampledTargets.end())
                m_SampledTargets.push_back(image);
        }
    }

    void Renderer::AddPasses(
        RenderGraphBuilder& graphBuilder,
        const SRGImageHandle output
    ) const
    {
        EE_PROFILE_ZONE_SCOPED_NAMED("GUI::Renderer::AddPasses")

        // The GUI blends over the output of earlier passes.
        SRGPassParameters parameters{ .RenderTarget = SRGRenderTarget{ output } };

        for (const auto& image : m_SampledTargets)
        {
            // Skip an image that lost its storage, so it does not fail the whole frame.
            if (!image->IsValid()) continue;

            // The pass that produces the image declares whether it has initial contents.
            auto handle = graphBuilder.FindImage(image);
            if (!handle.IsValid())
                handle = graphBuilder.RegisterExternalImage("GUI Image", image);

            parameters.Images.push_back({ handle, EResourceAccess::ShaderReadGraphics });
        }

        graphBuilder.AddPass(
            "GUI",
            std::move(parameters),
            [this](const RenderGraphPassContext& context)
            {
                const auto& cmd = context.GetCommandBuffer();

                const RenderPass* lastPass = nullptr;
                for (const auto& item : m_DrawItems)
                {
                    if (item.Pass != lastPass)
                    {
                        item.Pass->Bind(cmd);
                        lastPass = item.Pass;
                    }

                    item.Pass->Render(cmd, item.FirstInstance, item.InstanceCount);
                }
            }
        );
    }

    void Renderer::RegisterRenderPass(const Ref<RenderPass>& pass)
    {
        m_RenderPasses.push_back(pass);
        m_PassesByType[pass->GetHandleType()] = pass.get();
        EE_CORE_TRACE("GUI: Registered RenderPass.")
    }

    void Renderer::InitPerFrameData()
    {
        CalculateProjectionMatrix();

        m_PerFrameConstantBuffer = UniformBuffer::Create(
            m_GraphicsContext,
            sizeof(SPerFrameData),
            &m_PerFrameData
        );
    }

    void Renderer::InitRenderPasses(const ShaderLoader* shaderLoader)
    {
        const auto& quad = CreateRef<QuadRenderPass>(
            m_GraphicsContext,
            shaderLoader,
            m_DPIScale,
            m_PerFrameConstantBuffer
        );
        RegisterRenderPass(quad);

        const auto& text = CreateRef<TextRenderPass>(
            m_GraphicsContext,
            shaderLoader,
            m_DPIScale,
            m_PerFrameConstantBuffer
        );
        RegisterRenderPass(text);

        const auto& debug = CreateRef<DebugRenderPass>(
            m_GraphicsContext,
            shaderLoader,
            m_DPIScale,
            m_PerFrameConstantBuffer
        );
        RegisterRenderPass(debug);
    }

    void Renderer::CalculateProjectionMatrix()
    {
        // Orthographic projection
        m_PerFrameData.Proj = glm::ortho(0.0f, (float)m_RenderExtent.Width, 0.0f, (float)m_RenderExtent.Height);
    }
}
