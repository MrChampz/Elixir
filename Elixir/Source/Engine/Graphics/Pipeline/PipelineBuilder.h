#pragma once

#include <Engine/Graphics/Pipeline/Pipeline.h>

namespace Elixir
{
    class ELIXIR_API PipelineBuilder
    {
      public:
        PipelineBuilder();

        void SetInputTopology(EPrimitiveTopology topology);
        void SetPolygonMode(EPolygonMode mode);
        void SetCullMode(ECullMode mode, EFrontFace frontFace);
        void SetMultisamplingNone();
        void EnableAlphaBlending();
        /** @brief Adds alpha-weighted source color while preserving destination alpha. */
        void EnableAdditiveBlending();
        void EnableAlphaBlendingMax();
        void DisableBlending();
        void DisableDepthTest();

        /**
         * @brief Adds a render target that the pipeline writes.
         *
         * The order of the calls must match SRenderingInfo::RenderTargets. Targets accumulate
         * until Clear, and all of them use the blending selected in this builder.
         *
         * @param target Description of the render target.
         */
        void AddRenderTarget(const SPipelineRenderTargetInfo& target);

        void SetDepthStencilFormat(EDepthStencilImageFormat format);
        void SetShader(const Ref<Shader>& shader);
        void SetBufferLayout(const BufferLayout& layout);

        void Clear();

        SPipelineCreateInfo GetCreateInfo() const;
        Ref<GraphicsPipeline> Build(const GraphicsContext* context) const;

      protected:
        SPipelineInputAssemblyInfo m_InputAssembly;
        SPipelineRasterizationInfo m_Rasterization;
        SPipelineMultisampleInfo m_Multisample;
        SRenderTargetBlend m_RenderTargetBlend;
        SPipelineDepthStencilInfo m_DepthStencil;

        std::vector<SPipelineRenderTargetInfo> m_RenderTargets;
        EDepthStencilImageFormat m_DepthStencilFormat;

        Ref<Shader> m_Shader;
        BufferLayout m_VertexBufferLayout;
    };
}
