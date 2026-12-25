#pragma once

#include <Engine/Core/Buffer.h>
#include <Engine/Graphics/BufferLayout.h>
#include <Engine/Graphics/GraphicsContext.h>
#include <Engine/Graphics/Memory.h>
#include <Engine/Graphics/GraphicsTypes.h>
#include <Engine/Graphics/CommandBuffer.h>
#include <Engine/Graphics/SyncPoint.h>

namespace Elixir
{
    class Buffer;

    struct SBufferCreateInfo
    {
        SBuffer Buffer;
        EBufferUsage Usage;
        SAllocationInfo AllocationInfo;
    };

    /**
     * @brief Copy of host data into a buffer.
     *
     * The data is copied into staging memory before GraphicsContext::Upload returns, so the
     * caller can release it right away.
     */
    struct SBufferUpload
    {
        /** Buffer that receives the data. */
        Buffer* Destination = nullptr;

        /** Byte offset in the destination where the copy starts. */
        size_t Offset = 0;

        /** Bytes to copy. */
        std::span<const Byte> Data;

        /**
         * Pipeline stages of the next use, for an upload on the graphics queue. None leaves
         * the tracked state at the transfer write, so the next barrier waits for the copy.
         */
        EPipelineStage FinalStage = EPipelineStage::None;

        /** Memory accesses of the next use, for an upload on the graphics queue. */
        EPipelineAccess FinalAccess = EPipelineAccess::None;

        /**
         * True when no submitted GPU work can still access the destination range. The rest
         * of the buffer can be in use. The engine does not check this promise: a wrong value
         * causes a data race on the GPU.
         *
         * When true, the transfer queue writes the range, and the destination only needs to
         * stay alive until the upload is published. When false, the graphics queue records
         * the copy, and the destination must stay alive until the upload completes.
         */
        bool IsDestinationUnusedByGPU = false;
    };

    /**
     * @brief Fill of a buffer range with a repeated 32-bit value.
     */
    struct SBufferFill
    {
        /** Buffer to fill. */
        Buffer* Destination = nullptr;

        /** Byte offset where the fill starts. It must be a multiple of 4. */
        size_t Offset = 0;

        /** Bytes to fill, a multiple of 4. Zero fills until the end of the buffer. */
        size_t Size = 0;

        /** Value repeated over the range. */
        uint32_t Value = 0;

        /** Pipeline stages of the next use, for a fill on the graphics queue. */
        EPipelineStage FinalStage = EPipelineStage::None;

        /** Memory accesses of the next use, for a fill on the graphics queue. */
        EPipelineAccess FinalAccess = EPipelineAccess::None;

        /** True when no submitted GPU work can still access the range. See SBufferUpload. */
        bool IsDestinationUnusedByGPU = false;

        /**
         * @brief Tell whether the range starts and ends on a multiple of the value size.
         * @return True when the offset and the size are aligned. A size of zero is aligned.
         */
        bool IsAligned() const
        {
            return Offset % sizeof(Value) == 0 && Size % sizeof(Value) == 0;
        }
    };

    class ELIXIR_API Buffer
    {
      public:
        virtual ~Buffer() = default;

        /**
         * Fill all bytes of the buffer with the specified 32-bit value.
         *
         * @param data 32-bit value to fill the buffer with. The value will be repeated to fill the entire buffer.
         * @param offset Byte offset into the buffer where the data should be copied. Defaults to 0.
         * @param size Size of the data to copy in bytes. If 0, it will copy until the end of the buffer.
         */
        virtual void Fill(uint32_t data, size_t offset = 0, size_t size = 0);

        /**
         * Fill all bytes of the buffer with the specified 32-bit value.
         * This version does not flush the command buffer, it's up to the caller to flush it
         * after recording the fill operation.
         *
         * @param cmd The command buffer to record the fill operation into.
         * @param data 32-bit value to fill the buffer with. The value will be repeated to fill the entire buffer.
         * @param offset Byte offset into the buffer where the data should be copied. Defaults to 0.
         * @param size Size of the data to copy in bytes. If 0, it will copy until the end of the buffer.
         */
        virtual void Fill(
            const Ref<CommandBuffer>& cmd,
            uint32_t data,
            size_t offset = 0,
            size_t size = 0
        ) = 0;

        /**
         * Clears the buffer's contents, filling it with zeros.
         */
        virtual void Clear();

        /**
         * Clears the buffer's contents, filling it with zeros.
         * This version does not flush the command buffer, it's up to the caller to flush it
         * after recording the clear operation.
         *
         * @param cmd The command buffer to record the clear operation into.
         */
        virtual void Clear(const Ref<CommandBuffer>& cmd);

