#pragma once

#include <functional>
#include <Engine/Core/Core.h>
#include <Engine/Core/Handle.h>

namespace Elixir
{
    class Buffer;
    class Image;
}

namespace Elixir::Renderer
{
    /** @brief Tags image handles owned by one render graph. */
    struct SRGImageTag {};

    /** @brief Tags buffer handles owned by one render graph. */
    struct SRGBufferTag {};

    /** @brief Tags pass handles owned by one render graph. */
    struct SRGPassTag {};

    using RGImageHandle = SHandle<SRGImageTag>;
    using RGBufferHandle = SHandle<SRGBufferTag>;
    using RGPassHandle = SHandle<SRGPassTag>;

    /** @brief Describes whether an imported resource can be read before its first write. */
    enum class ERGInitialContents : uint8_t
    {
        Defined,
        Undefined
    };

    /** @brief Declares a whole-resource access; Write replaces all prior contents. */
    enum class ERGAccess : uint8_t
    {
        Read,
        Write,

        /** Preserves prior contents, including attachment loads and partial writes. */
        ReadWrite
    };

    /** @brief Controls whether a pass may be removed when its results are unused. */
    enum class ERGPassFlags : uint8_t
    {
        None,

        /** Keeps a pass with an observable effect not represented by its outputs. */
        NeverCull
    };

    /** @brief Declares how a pass uses an imported image. */
    struct SRGImageAccess
    {
        RGImageHandle Image;
        ERGAccess Access = ERGAccess::Read;
    };

    /** @brief Declares how a pass uses an imported buffer. */
    struct SRGBufferAccess
    {
        RGBufferHandle Buffer;
        ERGAccess Access = ERGAccess::Read;
    };

    /** @brief Lists every graph resource used by a pass, once per resource. */
    struct SRGPassParameters
    {
        std::vector<SRGImageAccess> Images;
        std::vector<SRGBufferAccess> Buffers;
    };

    /** @brief Describes a pass and its compiled scheduling state. */
    struct SRGPassInfo
    {
        std::string Name;

        /** Earlier passes with RAW, WAR, or WAW hazards on the same resource. */
        std::vector<RGPassHandle> Dependencies;

        bool Culled = false;
        bool Executed = false;
    };

    class RenderGraph;

    /**
     * @brief Resolves only the resources declared by the executing pass.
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
         * @return The image, or null after recording a graph validation error.
         */
        Ref<Image> GetImage(RGImageHandle handle) const;

        /**
         * @brief Resolves a buffer declared by this pass.
         * @param handle Buffer handle belonging to this graph and pass.
         * @return The buffer, or null after recording a graph validation error.
         */
        Ref<Buffer> GetBuffer(RGBufferHandle handle) const;

    private:
        /**
         * @brief Creates the context for a single executing pass.
         * @param graph Graph that retains the resources.
         * @param passIndex Index of the active pass.
         */
        RenderGraphPassContext(RenderGraph& graph, uint32_t passIndex);

