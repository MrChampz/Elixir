#pragma once

#include <Engine/Renderer/RenderGraph/RenderGraph.h>

namespace Elixir::Renderer
{
    /**
     * @brief Declares the resources and passes of one render graph.
     *
     * Reads consume the latest preceding write in declaration order, or existing external
     * contents. Writes can be partial, so they keep the passes that wrote before them. Only
     * a render target or depth-stencil target with ELoadAction::Clear or ELoadAction::NoAction
     * discards those writes.
     *
     * Invalid use logs one error and fails the builder; a failed builder ignores later
     * calls and cannot produce a graph.
     *
     * @thread_safety Use this object on one thread.
     */
    class ELIXIR_API RenderGraphBuilder final
    {
    public:
        /** @brief Creates an empty builder with its own handle generation. */
        RenderGraphBuilder();

        /**
         * @brief Registers an existing image without allocating GPU storage.
         * @param name Diagnostic resource name.
         * @param image Valid image retained by the graph.
         * @param contents Availability of contents before the first graph write.
         * @return A graph-local handle, or an invalid handle on failure.
         */
        SRGImageHandle RegisterExternalImage(
            std::string name,
            Ref<Image> image,
            ERGInitialContents contents = ERGInitialContents::Existing
        );

        /**
         * @brief Registers an existing buffer without allocating GPU storage.
         * @param name Diagnostic resource name.
         * @param buffer Valid buffer retained by the graph.
         * @param contents Availability of contents before the first graph write.
         * @return A graph-local handle, or an invalid handle on failure.
         */
        SRGBufferHandle RegisterExternalBuffer(
            std::string name,
            Ref<Buffer> buffer,
            ERGInitialContents contents = ERGInitialContents::Existing
        );

        /**
         * @brief Returns the image behind a handle, for example to read its extent or format.
         * @param handle Image handle belonging to this builder.
         * @return The image, or null for an invalid or foreign handle.
         */
        Ref<Image> GetImage(SRGImageHandle handle) const;

        /**
         * @brief Finds the handle of an image that is already registered.
         *
         * Use it to read an image that another system may have registered, without repeating
         * its initial contents.
         *
         * @param image Image to look for.
         * @return The handle, or an invalid handle when the image is null or not registered.
         */
        SRGImageHandle FindImage(const Ref<Image>& image) const;

        /**
         * @brief Preserves the final written version of an image.
         * @param handle Image whose final contents are observable after execution.
         */
        void MarkOutput(SRGImageHandle handle);

        /**
         * @brief Preserves the final written version of a buffer.
         * @param handle Buffer whose final contents are observable after execution.
         */
        void MarkOutput(SRGBufferHandle handle);

        /**
         * @brief Adds a deferred callback and its explicit resource accesses.
         * @param name Diagnostic pass name.
         * @param parameters Resources used by the callback, including captured resources.
         * @param execute Callback that records the pass.
         * @param flags Whether the pass has observable effects beyond its declared outputs.
         * @return A graph-local pass handle, or an invalid handle on failure.
         */
        SRGPassHandle AddPass(
            std::string name,
            SRGPassParameters parameters,
            RGExecutionFunc execute,
            ERGPassFlags flags = ERGPassFlags::None
        );

        /**
         * @brief Consumes the declarations and resolves dependencies, culling, and barriers.
         *
         * Passes that do not contribute to an output are culled unless marked NeverCull.
         * The builder ignores every call made after this one.
         *
         * @return The executable graph, or no value on failure.
         */
        std::optional<RenderGraph> Build() &&;

        RenderGraphBuilder(const RenderGraphBuilder&) = delete;
        RenderGraphBuilder& operator=(const RenderGraphBuilder&) = delete;

        RenderGraphBuilder(RenderGraphBuilder&&) = delete;
        RenderGraphBuilder& operator=(RenderGraphBuilder&&) = delete;

    private:
        struct SPass
        {
            std::string Name;
            SRGPassParameters Parameters;
            RGExecutionFunc Execute;
            ERGPassFlags Flags = ERGPassFlags::None;

            /** Earlier passes that must run before this one. */
            std::vector<SRGPassHandle> Dependencies;

            /** Dependencies whose contents this pass can need. Culling follows only these. */
            std::vector<SRGPassHandle> Producers;

            std::vector<SRGBarrier> Barriers;

            /** Whether an output or a NeverCull pass needs this pass. */
            bool Retained = false;
        };

        /**
         * @brief Retains the given passes and every pass that produces contents for them.
         * @param pending Passes to retain.
         */
        void RetainPasses(std::vector<SRGPassHandle> pending);

        /** @brief Plans the barriers of retained passes. Culled passes have no effect. */
        void PlanBarriers();

        /**
         * @brief Marks a registered resource as an output.
         * @tparam T Resource type, either Image or Buffer.
         * @param handle Resource whose final contents are observable after execution.
         */
        template <typename T>
        void MarkResourceOutput(SHandle<T> handle);

        RenderGraph::SResourceTable m_Resources;
        std::vector<SPass> m_Passes;

        /** Set by the first failure, and by Build() to ignore later calls. */
        bool m_Failed = false;
    };
}
