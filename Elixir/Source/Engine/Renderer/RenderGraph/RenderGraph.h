#pragma once

#include <Engine/Renderer/RenderGraph/RenderGraphDefinitions.h>

namespace Elixir
{
    class CommandBuffer;
}

namespace Elixir::Renderer
{
    class RenderGraph;
    struct SPooledImage;
    struct SPooledBuffer;

    /** @brief Describes a pass scheduled by a built render graph. */
    struct SRGPass
    {
        /** Name shown in error messages and in the profiler. */
        std::string Name;

        /** Resources that the pass declared. */
        SRGPassParameters Parameters;

        /** Callback that records the commands of the pass. */
        RGExecutionFunc Execute;

        /** Earlier passes with RAW, WAR, or WAW hazards on the same resource. */
        std::vector<SRGPassHandle> Dependencies;

        /**
         * Barriers that the graph records before this pass executes. Empty for culled passes.
         */
        std::vector<SRGBarrier> Barriers;

        /** Whether execution skips this pass because no output needs its results. */
        bool Culled = false;
    };

    /**
     * @brief Gives the executing pass its command buffer and declared resources.
     *
     * A pass must declare every resource that it resolves. The graph may otherwise cull the
     * pass that writes the resource. RenderGraphValidator rejects undeclared resources; while
     * it is disabled, this context returns them without an error.
     *
     * Valid only during its callback. Retrieved resources remain subject to their original
     * GPU usage and lifetime requirements.
     */
    class ELIXIR_API RenderGraphPassContext final
    {
        friend class RenderGraph;

    public:
        /**
         * @brief Returns the command buffer that records this graph.
         *
         * The declared accesses are already synchronized with earlier passes. Do not end or
         * submit the command buffer.
         *
         * A pass with render targets or a depth-stencil target is already rendering to them:
         * only bind and draw. Any other pass can record barriers between its own commands,
         * and must end any rendering that it begins.
         *
         * @return The command buffer, which is never null.
         */
        const Ref<CommandBuffer>& GetCommandBuffer() const { return m_CommandBuffer; }

        /**
         * @brief Resolves an image declared by this pass.
         * @param handle Image handle belonging to this graph and pass.
         * @return The image, or null after logging an error.
         */
        Ref<Image> GetImage(SRGImageHandle handle) const;

        /**
         * @brief Resolves a buffer declared by this pass.
         * @param handle Buffer handle belonging to this graph and pass.
         * @return The buffer, or null after logging an error.
         */
        Ref<Buffer> GetBuffer(SRGBufferHandle handle) const;

        RenderGraphPassContext(const RenderGraphPassContext&) = delete;
        RenderGraphPassContext& operator=(const RenderGraphPassContext&) = delete;

    private:
        /**
         * @brief Creates the context for a single executing pass.
         * @param graph Graph that retains the resources.
         * @param pass Pass whose callback is about to execute.
         * @param cmd Command buffer that records the pass.
         */
        RenderGraphPassContext(
            const RenderGraph& graph,
            const SRGPass& pass,
            const Ref<CommandBuffer>& cmd
        );

        const RenderGraph& m_Graph;
        const SRGPass& m_Pass;
        const Ref<CommandBuffer>& m_CommandBuffer;
    };

    /**
     * @brief Executes an immutable sequence of rendering passes.
     *
     * RenderGraphBuilder creates this object with its dependencies and culling resolved.
     * Execution preserves declaration order for retained passes.
     *
     * The graph records the barriers between passes. It does not change image layouts, so
     * images must already have a layout that allows every declared access, such as General.
     * The graph retains resources until destruction, which returns those that it created to
     * their pools. Destroy it on the rendering thread when it created any.
     *
     * @thread_safety Use this object on one thread.
     */
    class ELIXIR_API RenderGraph final
    {
        friend class RenderGraphBuilder;
        friend class RenderGraphPassContext;

    public:
        /**
         * @brief Records the barriers and callback of each retained pass, sequentially.
         *
         * Each call records the passes again. A callback that cannot record its pass does
         * not stop the remaining callbacks. A pass logs an error and does not execute when
         * a render target or its depth-stencil target lost its storage. A null command buffer
         * logs an error and records nothing. The caller submits the command buffer.
         *
         * Each retained pass has its own GPU timing zone, which includes its barriers. The
         * profiler only shows them for the command buffer of the frame.
         *
         * @param cmd Command buffer that records every pass.
         * @pre The command buffer is recording, outside BeginRendering and EndRendering.
         */
        void Execute(const Ref<CommandBuffer>& cmd) const;

