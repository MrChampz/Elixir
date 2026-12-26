#pragma once

#include <Engine/Graphics/Buffer.h>
#include <Graphics/Vulkan/VulkanGraphicsContext.h>

#include <vulkan/vulkan.h>
#include <vk_mem_alloc.h>

namespace Elixir::Vulkan
{
    VkBuffer TryToGetVulkanBuffer(const Buffer* buffer);

    /**
     * @brief Updates the uses that the next Buffer::Barrier call waits for.
     *
     * A write replaces the earlier uses. A read adds to them.
     *
     * @param buffer Vulkan buffer whose barrier was recorded.
     * @param stages Pipeline stages that use the buffer.
     * @param accesses Memory accesses that those stages make.
     */
    void SetVulkanBufferState(
        Buffer* buffer,
        VkPipelineStageFlags2 stages,
        VkAccessFlags2 accesses
    );

    template <class Base>
    class VulkanBaseBuffer : public Base
    {
      public:
        virtual ~VulkanBaseBuffer() = default;

        virtual void Fill(
            const Ref<CommandBuffer>& cmd,
            uint32_t data,
            size_t offset = 0,
            size_t size = 0
        ) override;

        using Buffer::Barrier;
        virtual void Barrier(
            const CommandBuffer* cmd,
            EPipelineStage stage,
            EPipelineAccess access
        ) override;

        using Buffer::Copy;
        virtual void Copy(
            const CommandBuffer* cmd,
            const Buffer* dst,
            std::span<SBufferCopy> regions = {}
        ) override;

        [[nodiscard]] virtual bool IsValid() const override
        {
            return m_Buffer != VK_NULL_HANDLE;
        }

        /**
         * @brief Updates the uses that the next barrier waits for.
         *
         * A write replaces the earlier uses. A read adds to them.
         *
         * @param stages Pipeline stages that use the buffer.
         * @param accesses Memory accesses that those stages make.
         */
        void SetPipelineState(VkPipelineStageFlags2 stages, VkAccessFlags2 accesses);

        [[nodiscard]] VkBuffer GetVulkanBuffer() const { return m_Buffer; }
        [[nodiscard]] const VkDescriptorBufferInfo& GetVulkanDescriptorInfo() const
        {
            return m_DescriptorInfo;
        }

        VulkanBaseBuffer& operator=(const VulkanBaseBuffer&) = delete;
        VulkanBaseBuffer& operator=(VulkanBaseBuffer&&) = delete;

      protected:
        VulkanBaseBuffer(const GraphicsContext* context, const SBufferCreateInfo& info);
        VulkanBaseBuffer(const VulkanBaseBuffer&) = delete;
        VulkanBaseBuffer(VulkanBaseBuffer&&) = delete;

        virtual void Destroy() override;

        virtual void CreateBuffer(const SBufferCreateInfo& info);
        virtual void InitBuffer(const SBuffer& buffer);
        virtual void CreateDescriptorInfo();

        /**
         * Stages and accesses of the last write and of every read after it. Barriers after a
         * read also wait for the write, because MoltenVK does not chain two barriers when the
         * stage between them is idle.
         */
        VkPipelineStageFlags2 m_PipelineStage = VK_PIPELINE_STAGE_2_NONE;
        VkAccessFlags2 m_PipelineAccess = VK_ACCESS_2_NONE;

        VkBuffer m_Buffer = VK_NULL_HANDLE;
        VkDescriptorBufferInfo m_DescriptorInfo{};

        VmaAllocation m_Allocation = VK_NULL_HANDLE;

        const VulkanGraphicsContext* m_GraphicsContext;
    };

    template <class Base>
    class VulkanDynamicBuffer : public VulkanBaseBuffer<Base>
    {
      public:
        virtual void* Map() override;
        virtual void Unmap() override;

      protected:
        VulkanDynamicBuffer(const GraphicsContext* context, const SBufferCreateInfo& info);
    };

    class ELIXIR_API VulkanBuffer final : public VulkanBaseBuffer<Buffer>
    {
      public:
        VulkanBuffer(const GraphicsContext* context, const SBufferCreateInfo& info);
        ~VulkanBuffer() override;
    };

