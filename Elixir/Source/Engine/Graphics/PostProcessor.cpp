#include "epch.h"
#include "PostProcessor.h"

#include <Engine/Graphics/CommandBuffer.h>
#include <Engine/Renderer/RenderGraph.h>
#include <Engine/Graphics/GraphicsContext.h>
#include <Engine/Graphics/Pipeline/PipelineBuilder.h>
#include <Engine/Graphics/SamplerBuilder.h>
#include <Engine/Graphics/Shader/ShaderLoader.h>

namespace Elixir
{
    namespace
    {
        struct alignas(16) SPostProcessFrameData
        {
            glm::vec2 InverseSceneSize{};
            float BloomThreshold = 1.0f;
            float BloomKnee = 0.5f;
            float BloomRadius = 6.0f;
            float BloomIntensity = 0.08f;
            float Exposure = 0.0f;
            float Padding = 0.0f;
        };

        Ref<GraphicsPipeline> CreateFullscreenPipeline(
            const GraphicsContext* context,
            const Ref<Shader>& shader,
            const EImageFormat colorFormat
        )
        {
            PipelineBuilder builder;
            builder.SetShader(shader);
            builder.SetInputTopology(EPrimitiveTopology::TriangleList);
            builder.SetPolygonMode(EPolygonMode::Fill);
            builder.DisableBlending();
            builder.DisableDepthTest();
            builder.SetColorAttachmentFormat(colorFormat);
            builder.SetBufferLayout({});
            return builder.Build(context);
        }

        bool HasEqualExtent(const Extent3D& lhs, const Extent3D& rhs)
        {
            return lhs.Width == rhs.Width && lhs.Height == rhs.Height && lhs.Depth == rhs.Depth;
        }
    }

    PostProcessor::PostProcessor(
        const GraphicsContext* context,
        const ShaderLoader* shaderLoader,
        const Extent3D& extent
    ) : m_Context(context),
        m_FrameBuffers(*context)
    {
        EE_CORE_ASSERT(m_Context, "PostProcessor requires a graphics context.")
        EE_CORE_ASSERT(shaderLoader, "PostProcessor requires a shader loader.")

        m_BloomShader = shaderLoader->LoadShader("./Shaders/", "PostProcessBloom");
        m_ToneMapShader = shaderLoader->LoadShader("./Shaders/", "PostProcessToneMap");

        EE_CORE_ASSERT(m_BloomShader, "PostProcessBloom shader could not be loaded.")
        EE_CORE_ASSERT(m_ToneMapShader, "PostProcessToneMap shader could not be loaded.")

        m_BloomPipeline = CreateFullscreenPipeline(
            m_Context,
            m_BloomShader,
            EImageFormat::R16G16B16A16_SFLOAT
        );
        m_ToneMapPipeline = CreateFullscreenPipeline(
            m_Context,
            m_ToneMapShader,
            EImageFormat::R8G8B8A8_SRGB
        );

        constexpr SPostProcessFrameData frameData{};
        m_FrameBuffers.ForEach([this, &frameData](Ref<UniformBuffer>& frameBuffer)
        {
            frameBuffer = UniformBuffer::Create(m_Context, sizeof(frameData), &frameData);
        });
        m_Sampler = SamplerBuilder()
            .SetAddressModeU(ESamplerAddressMode::ClampToEdge)
            .SetAddressModeV(ESamplerAddressMode::ClampToEdge)
            .SetAddressModeW(ESamplerAddressMode::ClampToEdge)
            .Build(m_Context);

        m_BloomShader->BindSampler("postProcessSampler", m_Sampler);
        m_ToneMapShader->BindSampler("postProcessSampler", m_Sampler);

        EE_CORE_ASSERT(
            extent.Width > 0 && extent.Height > 0 && extent.Depth > 0,
            "Post-process targets require a non-zero extent."
        )
        m_BloomTarget = Image::Create(m_Context, {
            .Width = extent.Width,
            .Height = extent.Height,
            .Depth = extent.Depth,
            .Type = EImageType::_2D,
            .Format = EImageFormat::R16G16B16A16_SFLOAT,
            .Usage = EImageUsage::ColorAttachment | EImageUsage::Sampled |
                EImageUsage::TransferSrc | EImageUsage::TransferDst,
            .InitialLayout = EImageLayout::General,
        });
        EE_CORE_ASSERT(m_BloomTarget, "PostProcessor could not create its bloom target.")
    }

    void PostProcessor::Resize(const Extent3D& extent)
    {
        EE_CORE_ASSERT(
            m_Context->IsRenderThread() && !m_Context->IsFrameRecording(),
            "Post-process targets must be resized on the rendering thread before frame recording."
        )
        EE_CORE_ASSERT(
            extent.Width > 0 && extent.Height > 0 && extent.Depth > 0,
            "Post-process targets require a non-zero extent."
        )
        if (!HasEqualExtent(m_BloomTarget->GetExtent(), extent))
            m_BloomTarget->Resize(extent);
    }

