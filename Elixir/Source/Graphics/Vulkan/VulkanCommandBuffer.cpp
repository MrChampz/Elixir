#include "epch.h"
#include "VulkanCommandBuffer.h"

#include "VulkanGraphicsContext.h"
#include "Converters.h"
#include "Utils.h"
#include "VulkanBuffer.h"
#include "VulkanImage.h"
#include "VulkanPipeline.h"
#include "VulkanProfiler.h"
#include "VulkanShader.h"
#include "VulkanUploadQueue.h"

#include <Engine/Instrumentation/GraphicsStats.h>


namespace Elixir::Vulkan
{
    VulkanCommandBuffer::VulkanCommandBuffer(
        const GraphicsContext* context,
        const VkCommandPool pool,
        const ECommandBufferLevel level
    ) : CommandBuffer(context, level),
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

    void VulkanCommandBuffer::Begin()
    {
        EE_PROFILE_ZONE_SCOPED()

        if (m_State == EState::Recording)
            return;

        VkCommandBufferInheritanceInfo inheritanceInfo{};
        inheritanceInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_INHERITANCE_INFO;

        VkCommandBufferBeginInfo beginInfo = {};
        beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        beginInfo.pNext = nullptr;
        beginInfo.pInheritanceInfo = &inheritanceInfo;
        beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;

        VK_CHECK_RESULT(vkBeginCommandBuffer(m_CommandBuffer, &beginInfo));
        m_State = EState::Recording;
    }

    void VulkanCommandBuffer::End()
    {
        EE_PROFILE_ZONE_SCOPED()

        if (m_State != EState::Recording)
            return;

        VK_CHECK_RESULT(vkEndCommandBuffer(m_CommandBuffer));
        m_State = EState::Executable;
    }