        /**
         * @brief Record a barrier from the last recorded use of this buffer to the next one.
         *
         * The last use follows recording order, so only the rendering thread can call this.
         *
         * @param cmd Recording command buffer that receives the barrier.
         * @param stage Pipeline stages of the next use.
         * @param access Memory accesses of the next use.
         */
        void Barrier(const Ref<CommandBuffer>& cmd, EPipelineStage stage, EPipelineAccess access);

        /**
         * @brief Record a barrier from the last recorded use of this buffer to the next one.
         * @param cmd Recording command buffer that receives the barrier.
         * @param stage Pipeline stages of the next use.
         * @param access Memory accesses of the next use.
         * @pre Call on the rendering thread.
         */
        virtual void Barrier(const CommandBuffer* cmd, EPipelineStage stage, EPipelineAccess access) = 0;

        virtual void Copy(
            const Ref<CommandBuffer>& cmd,
            const Ref<Buffer>& dst,
            std::span<SBufferCopy> regions = {}
        );
        virtual void Copy(
            const Ref<CommandBuffer>& cmd,
            const Buffer* dst,
            std::span<SBufferCopy> regions = {}
        );
        virtual void Copy(
            const CommandBuffer* cmd,
            const Ref<Buffer>& dst,
            std::span<SBufferCopy> regions = {}
        );
        virtual void Copy(
            const CommandBuffer* cmd,
            const Buffer* dst,
            std::span<SBufferCopy> regions = {}
        ) = 0;

        [[nodiscard]] virtual bool IsValid() const = 0;

        [[nodiscard]] const UUID& GetUUID() const { return m_UUID; }
        [[nodiscard]] EBufferUsage GetUsage() const { return m_Usage; }

        /**
         * Returns the buffer size in bytes.
         * @return The buffer size in bytes.
         */
        [[nodiscard]] size_t GetSize() const { return m_Size; }

        [[nodiscard]] const SAllocationInfo& GetAllocationInfo() const { return m_AllocationInfo; }

        /**
         * @brief Get the sync point of the initial upload.
         * @return The point to wait for before the host reads data that the GPU wrote, or an
         * invalid point when the buffer had no initial upload. A buffer created without data
         * also has an invalid point when its initial fill was rejected.
         */
        SSyncPoint GetUploadSyncPoint() const { return m_UploadSyncPoint; }

        bool operator==(const Buffer& other) const
        {
            return m_UUID == other.m_UUID;
        }

        Buffer& operator=(const Buffer&) = delete;
        Buffer& operator=(Buffer&&) = delete;

        /**
         * @brief Create a buffer.
         * @param context Graphics context that owns the buffer.
         * @param info Buffer data, usage flags, and memory preferences.
         * @return The buffer, or null when its storage cannot be created or its initial data
         * is rejected.
         */
        static Ref<Buffer> Create(
            const GraphicsContext* context,
            const SBufferCreateInfo& info
        );

      protected:
        Buffer(const GraphicsContext* context, const SBufferCreateInfo& info);
        Buffer(const Buffer&) = delete;
        Buffer(Buffer&&) = delete;

        /**
         * @brief Releases storage after all GPU work using the buffer has completed;
         * repeated calls are safe.
         */
        virtual void Destroy() = 0;

        UUID m_UUID;
        std::string m_DebugName;

        EPipelineStage m_PipelineStage = EPipelineStage::None;
        EPipelineAccess m_PipelineAccess = EPipelineAccess::None;

        /** Set once during construction, before the buffer is shared. */
        SSyncPoint m_UploadSyncPoint;

        EBufferUsage m_Usage;
        size_t m_Size;

        SAllocationInfo m_AllocationInfo;

        const GraphicsContext* m_GraphicsContext;
    };

    class ELIXIR_API DynamicBuffer : public Buffer
    {
      public:
        ~DynamicBuffer() override = default;

        virtual void* Map() = 0;
        virtual void Unmap() = 0;

      protected:
        DynamicBuffer(const GraphicsContext* context, const SBufferCreateInfo& info);
        DynamicBuffer(const DynamicBuffer&) = delete;

        void* m_PersistentMapping = nullptr;
    };

    class ELIXIR_API StagingBuffer : public DynamicBuffer
    {
    public:
        ~StagingBuffer() override = default;

        StagingBuffer& operator=(const StagingBuffer&) = delete;

        static Ref<StagingBuffer> Create(
            const GraphicsContext* context,
            size_t size,
            const void* data = nullptr
        );

        static SBufferCreateInfo CreateBufferInfo(size_t size, const void* data);

    protected:
        StagingBuffer(
            const GraphicsContext* context,
            size_t size,
            const void* data = nullptr
        );
        StagingBuffer(const GraphicsContext* context, const SBufferCreateInfo& info);
        StagingBuffer(const StagingBuffer&) = delete;
    };

    class ELIXIR_API VertexBuffer : public Buffer
    {
      public:
        ~VertexBuffer() override = default;

