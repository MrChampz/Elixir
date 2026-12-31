#include "epch.h"
#include "PipelineBuilder.h"

namespace Elixir
{
    PipelineBuilder::PipelineBuilder()
    {
        Clear();
    }

    void PipelineBuilder::SetInputTopology(const EPrimitiveTopology topology)
    {
        m_InputAssembly.Topology = topology;
        m_InputAssembly.PrimitiveRestartEnable = false;
    }

    void PipelineBuilder::SetPolygonMode(const EPolygonMode mode)
    {
        m_Rasterization.PolygonMode = mode;
        m_Rasterization.LineWidth = 1.0f;
    }

    void PipelineBuilder::SetCullMode(const ECullMode mode, const EFrontFace frontFace)
    {
        m_Rasterization.CullMode = mode;
        m_Rasterization.FrontFace = frontFace;
    }

    void PipelineBuilder::SetMultisamplingNone()
    {
        m_Multisample.SampleShadingEnable = false;
        m_Multisample.RasterizationSamples = ESampleCount::_1;
        m_Multisample.MinSampleShading = 1.0f;
        m_Multisample.SampleMask = nullptr;
        m_Multisample.AlphaToCoverageEnable = false;
        m_Multisample.AlphaToOneEnable = false;
    }

    void PipelineBuilder::EnableAlphaBlending()
    {
        m_RenderTargetBlend.BlendEnable = true;
        m_RenderTargetBlend.SrcColorBlendFactor = EBlendFactor::SrcAlpha;
        m_RenderTargetBlend.DstColorBlendFactor = EBlendFactor::OneMinusSrcAlpha;
        m_RenderTargetBlend.ColorBlendOp = EBlendOp::Add;
        m_RenderTargetBlend.SrcAlphaBlendFactor = EBlendFactor::One;
        m_RenderTargetBlend.DstAlphaBlendFactor = EBlendFactor::OneMinusSrcAlpha;
        m_RenderTargetBlend.AlphaBlendOp = EBlendOp::Add;
        m_RenderTargetBlend.ColorWriteMask = EColorComponent::R |
            EColorComponent::G | EColorComponent::B | EColorComponent::A;

        m_Multisample.RasterizationSamples = ESampleCount::_1;
    }

    void PipelineBuilder::EnableAdditiveBlending()
    {
        m_RenderTargetBlend.BlendEnable = true;
        m_RenderTargetBlend.SrcColorBlendFactor = EBlendFactor::SrcAlpha;
        m_RenderTargetBlend.DstColorBlendFactor = EBlendFactor::One;
        m_RenderTargetBlend.ColorBlendOp = EBlendOp::Add;
        m_RenderTargetBlend.SrcAlphaBlendFactor = EBlendFactor::Zero;
        m_RenderTargetBlend.DstAlphaBlendFactor = EBlendFactor::One;
        m_RenderTargetBlend.AlphaBlendOp = EBlendOp::Add;
        m_RenderTargetBlend.ColorWriteMask = EColorComponent::R |
            EColorComponent::G | EColorComponent::B | EColorComponent::A;
        m_Multisample.RasterizationSamples = ESampleCount::_1;
    }

    void PipelineBuilder::EnableAlphaBlendingMax()
    {
        m_RenderTargetBlend.BlendEnable = true;
        m_RenderTargetBlend.SrcColorBlendFactor = EBlendFactor::SrcAlpha;
        m_RenderTargetBlend.DstColorBlendFactor = EBlendFactor::OneMinusSrcAlpha;
        m_RenderTargetBlend.ColorBlendOp = EBlendOp::Max;
        m_RenderTargetBlend.SrcAlphaBlendFactor = EBlendFactor::One;
        m_RenderTargetBlend.DstAlphaBlendFactor = EBlendFactor::OneMinusSrcAlpha;
        m_RenderTargetBlend.AlphaBlendOp = EBlendOp::Max;
        m_RenderTargetBlend.ColorWriteMask = EColorComponent::R |
            EColorComponent::G | EColorComponent::B | EColorComponent::A;

        m_Multisample.RasterizationSamples = ESampleCount::_1;
    }

    void PipelineBuilder::DisableBlending()
    {
        m_RenderTargetBlend.BlendEnable = false;
        m_RenderTargetBlend.ColorWriteMask = EColorComponent::R |
            EColorComponent::G | EColorComponent::B | EColorComponent::A;
    }

    void PipelineBuilder::DisableDepthTest()
    {
        m_DepthStencil.DepthTestEnable = false;
        m_DepthStencil.DepthWriteEnable = false;
        m_DepthStencil.DepthCompareOp = ECompareOp::Never;
        m_DepthStencil.DepthBoundsTestEnable = false;
        m_DepthStencil.StencilTestEnable = false;
        m_DepthStencil.Front = {};
        m_DepthStencil.Back = {};
        m_DepthStencil.MinDepthBounds = 0.0f;
        m_DepthStencil.MaxDepthBounds = 1.0f;
    }

    void PipelineBuilder::AddRenderTarget(const SPipelineRenderTargetInfo& target)
    {
        m_RenderTargets.push_back(target);
    }

    void PipelineBuilder::SetDepthStencilFormat(const EDepthStencilImageFormat format)
    {
        m_DepthStencilFormat = format;
    }

    void PipelineBuilder::SetShader(const Ref<Shader>& shader)
    {
        m_Shader = shader;
    }

    void PipelineBuilder::SetBufferLayout(const BufferLayout& layout)
    {
        m_VertexBufferLayout = layout;
    }

    void PipelineBuilder::Clear()
    {
        m_InputAssembly = {};
        m_Rasterization = {};
        m_Multisample = {};
        m_DepthStencil = {};
        m_RenderTargetBlend = {};
        m_Shader = nullptr;
        m_VertexBufferLayout = {};
        m_RenderTargets.clear();
        m_DepthStencilFormat = EDepthStencilImageFormat::Undefined;
    }

    SPipelineCreateInfo PipelineBuilder::GetCreateInfo() const
    {
        SPipelineColorBlendInfo colorBlend{};
        colorBlend.LogicOpEnable = false;
        colorBlend.LogicOp = ELogicOp::Copy;
        colorBlend.RenderTargets.assign(m_RenderTargets.size(), m_RenderTargetBlend);

        SPipelineCreateInfo info{};
        info.InputAssembly = m_InputAssembly;
        info.Rasterization = m_Rasterization;
        info.Multisample = m_Multisample;
        info.ColorBlend = colorBlend;
        info.DepthStencil = m_DepthStencil;
        info.RenderTargets = m_RenderTargets;
        info.DepthStencilFormat = m_DepthStencilFormat;
        info.Shader = m_Shader;
        info.VertexBufferLayout = m_VertexBufferLayout;

        return info;
    }

    Ref<GraphicsPipeline> PipelineBuilder::Build(const GraphicsContext* context) const
    {
        return GraphicsPipeline::Create(context, GetCreateInfo());
    }
}