    void PostProcessor::Apply(
        const Ref<Image>& sceneTarget,
        const Ref<Image>& renderTarget
    )
    {
        if (!sceneTarget || !renderTarget || !m_BloomTarget ||
            !sceneTarget->IsValid() || !renderTarget->IsValid() || !m_BloomTarget->IsValid())
        {
            EE_CORE_ERROR("Post processing requires valid scene, bloom, and render targets.")
            return;
        }
        const auto extent = sceneTarget->GetExtent();
        if (!HasEqualExtent(extent, renderTarget->GetExtent()) ||
            !HasEqualExtent(extent, m_BloomTarget->GetExtent()))
        {
            EE_CORE_ERROR("Post-process targets must have equal extents before Apply.")
            return;
        }

        const SPostProcessFrameData frameData{
            .InverseSceneSize = {
                1.0f / static_cast<float>(extent.Width),
                1.0f / static_cast<float>(extent.Height),
            },
            .BloomThreshold = m_Settings.BloomThreshold,
            .BloomKnee = m_Settings.BloomKnee,
            .BloomRadius = m_Settings.BloomRadius,
            .BloomIntensity = m_Settings.BloomIntensity,
            .Exposure = m_Settings.Exposure,
        };
        const auto& frameBuffer = m_FrameBuffers.GetCurrent();
        frameBuffer->UpdateData(&frameData, sizeof(frameData));
        m_BloomShader->BindConstantBuffer("cbPostProcess", frameBuffer);
        m_ToneMapShader->BindConstantBuffer("cbPostProcess", frameBuffer);

        using namespace Renderer;
        RenderGraph graph;
        const auto scene = graph.ImportTexture("SceneHDR", sceneTarget);
        const auto bloom = graph.ImportTexture(
            "Bloom",
            m_BloomTarget,
            ERGInitialContents::Undefined
        );
        const auto output = graph.ImportTexture(
            "DisplayOutput",
            renderTarget,
            ERGInitialContents::Undefined
        );
        const auto frame = graph.ImportBuffer("PostProcessFrame", frameBuffer);
        graph.AddPass(
            "Bloom",
            {
                .Textures = {{scene, ERGAccess::Read}, {bloom, ERGAccess::Write}},
                .Buffers = {{frame, ERGAccess::Read}}
            },
            [this, scene, bloom](const RenderGraphPassContext& pass)
            {
                return RecordBloom(pass.GetTexture(scene), pass.GetTexture(bloom));
            }
        );
        graph.AddPass(
            "ToneMap",
            {
                .Textures = {
                    {scene, ERGAccess::Read},
                    {bloom, ERGAccess::Read},
                    {output, ERGAccess::Write}
                },
                .Buffers = {{frame, ERGAccess::Read}}
            },
            [this, scene, bloom, output](const RenderGraphPassContext& pass)
            {
                return RecordToneMap(
                    pass.GetTexture(scene),
                    pass.GetTexture(bloom),
                    pass.GetTexture(output)
                );
            }
        );
        graph.MarkExternalOutput(output);
        graph.Execute();
    }

    bool PostProcessor::RecordBloom(
        const Ref<Image>& sceneTarget,
        const Ref<Image>& bloomTarget
    )
    {
        if (!sceneTarget || !bloomTarget) return false;
        const auto extent = sceneTarget->GetExtent();
        const SRenderingInfo bloomRenderingInfo{
            .ColorAttachment = bloomTarget,
            .RenderArea = extent,
        };

        const auto bloomCommandBuffer = m_Context->GetSecondaryCommandBuffer();
        if (!bloomCommandBuffer) return false;
        bloomCommandBuffer->Begin(bloomRenderingInfo);

        sceneTarget->Barrier(bloomCommandBuffer.get());
        bloomTarget->Barrier(bloomCommandBuffer.get());
        m_BloomShader->BindImage("sceneTarget", sceneTarget);
        bloomCommandBuffer->BeginRendering(bloomRenderingInfo);
        bloomCommandBuffer->SetViewports({{
            .Width = static_cast<float>(extent.Width),
            .Height = static_cast<float>(extent.Height),
            .MaxDepth = 1.0f,
        }});
        bloomCommandBuffer->SetScissors({{ .Extent = { extent.Width, extent.Height } }});
        m_BloomPipeline->Bind(bloomCommandBuffer);
        bloomCommandBuffer->Draw(3);
        bloomCommandBuffer->EndRendering();

        bloomCommandBuffer->End();
        m_Context->EnqueueSecondaryCommandBuffer(bloomCommandBuffer);

        return true;
    }

    bool PostProcessor::RecordToneMap(
        const Ref<Image>& sceneTarget,
        const Ref<Image>& bloomTarget,
        const Ref<Image>& renderTarget
    )
    {
        if (!sceneTarget || !bloomTarget || !renderTarget) return false;
        const auto extent = sceneTarget->GetExtent();
        const SRenderingInfo toneMapRenderingInfo{
            .ColorAttachment = renderTarget,
            .RenderArea = extent,
        };

        const auto toneMapCommandBuffer = m_Context->GetSecondaryCommandBuffer();
        if (!toneMapCommandBuffer) return false;
        toneMapCommandBuffer->Begin(toneMapRenderingInfo);

        bloomTarget->Barrier(toneMapCommandBuffer.get());
        renderTarget->Barrier(toneMapCommandBuffer.get());
        m_ToneMapShader->BindImage("sceneTarget", sceneTarget);
        m_ToneMapShader->BindImage("bloomTarget", bloomTarget);
        toneMapCommandBuffer->BeginRendering(toneMapRenderingInfo);
        toneMapCommandBuffer->SetViewports({{
            .Width = static_cast<float>(extent.Width),
            .Height = static_cast<float>(extent.Height),
            .MaxDepth = 1.0f,
        }});
        toneMapCommandBuffer->SetScissors({{ .Extent = { extent.Width, extent.Height } }});
        m_ToneMapPipeline->Bind(toneMapCommandBuffer);
        toneMapCommandBuffer->Draw(3);
        toneMapCommandBuffer->EndRendering();

        toneMapCommandBuffer->End();
        m_Context->EnqueueSecondaryCommandBuffer(toneMapCommandBuffer);
        return true;
    }

}