        /**
         * @brief Returns all passes in declaration order, including culled passes.
         * @return A view valid until the graph is moved or destroyed.
         */
        std::span<const SRGPass> GetPasses() const { return m_Passes; }

        RenderGraph(const RenderGraph&) = delete;
        RenderGraph& operator=(const RenderGraph&) = delete;

        /**
         * @brief Takes the passes and resources of another graph.
         * @param other Graph to move from. Do not use it afterwards.
         */
        RenderGraph(RenderGraph&& other) noexcept = default;

        /**
         * @brief Replaces the passes and resources with those of another graph.
         * @param other Graph to move from. Do not use it afterwards.
         * @return This graph.
         */
        RenderGraph& operator=(RenderGraph&& other) noexcept = default;

    private:
        /** Image or buffer of the graph. */
        struct SResource
        {
            /** Name shown in error messages. */
            std::string Name;

            /**
             * Description of Buffer, available even while Buffer is null. No value for an
             * image.
             */
            std::optional<SRGBufferInfo> BufferInfo;

            /**
             * Buffer that passes access. An external buffer has it from registration. A buffer
             * that the graph creates receives it from PooledBuffer in Build(), and until then
             * has only BufferInfo. Null for an image.
             */
            Ref<Buffer> Buffer;

            /**
             * Pool entry that owns Buffer and reserves it for this graph. Null for an external
             * buffer, and for a created buffer that no retained pass uses.
             */
            Ref<SPooledBuffer> PooledBuffer;

            /**
             * Description of Image, available even while Image is null. No value for a buffer.
             */
            std::optional<SRGImageInfo> ImageInfo;

            /**
             * Image that passes access. An external image has it from registration. An image
             * that the graph creates receives it from PooledImage in Build(), and until then
             * has only ImageInfo. Null for a buffer.
             */
            Ref<Image> Image;

            /**
             * Pool entry that owns Image and reserves it for this graph. Null for an external
             * image, and for a created image that no retained pass uses.
             */
            Ref<SPooledImage> PooledImage;

            /** Whether passes can read the resource before its first write. */
            ERGInitialContents Contents = ERGInitialContents::Existing;

            /** Whether the final contents are observable after the graph executes. */
            bool Output = false;

            /** Reads that every later pass can make undeclared. None by default. */
            EResourceAccess ExternalAccess = EResourceAccess::None;

            /** @brief Checks whether the resource has GPU storage. */
            bool IsValid() const;
        };

        /** Resources and the handle generation shared by a builder and its graph. */
        struct SResourceTable
        {
            /** Identifies the graph, so that handles of other graphs are rejected. */
            uint32_t Generation = 0;

            /** Resources in the order of their handle indices. */
            std::vector<SResource> Entries;

            /**
             * @brief Finds a registered or created image.
             * @param handle Image handle to resolve.
             * @return The resource, or null for an invalid, foreign, or buffer handle.
             */
            const SResource* Find(SRGImageHandle handle) const;

            /**
             * @brief Finds a registered or created buffer.
             * @param handle Buffer handle to resolve.
             * @return The resource, or null for an invalid, foreign, or image handle.
             */
            const SResource* Find(SRGBufferHandle handle) const;
        };

        /**
         * @brief Retains resolved passes and their resources.
         * @param resources Resources referenced by the passes.
         * @param passes Passes in declaration order with culling resolved.
         */
        RenderGraph(SResourceTable resources, std::vector<SRGPass> passes);

        /**
         * @brief Records the barriers, rendering scope and callback of a pass.
         * @param cmd Command buffer that records the pass.
         * @param pass Retained pass to record.
         */
        void ExecutePass(const Ref<CommandBuffer>& cmd, const SRGPass& pass) const;

        /**
         * @brief Records the planned barriers of a pass.
         * @param cmd Command buffer that receives the barriers.
         * @param pass Pass that is about to execute.
         */
        void RecordBarriers(CommandBuffer& cmd, const SRGPass& pass) const;

        /**
         * @brief Begins rendering to the targets of a pass, over the whole images.
         * @param cmd Command buffer that records the pass.
         * @param pass Pass that declares render targets, a depth-stencil target, or both.
         * @return False after logging an error when a target has no storage.
         */
        bool BeginRendering(CommandBuffer& cmd, const SRGPass& pass) const;

        SResourceTable m_Resources;
        std::vector<SRGPass> m_Passes;
    };
}