        void Bind(
            const Ref<CommandBuffer>& cmd,
            uint32_t bindingCount = 1,
            uint32_t firstBinding = 0
        ) const;

        [[nodiscard]] const BufferLayout& GetLayout() const { return m_Layout; }
        void SetLayout(const BufferLayout& layout) { m_Layout = layout; }

        [[nodiscard]] BufferAddress GetAddress() const { return m_Address; }

        /**
         * @brief Create a vertex buffer with transfer and device-address support.
         * @param context Graphics context that owns the buffer.
         * @param size Buffer capacity in bytes.
         * @param data Initial bytes to upload, or null to leave contents uninitialized.
         * @return The buffer, or null when its storage cannot be created or its initial data
         * is rejected.
         */
        static Ref<VertexBuffer> Create(
            const GraphicsContext* context,
            size_t size,
            const void* data = nullptr
        );

        /**
         * @brief Create a vertex buffer with explicit uses, such as storage access.
         * @param context Graphics context that owns the buffer.
         * @param info Buffer data, explicit usage flags, and memory preferences.
         * @return An empty reference if VertexBuffer usage is missing, the storage cannot
         * be created, or the initial data is rejected.
         */
        static Ref<VertexBuffer> Create(
            const GraphicsContext* context,
            const SBufferCreateInfo& info
        );

        static SBufferCreateInfo CreateBufferInfo(size_t size, const void* data);

      protected:
        VertexBuffer(const GraphicsContext* context, size_t size, const void* data = nullptr);
        VertexBuffer(const GraphicsContext* context, const SBufferCreateInfo& info);
        VertexBuffer(const VertexBuffer&) = delete;

        virtual void CreateBufferAddress() = 0;

        BufferLayout m_Layout;
        BufferAddress m_Address;
    };

    class ELIXIR_API DynamicVertexBuffer : public DynamicBuffer
    {
    public:
        ~DynamicVertexBuffer() override = default;

        void Bind(
            const Ref<CommandBuffer>& cmd,
            uint32_t bindingCount = 1,
            uint32_t firstBinding = 0
        ) const;

        void UpdateData(const void* data, size_t size, size_t offset = 0) const;

        [[nodiscard]] const BufferLayout& GetLayout() const { return m_Layout; }
        void SetLayout(const BufferLayout& layout) { m_Layout = layout; }

        [[nodiscard]] BufferAddress GetAddress() const { return m_Address; }

        static Ref<DynamicVertexBuffer> Create(
            const GraphicsContext* context,
            size_t size,
            const void* data = nullptr
        );

        static SBufferCreateInfo CreateBufferInfo(size_t size, const void* data);

    protected:
        DynamicVertexBuffer(const GraphicsContext* context, size_t size, const void* data = nullptr);
        DynamicVertexBuffer(const GraphicsContext* context, const SBufferCreateInfo& info);
        DynamicVertexBuffer(const DynamicVertexBuffer&) = delete;

        virtual void CreateBufferAddress() = 0;

        BufferLayout m_Layout;
        BufferAddress m_Address;
    };

    class ELIXIR_API IndexBuffer : public Buffer
    {
      public:
        ~IndexBuffer() override = default;

        void Bind(const Ref<CommandBuffer>& cmd) const;

        [[nodiscard]] EIndexType GetIndexType() const { return m_IndexType; }

        /**
         * @brief Create an index buffer with transfer support and device-local memory.
         * @param context Graphics context that owns the buffer.
         * @param size Buffer capacity in bytes.
         * @param data Initial bytes to upload, or null to leave the contents uninitialized.
         * @param type Integer type of the indices.
         * @return The buffer, or null when its storage cannot be created or its initial data
         * is rejected.
         */
        static Ref<IndexBuffer> Create(
            const GraphicsContext* context,
            size_t size,
            const void* data = nullptr,
            EIndexType type = EIndexType::UInt32
        );

        static SBufferCreateInfo CreateBufferInfo(size_t size, const void* data);

      protected:
        IndexBuffer(
            const GraphicsContext* context,
            size_t size,
            const void* data = nullptr,
            EIndexType type = EIndexType::UInt32
        );
        IndexBuffer(
            const GraphicsContext* context,
            const SBufferCreateInfo& info,
            EIndexType type = EIndexType::UInt32
        );
        IndexBuffer(const IndexBuffer&) = delete;

        EIndexType m_IndexType;
    };

    class ELIXIR_API DynamicIndexBuffer : public DynamicBuffer
    {
    public:
        ~DynamicIndexBuffer() override = default;

        void Bind(const Ref<CommandBuffer>& cmd) const;

        void UpdateData(const void* data, size_t size, size_t offset = 0) const;

        [[nodiscard]] EIndexType GetIndexType() const { return m_IndexType; }

