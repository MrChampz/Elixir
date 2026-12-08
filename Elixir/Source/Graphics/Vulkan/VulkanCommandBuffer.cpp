#include "epch.h"
#include "VulkanCommandBuffer.h"

#include "VulkanGraphicsContext.h"
#include "Converters.h"
#include "Utils.h"
#include "VulkanBuffer.h"
#include "VulkanPipeline.h"
#include "VulkanShader.h"

namespace Elixir::Vulkan
{
    VulkanCommandBuffer::VulkanCommandBuffer(
        const GraphicsContext* context,
        const VkCommandPool pool,
        const ECommandBufferLevel level
    ) : CommandBuffer(context, level),
        m_Ended(true),
        m_CommandPool(pool)
    {
        EE_PROFILE_ZONE_SCOPED()
        m_GraphicsContext = static_cast<const VulkanGraphicsContext*>(context);
        AllocateCommandBuffer();
    }

    VulkanCommandBuffer::~VulkanCommandBuffer()
    {
        EE_PROFILE_ZONE_SCOPED()
    }

    void VulkanCommandBuffer::Begin(const SRenderingInfo& info)
    {
        EE_PROFILE_ZONE_SCOPED()
        if (!m_Ended) return;

        m_RenderingInfo = info;

        VkCommandBufferInheritanceInfo inheritanceInfo{};
        inheritanceInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_INHERITANCE_INFO;

        VkCommandBufferInheritanceRenderingInfo renderingInfo{};
        VkFormat colorFormat = VK_FORMAT_UNDEFINED;

        const auto hasAttachment = info.ColorAttachment || info.DepthStencilAttachment;

        if (IsSecondary() && hasAttachment)
        {
            renderingInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_INHERITANCE_RENDERING_INFO;
            renderingInfo.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

            if (info.ColorAttachment)
            {
                colorFormat = Converters::GetFormat(info.ColorAttachment->GetFormat());

                renderingInfo.colorAttachmentCount = 1;
                renderingInfo.pColorAttachmentFormats = &colorFormat;
            }

            if (info.DepthStencilAttachment)
            {
                renderingInfo.depthAttachmentFormat =
                    Converters::GetFormat(info.DepthStencilAttachment->GetFormat());
            }

            inheritanceInfo.pNext = &renderingInfo;
        }

        VkCommandBufferBeginInfo beginInfo = {};
        beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        beginInfo.pNext = nullptr;
        beginInfo.pInheritanceInfo = &inheritanceInfo;
        beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;

        VK_CHECK_RESULT(vkBeginCommandBuffer(m_CommandBuffer, &beginInfo));
        m_Ended = false;
    }

    void VulkanCommandBuffer::End()
    {
        EE_PROFILE_ZONE_SCOPED()

        if (m_Ended) return;

        VK_CHECK_RESULT(vkEndCommandBuffer(m_CommandBuffer));
        m_Ended = true;
    }

    void VulkanCommandBuffer::Reset()
    {
        EE_PROFILE_ZONE_SCOPED()
        VK_CHECK_RESULT(vkResetCommandBuffer(m_CommandBuffer, 0));
    }

    void VulkanCommandBuffer::Dispatch(
        const uint32_t groupCountX,
        const uint32_t groupCountY,
        const uint32_t groupCountZ
    )
    {
        EE_PROFILE_ZONE_SCOPED()
        vkCmdDispatch(m_CommandBuffer, groupCountX, groupCountY, groupCountZ);
    }

    void VulkanCommandBuffer::DispatchIndirect(
        const Ref<Buffer>& commands,
        const uint32_t offset
    )
    {
        if (!commands || !commands->IsValid() ||
            !HasAnyFlags(commands->GetUsage(), EBufferUsage::IndirectBuffer) ||
            offset % 4 != 0 || commands->GetSize() < sizeof(VkDispatchIndirectCommand) ||
            offset > commands->GetSize() - sizeof(VkDispatchIndirectCommand))
        {
            EE_CORE_ERROR("Indirect dispatch requires a valid, aligned command buffer range.");
            return;
        }
        const auto buffer = TryToGetVulkanBuffer(commands.get());
        if (buffer == VK_NULL_HANDLE)
        {
            EE_CORE_ERROR("Indirect dispatch could not resolve its Vulkan buffer.");
            return;
        }
        vkCmdDispatchIndirect(m_CommandBuffer, buffer, offset);
    }

