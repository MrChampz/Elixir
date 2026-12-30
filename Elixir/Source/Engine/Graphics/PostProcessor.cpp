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
        constexpr auto BloomFormat = EImageFormat::R16G16B16A16_SFLOAT;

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
            const GraphicsContext& context,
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
            builder.SetRenderTargetFormat(colorFormat);
            builder.SetBufferLayout({});
            return builder.Build(&context);
        }
    }

    PostProcessor::PostProcessor(
        const GraphicsContext& context,
        const ShaderLoader* shaderLoader
    ) : m_Context(context),
        m_FrameBuffers(context)
    {
        EE_CORE_ASSERT(shaderLoader, "PostProcessor requires a shader loader.")

        m_BloomShader = shaderLoader->LoadShader("./Shaders/", "PostProcessBloom");
        m_ToneMapShader = shaderLoader->LoadShader("./Shaders/", "PostProcessToneMap");

        EE_CORE_ASSERT(m_BloomShader, "PostProcessBloom shader could not be loaded.")
        EE_CORE_ASSERT(m_ToneMapShader, "PostProcessToneMap shader could not be loaded.")

        m_BloomPipeline = CreateFullscreenPipeline(
            m_Context,
            m_BloomShader,
            BloomFormat
        );
        m_ToneMapPipeline = CreateFullscreenPipeline(
            m_Context,
            m_ToneMapShader,
            EImageFormat::R8G8B8A8_SRGB
        );

        constexpr SPostProcessFrameData frameData{};
        m_FrameBuffers.ForEach([this, &frameData](Ref<UniformBuffer>& frameBuffer)
        {
            frameBuffer = UniformBuffer::Create(&m_Context, sizeof(frameData), &frameData);
        });
        m_Sampler = SamplerBuilder()
            .SetAddressModeU(ESamplerAddressMode::ClampToEdge)
            .SetAddressModeV(ESamplerAddressMode::ClampToEdge)
            .SetAddressModeW(ESamplerAddressMode::ClampToEdge)
            .Build(&m_Context);

        m_BloomShader->BindSampler("postProcessSampler", m_Sampler);
        m_ToneMapShader->BindSampler("postProcessSampler", m_Sampler);
    }

    void PostProcessor::AddPasses(
        RenderGraphBuilder& graphBuilder,
        const SRGImageHandle sceneColor,
        const SRGImageHandle output
    )
    {
        EE_PROFILE_ZONE_SCOPED_NAMED("PostProcessor::AddPasses")

        const auto sceneInfo = graphBuilder.GetImageInfo(sceneColor);
        const auto outputInfo = graphBuilder.GetImageInfo(output);
        if (!sceneInfo || !outputInfo)
        {
            EE_CORE_ERROR("Post processing requires a scene target and a render target.")
            return;
        }

        const auto& extent = sceneInfo->Extent;
        EE_CORE_ASSERT(
            extent == outputInfo->Extent,
            "Post-process targets must have equal extents."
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

        const auto bloom = graphBuilder.CreateImage(
            "Bloom",
            {
                .Extent = extent,
                .Format = BloomFormat
            }
        );

        constexpr auto shaderRead = EResourceAccess::ShaderReadGraphics;

        // Both passes draw one triangle that covers every pixel.
        graphBuilder.AddPass(
            "Bloom",
            {
                .Images = {{ sceneColor, shaderRead }},
                .RenderTarget = SRGRenderTarget{ bloom, ELoadAction::NoAction }
            },
            [this, sceneColor](const RenderGraphPassContext& pass)
            {
                m_BloomShader->BindImage("sceneTarget", pass.GetImage(sceneColor));
                m_BloomPipeline->Bind(pass.GetCommandBuffer());
                pass.GetCommandBuffer()->Draw(3);
            }
        );
        graphBuilder.AddPass(
            "ToneMap",
            {
                .Images = {{ sceneColor, shaderRead }, { bloom, shaderRead }},
                .RenderTarget = SRGRenderTarget{ output, ELoadAction::NoAction }
            },
            [this, sceneColor, bloom](const RenderGraphPassContext& pass)
            {
                m_ToneMapShader->BindImage("sceneTarget", pass.GetImage(sceneColor));
                m_ToneMapShader->BindImage("bloomTarget", pass.GetImage(bloom));
                m_ToneMapPipeline->Bind(pass.GetCommandBuffer());
                pass.GetCommandBuffer()->Draw(3);
            }
        );
    }

}
