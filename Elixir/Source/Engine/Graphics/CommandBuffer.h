#pragma once

#include <Engine/Graphics/GraphicsContext.h>
#include <Engine/Graphics/GraphicsTypes.h>

namespace Elixir
{
    class Texture;
    class PushConstantBuffer;
    class GraphicsPipeline;
    class ComputePipeline;
    class Buffer;
    class VertexBuffer;
    class DynamicVertexBuffer;
    class IndexBuffer;
    class DynamicIndexBuffer;

    enum class ECommandBufferLevel : uint8_t
    {
        Primary = 0,
        Secondary
    };

    class ELIXIR_API CommandBuffer
    {
        friend class GPUProfilerZone;

    public:
        virtual ~CommandBuffer() = default;

        /** @brief Starts recording commands. Does nothing if recording already started. */
        virtual void Begin() = 0;
        virtual void End() = 0;

        virtual void Reset() = 0;

        /** Dispatching compute methods */

        virtual void Dispatch(
            uint32_t groupCountX,
            uint32_t groupCountY = 1,
            uint32_t groupCountZ = 1
        ) = 0;

        /** Synchronization methods **/

        /**
         * @brief Records several barriers at once.
         *
         * Each barrier covers the whole resource and keeps the layout of images. Buffers
         * remember the new accesses, so a later Buffer::Barrier call waits for them.
         * Invalid barriers log an error and are skipped.
         *
         * @param barriers Barriers to record.
         * @pre The command buffer is recording, outside BeginRendering and EndRendering.
         */
        virtual void Barrier(std::span<const SBarrier> barriers) = 0;

        /** Drawing methods **/

        virtual void BeginRendering(const SRenderingInfo& info) = 0;
        virtual void EndRendering() = 0;

        virtual void Draw(
            uint32_t vertexCount,
            uint32_t instanceCount = 1,
            uint32_t firstVertex = 0,
            uint32_t firstInstance = 0
        ) = 0;

        virtual void DrawIndexed(
            uint32_t indexCount,
            uint32_t instanceCount = 1,
            uint32_t firstIndex = 0,
            uint32_t vertexOffset = 0,
            uint32_t firstInstance = 0
        ) = 0;

        /** Set methods **/

        virtual void SetViewports(
            const std::vector<Viewport>& viewports,
            uint32_t firstViewport = 0
        ) = 0;

        virtual void SetScissors(
            const std::vector<Rect2D>& scissors,
            uint32_t firstScissor = 0
        ) = 0;

        virtual void SetPushConstant(
            const Ref<PushConstantBuffer>& buffer,
            const Ref<Shader>& shader,
            EShaderStage stages
        );
        virtual void SetPushConstant(
            const Ref<PushConstantBuffer>& buffer,
            const Shader* shader,
            EShaderStage stages
        ) = 0;

        /** Bind methods **/

        /**
         * Binds a pipeline for Command Buffer execution.
         * NOTE: This method should not be used directly!
         * It's intended to be used by Pipeline implementation.
         *
         * @param pipeline GraphicsPipeline instance to be bound.
         */
        virtual void BindPipeline(const GraphicsPipeline* pipeline) = 0;

        /**
         * Binds a pipeline for Command Buffer execution.
         * NOTE: This method should not be used directly!
         * It's intended to be used by Pipeline implementation.
         *
         * @param pipeline ComputePipeline instance to be bound.
         */
        virtual void BindPipeline(const ComputePipeline* pipeline) = 0;

        virtual void BindVertexBuffers(
            std::span<const VertexBuffer*> vertexBuffers,
            std::span<uint64_t> offsets = {},
            uint32_t bindingCount = 1,
            uint32_t firstBinding = 0
        ) = 0;
        virtual void BindVertexBuffers(
            std::span<const DynamicVertexBuffer*> vertexBuffers,
            std::span<uint64_t> offsets = {},
            uint32_t bindingCount = 1,
            uint32_t firstBinding = 0
        ) = 0;
        virtual void BindVertexBuffers(
            std::span<const Buffer*> vertexBuffers,
            std::span<uint64_t> offsets = {},
            uint32_t bindingCount = 1,
            uint32_t firstBinding = 0
        ) = 0;
        virtual void BindIndexBuffer(const IndexBuffer* indexBuffer) = 0;
        virtual void BindIndexBuffer(const DynamicIndexBuffer* indexBuffer) = 0;
        virtual void BindIndexBuffer(
            const Buffer* indexBuffer,
            EIndexType indexType = EIndexType::UInt32
        ) = 0;

        template <typename T, typename... Args>
        void BindBuffer(const Buffer* buffer, Args... args);

        /** Resource handling methods **/

        // virtual void TransitionImage(Image* image, EImageLayout layout);
        // virtual void TransitionImage(const Ref<Image>& image, EImageLayout layout);

        virtual void CopyBuffer(
            const Ref<Buffer>& src,
            const Ref<Buffer>& dst,
            std::span<SBufferCopy> regions = {}
        );