    void VulkanCommandBuffer::Reset()
    {
        EE_PROFILE_ZONE_SCOPED()
        VK_CHECK_RESULT(vkResetCommandBuffer(m_CommandBuffer, 0));
        m_State = EState::Initial;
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

    void VulkanCommandBuffer::Barrier(const std::span<const SBarrier> barriers)
    {
        EE_PROFILE_ZONE_SCOPED()

        std::vector<VkImageMemoryBarrier2> imageBarriers;
        std::vector<VkBufferMemoryBarrier2> bufferBarriers;

        for (const auto& [resource, before, after] : barriers)
        {
            if (after == EResourceAccess::None || HasAnyFlags(after, EResourceAccess::Unknown))
            {
                EE_CORE_ERROR("A barrier must state the accesses that wait for it.")
                continue;
            }

            const auto srcStages = Converters::GetResourceStageFlags(before);
            const auto srcAccesses = Converters::GetResourceAccessFlags(before);
            const auto dstStages = Converters::GetResourceStageFlags(after);
            const auto dstAccesses = Converters::GetResourceAccessFlags(after);

            if (Image* const* image = std::get_if<Image*>(&resource))
            {
                const auto handle = TryToGetVulkanImageHandle(*image);
                if (handle == VK_NULL_HANDLE)
                {
                    EE_CORE_ERROR("Cannot synchronize an image without native storage.")
                    continue;
                }

                const auto layout = (*image)->GetLayout();
                if (layout == EImageLayout::Undefined)
                {
                    EE_CORE_ERROR("Cannot synchronize an image before its first transition.")
                    continue;
                }

                const auto aspect = Converters::GetImageAspect((*image)->GetAspect());

                VkImageMemoryBarrier2 barrier = {};
                barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
                barrier.srcStageMask = srcStages;
                barrier.srcAccessMask = srcAccesses;
                barrier.dstStageMask = dstStages;
                barrier.dstAccessMask = dstAccesses;
                barrier.oldLayout = Converters::GetImageLayout(layout);
                barrier.newLayout = barrier.oldLayout;
                barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                barrier.image = handle;
                barrier.subresourceRange = Initializers::ImageSubresourceRange(aspect);
                imageBarriers.push_back(barrier);
            }
            else if (Buffer* const* buffer = std::get_if<Buffer*>(&resource))
            {
                const auto handle = TryToGetVulkanBuffer(*buffer);
                if (handle == VK_NULL_HANDLE)
                {
                    EE_CORE_ERROR("Cannot synchronize a buffer without native storage.")
                    continue;
                }

                VkBufferMemoryBarrier2 barrier = {};
                barrier.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2;
                barrier.srcStageMask = srcStages;
                barrier.srcAccessMask = srcAccesses;
                barrier.dstStageMask = dstStages;
                barrier.dstAccessMask = dstAccesses;
                barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                barrier.buffer = handle;
                barrier.size = VK_WHOLE_SIZE;
                bufferBarriers.push_back(barrier);

                SetVulkanBufferState(*buffer, dstStages, dstAccesses);
            }
        }

        if (imageBarriers.empty() && bufferBarriers.empty())
            return;

        VkDependencyInfo dependency = {};
        dependency.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
        dependency.imageMemoryBarrierCount = (uint32_t)imageBarriers.size();
        dependency.pImageMemoryBarriers = imageBarriers.data();
        dependency.bufferMemoryBarrierCount = (uint32_t)bufferBarriers.size();
        dependency.pBufferMemoryBarriers = bufferBarriers.data();

        vkCmdPipelineBarrier2(m_CommandBuffer, &dependency);
    }

    void VulkanCommandBuffer::BeginRendering(const SRenderingInfo& info)
    {
        EE_PROFILE_ZONE_SCOPED()

        Begin();

        std::vector<VkRenderingAttachmentInfo> colorInfos;
        colorInfos.reserve(info.RenderTargets.size());

        for (const auto& [image, loadAction, clearColor] : info.RenderTargets)
            colorInfos.push_back(Initializers::AttachmentInfo(image, loadAction, clearColor));

        VkRenderingAttachmentInfo depthStencilInfo{};
        const VkRenderingAttachmentInfo* depthInfo = nullptr;
        const VkRenderingAttachmentInfo* stencilInfo = nullptr;

        if (info.DepthStencil)
        {
            depthStencilInfo = Initializers::DepthStencilAttachmentInfo(
                info.DepthStencil,
                info.DepthLoadAction,
                info.DepthStencilAccess,
                info.ClearDepth
            );
            depthInfo = &depthStencilInfo;

            if (info.DepthStencil->GetAspect() & EImageAspect::Stencil)
                stencilInfo = &depthStencilInfo;
        }

        const auto renderInfo = Initializers::RenderingInfo(
            info.RenderArea,
            colorInfos,
            depthInfo,
            stencilInfo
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

    void VulkanCommandBuffer::ExecuteCommands(const std::span<const Ref<CommandBuffer>> cmds)
    {
        EE_PROFILE_ZONE_SCOPED()
        if (cmds.empty()) return;

        if (!IsPrimary())
        {
            EE_CORE_ERROR("Only a primary command buffer can execute other command buffers.")
            return;
        }

        std::vector<VkCommandBuffer> vkCmds;
        vkCmds.reserve(cmds.size());

        for (const auto& cmd : cmds)
        {
            const auto vkCmd = std::static_pointer_cast<VulkanCommandBuffer>(cmd);
            if (!vkCmd || !vkCmd->IsSecondary() || vkCmd->m_State != EState::Executable)
            {
                EE_CORE_ERROR("Only recorded secondary command buffers can be executed, once.")
                return;
            }

            const auto handle = vkCmd->GetVulkanCommandBuffer();
            if (std::ranges::find(vkCmds, handle) != vkCmds.end())
            {
                EE_CORE_ERROR("A secondary command buffer cannot repeat in the same list.")
                return;
            }

            vkCmds.push_back(handle);
        }

        vkCmdExecuteCommands(m_CommandBuffer, (uint32_t)vkCmds.size(), vkCmds.data());

        // Vulkan allows only one execution of each recording.
        for (const auto& cmd : cmds)
        {
            const auto vkCmd = std::static_pointer_cast<VulkanCommandBuffer>(cmd);
            vkCmd->m_State = EState::Initial;
        }

        // The completion of other command buffers is unknown, so theirs cannot be reused.
        if (!m_GraphicsContext->IsFrameCommandBuffer(this)) return;

        for (const auto& cmd : cmds)
            m_GraphicsContext->RecycleCommandBuffer(cmd);
    }

    void VulkanCommandBuffer::Flush()
    {
        EE_PROFILE_ZONE_SCOPED()

        End();

        if (!m_GraphicsContext->IsRenderThread())
        {
            EE_CORE_ERROR("Only the rendering thread can flush commands. Use Upload().")
            return;
        }

        m_GraphicsContext->SubmitGraphicsAndWait(m_CommandBuffer);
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
        const SGraphicsSubmitPrefix& prefix,
        const VkSemaphore swapchainSemaphore,
        const VkSemaphore renderSemaphore,
        const VkFence renderFence
    )
    {
        EE_PROFILE_ZONE_SCOPED()
        EE_CORE_ASSERT(!IsSecondary(), "Secondary command buffers cannot be submitted!")

        End();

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

        VK_CHECK_RESULT(
            m_GraphicsContext->SubmitToGraphicsQueue(
                prefix,
                { &m_CommandBuffer, 1 },
                { &waitInfo, 1 },
                { &signalInfo, 1 },
                renderFence
            )
        );

        GraphicsStats::RecordFrameSubmit();
    }

    void VulkanCommandBuffer::BeginZone(const std::string_view name)
    {
        // The profiler stops collecting when a command buffer with zones is never executed.
        if (m_GraphicsContext->IsFrameCommandBuffer(this))
            m_GraphicsContext->GetProfiler()->BeginZone(m_CommandBuffer, name);
    }

    void VulkanCommandBuffer::EndZone()
    {
        if (m_GraphicsContext->IsFrameCommandBuffer(this))
            m_GraphicsContext->GetProfiler()->EndZone();
    }
}
