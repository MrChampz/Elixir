#include "epch.h"
#include "VulkanBuffer.h"

#include <Engine/Graphics/CommandBuffer.h>
#include <Engine/Instrumentation/GraphicsStats.h>
#include <Graphics/Vulkan/VulkanCommandBuffer.h>
#include <Graphics/Vulkan/Initializers.h>
#include <Graphics/Vulkan/Utils.h>

namespace Elixir::Vulkan
{
    namespace
    {
        using VulkanBufferTypes = std::tuple<
            VulkanDynamicBuffer<StagingBuffer>,
            VulkanDynamicBuffer<UniformBuffer>,
            VulkanBaseBuffer<StorageBuffer>,
            VulkanDynamicBuffer<DynamicStorageBuffer>,
            VulkanBaseBuffer<VertexBuffer>,
            VulkanDynamicBuffer<DynamicVertexBuffer>,
            VulkanBaseBuffer<IndexBuffer>,
            VulkanDynamicBuffer<DynamicIndexBuffer>,
            VulkanBaseBuffer<Buffer>
        >;

        template <size_t I = 0>
        VkBuffer TryToGetVulkanBufferHandle(const Buffer* buffer)
        {
            if constexpr (I < std::tuple_size_v<VulkanBufferTypes>)
            {
                using BufferType = std::tuple_element_t<I, VulkanBufferTypes>;

                if (auto* buff = dynamic_cast<const BufferType*>(buffer))
                {
                    return buff->GetVulkanBuffer();
                }

                return TryToGetVulkanBufferHandle<I + 1>(buffer);
            }

            EE_CORE_ASSERT(false, "Unsupported buffer type!")
            return VK_NULL_HANDLE;
        }

        /**
         * @brief Finds the type of a buffer and updates its pipeline state.
         * @tparam I Index of the first buffer type to try.
         * @param buffer Vulkan buffer to change.
         * @param stages Pipeline stages that use the buffer.
         * @param accesses Memory accesses that those stages make.
         */
        template <size_t I = 0>
        void SetPipelineStateOf(
            Buffer* buffer,
            const VkPipelineStageFlags2 stages,
            const VkAccessFlags2 accesses
        )
        {
            if constexpr (I < std::tuple_size_v<VulkanBufferTypes>)
            {
                using BufferType = std::tuple_element_t<I, VulkanBufferTypes>;

                if (auto* vulkanBuffer = dynamic_cast<BufferType*>(buffer))
                    vulkanBuffer->SetPipelineState(stages, accesses);
                else
                    SetPipelineStateOf<I + 1>(buffer, stages, accesses);
            }
            else
            {
                EE_CORE_ASSERT(false, "Unsupported buffer type!")
            }
        }
    }

    VkBuffer TryToGetVulkanBuffer(const Buffer* buffer)
    {
        if (!buffer) return VK_NULL_HANDLE;
        return TryToGetVulkanBufferHandle(buffer);
    }

    void SetVulkanBufferState(
        Buffer* buffer,
        const VkPipelineStageFlags2 stages,
        const VkAccessFlags2 accesses
    )
    {
        SetPipelineStateOf(buffer, stages, accesses);
    }

    /* VulkanBaseBuffer */