        RenderGraph& m_Graph;
        uint32_t m_PassIndex;
    };

    using RGExecutionFunc = std::function<bool(const RenderGraphPassContext&)>;

    /**
     * @brief Validates and executes a single-use graph of sequential rendering passes.
     *
     * Reads consume the latest preceding write in declaration order, or defined imported
     * contents. Writes replace a resource; partial writes require ReadWrite. Compilation
     * tracks hazards and removes passes that do not contribute to marked outputs or
     * NeverCull passes. Execution preserves declaration order for retained passes.
     *
     * Callbacks record and submit commands using existing graphics APIs and must provide
     * all GPU barriers and transitions. The graph retains imports until destruction;
     * callers must retain them until GPU work has completed.
     *
     * Invalid use logs one error and fails the graph; a failed graph ignores later calls
     * and never invokes callbacks.
     *
     * @thread_safety Use this object on one thread.
     */
    class ELIXIR_API RenderGraph final
    {
        friend class RenderGraphPassContext;

    public:
        /** @brief Creates an empty graph with its own handle generation. */
        RenderGraph();

        /** @brief Releases declarations, callbacks, and retained imports. */
        ~RenderGraph();

        /**
         * @brief Registers an existing image without allocating GPU storage.
         * @param name Diagnostic resource name.
         * @param image Valid image retained by the graph.
         * @param contents Availability of contents before the first graph write.
         * @return A graph-local handle, or an invalid handle on failure.
         */
        RGImageHandle ImportImage(
            std::string name,
            Ref<Image> image,
            ERGInitialContents contents = ERGInitialContents::Defined
        );

        /**
         * @brief Registers an existing buffer without allocating GPU storage.
         * @param name Diagnostic resource name.
         * @param buffer Valid buffer retained by the graph.
         * @param contents Availability of contents before the first graph write.
         * @return A graph-local handle, or an invalid handle on failure.
         */
        RGBufferHandle ImportBuffer(
            std::string name,
            Ref<Buffer> buffer,
            ERGInitialContents contents = ERGInitialContents::Defined
        );

        /**
         * @brief Preserves the final written version of an image.
         * @param handle Image whose final contents are observable after execution.
         */
        void MarkExternalOutput(RGImageHandle handle);

        /**
         * @brief Preserves the final written version of a buffer.
         * @param handle Buffer whose final contents are observable after execution.
         */
        void MarkExternalOutput(RGBufferHandle handle);

        /**
         * @brief Adds a deferred callback and its explicit resource accesses.
         * @param name Diagnostic pass name.
         * @param parameters Resources used by the callback, including captured resources.
         * @param execute Callback returning false to stop execution after a recording failure.
         * @param flags Whether the pass has observable effects beyond its declared outputs.
         * @return A graph-local pass handle, or an invalid handle on failure.
         */
        RGPassHandle AddPass(
            std::string name,
            SRGPassParameters parameters,
            RGExecutionFunc execute,
            ERGPassFlags flags = ERGPassFlags::None
        );

        /**
         * @brief Validates all passes and computes dependencies and pass culling.
         *
         * A failed graph never invokes callbacks.
         *
         * @return True when the graph is ready to execute.
         */
        bool Compile();

        /**
         * @brief Compiles if needed and invokes each retained callback once, sequentially.
         * @return True when every retained pass was recorded. On failure, external outputs
         * may be unwritten or incomplete.
         */
        bool Execute();

        /**
         * @brief Returns pass information in declaration order.
         * @return A view valid until the next AddPass call or graph destruction.
         */
        std::span<const SRGPassInfo> GetPasses() const { return m_PassInfos; }

        /** @brief Reports whether a compiled plan is available before execution. */
        bool IsCompiled() const { return m_State == EState::Compiled; }

        RenderGraph(const RenderGraph& source) = delete;
        RenderGraph& operator=(const RenderGraph& source) = delete;

        RenderGraph(RenderGraph&& source) = delete;
        RenderGraph& operator=(RenderGraph&& source) = delete;

    private:
        enum class EState : uint8_t
        {
            Building, Compiled, Executing, Executed, Failed
        };

        enum class EResourceType : uint8_t
        {
            Image, Buffer
        };

        struct SResource
        {
            std::string Name;
            EResourceType Type;
            Ref<Image> Image;
            Ref<Buffer> Buffer;
            ERGInitialContents Contents;
            bool ExternalOutput = false;
        };

        struct SPass
        {
            SRGPassParameters Parameters;
            RGExecutionFunc Execute;
            ERGPassFlags Flags;

            /** Consumed-version producers; ordering-only hazards do not keep passes live. */
            std::vector<uint32_t> DataDependencies;
        };

        /**
         * @brief Rejects changes after setup has finished.
         * @return True while the graph accepts declarations; otherwise false after
         * failing the graph.
         */
        bool EnsureBuilding();

        /** @brief Rejects imports destroyed before compilation or execution. */
        bool ValidateImports();

        /**
         * @brief Checks resource ownership, index, and type.
         * @tparam T Tag that identifies an image or buffer handle.
         * @param handle Typed resource handle to validate before accessing its record.
         */
        template <typename T>
        requires (std::same_as<T, SRGImageTag> || std::same_as<T, SRGBufferTag>)
        bool ValidateHandle(SHandle<T> handle);

        /**
         * @brief Checks whether an imported GPU resource remains available.
         * @param resource Valid graph record whose underlying resource must still exist.
         */
        bool ValidateResource(const SResource& resource);

        /**
         * @brief Rejects declared resources invalidated by an earlier pass.
         * @param passIndex Pass whose callback is about to execute.
         */
        bool ValidatePassResources(uint32_t passIndex);

        /**
         * @brief Resolves a resource declared by the active pass.
         * @tparam T Tag that identifies an image or buffer handle.
         * @param passIndex Pass whose callback requests the resource.
         * @param handle Typed resource handle declared by that pass.
         * @return The resource record, or null after failing the graph.
         */
        template <typename T>
        requires (std::same_as<T, SRGImageTag> || std::same_as<T, SRGBufferTag>)
        const SResource* ResolvePassResource(uint32_t passIndex, SHandle<T> handle);

        /**
         * @brief Logs the first failure and disables graph execution.
         * @param message Diagnostic failure description.
         * @return False for use by validating operations.
         */
        bool Fail(std::string_view message);

        uint32_t m_Generation = 0;
        EState m_State = EState::Building;
        uint32_t m_ActivePass = UINT32_MAX;
        std::vector<SResource> m_Resources;
        std::vector<SPass> m_Passes;
        std::vector<SRGPassInfo> m_PassInfos;
    };
}