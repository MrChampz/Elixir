#pragma once

#include <Engine/Graphics/FrameSlotState.h>
#include <Engine/Graphics/Buffer.h>
#include <Engine/Mesh/SkinningBatch.h>
#include <Engine/Renderer/RenderGraph/RenderGraphDefinitions.h>

namespace Elixir::Renderer { class RenderGraphBuilder; }

namespace Elixir
{
    class CommandBuffer;
    class ShaderLoader;
    class ComputePipeline;
    class Shader;

    /**
     * @brief Adds batched compute skinning to a render graph.
     *
     * Owns the compute shader, pipeline, and per-slot uploads for matrices, jobs, and blocks.
     * Reads persistent source vertices and writes output in SStaticMeshVertex layout.
     * The caller owns the geometry buffers.
     */
    class ELIXIR_API SkinningPass final
    {
    public:
        /**
         * @brief Load the skinning compute shader and create its pipeline.
         * @param context Graphics context used to create resources and query device limits.
         * @param shaderLoader Loads the Skinning compute shader from the shader directory.
         * @pre The graphics context outlives this pass.
         */
        SkinningPass(const GraphicsContext& context, const ShaderLoader& shaderLoader);

        /** @brief Check whether the compute shader and pipeline are available. */
        bool IsValid() const;

        /**
         * @brief Uploads the batch and adds the pass that skins its vertices.
         *
         * The graph culls the pass unless a later pass reads its output. Declare those reads,
         * or call RenderGraphBuilder::UseExternalAccess for draws that get the buffer from
         * outside the graph. No vertices are copied back to the CPU.
         *
         * @param graphBuilder Builder of the frame graph that receives the pass.
         * @param batch Instance palettes, vertex ranges, and workgroup assignments. The pass
         * does not use it after this call.
         * @param source Source buffer with the SSkeletalMeshVertex byte layout.
         * @param output Destination buffer with the SStaticMeshVertex byte layout. Its earlier
         * contents are not preserved.
         * @return The handle of the output, or an invalid handle when no pass was added. That
         * happens for a batch without work, and after logging an error for invalid resources,
         * limits, job ranges, or upload allocations.
         * @pre Source and output have storage usage, are distinct, and outlive the GPU work.
         * @pre The GPU finished the earlier work of the current frame slot.
         * @pre Call at most once per frame. The graph executes in this frame, while this
         * object exists.
         */
        Elixir::Renderer::SRGBufferHandle AddPass(
            Elixir::Renderer::RenderGraphBuilder& graphBuilder,
            const SkinningBatch& batch,
            const Ref<VertexBuffer>& source,
            const Ref<VertexBuffer>& output
        );

    private:
        /** Retains independent upload buffers for one frame slot in flight. */
        struct SFrameBuffers
        {
            /** Column-major skin matrices, addressed by SSkinningJob::BoneMatrixOffset. */
            Ref<DynamicStorageBuffer> Matrices;

            /** Vertex ranges and palette offsets, one entry per submitted instance. */
            Ref<DynamicStorageBuffer> Jobs;

            /** Job index and first vertex for each compute workgroup. */
            Ref<DynamicStorageBuffer> Blocks;
        };

        /**
         * @brief Reuse or grow an upload buffer to hold the requested byte count.
         * @param buffer Upload buffer to keep or replace with a larger allocation.
         * @param bytes Required buffer size in bytes.
         * @return True if a valid buffer has sufficient capacity; false if growth fails or
         * the requested allocation size is unsupported.
         */
        bool EnsureBuffer(Ref<DynamicStorageBuffer>& buffer, size_t bytes);

        /**
         * @brief Records the dispatches, split by the X workgroup limit of the device.
         * @param cmd Command buffer that records the pass.
         * @param buffers Uploaded matrices, jobs, and blocks.
         * @param source Source vertices.
         * @param output Destination vertices.
         * @param blockCount Number of workgroups to dispatch.
         */
        void Dispatch(
            const Ref<CommandBuffer>& cmd,
            const SFrameBuffers& buffers,
            const Ref<Buffer>& source,
            const Ref<Buffer>& output,
            uint32_t blockCount
        ) const;

        Ref<Shader> m_Shader;
        Ref<ComputePipeline> m_Pipeline;
        FrameSlotState<SFrameBuffers> m_FrameBuffers;

        const GraphicsContext& m_Context;
    };
}