    class ELIXIR_API VulkanStagingBuffer final : public VulkanDynamicBuffer<StagingBuffer>
    {
    public:
        VulkanStagingBuffer(
            const GraphicsContext* context,
            size_t size,
            const void* data = nullptr
        );
        VulkanStagingBuffer(const GraphicsContext* context, const SBufferCreateInfo& info);
        ~VulkanStagingBuffer() override;

    protected:
        void InitBuffer(const SBuffer& buffer) override;
    };

    class ELIXIR_API VulkanVertexBuffer final : public VulkanBaseBuffer<VertexBuffer>
    {
      public:
        VulkanVertexBuffer(
            const GraphicsContext* context,
            size_t size,
            const void* data = nullptr
        );
        VulkanVertexBuffer(const GraphicsContext* context, const SBufferCreateInfo& info);
        ~VulkanVertexBuffer() override;

      protected:
        void CreateBufferAddress() override;
    };

    class ELIXIR_API VulkanDynamicVertexBuffer final
        : public VulkanDynamicBuffer<DynamicVertexBuffer>
    {
    public:
        VulkanDynamicVertexBuffer(
            const GraphicsContext* context,
            size_t size,
            const void* data = nullptr
        );
        VulkanDynamicVertexBuffer(const GraphicsContext* context, const SBufferCreateInfo& info);
        ~VulkanDynamicVertexBuffer() override;

    protected:
        void InitBuffer(const SBuffer& buffer) override;
        void CreateBufferAddress() override;
    };

    class ELIXIR_API VulkanIndexBuffer final : public VulkanBaseBuffer<IndexBuffer>
    {
      public:
        VulkanIndexBuffer(
            const GraphicsContext* context,
            size_t size,
            const void* data = nullptr,
            EIndexType type = EIndexType::UInt32
        );
        VulkanIndexBuffer(
            const GraphicsContext* context,
            const SBufferCreateInfo& info,
            EIndexType type = EIndexType::UInt32
        );
        ~VulkanIndexBuffer() override;
    };

    class ELIXIR_API VulkanDynamicIndexBuffer final
        : public VulkanDynamicBuffer<DynamicIndexBuffer>
    {
    public:
        VulkanDynamicIndexBuffer(
            const GraphicsContext* context,
            size_t size,
            const void* data = nullptr,
            EIndexType type = EIndexType::UInt32
        );
        VulkanDynamicIndexBuffer(
            const GraphicsContext* context,
            const SBufferCreateInfo& info,
            EIndexType type = EIndexType::UInt32
        );
        ~VulkanDynamicIndexBuffer() override;

      protected:
        void InitBuffer(const SBuffer& buffer) override;
    };

    class ELIXIR_API VulkanStorageBuffer final : public VulkanBaseBuffer<StorageBuffer>
    {
    public:
        VulkanStorageBuffer(
            const GraphicsContext* context,
            size_t size,
            const void* data = nullptr
        );
        VulkanStorageBuffer(const GraphicsContext* context, const SBufferCreateInfo& info);
        ~VulkanStorageBuffer() override;
    };

    class ELIXIR_API VulkanDynamicStorageBuffer final
        : public VulkanDynamicBuffer<DynamicStorageBuffer>
    {
    public:
        VulkanDynamicStorageBuffer(
            const GraphicsContext* context,
            size_t size,
            const void* data = nullptr
        );
        VulkanDynamicStorageBuffer(const GraphicsContext* context, const SBufferCreateInfo& info);
        ~VulkanDynamicStorageBuffer() override;

    protected:
        void InitBuffer(const SBuffer& buffer) override;
    };

    class ELIXIR_API VulkanUniformBuffer final : public VulkanDynamicBuffer<UniformBuffer>
    {
    public:
        VulkanUniformBuffer(
            const GraphicsContext* context,
            size_t size,
            const void* data = nullptr
        );
        VulkanUniformBuffer(
            const GraphicsContext* context,
            const SBufferCreateInfo& info
        );
        ~VulkanUniformBuffer() override;

    protected:
        void InitBuffer(const SBuffer& buffer) override;
    };
}