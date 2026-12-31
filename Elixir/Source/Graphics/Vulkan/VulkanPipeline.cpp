#include "epch.h"
#include "VulkanPipeline.h"

#include "Utils.h"
#include "VulkanCommandBuffer.h"
#include "VulkanShader.h"
#include "VulkanShaderModule.h"

#include <Engine/Graphics/Utils.h>

namespace Elixir::Vulkan
{
    /* VulkanGraphicsPipeline */

    VulkanGraphicsPipeline::VulkanGraphicsPipeline(
        const GraphicsContext* context,
        const SPipelineCreateInfo& info
    ) : GraphicsPipeline(context, info), m_Pipeline(VK_NULL_HANDLE)
    {
        EE_PROFILE_ZONE_SCOPED()
        m_GraphicsContext = static_cast<const VulkanGraphicsContext*>(context);
        BindShader();
        CreatePipeline();
    }

    VulkanGraphicsPipeline::~VulkanGraphicsPipeline()
    {
        EE_PROFILE_ZONE_SCOPED()

        vkDestroyPipeline(
            m_GraphicsContext->GetDevice(),
            m_Pipeline,
            nullptr
        );

        m_ShaderStages.clear();
        m_PipelineLayout = VK_NULL_HANDLE;
    }

    void VulkanGraphicsPipeline::Bind(const Ref<CommandBuffer>& cmd)
    {
        cmd->BindPipeline(this);
        m_Shader->Bind(cmd, this);
    }

    void VulkanGraphicsPipeline::BindShader()
    {
        const auto vkShader = static_pointer_cast<VulkanShader>(m_Shader);

        m_PipelineLayout = vkShader->GetPipelineLayout();

        for (const auto module : m_Shader->GetModules())
        {
            const auto vkModule = static_pointer_cast<VulkanShaderModule>(module);

            VkPipelineShaderStageCreateInfo stageInfo = {};
            stageInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
            stageInfo.stage = Converters::GetShaderStage(module->GetStage());
            stageInfo.module = vkModule->GetVulkanShaderModule();
            stageInfo.pName = module->GetEntrypoint().c_str();

            m_ShaderStages.push_back(stageInfo);
        }
    }

    void VulkanGraphicsPipeline::CreatePipeline()
    {
        EE_CORE_ASSERT(
            m_ColorBlend.RenderTargets.size() == m_RenderTargets.size(),
            "A graphics pipeline requires the blending of each render target."
        )

        std::vector<VkFormat> colorAttachmentFormats;
        colorAttachmentFormats.reserve(m_RenderTargets.size());

        for (const auto& target : m_RenderTargets)
            colorAttachmentFormats.push_back(Converters::GetFormat(target.Format));

        VkPipelineRenderingCreateInfo renderingInfo = {};
        renderingInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO;
        renderingInfo.colorAttachmentCount = (uint32_t)colorAttachmentFormats.size();
        renderingInfo.pColorAttachmentFormats = colorAttachmentFormats.data();
        renderingInfo.depthAttachmentFormat = Converters::GetFormat(m_DepthStencilFormat);

        const auto aspect = Graphics::Utils::CalculateImageAspect(m_DepthStencilFormat);
        if (aspect & EImageAspect::Stencil)
            renderingInfo.stencilAttachmentFormat = renderingInfo.depthAttachmentFormat;

        VkGraphicsPipelineCreateInfo info = {};
        info.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
        info.pNext = &renderingInfo;

        info.stageCount = (uint32_t)m_ShaderStages.size();
        info.pStages = m_ShaderStages.data();

        const auto vertexInputState = CreateVertexInputState();
        info.pVertexInputState = &vertexInputState;

        const auto inputAssemblyState = CreateInputAssemblyState();
        info.pInputAssemblyState = &inputAssemblyState;

        const auto viewportState = CreateViewportState();
        info.pViewportState = &viewportState;

        const auto rasterizationState = CreateRasterizationState();
        info.pRasterizationState = &rasterizationState;

        const auto multisampleState = CreateMultisampleState();
        info.pMultisampleState = &multisampleState;

        const auto colorBlendState = CreateColorBlendState();
        info.pColorBlendState = &colorBlendState;

        const auto depthStencilState = CreateDepthStencilState();
        info.pDepthStencilState = &depthStencilState;

        const auto dynamicState = CreateDynamicState();
        info.pDynamicState = &dynamicState;

        info.layout = m_PipelineLayout;

        VK_CHECK_RESULT(
            vkCreateGraphicsPipelines(
                m_GraphicsContext->GetDevice(),
                VK_NULL_HANDLE,
                1,
                &info,
                nullptr,
                &m_Pipeline
            )
        );
    }