    void VulkanCommandBuffer::BeginRendering(const SRenderingInfo& info)
    {
        EE_PROFILE_ZONE_SCOPED()

        m_RenderingInfo = info;
        Begin(info);

        const auto colorInfo = Initializers::AttachmentInfo(info.ColorAttachment);

        VkRenderingAttachmentInfo depthStencilInfo{};
        if (info.DepthStencilAttachment)
        {
            depthStencilInfo = Initializers::DepthStencilAttachmentInfo(
                info.DepthStencilAttachment,
                info.DepthClearValue
            );
        }

        const auto renderInfo = Initializers::RenderingInfo(
            info.RenderArea,
            &colorInfo,
            info.DepthStencilAttachment ? &depthStencilInfo : nullptr
        );

        vkCmdBeginRendering(m_CommandBuffer, &renderInfo);
    }

    void VulkanCommandBuffer::EndRendering()
    {
        EE_PROFILE_ZONE_SCOPED()
        vkCmdEndRendering(m_CommandBuffer);
    }

    void VulkanCommandBuffer::Draw(
        const uint32_t vertexCount,
        const uint32_t instanceCount,
        const uint32_t firstVertex,
        const uint32_t firstInstance
    )
    {
        EE_PROFILE_ZONE_SCOPED()
        vkCmdDraw(m_CommandBuffer, vertexCount, instanceCount, firstVertex, firstInstance);
    }

    void VulkanCommandBuffer::DrawIndirect(const Ref<Buffer>& commands, const uint32_t offset)
    {
        if (!commands || !commands->IsValid() ||
            !HasAnyFlags(commands->GetUsage(), EBufferUsage::IndirectBuffer) ||
            offset % 4 != 0 || commands->GetSize() < sizeof(VkDrawIndirectCommand) ||
            offset > commands->GetSize() - sizeof(VkDrawIndirectCommand))
        {
            EE_CORE_ERROR("Indirect drawing requires a valid, aligned command buffer range.");
            return;
        }
        const auto buffer = TryToGetVulkanBuffer(commands.get());
        if (buffer == VK_NULL_HANDLE)
        {
            EE_CORE_ERROR("Indirect drawing could not resolve its Vulkan buffer.");
            return;
        }
        vkCmdDrawIndirect(m_CommandBuffer, buffer, offset, 1, sizeof(VkDrawIndirectCommand));
    }

    void VulkanCommandBuffer::DrawIndexed(
        const uint32_t indexCount,
        const uint32_t instanceCount,
        const uint32_t firstIndex,
        const uint32_t vertexOffset,
        const uint32_t firstInstance
    )
    {
        EE_PROFILE_ZONE_SCOPED()
        vkCmdDrawIndexed(
            m_CommandBuffer,
            indexCount,
            instanceCount,
            firstIndex,
            vertexOffset,
            firstInstance
        );
    }

    void VulkanCommandBuffer::SetViewports(
        const std::vector<Viewport>& viewports,
        const uint32_t firstViewport
    )
    {
        EE_PROFILE_ZONE_SCOPED()

        std::vector<VkViewport> data(viewports.size());

        std::ranges::transform(
            viewports,
            data.begin(),
            Converters::GetViewport
        );

        vkCmdSetViewport(
            m_CommandBuffer,
            firstViewport,
            (uint32_t)data.size(),
            data.data()
        );
    }

    void VulkanCommandBuffer::SetScissors(
        const std::vector<Rect2D>& scissors,
        const uint32_t firstScissor
    )
    {
        EE_PROFILE_ZONE_SCOPED()

        std::vector<VkRect2D> data(scissors.size());

        std::ranges::transform(
            scissors,
            data.begin(),
            Converters::GetRect2D
        );

        vkCmdSetScissor(
            m_CommandBuffer,
            firstScissor,
            (uint32_t)data.size(),
            data.data()
        );
    }

    void VulkanCommandBuffer::SetPushConstant(
        const Ref<PushConstantBuffer>& buffer,
        const Shader* shader,
        const EShaderStage stages
    )
    {
        const auto vkShader = static_cast<const VulkanShader*>(shader);
        auto& data = buffer->GetBuffer();
        vkCmdPushConstants(
            m_CommandBuffer,
            vkShader->GetPipelineLayout(),
            Converters::GetShaderStages(stages),
            0,
            buffer->GetSize(),
            data.As<void>()
        );
    }

    void VulkanCommandBuffer::BindPipeline(const GraphicsPipeline* pipeline)
    {
        const auto vkPipeline = static_cast<const VulkanGraphicsPipeline*>(pipeline);
        vkCmdBindPipeline(
            m_CommandBuffer,
            VK_PIPELINE_BIND_POINT_GRAPHICS,
            vkPipeline->GetVulkanPipeline()
        );
    }

    void VulkanCommandBuffer::BindPipeline(const ComputePipeline* pipeline)
    {
        const auto vkPipeline = static_cast<const VulkanComputePipeline*>(pipeline);
        vkCmdBindPipeline(
            m_CommandBuffer,
            VK_PIPELINE_BIND_POINT_COMPUTE,
            vkPipeline->GetVulkanPipeline()
        );
    }

