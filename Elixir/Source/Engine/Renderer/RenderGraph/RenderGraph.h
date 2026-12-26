#pragma once

#include <Engine/Renderer/RenderGraph/RenderGraphDefinitions.h>

namespace Elixir::Renderer
{
    class RenderGraph;

    /** @brief Describes a pass scheduled by a built render graph. */
    struct SRGPass
    {
        std::string Name;
        SRGPassParameters Parameters;
        RGExecutionFunc Execute;

        /** Earlier passes with RAW, WAR, or WAW hazards on the same resource. */
        std::vector<SRGPassHandle> Dependencies;

        /**
         * Image barriers that this pass needs before it executes. Empty for culled passes.
         * The graph only plans them: callbacks must still record their own barriers.
         */
        std::vector<SRGImageBarrier> ImageBarriers;

        /** Buffer barriers, with the same rules as the image barriers. */
        std::vector<SRGBufferBarrier> BufferBarriers;

        /** Whether execution skips this pass because no output needs its results. */
        bool Culled = false;
    };

    /**
     * @brief Resolves the resources declared by the executing pass.
     *
     * A pass must declare every resource that it resolves. The graph may otherwise cull the
     * pass that writes the resource. RenderGraphValidator rejects undeclared resources; while
     * it is disabled, this context returns them without an error.
     *
     * Valid only during its callback. Retrieved resources remain subject to their original
     * GPU usage and lifetime requirements. This context does not insert barriers.
     */
    class ELIXIR_API RenderGraphPassContext final
    {
        friend class RenderGraph;

    public:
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
         */
        RenderGraphPassContext(const RenderGraph& graph, const SRGPass& pass);

        const RenderGraph& m_Graph;
        const SRGPass& m_Pass;
    };

    /**
     * @brief Executes an immutable sequence of rendering passes.
     *
     * RenderGraphBuilder creates this object with its dependencies and culling resolved.
     * Execution preserves declaration order for retained passes.
     *
     * Callbacks record and submit commands using existing graphics APIs and must provide
     * all GPU barriers and transitions. The graph retains resources until destruction.
     *
     * @thread_safety Use this object on one thread.
     */
    class ELIXIR_API RenderGraph final
    {
        friend class RenderGraphBuilder;
        friend class RenderGraphPassContext;

    public:
        /**
         * @brief Invokes each retained callback once, sequentially.
         *
         * Each call records the passes again. A callback that cannot record its pass does
         * not stop the remaining callbacks.
         */
        void Execute() const;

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
        /** Registered resource that owns exactly one image or buffer. */
        struct SResource
        {
            std::string Name;
            Ref<Image> Image;
            Ref<Buffer> Buffer;
            ERGInitialContents Contents = ERGInitialContents::Existing;
            bool Output = false;

            /** @brief Checks whether the resource has GPU storage. */
            bool IsValid() const;
        };

        /** Resources and the handle generation shared by a builder and its graph. */
        struct SResourceTable
        {
            uint32_t Generation = 0;
            std::vector<SResource> Entries;

            /**
             * @brief Finds a registered image.
             * @param handle Image handle to resolve.
             * @return The resource, or null for an invalid, foreign, or buffer handle.
             */
            const SResource* Find(SRGImageHandle handle) const;

            /**
             * @brief Finds a registered buffer.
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

        SResourceTable m_Resources;
        std::vector<SRGPass> m_Passes;
    };
}