    VkPipelineVertexInputStateCreateInfo VulkanGraphicsPipeline::CreateVertexInputState()
    {
        m_Bindings.reserve(m_BufferLayout.GetBindingCount());
        m_Attributes.reserve(m_BufferLayout.GetAttributeCount());

        uint32_t location = 0;
        for (const auto& binding : m_BufferLayout)
        {
            VkVertexInputBindingDescription bindingDesc = {};
            bindingDesc.binding = binding.GetBinding();
            bindingDesc.inputRate = Converters::GetInputRate(binding.GetInputRate());
            bindingDesc.stride = binding.GetStride();

            m_Bindings.push_back(bindingDesc);

            for (const auto& attribute : binding)
            {
                VkVertexInputAttributeDescription attributeDesc = {};
                attributeDesc.binding = binding.GetBinding();
                attributeDesc.location = location;
                attributeDesc.format = Converters::GetFormat(attribute.GetType());
                attributeDesc.offset = attribute.GetOffset();

                m_Attributes.push_back(attributeDesc);
                location++;
            }
        }

        VkPipelineVertexInputStateCreateInfo info = {};
        info.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
        info.pNext = nullptr;
        info.vertexBindingDescriptionCount = (uint32_t)m_Bindings.size();
        info.pVertexBindingDescriptions = m_Bindings.data();
        info.vertexAttributeDescriptionCount = (uint32_t)m_Attributes.size();
        info.pVertexAttributeDescriptions = m_Attributes.data();

        return info;
    }

    VkPipelineInputAssemblyStateCreateInfo VulkanGraphicsPipeline::CreateInputAssemblyState() const
    {
        VkPipelineInputAssemblyStateCreateInfo info = {};
        info.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
        info.pNext = nullptr;
        info.topology = Converters::GetPrimitiveTopology(m_InputAssembly.Topology);
        info.primitiveRestartEnable = m_InputAssembly.PrimitiveRestartEnable;

        return info;
    }

    VkPipelineViewportStateCreateInfo VulkanGraphicsPipeline::CreateViewportState()
    {
        VkPipelineViewportStateCreateInfo info = {};
        info.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
        info.pNext = nullptr;
        info.viewportCount = 1;
        info.scissorCount = 1;
        info.pViewports = nullptr;
        info.pScissors = nullptr;

        return info;
    }

    VkPipelineRasterizationStateCreateInfo VulkanGraphicsPipeline::CreateRasterizationState() const
    {
        VkPipelineRasterizationStateCreateInfo info = {};
        info.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
        info.depthClampEnable = m_Rasterization.DepthClampEnable;
        info.rasterizerDiscardEnable = m_Rasterization.RasterizerDiscardEnable;
        info.polygonMode = Converters::GetPolygonMode(m_Rasterization.PolygonMode);
        info.cullMode = Converters::GetCullMode(m_Rasterization.CullMode);
        info.frontFace = Converters::GetFrontFace(m_Rasterization.FrontFace);
        info.depthBiasEnable = m_Rasterization.DepthBiasEnable;
        info.depthBiasConstantFactor = m_Rasterization.DepthBiasConstantFactor;
        info.depthBiasClamp = m_Rasterization.DepthBiasClamp;
        info.depthBiasSlopeFactor = m_Rasterization.DepthBiasSlopeFactor;
        info.lineWidth = m_Rasterization.LineWidth;

        return info;
    }

    VkPipelineMultisampleStateCreateInfo VulkanGraphicsPipeline::CreateMultisampleState() const
    {
        VkPipelineMultisampleStateCreateInfo info = {};
        info.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
        info.sampleShadingEnable = m_Multisample.SampleShadingEnable;
        info.rasterizationSamples = Converters::GetSampleCount(m_Multisample.RasterizationSamples);
        info.minSampleShading = m_Multisample.MinSampleShading;
        info.pSampleMask = m_Multisample.SampleMask;
        info.alphaToCoverageEnable = m_Multisample.AlphaToCoverageEnable;
        info.alphaToOneEnable = m_Multisample.AlphaToOneEnable;

        return info;
    }