    void VulkanCommandBuffer::BindVertexBuffers(
        const std::span<const VertexBuffer*> vertexBuffers,
        std::span<uint64_t> offsets,
        const uint32_t bindingCount,
        const uint32_t firstBinding
    )
    {
        std::vector<VkBuffer> buffers;
        buffers.reserve(vertexBuffers.size());

        for (const auto& buffer : vertexBuffers)
        {
            buffers.push_back(TryToGetVulkanBuffer(buffer));
        }

        std::vector<uint64_t> defaultOffsets;
        if (offsets.empty())
        {
            defaultOffsets.resize(bindingCount, 0);
            offsets = defaultOffsets;
        }

        if (vertexBuffers.size() < bindingCount || offsets.size() < bindingCount)
        {
            EE_CORE_ERROR("Vertex bindings require one buffer and offset per binding.")
            return;
        }

        vkCmdBindVertexBuffers(
            m_CommandBuffer,
            firstBinding,
            bindingCount,
            buffers.data(),
            offsets.data()
        );
    }

    void VulkanCommandBuffer::BindVertexBuffers(
        const std::span<const DynamicVertexBuffer*> vertexBuffers,
        std::span<uint64_t> offsets,
        const uint32_t bindingCount,
        const uint32_t firstBinding
    )
    {
        std::vector<VkBuffer> buffers;
        buffers.reserve(vertexBuffers.size());

        for (const auto& buffer : vertexBuffers)
        {
            buffers.push_back(TryToGetVulkanBuffer(buffer));
        }

        std::vector<uint64_t> defaultOffsets;
        if (offsets.empty())
        {
            defaultOffsets.resize(bindingCount, 0);
            offsets = defaultOffsets;
        }

        if (vertexBuffers.size() < bindingCount || offsets.size() < bindingCount)
        {
            EE_CORE_ERROR("Vertex bindings require one buffer and offset per binding.")
            return;
        }

        vkCmdBindVertexBuffers(
            m_CommandBuffer,
            firstBinding,
            bindingCount,
            buffers.data(),
            offsets.data()
        );
    }

    void VulkanCommandBuffer::BindVertexBuffers(
        const std::span<const Buffer*> vertexBuffers,
        std::span<uint64_t> offsets,
        const uint32_t bindingCount,
        const uint32_t firstBinding
    )
    {
        std::vector<VkBuffer> buffers;
        buffers.reserve(vertexBuffers.size());

        for (const auto& buffer : vertexBuffers)
        {
            buffers.push_back(TryToGetVulkanBuffer(buffer));
        }

        std::vector<uint64_t> defaultOffsets;
        if (offsets.empty())
        {
            defaultOffsets.resize(bindingCount, 0);
            offsets = defaultOffsets;
        }

        if (vertexBuffers.size() < bindingCount || offsets.size() < bindingCount)
        {
            EE_CORE_ERROR("Vertex bindings require one buffer and offset per binding.")
            return;
        }

        vkCmdBindVertexBuffers(
            m_CommandBuffer,
            firstBinding,
            bindingCount,
            buffers.data(),
            offsets.data()
        );
    }

    void VulkanCommandBuffer::BindIndexBuffer(const IndexBuffer* indexBuffer)
    {
        const auto vkBuffer = static_cast<const VulkanIndexBuffer*>(indexBuffer);
        vkCmdBindIndexBuffer(
            m_CommandBuffer,
            vkBuffer->GetVulkanBuffer(),
            0,
            Converters::GetIndexType(indexBuffer->GetIndexType())
        );
    }

    void VulkanCommandBuffer::BindIndexBuffer(const DynamicIndexBuffer* indexBuffer)
    {
        const auto vkBuffer = static_cast<const VulkanDynamicIndexBuffer*>(indexBuffer);
        vkCmdBindIndexBuffer(
            m_CommandBuffer,
            vkBuffer->GetVulkanBuffer(),
            0,
            Converters::GetIndexType(indexBuffer->GetIndexType())
        );
    }

    void VulkanCommandBuffer::BindIndexBuffer(
        const Buffer* indexBuffer,
        const EIndexType indexType
    )
    {
        vkCmdBindIndexBuffer(
            m_CommandBuffer,
            TryToGetVulkanBuffer(indexBuffer),
            0,
            Converters::GetIndexType(indexType)
        );
    }

