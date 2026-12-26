#include "epch.h"
#include "PostProcessor.h"

#include <Engine/Graphics/CommandBuffer.h>
#include <Engine/Graphics/GraphicsContext.h>
#include <Engine/Graphics/Pipeline/PipelineBuilder.h>
#include <Engine/Graphics/SamplerBuilder.h>
#include <Engine/Graphics/Shader/ShaderLoader.h>
#include <Engine/Renderer/RenderGraph/RenderGraphBuilder.h>

namespace Elixir
{
    using namespace Renderer;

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
        EE_PROFILE_ZONE_SCOPED_NAMED("PostProcessor::Apply")

        if (!sceneTarget || !renderTarget)
        {
            EE_CORE_ERROR("Post processing requires a scene target and a render target.")
            return;
        }

        EE_CORE_ASSERT(
            HasEqualExtent(sceneTarget->GetExtent(), renderTarget->GetExtent()),
            "Post-process targets must have equal extents."
        )

        const auto extent = sceneTarget->GetExtent();
        EE_CORE_ASSERT(
            m_BloomTarget && HasEqualExtent(m_BloomTarget->GetExtent(), extent),
            "Post-process targets must be resized before Apply."
        )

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

        RenderGraphBuilder builder;
        const auto scene = builder.RegisterExternalImage("Scene", sceneTarget);
        const auto bloom = builder.RegisterExternalImage(
            "Bloom",
            m_BloomTarget,
            ERGInitialContents::None
        );
        const auto output = builder.RegisterExternalImage(
            "Output",
            renderTarget,
            ERGInitialContents::None
        );

        constexpr auto shaderRead = EResourceAccess::ShaderReadGraphics;

        // Both passes draw one triangle that covers every pixel.
        builder.AddPass(
            "Bloom",
            {
                .Images = {{ scene, shaderRead }},
                .RenderTarget = SRGRenderTarget{ bloom, ELoadAction::NoAction }
            },
            [this, scene](const RenderGraphPassContext& pass)
            {
                m_BloomShader->BindImage("sceneTarget", pass.GetImage(scene));
                m_BloomPipeline->Bind(pass.GetCommandBuffer());
                pass.GetCommandBuffer()->Draw(3);
            }
        );
        builder.AddPass(
            "ToneMap",
            {
                .Images = {{ scene, shaderRead }, { bloom, shaderRead }},
                .RenderTarget = SRGRenderTarget{ output, ELoadAction::NoAction }
            },
            [this, scene, bloom](const RenderGraphPassContext& pass)
            {
                m_ToneMapShader->BindImage("sceneTarget", pass.GetImage(scene));
                m_ToneMapShader->BindImage("bloomTarget", pass.GetImage(bloom));
                m_ToneMapPipeline->Bind(pass.GetCommandBuffer());
                pass.GetCommandBuffer()->Draw(3);
            }
        );
        builder.MarkOutput(output);

        // The builder already logged the reason when it cannot produce a graph.
        const auto graph = std::move(builder).Build();
        if (!graph) return;

        const auto cmd = m_Context->GetSecondaryCommandBuffer("Post Process");
        cmd->Begin();

        graph->Execute(cmd);

        cmd->End();
        m_Context->EnqueueSecondaryCommandBuffer(cmd);
    }

}
