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
        /**
         * @brief Creates an empty builder with its own handle generation.
         * @param context Initialized graphics context that supplies the resources of
         * CreateImage and CreateBuffer.
         */
        explicit RenderGraphBuilder(const GraphicsContext& context);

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
         * @brief Declares an image that exists only while this graph uses it.
         *
         * Build() takes the image from a pool when a retained pass uses it. The
         * declared accesses determine its usage, with shader reads as sampled reads. Its
         * contents are undefined until a pass writes it, and are lost after the graph
         * executes, so it cannot be an output.
         *
         * @param name Diagnostic resource name.
         * @param info Description with a non-zero width and height, a depth of one, and a
         * defined format.
         * @return A graph-local handle, or an invalid handle on failure.
         */
        SRGImageHandle CreateImage(std::string name, const SRGImageInfo& info);

        /**
         * @brief Declares a buffer that exists only while this graph uses it.
         *
         * Build() takes the buffer from a pool when a retained pass uses it. The
         * declared accesses determine its usage, with shader reads and writes as storage
         * buffer accesses. Its contents are undefined until a pass writes it, and are lost
         * after the graph executes, so it cannot be an output or have external access.
         *
         * @param name Diagnostic resource name.
         * @param info Description with a size that is a non-zero multiple of four.
         * @return A graph-local handle, or an invalid handle on failure.
         */
        SRGBufferHandle CreateBuffer(std::string name, const SRGBufferInfo& info);

        /**
         * @brief Returns the extent and format of an external or created image.
         * @param handle Image handle belonging to this builder.
         * @return The description, or no value for an invalid or foreign handle.
         */
        std::optional<SRGImageInfo> GetImageInfo(SRGImageHandle handle) const;

        /**
         * @brief Returns the size of an external or created buffer.
         * @param handle Buffer handle belonging to this builder.
         * @return The description, or no value for an invalid or foreign handle.
         */
        std::optional<SRGBufferInfo> GetBufferInfo(SRGBufferHandle handle) const;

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
         * @brief Preserves the final written version of an external image.
         * @param handle External image whose final contents are observable after execution.
         */
        void MarkOutput(SRGImageHandle handle);

        /**
         * @brief Preserves the final written version of an external buffer.
         * @param handle External buffer whose final contents are observable after execution.
         */
        void MarkOutput(SRGBufferHandle handle);

        /**
         * @brief Lets every pass added after this call read a buffer without declaring it.
         *
         * Use it after the last pass that writes the buffer, when its readers get it from
         * outside the graph, such as the vertex buffers of draws. The graph treats each later
         * pass as a reader, so it keeps the writers and synchronizes them with those reads.
         * Declaring the buffer in a later pass is an error.
         *
         * @param handle External buffer that the later passes can read.
         * @param access Reads that those passes can make.
         */
        void UseExternalAccess(SRGBufferHandle handle, EResourceAccess access);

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
            /** Name shown in error messages and in the profiler. */
            std::string Name;

            /** Resources that the pass declared. */
            SRGPassParameters Parameters;

            /** Callback that records the commands of the pass. */
            RGExecutionFunc Execute;

            /** Whether the graph can cull the pass. */
            ERGPassFlags Flags = ERGPassFlags::None;

            /** Earlier passes that must run before this one. */
            std::vector<SRGPassHandle> Dependencies;

            /** Dependencies whose contents this pass can need. Culling follows only these. */
            std::vector<SRGPassHandle> Producers;

            /** Barriers to record before the pass. Empty until PlanBarriers(). */
            std::vector<SRGBarrier> Barriers;

            /** Whether an output or a NeverCull pass needs this pass. */
            bool Retained = false;
        };

        /**
         * @brief Retains the given passes and every pass that produces contents for them.
         * @param pending Passes to retain.
         */
        void RetainPasses(std::vector<SRGPassHandle> pending);

        /**
         * @brief Takes the created images that retained passes use from the pool.
         * @return False after logging an error when an image cannot be created.
         */
        bool AcquireImages();

        /**
         * @brief Takes the created buffers that retained passes use from the pool.
         * @return False after logging an error when a buffer cannot be created.
         */
        bool AcquireBuffers();

        /** @brief Plans the barriers of retained passes. Culled passes have no effect. */
        void PlanBarriers();

        /**
         * @brief Marks a registered resource as an output.
         * @tparam T Resource type, either Image or Buffer.
         * @param handle Resource whose final contents are observable after execution.
         */
        template <typename T>
        void MarkResourceOutput(SHandle<T> handle);

        const GraphicsContext& m_Context;

        RenderGraph::SResourceTable m_Resources;
        std::vector<SPass> m_Passes;

        /** Set by the first failure, and by Build() to ignore later calls. */
        bool m_Failed = false;
    };
}