    VkPipelineColorBlendStateCreateInfo VulkanGraphicsPipeline::CreateColorBlendState()
    {
        m_ColorBlendAttachments.clear();
        m_ColorBlendAttachments.reserve(m_ColorBlend.RenderTargets.size());

        for (const auto& attachment : m_ColorBlend.RenderTargets)
        {
            VkPipelineColorBlendAttachmentState state = {};
            state.blendEnable = attachment.BlendEnable;
            state.srcColorBlendFactor = Converters::GetBlendFactor(attachment.SrcColorBlendFactor);
            state.dstColorBlendFactor = Converters::GetBlendFactor(attachment.DstColorBlendFactor);
            state.colorBlendOp = Converters::GetBlendOp(attachment.ColorBlendOp);
            state.srcAlphaBlendFactor = Converters::GetBlendFactor(attachment.SrcAlphaBlendFactor);
            state.dstAlphaBlendFactor = Converters::GetBlendFactor(attachment.DstAlphaBlendFactor);
            state.alphaBlendOp = Converters::GetBlendOp(attachment.AlphaBlendOp);
            state.colorWriteMask = Converters::GetColorComponents(attachment.ColorWriteMask);

            m_ColorBlendAttachments.push_back(state);
        }

        VkPipelineColorBlendStateCreateInfo info = {};
        info.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
        info.pNext = nullptr;
        info.logicOpEnable = m_ColorBlend.LogicOpEnable;
        info.logicOp = Converters::GetLogicOp(m_ColorBlend.LogicOp);
        info.attachmentCount = (uint32_t)m_ColorBlendAttachments.size();
        info.pAttachments = m_ColorBlendAttachments.data();
        (*info.blendConstants) = m_ColorBlend.BlendConstants[0];

        return info;
    }

    VkPipelineDepthStencilStateCreateInfo VulkanGraphicsPipeline::CreateDepthStencilState() const
    {
        VkPipelineDepthStencilStateCreateInfo info = {};
        info.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
        info.pNext = nullptr;
        info.depthTestEnable = m_DepthStencil.DepthTestEnable;
        info.depthWriteEnable = m_DepthStencil.DepthWriteEnable;
        info.depthCompareOp = Converters::GetCompareOp(m_DepthStencil.DepthCompareOp);
        info.depthBoundsTestEnable = m_DepthStencil.DepthBoundsTestEnable;
        info.stencilTestEnable = m_DepthStencil.StencilTestEnable;
        info.front = Converters::GetStencilOpState(m_DepthStencil.Front);
        info.back = Converters::GetStencilOpState(m_DepthStencil.Back);
        info.minDepthBounds = m_DepthStencil.MinDepthBounds;
        info.maxDepthBounds = m_DepthStencil.MaxDepthBounds;

        return info;
    }

    VkPipelineDynamicStateCreateInfo VulkanGraphicsPipeline::CreateDynamicState() const
    {
        VkPipelineDynamicStateCreateInfo info = {};
        info.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
        info.pDynamicStates = m_DynamicState.data();
        info.dynamicStateCount = m_DynamicState.size();

        return info;
    }

    /* VulkanComputePipeline */

    VulkanComputePipeline::VulkanComputePipeline(
        const GraphicsContext* context,
        const SPipelineCreateInfo& info
    ): ComputePipeline(context, info), m_Pipeline(VK_NULL_HANDLE)
    {
        EE_PROFILE_ZONE_SCOPED()
        m_GraphicsContext = static_cast<const VulkanGraphicsContext*>(context);
        BindShader();
        CreatePipeline();
    }

    VulkanComputePipeline::~VulkanComputePipeline()
    {
        EE_PROFILE_ZONE_SCOPED()

        vkDestroyPipeline(
            m_GraphicsContext->GetDevice(),
            m_Pipeline,
            nullptr
        );

        m_PipelineLayout = VK_NULL_HANDLE;
    }

    void VulkanComputePipeline::Bind(const Ref<CommandBuffer>& cmd)
    {
        cmd->BindPipeline(this);
        m_Shader->Bind(cmd, this);
    }

    void VulkanComputePipeline::BindShader()
    {
        const auto vkShader = static_pointer_cast<VulkanShader>(m_Shader);

        m_PipelineLayout = vkShader->GetPipelineLayout();

        const auto computeModule = m_Shader->GetModule(EShaderStage::Compute);
        EE_CORE_ASSERT(computeModule, "Compute shader module not found in shader!")

        const auto vkModule = static_pointer_cast<VulkanShaderModule>(computeModule);

        m_ShaderStage = {};
        m_ShaderStage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        m_ShaderStage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
        m_ShaderStage.module = vkModule->GetVulkanShaderModule();
        m_ShaderStage.pName = computeModule->GetEntrypoint().c_str();
    }

    void VulkanComputePipeline::CreatePipeline()
    {
        VkComputePipelineCreateInfo info = {};
        info.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
        info.pNext = nullptr;
        info.layout = m_PipelineLayout;
        info.stage = m_ShaderStage;

        VK_CHECK_RESULT(
            vkCreateComputePipelines(
                m_GraphicsContext->GetDevice(),
                VK_NULL_HANDLE,
                1,
                &info,
                nullptr,
                &m_Pipeline
            )
        );
    }
}