    void VulkanCommandBuffer::BindDescriptorSets(
        const Pipeline* pipeline,
        const VkPipelineLayout layout,
        const uint32_t firstSet,
        const std::vector<VkDescriptorSet>& descriptorSets,
        const uint32_t dynamicOffsetCount,
        const uint32_t* dynamicOffsets
    ) const
    {
        if (descriptorSets.empty()) return;

        vkCmdBindDescriptorSets(
            m_CommandBuffer,
            pipeline->IsGraphics()
                ? VK_PIPELINE_BIND_POINT_GRAPHICS
                : VK_PIPELINE_BIND_POINT_COMPUTE,
            layout,
            firstSet,
            descriptorSets.size(),
            descriptorSets.data(),
            dynamicOffsetCount,
            dynamicOffsets
        );
    }

    void VulkanCommandBuffer::ExecuteCommands(const std::span<Ref<CommandBuffer>> cmds)
    {
        if (cmds.empty()) return;

        std::vector<VkCommandBuffer> vkCmds;
        vkCmds.reserve(cmds.size());

        for (auto const& cmd : cmds)
        {
            const auto vkCmd = std::static_pointer_cast<VulkanCommandBuffer>(cmd);
            vkCmds.push_back(vkCmd->GetVulkanCommandBuffer());
        }

        vkCmdExecuteCommands(
            m_CommandBuffer,
            (uint32_t)vkCmds.size(),
            vkCmds.data()
        );
    }

    void VulkanCommandBuffer::Flush()
    {
        EE_PROFILE_ZONE_SCOPED()

        const auto device = m_GraphicsContext->GetDevice();
        const auto graphicsQueue = m_GraphicsContext->GetGraphicsQueue();

        End();

        VkSubmitInfo submitInfo = {};
        submitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
        submitInfo.signalSemaphoreCount = 0;
        submitInfo.waitSemaphoreCount = 0;
        submitInfo.commandBufferCount = 1;
        submitInfo.pCommandBuffers = &m_CommandBuffer;

        VkFenceCreateInfo fenceInfo = {};
        fenceInfo.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;

        VkFence fence;
        VK_CHECK_RESULT(vkCreateFence(device, &fenceInfo, nullptr, &fence));

        VK_CHECK_RESULT(vkQueueSubmit(graphicsQueue, 1, &submitInfo, fence));

        VK_CHECK_RESULT(vkWaitForFences(device, 1, &fence, VK_TRUE, UINT64_MAX));
        vkDestroyFence(device, fence, nullptr);
    }

    void VulkanCommandBuffer::AllocateCommandBuffer()
    {
        VkCommandBufferAllocateInfo allocInfo = {};
        allocInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
        allocInfo.pNext = nullptr;
        allocInfo.commandPool = m_CommandPool;
        allocInfo.commandBufferCount = 1;
        allocInfo.level = Converters::GetCommandBufferLevel(m_Level);

        VK_CHECK_RESULT(
            vkAllocateCommandBuffers(
                m_GraphicsContext->GetDevice(),
                &allocInfo,
                &m_CommandBuffer
            )
        );
    }

    void VulkanCommandBuffer::Submit(
        const VkSemaphore swapchainSemaphore,
        const VkSemaphore renderSemaphore,
        const VkFence renderFence
    )
    {
        EE_PROFILE_ZONE_SCOPED()
        EE_CORE_ASSERT(!IsSecondary(), "Secondary command buffers cannot be submitted!")

        const auto graphicsQueue = m_GraphicsContext->GetGraphicsQueue();

        End();

        VkCommandBufferSubmitInfo cmdInfo = {};
        cmdInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO;
        cmdInfo.pNext = nullptr;
        cmdInfo.commandBuffer = m_CommandBuffer;
        cmdInfo.deviceMask = 0;

        VkSemaphoreSubmitInfo waitInfo = {};
        waitInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO;
        waitInfo.pNext = nullptr;
        waitInfo.semaphore = swapchainSemaphore;
        waitInfo.stageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT_KHR;
        waitInfo.deviceIndex = 0;
        waitInfo.value = 0;

        VkSemaphoreSubmitInfo signalInfo = {};
        signalInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO;
        signalInfo.pNext = nullptr;
        signalInfo.semaphore = renderSemaphore;
        signalInfo.stageMask = VK_PIPELINE_STAGE_2_ALL_GRAPHICS_BIT;  // NOTE: Possible optimization.
        signalInfo.deviceIndex = 0;
        signalInfo.value = 0;

        VkSubmitInfo2 submitInfo = {};
        submitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2;
        submitInfo.pNext = nullptr;
        submitInfo.waitSemaphoreInfoCount = 1;
        submitInfo.pWaitSemaphoreInfos = &waitInfo;
        submitInfo.signalSemaphoreInfoCount = 1;
        submitInfo.pSignalSemaphoreInfos = &signalInfo;
        submitInfo.commandBufferInfoCount = 1;
        submitInfo.pCommandBufferInfos = &cmdInfo;

        VK_CHECK_RESULT(vkQueueSubmit2(graphicsQueue, 1, &submitInfo, renderFence));
    }
}