        static Ref<DynamicIndexBuffer> Create(
            const GraphicsContext* context,
            size_t size,
            const void* data = nullptr,
            EIndexType type = EIndexType::UInt32
        );

        static SBufferCreateInfo CreateBufferInfo(size_t size, const void* data);

    protected:
        DynamicIndexBuffer(
            const GraphicsContext* context,
            size_t size,
            const void* data = nullptr,
            EIndexType type = EIndexType::UInt32
        );
        DynamicIndexBuffer(
            const GraphicsContext* context,
            const SBufferCreateInfo& info,
            EIndexType type = EIndexType::UInt32
        );
        DynamicIndexBuffer(const IndexBuffer&) = delete;

        EIndexType m_IndexType;
    };

    class ELIXIR_API StorageBuffer : public Buffer
    {
    public:
        ~StorageBuffer() override = default;

        template <typename T, typename... Args>
        void BindAs(const Ref<CommandBuffer>& cmd, Args... args)
        {
            cmd->BindBuffer<T>(this, args...);
        }

        /**
         * @brief Create a storage buffer with transfer support and device-local memory.
         * @param context Graphics context that owns the buffer.
         * @param size Buffer capacity in bytes.
         * @param data Initial bytes to upload, or null to leave the contents uninitialized.
         * @return The buffer, or null when its storage cannot be created or its initial data
         * is rejected.
         */
        static Ref<StorageBuffer> Create(
            const GraphicsContext* context,
            size_t size,
            const void* data = nullptr
        );

        /**
         * @brief Create a storage buffer with explicitly combined usage flags.
         * @param context Graphics context that owns the buffer.
         * @param info Size, initial data, usage flags, and memory preferences.
         * @return An empty reference if the storage usage flag is missing, the storage cannot
         * be created, or the initial data is rejected.
         */
        static Ref<StorageBuffer> Create(
            const GraphicsContext* context,
            const SBufferCreateInfo& info
        );

        static SBufferCreateInfo CreateBufferInfo(size_t size, const void* data);

    protected:
        StorageBuffer(const GraphicsContext* context, size_t size, const void* data = nullptr);
        StorageBuffer(const GraphicsContext* context, const SBufferCreateInfo& info);
        StorageBuffer(const StorageBuffer&) = delete;
    };

    class ELIXIR_API DynamicStorageBuffer : public DynamicBuffer
    {
    public:
        ~DynamicStorageBuffer() override = default;

        template <typename T, typename... Args>
        void BindAs(const Ref<CommandBuffer>& cmd, Args... args)
        {
            cmd->BindBuffer<T>(this, args...);
        }

        void UpdateData(const void* data, size_t size, size_t offset = 0) const;

        static Ref<DynamicStorageBuffer> Create(
            const GraphicsContext* context,
            size_t size,
            const void* data = nullptr
        );

        static SBufferCreateInfo CreateBufferInfo(size_t size, const void* data);

    protected:
        DynamicStorageBuffer(const GraphicsContext* context, size_t size, const void* data = nullptr);
        DynamicStorageBuffer(const GraphicsContext* context, const SBufferCreateInfo& info);
        DynamicStorageBuffer(const DynamicStorageBuffer&) = delete;
    };

    class ELIXIR_API UniformBuffer : public DynamicBuffer
    {
    public:
        ~UniformBuffer() override = default;

        void UpdateData(const void* data, size_t size, size_t offset = 0);

        static Ref<UniformBuffer> Create(
            const GraphicsContext* context,
            size_t size,
            const void* data = nullptr
        );

        static SBufferCreateInfo CreateBufferInfo(size_t size, const void* data);

    protected:
        UniformBuffer(
            const GraphicsContext* context,
            size_t size,
            const void* data = nullptr
        );
        UniformBuffer(const GraphicsContext* context, const SBufferCreateInfo& info);
    };

    class ELIXIR_API PushConstantBuffer final
    {
    public:
        PushConstantBuffer(
            const GraphicsContext* context,
            size_t size,
            const void* data = nullptr
        );

        ~PushConstantBuffer() = default;

        void* Map();
        static void Unmap(uint32_t size) {}
        static void Unmap(uint32_t offset, uint32_t size) {}

        const UUID& GetUUID() const { return m_UUID; }
        SBuffer& GetBuffer() { return m_Buffer; }
        const SBuffer& GetBuffer() const { return m_Buffer; }
        uint32_t GetSize() const { return m_Size; }

        bool operator==(const PushConstantBuffer& other) const
        {
            return m_UUID == other.m_UUID;
        }

        static Ref<PushConstantBuffer> Create(
            const GraphicsContext* context,
            size_t size,
            const void* data = nullptr
        );

    protected:
        UUID m_UUID;
        std::string m_DebugName;

        SBuffer m_Buffer;
        uint32_t m_Size;

        const GraphicsContext* m_GraphicsContext;
    };
}
