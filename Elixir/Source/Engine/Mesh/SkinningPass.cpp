#include "epch.h"
#include "SkinningPass.h"

#include <Engine/Mesh/StaticMesh.h>
#include <Engine/Graphics/Pipeline/Pipeline.h>
#include <Engine/Graphics/Shader/ShaderLoader.h>
#include <Engine/Renderer/RenderGraph/RenderGraphBuilder.h>

namespace Elixir
{
    using namespace Elixir::Renderer;

    SkinningPass::SkinningPass(
        const GraphicsContext& context,
        const ShaderLoader& shaderLoader
    ) : m_FrameBuffers(context),
        m_Context(context)
    {
        m_Shader = shaderLoader.LoadShader(
            "./Shaders/Mesh/", "Skinning",
            EShaderStage::Compute
        );

        if (!m_Shader)
        {
            EE_CORE_ERROR("GPU skinning shader could not be loaded.")
            return;
        }

        m_Pipeline = ComputePipeline::Create(&context, { .Shader = m_Shader });
    }

    bool SkinningPass::IsValid() const
    {
        return m_Shader && m_Pipeline;
    }

    bool SkinningPass::EnsureBuffer(Ref<DynamicStorageBuffer>& buffer, const size_t bytes)
    {
        if (buffer && buffer->IsValid() && buffer->GetSize() >= bytes)
            return true;

        const auto limit = std::min<uint64_t>(
            m_Context.GetMaxStorageBufferRange(),
            UINT32_MAX / 2
        );

        if (bytes == 0 || bytes > limit)
        {
            EE_CORE_ERROR("GPU skinning upload exceeds the supported buffer size.")
            return false;
        }

        size_t capacity = 256;
        while (capacity < bytes) capacity *= 2;
        capacity = std::min<size_t>(capacity, limit);

        buffer = DynamicStorageBuffer::Create(&m_Context, capacity);

        return buffer && buffer->IsValid();
    }

    SRGBufferHandle SkinningPass::AddPass(
        RenderGraphBuilder& graphBuilder,
        const SkinningBatch& batch,
        const Ref<VertexBuffer>& source,
        const Ref<VertexBuffer>& output
    )
    {
        if (!IsValid() || !source || !output || !source->IsValid() || !output->IsValid())
        {
            EE_CORE_ERROR("GPU skinning requires a pipeline and valid geometry buffers.")
            return {};
        }

        if (!HasAnyFlags(source->GetUsage(), EBufferUsage::StorageBuffer) ||
            !HasAnyFlags(output->GetUsage(), EBufferUsage::StorageBuffer))
        {
            EE_CORE_ERROR("GPU skinning requires storage usage on both vertex buffers.")
            return {};
        }

        if (batch.GetBlocks().empty()) return {};

        const auto maxWorkGroupCount = m_Context.GetMaxComputeWorkGroupCount();
        if (maxWorkGroupCount.x == 0 || maxWorkGroupCount.y == 0 || maxWorkGroupCount.z == 0)
        {
            EE_CORE_ERROR("GPU skinning requires nonzero compute workgroup limits.")
            return {};
        }

        const auto rangeLimit = m_Context.GetMaxStorageBufferRange();
        if (source->GetSize() > rangeLimit || output->GetSize() > rangeLimit)
        {
            EE_CORE_ERROR("GPU skinning geometry exceeds the device storage-buffer range; use smaller geometry pool capacities.")
            return {};
        }

        for (const auto& job : batch.GetJobs())
        {
            const auto sourceEndByteOffset = (uint64_t(job.SourceVertexOffset) + job.VertexCount)
                * sizeof(SSkeletalMeshVertex);
            const auto outputEndByteOffset = (uint64_t(job.OutputVertexOffset) + job.VertexCount)
                * sizeof(SStaticMeshVertex);

            if (sourceEndByteOffset > source->GetSize() ||
                outputEndByteOffset > output->GetSize())
            {
                EE_CORE_ERROR("GPU skinning job exceeds its geometry buffers.")
                return {};
            }
        }

        auto& frame = m_FrameBuffers.GetCurrent();

        const auto matrixBytes = batch.GetMatrices().size() * sizeof(glm::mat4);
        const auto jobBytes = batch.GetJobs().size() * sizeof(SSkinningJob);
        const auto blockBytes = batch.GetBlocks().size() * sizeof(SSkinningBlock);

        if (!EnsureBuffer(frame.Matrices, matrixBytes) ||
            !EnsureBuffer(frame.Jobs, jobBytes) ||
            !EnsureBuffer(frame.Blocks, blockBytes))
            return {};

        frame.Matrices->UpdateData(batch.GetMatrices().data(), matrixBytes);
        frame.Jobs->UpdateData(batch.GetJobs().data(), jobBytes);
        frame.Blocks->UpdateData(batch.GetBlocks().data(), blockBytes);

        const auto sourceHandle = graphBuilder.RegisterExternalBuffer(
            "Skinning Source Vertices",
            source
        );
        const auto outputHandle = graphBuilder.RegisterExternalBuffer(
            "Skinned Vertices",
            output,
            ERGInitialContents::None
        );

        const auto blockCount = (uint32_t)batch.GetBlocks().size();
        const auto pass = graphBuilder.AddPass(
            "Skinning",
            {
                .Buffers = {
                    { sourceHandle, EResourceAccess::ShaderReadCompute },
                    { outputHandle, EResourceAccess::ShaderWriteCompute }
                }
            },
            [this, buffers = frame, sourceHandle, outputHandle, blockCount](
                const RenderGraphPassContext& context
            )
            {
                const auto vertices = context.GetBuffer(sourceHandle);
                const auto skinned = context.GetBuffer(outputHandle);
                if (!vertices || !skinned) return;

                Dispatch(
                    context.GetCommandBuffer(),
                    buffers,
                    vertices,
                    skinned,
                    blockCount
                );
            }
        );

        return pass.IsValid() ? outputHandle : SRGBufferHandle{};
    }

    void SkinningPass::Dispatch(
        const Ref<CommandBuffer>& cmd,
        const SFrameBuffers& buffers,
        const Ref<Buffer>& source,
        const Ref<Buffer>& output,
        const uint32_t blockCount
    ) const
    {
        m_Shader->BindStorageBuffer("sourceVertices", source);
        m_Shader->BindStorageBuffer("boneMatrices", buffers.Matrices);
        m_Shader->BindStorageBuffer("jobs", buffers.Jobs);
        m_Shader->BindStorageBuffer("blocks", buffers.Blocks);
        m_Shader->BindStorageBuffer("outputVertices", output);

        m_Pipeline->Bind(cmd);

        const auto groupLimit = m_Context.GetMaxComputeWorkGroupCount().x;
        for (uint32_t first = 0; first < blockCount;)
        {
            m_Shader->SetPushConstant(cmd, "pc", &first, sizeof(first));

            const auto count = std::min(groupLimit, blockCount - first);
            cmd->Dispatch(count);
            first += count;
        }
    }
}