        virtual void CopyBuffer(
            const Ref<Buffer>& src,
            const Buffer* dst,
            std::span<SBufferCopy> regions = {}
        );

        // virtual void CopyBufferToImage(
        //     const Ref<BufferBase>& src,
        //     const Ref<Image>& dst,
        //     std::span<BufferImageCopy> regions = {}
        // ) = 0;

        // virtual void CopyBufferToImage(
        //     const Ref<BufferBase>& src,
        //     Image* dst,
        //     std::span<BufferImageCopy> regions = {}
        // ) = 0;

        // virtual void CopyImage(const Ref<Image>& src, const Ref<Image>& dst);
        // virtual void CopyImage(const Ref<Image>& src, const Ref<Image>& dst, Extent3D dstExtent);

        /** Submit and execution methods **/

        virtual void ExecuteCommands(std::span<Ref<CommandBuffer>> cmds) = 0;

        // virtual void Submit(
        //     const Ref<Pipeline>& pipeline,
        //     const Ref<VertexBuffer>& vertexBuffer,
        //     const Ref<IndexBuffer>& indexBuffer,
        //     uint32_t indexCount = 0
        // ) = 0;

        /**
         * @brief Submit this primary command buffer and wait until the GPU completes it.
         * @pre Call on the rendering thread. Other threads must use GraphicsContext::Upload().
         */
        virtual void Flush() = 0;

        [[nodiscard]] ECommandBufferLevel GetLevel() const { return m_Level; }
        [[nodiscard]] bool IsPrimary() const { return m_Level == ECommandBufferLevel::Primary; }
        [[nodiscard]] bool IsSecondary() const { return m_Level == ECommandBufferLevel::Secondary; }

        /**
         * @brief Get the name of this command buffer.
         *
         * The profiler shows the name on the GPU zone that times this command buffer.
         *
         * @return The name given when the command buffer was acquired, or the default name
         * for its level.
         */
        std::string_view GetName() const { return m_Name; }

        /** Name of a primary command buffer that was not given one. */
        static constexpr std::string_view DEFAULT_PRIMARY_NAME = "Primary Command Buffer";

        /** Name of a secondary command buffer that was not given one. */
        static constexpr std::string_view DEFAULT_SECONDARY_NAME = "Secondary Command Buffer";

      protected:
        /**
         * @brief Create the API-independent state of a command buffer.
         * @param context Graphics context that owns the command buffer.
         * @param level Level of the command buffer.
         * @param name Name shown by the profiler. It must stay valid until the command buffer
         * is executed. Empty uses the default name for the level.
         */
        explicit CommandBuffer(
            const GraphicsContext* context,
            const ECommandBufferLevel level,
            const std::string_view name = {}
        ) : m_Level(level), m_GraphicsContext(context)
        {
            SetName(name);
        }

        /**
         * @brief Get the default name for a command buffer level.
         * @param level Level of the command buffer.
         * @return DEFAULT_PRIMARY_NAME or DEFAULT_SECONDARY_NAME.
         */
        static std::string_view GetDefaultName(const ECommandBufferLevel level)
        {
            if (level == ECommandBufferLevel::Primary) return DEFAULT_PRIMARY_NAME;
            return DEFAULT_SECONDARY_NAME;
        }

        /**
         * @brief Set the name of this command buffer.
         *
         * A backend uses it to rename a command buffer that it reuses.
         *
         * @param name Name shown by the profiler. It must stay valid until the command buffer
         * is executed. Empty uses the default name for the level of the command buffer.
         */
        void SetName(const std::string_view name)
        {
            m_Name = name.empty() ? GetDefaultName(m_Level) : name;
        }

        ECommandBufferLevel m_Level;

        const GraphicsContext* m_GraphicsContext;

        /** Name shown by the profiler. It refers to a string that outlives the execution. */
        std::string_view m_Name;

      private:
        /**
         * @brief Opens a GPU timing zone. Only GPUProfilerZone calls it.
         * @param name Name shown by the profiler, which copies it.
         */
        virtual void BeginZone(std::string_view name) {} // TODO: remove this method

        /** @brief Closes the most recent zone. Only GPUProfilerZone calls it. */
        virtual void EndZone() {} // TODO: remove this method
    };

    template <typename T, typename... Args>
    void CommandBuffer::BindBuffer(const Buffer* buffer, Args... args)
    {
        if constexpr (std::is_same_v<T, VertexBuffer> || std::is_same_v<T, DynamicVertexBuffer>)
        {
            const Buffer* buffers[] = { buffer };
            BindVertexBuffers(buffers, args...);
        }
        else if constexpr (std::is_same_v<T, IndexBuffer> || std::is_same_v<T, DynamicIndexBuffer>)
        {
            BindIndexBuffer(buffer, args...);
        }
        else
        {
            EE_CORE_ASSERT(false, "Unsupported buffer type!")
        }
    }
}