    template <class Base>
    void VulkanBaseBuffer<Base>::Fill(
        const Ref<CommandBuffer>& cmd,
        const uint32_t data,
        size_t offset,
        size_t size
    )
    {
        EE_PROFILE_ZONE_SCOPED()
        EE_CORE_ASSERT(offset < this->GetSize(), "Fill offset exceeds buffer size!")
        EE_CORE_ASSERT(size == 0 || (offset + size <= this->GetSize()), "Fill range exceeds buffer size!")

        if (!this->IsValid()) return;

        const auto vkCmd = std::static_pointer_cast<const VulkanCommandBuffer>(cmd);

        vkCmdFillBuffer(
            vkCmd->GetVulkanCommandBuffer(),
            m_Buffer,
            offset,
            size == 0 ? VK_WHOLE_SIZE : size,
            data
        );

        SetPipelineState(VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
    }

    template <class Base>
    void VulkanBaseBuffer<Base>::Destroy()
    {
        EE_PROFILE_ZONE_SCOPED()

        if (!this->IsValid()) return;

        const auto buffer = std::exchange(m_Buffer, VK_NULL_HANDLE);
        const auto allocation = std::exchange(m_Allocation, VK_NULL_HANDLE);

        m_DescriptorInfo = {};

        const auto allocator = m_GraphicsContext->GetAllocator();
        m_GraphicsContext->DeferResourceRelease([allocator, buffer, allocation]()
        {
            vmaDestroyBuffer(allocator, buffer, allocation);
        });
    }

    template <class Base>
    void VulkanBaseBuffer<Base>::Barrier(
        const CommandBuffer* cmd,
        const EPipelineStage stage,
        const EPipelineAccess access
    )
    {
        EE_PROFILE_ZONE_SCOPED()

        const auto vkCmd = static_cast<const VulkanCommandBuffer*>(cmd);
        const auto nextStage = Converters::GetPipelineStageFlags(stage);
        const auto nextAccess = Converters::GetPipelineAccessFlags(access);

        CommandUtils::BufferBarrier(
            vkCmd->GetVulkanCommandBuffer(),
            m_Buffer,
            m_PipelineStage,
            m_PipelineAccess,
            nextStage,
            nextAccess
        );

        SetPipelineState(nextStage, nextAccess);
    }

    template <class Base>
    void VulkanBaseBuffer<Base>::SetPipelineState(
        const VkPipelineStageFlags2 stages,
        const VkAccessFlags2 accesses
    )
    {
        constexpr auto writeAccesses =
            VK_ACCESS_2_SHADER_WRITE_BIT |
            VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT |
            VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT |
            VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT |
            VK_ACCESS_2_TRANSFER_WRITE_BIT |
            VK_ACCESS_2_HOST_WRITE_BIT |
            VK_ACCESS_2_MEMORY_WRITE_BIT;

        if ((accesses & writeAccesses) != 0)
        {
            m_PipelineStage = stages;
            m_PipelineAccess = accesses;
        }
        else
        {
            m_PipelineStage |= stages;
            m_PipelineAccess |= accesses;
        }
    }

    template <class Base>
    void VulkanBaseBuffer<Base>::Copy(
        const CommandBuffer* cmd,
        const Buffer* dst,
        const std::span<SBufferCopy> regions
    )
    {
        EE_PROFILE_ZONE_SCOPED()

        const auto vk_Cmd = static_cast<const VulkanCommandBuffer*>(cmd);
        const auto vk_Dst = TryToGetVulkanBuffer(dst);

        EE_CORE_ASSERT(vk_Dst != VK_NULL_HANDLE, "Invalid destination buffer!")

        SBufferCopy defaultRegion = SBufferCopy::Default(this->GetSize());
        const auto copyRegions = regions.empty()
            ? std::span(&defaultRegion, 1)
            : regions;

        std::vector<VkBufferCopy> bufferCopies(copyRegions.size());

        std::ranges::transform(
            copyRegions,
            bufferCopies.begin(),
            Converters::GetBufferCopy
        );

        vkCmdCopyBuffer(
            vk_Cmd->GetVulkanCommandBuffer(),
            GetVulkanBuffer(),
            vk_Dst,
            bufferCopies.size(),
            bufferCopies.data()
        );
    }

    template <class Base>
    VulkanBaseBuffer<Base>::VulkanBaseBuffer(
        const GraphicsContext* context,
        const SBufferCreateInfo& info
    ) : Base(context, info)
    {
        EE_PROFILE_ZONE_SCOPED()
        m_GraphicsContext = static_cast<const VulkanGraphicsContext*>(context);
    }

    template <class Base>
    void VulkanBaseBuffer<Base>::CreateBuffer(const SBufferCreateInfo& info)
    {
        EE_PROFILE_ZONE_SCOPED()

        auto bufferInfo = Initializers::BufferCreateInfo(info);
        const auto allocInfo = Initializers::AllocationCreateInfo(info.AllocationInfo);

        // The transfer queue writes buffers that the graphics queue uses.
        const auto families = m_GraphicsContext->GetBufferQueueFamilies();
        if (families.size() > 1)
        {
            bufferInfo.sharingMode = VK_SHARING_MODE_CONCURRENT;
            bufferInfo.queueFamilyIndexCount = (uint32_t)families.size();
            bufferInfo.pQueueFamilyIndices = families.data();
        }

        VK_CHECK_RESULT(
            vmaCreateBuffer(
                m_GraphicsContext->GetAllocator(), &bufferInfo, &allocInfo, &m_Buffer,
                &m_Allocation, nullptr
            )
        );

        if (!this->m_DebugName.empty())
        {
            vmaSetAllocationName(
                m_GraphicsContext->GetAllocator(),
                m_Allocation,
                this->m_DebugName.c_str()
            );
        }
    }

    template <class Base>
    void VulkanBaseBuffer<Base>::InitBuffer(const SBuffer& buffer)
    {
        if (buffer.Data)
        {
            EE_PROFILE_ZONE_SCOPED_NAMED("Buffer Upload")
            EE_PROFILE_ZONE_VALUE((uint64_t)buffer.Size)

            // No GPU work knows the new buffer, so the transfer queue can write it.
            SBufferUpload upload;
            upload.Destination = this;
            upload.Data = { static_cast<const Byte*>(buffer.Data), buffer.Size };
            upload.IsDestinationUnusedByGPU = true;

            this->m_UploadSyncPoint = m_GraphicsContext->Upload(upload);

            // Create returns null for a buffer without storage.
            if (!this->m_UploadSyncPoint.IsValid())
                Destroy();
        }
        else
        {
            SBufferFill fill;
            fill.Destination = this;
            fill.IsDestinationUnusedByGPU = true;
            this->m_UploadSyncPoint = m_GraphicsContext->Upload(fill);
        }
    }

    template <class Base>
    void VulkanBaseBuffer<Base>::CreateDescriptorInfo()
    {
        m_DescriptorInfo = {};
        m_DescriptorInfo.buffer = m_Buffer;
        m_DescriptorInfo.offset = 0;
        m_DescriptorInfo.range = VK_WHOLE_SIZE;
    }

    /* VulkanDynamicBuffer */

    template <class Base>
    void* VulkanDynamicBuffer<Base>::Map()
    {
        EE_PROFILE_ZONE_SCOPED()

        if (!this->m_PersistentMapping)
        {
            VK_CHECK_RESULT(vmaMapMemory(
                this->m_GraphicsContext->GetAllocator(),
                this->m_Allocation,
                &this->m_PersistentMapping
            ));
        }

        return this->m_PersistentMapping;
    }

    template <class Base>
    void VulkanDynamicBuffer<Base>::Unmap()
    {
        EE_PROFILE_ZONE_SCOPED()
        vmaUnmapMemory(this->m_GraphicsContext->GetAllocator(), this->m_Allocation);
        this->m_PersistentMapping = nullptr;
    }

    template <class Base>
    VulkanDynamicBuffer<Base>::VulkanDynamicBuffer(
        const GraphicsContext* context,
        const SBufferCreateInfo& info
    ) : VulkanBaseBuffer<Base>(context, info)
    {
        EE_PROFILE_ZONE_SCOPED()
    }

    /* VulkanBuffer */

    VulkanBuffer::VulkanBuffer(const GraphicsContext* context, const SBufferCreateInfo& info)
        : VulkanBaseBuffer(context, info)
    {
        EE_PROFILE_ZONE_SCOPED()
        VulkanBuffer::CreateBuffer(info);
        VulkanBuffer::InitBuffer(info.Buffer);
        VulkanBuffer::CreateDescriptorInfo();
    }

    VulkanBuffer::~VulkanBuffer()
    {
        EE_PROFILE_ZONE_SCOPED()
        VulkanBuffer::Destroy();
    }

    /* VulkanStagingBuffer */

    VulkanStagingBuffer::VulkanStagingBuffer(
        const GraphicsContext* context,
        const size_t size,
        const void* data
    ) : VulkanStagingBuffer(context, CreateBufferInfo(size, data)) {}

    VulkanStagingBuffer::VulkanStagingBuffer(
        const GraphicsContext* context,
        const SBufferCreateInfo& info
    )
        : VulkanDynamicBuffer(context, info)
    {
        EE_PROFILE_ZONE_SCOPED()
        GraphicsStats::RecordStagingBuffer(info.Buffer.Size);
        VulkanStagingBuffer::CreateBuffer(info);
        VulkanStagingBuffer::InitBuffer(info.Buffer);
        VulkanStagingBuffer::CreateDescriptorInfo();
    }

    VulkanStagingBuffer::~VulkanStagingBuffer()
    {
        EE_PROFILE_ZONE_SCOPED()
        VulkanStagingBuffer::Destroy();
    }

    void VulkanStagingBuffer::InitBuffer(const SBuffer& buffer)
    {
        EE_PROFILE_ZONE_SCOPED()
        if (buffer.Data)
        {
            void* mapped = Map();
            Memory::Memcpy(mapped, buffer.Data, m_Size);
            Unmap();
        }
    }

    /* VulkanVertexBuffer */

    VulkanVertexBuffer::VulkanVertexBuffer(
        const GraphicsContext* context,
        const size_t size,
        const void* data
    ) : VulkanVertexBuffer(context, CreateBufferInfo(size, data)) {}

    VulkanVertexBuffer::VulkanVertexBuffer(
        const GraphicsContext* context,
        const SBufferCreateInfo& info
    )
        : VulkanBaseBuffer(context, info)
    {
        EE_PROFILE_ZONE_SCOPED()
        VulkanVertexBuffer::CreateBuffer(info);
        VulkanVertexBuffer::InitBuffer(info.Buffer);
        VulkanVertexBuffer::CreateDescriptorInfo();

        if (IsValid() && HasAnyFlags(info.Usage, EBufferUsage::ShaderDeviceAddress))
            CreateBufferAddress();
    }

    VulkanVertexBuffer::~VulkanVertexBuffer()
    {
        EE_PROFILE_ZONE_SCOPED()
        VulkanVertexBuffer::Destroy();
    }

    void VulkanVertexBuffer::CreateBufferAddress()
    {
        VkBufferDeviceAddressInfo addressInfo = {};
        addressInfo.sType = VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO;
        addressInfo.buffer = m_Buffer;

        m_Address = vkGetBufferDeviceAddress(m_GraphicsContext->GetDevice(), &addressInfo);
    }

    /* VulkanDynamicVertexBuffer */

    VulkanDynamicVertexBuffer::VulkanDynamicVertexBuffer(
        const GraphicsContext* context,
        const size_t size,
        const void* data
    ) : VulkanDynamicVertexBuffer(context, CreateBufferInfo(size, data)) {}

    VulkanDynamicVertexBuffer::VulkanDynamicVertexBuffer(
        const GraphicsContext* context,
        const SBufferCreateInfo& info
    ) : VulkanDynamicBuffer(context, info)
    {
        EE_PROFILE_ZONE_SCOPED()
        VulkanDynamicVertexBuffer::CreateBuffer(info);
        VulkanDynamicVertexBuffer::InitBuffer(info.Buffer);
        VulkanDynamicVertexBuffer::CreateDescriptorInfo();
        CreateBufferAddress();
    }

    VulkanDynamicVertexBuffer::~VulkanDynamicVertexBuffer()
    {
        EE_PROFILE_ZONE_SCOPED()
        if (m_PersistentMapping)
            VulkanDynamicBuffer::Unmap();
        VulkanDynamicVertexBuffer::Destroy();
    }

    void VulkanDynamicVertexBuffer::InitBuffer(const SBuffer& buffer)
    {
        EE_PROFILE_ZONE_SCOPED()

        m_PersistentMapping = Map();

        if (buffer.Data)
        {
            Memory::Memcpy(m_PersistentMapping, buffer.Data, m_Size);
        }
    }

    void VulkanDynamicVertexBuffer::CreateBufferAddress()
    {
        VkBufferDeviceAddressInfo addressInfo = {};
        addressInfo.sType = VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO;
        addressInfo.buffer = m_Buffer;

        m_Address = vkGetBufferDeviceAddress(m_GraphicsContext->GetDevice(), &addressInfo);
    }

    /* VulkanIndexBuffer */

    VulkanIndexBuffer::VulkanIndexBuffer(
        const GraphicsContext* context,
        const size_t size,
        const void* data,
        const EIndexType type
    ) : VulkanIndexBuffer(context, CreateBufferInfo(size, data), type) {}

    VulkanIndexBuffer::VulkanIndexBuffer(
        const GraphicsContext* context,
        const SBufferCreateInfo& info,
        const EIndexType type
    )
        : VulkanBaseBuffer(context, info)
    {
        EE_PROFILE_ZONE_SCOPED()
        VulkanIndexBuffer::CreateBuffer(info);
        VulkanIndexBuffer::InitBuffer(info.Buffer);
        VulkanIndexBuffer::CreateDescriptorInfo();
    }

    VulkanIndexBuffer::~VulkanIndexBuffer()
    {
        EE_PROFILE_ZONE_SCOPED()
        VulkanIndexBuffer::Destroy();
    }

    /* VulkanDynamicIndexBuffer */

    VulkanDynamicIndexBuffer::VulkanDynamicIndexBuffer(
        const GraphicsContext* context,
        const size_t size,
        const void* data,
        const EIndexType type
    ) : VulkanDynamicIndexBuffer(context, CreateBufferInfo(size, data), type) {}

    VulkanDynamicIndexBuffer::VulkanDynamicIndexBuffer(
        const GraphicsContext* context,
        const SBufferCreateInfo& info,
        const EIndexType type
    ) : VulkanDynamicBuffer(context, info)
    {
        EE_PROFILE_ZONE_SCOPED()
        VulkanDynamicIndexBuffer::CreateBuffer(info);
        VulkanDynamicIndexBuffer::InitBuffer(info.Buffer);
        VulkanDynamicIndexBuffer::CreateDescriptorInfo();
    }

    VulkanDynamicIndexBuffer::~VulkanDynamicIndexBuffer()
    {
        EE_PROFILE_ZONE_SCOPED()
        if (m_PersistentMapping)
            VulkanDynamicBuffer::Unmap();
        VulkanDynamicIndexBuffer::Destroy();
    }

    void VulkanDynamicIndexBuffer::InitBuffer(const SBuffer& buffer)
    {
        m_PersistentMapping = Map();

        if (buffer.Data)
        {
            Memory::Memcpy(m_PersistentMapping, buffer.Data, m_Size);
        }
    }

    /* VulkanStorageBuffer */

    VulkanStorageBuffer::VulkanStorageBuffer(
        const GraphicsContext* context,
        const size_t size,
        const void* data
    ) : VulkanStorageBuffer(context, CreateBufferInfo(size, data)) {}

    VulkanStorageBuffer::VulkanStorageBuffer(
        const GraphicsContext* context,
        const SBufferCreateInfo& info
    ) : VulkanBaseBuffer(context, info)
    {
        EE_PROFILE_ZONE_SCOPED()
        VulkanStorageBuffer::CreateBuffer(info);
        VulkanStorageBuffer::InitBuffer(info.Buffer);
        VulkanStorageBuffer::CreateDescriptorInfo();
    }

    VulkanStorageBuffer::~VulkanStorageBuffer()
    {
        EE_PROFILE_ZONE_SCOPED()
        VulkanStorageBuffer::Destroy();
    }

    /* VulkanDynamicStorageBuffer */

    VulkanDynamicStorageBuffer::VulkanDynamicStorageBuffer(
        const GraphicsContext* context,
        const size_t size,
        const void* data
    ) : VulkanDynamicStorageBuffer(context, CreateBufferInfo(size, data)) {}

    VulkanDynamicStorageBuffer::VulkanDynamicStorageBuffer(
        const GraphicsContext* context,
        const SBufferCreateInfo& info
    ) : VulkanDynamicBuffer(context, info)
    {
        EE_PROFILE_ZONE_SCOPED()
        VulkanDynamicStorageBuffer::CreateBuffer(info);
        VulkanDynamicStorageBuffer::InitBuffer(info.Buffer);
        VulkanDynamicStorageBuffer::CreateDescriptorInfo();
    }

    VulkanDynamicStorageBuffer::~VulkanDynamicStorageBuffer()
    {
        EE_PROFILE_ZONE_SCOPED()
        if (m_PersistentMapping)
            VulkanDynamicBuffer::Unmap();
        VulkanDynamicStorageBuffer::Destroy();
    }

    void VulkanDynamicStorageBuffer::InitBuffer(const SBuffer& buffer)
    {
        EE_PROFILE_ZONE_SCOPED()

        m_PersistentMapping = Map();

        if (buffer.Data)
        {
            Memory::Memcpy(m_PersistentMapping, buffer.Data, m_Size);
        }
    }

    /* VulkanUniformBuffer */

    VulkanUniformBuffer::VulkanUniformBuffer(
        const GraphicsContext* context,
        const size_t size,
        const void* data
    ) : VulkanUniformBuffer(context, CreateBufferInfo(size, data)) {}

    VulkanUniformBuffer::VulkanUniformBuffer(
        const GraphicsContext* context,
        const SBufferCreateInfo& info
    )
        : VulkanDynamicBuffer(context, info)
    {
        EE_PROFILE_ZONE_SCOPED()
        VulkanUniformBuffer::CreateBuffer(info);
        VulkanUniformBuffer::InitBuffer(info.Buffer);
        VulkanUniformBuffer::CreateDescriptorInfo();
    }

    VulkanUniformBuffer::~VulkanUniformBuffer()
    {
        EE_PROFILE_ZONE_SCOPED()
        VulkanUniformBuffer::Destroy();
    }

    void VulkanUniformBuffer::InitBuffer(const SBuffer& buffer)
    {
        EE_PROFILE_ZONE_SCOPED()
        if (buffer.Data)
        {
            void* mapped = Map();
            Memory::Memcpy(mapped, buffer.Data, m_Size);
            Unmap();
        }
    }
}
