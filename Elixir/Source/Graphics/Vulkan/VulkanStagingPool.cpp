#include "epch.h"
#include "VulkanStagingPool.h"

#include <Engine/Core/Memory.h>
#include <Engine/Graphics/Buffer.h>
#include <Graphics/Vulkan/VulkanGraphicsContext.h>

namespace Elixir::Vulkan
{
    namespace
    {
        constexpr size_t MIN_CAPACITY = 64 * 1024;

        /** Requests above this size get a buffer of their exact size. */
        constexpr size_t MAX_ROUNDED_CAPACITY = 16ull * 1024 * 1024;
    }

    VulkanStagingPool::VulkanStagingPool(
        const VulkanGraphicsContext& context,
        const size_t maxIdleBytes
    ) : m_GraphicsContext(context),
        m_MaxIdleBytes(maxIdleBytes) {}

    Ref<StagingBuffer> VulkanStagingPool::Acquire(const std::span<const Byte> data)
    {
        EE_PROFILE_ZONE_SCOPED()
        EE_PROFILE_ZONE_VALUE((uint64_t)data.size())

        if (data.empty())
        {
            EE_CORE_ERROR("A staging buffer needs data to copy.")
            return nullptr;
        }

        const auto capacity = GetCapacity(data.size());

        Ref<StagingBuffer> buffer;
        {
            std::scoped_lock lock(m_Mutex);
            const auto found = m_Idle.find(capacity);
            if (found != m_Idle.end())
            {
                buffer = std::move(found->second);
                m_Idle.erase(found);
                m_IdleBytes -= capacity;
            }
        }

        if (!buffer)
            buffer = StagingBuffer::Create(&m_GraphicsContext, capacity, nullptr);

        if (!buffer || !buffer->IsValid())
        {
            EE_CORE_ERROR("Could not create a staging buffer of {} bytes.", capacity)
            return nullptr;
        }

        auto* mapped = buffer->Map();
        if (!mapped)
        {
            EE_CORE_ERROR("Could not map a staging buffer.")
            return nullptr;
        }

        Memory::Memcpy(mapped, data.data(), data.size());
        buffer->Unmap();

        return buffer;
    }

    void VulkanStagingPool::Recycle(Ref<StagingBuffer> buffer)
    {
        if (!buffer) return;

        const auto capacity = buffer->GetSize();
        {
            std::scoped_lock lock(m_Mutex);
            if (m_IdleBytes + capacity <= m_MaxIdleBytes)
            {
                m_Idle.emplace(capacity, std::move(buffer));
                m_IdleBytes += capacity;
                return;
            }
        }

        // Release the buffer outside the lock, because its release can queue a task.
        buffer.reset();
    }

    void VulkanStagingPool::Clear()
    {
        std::multimap<size_t, Ref<StagingBuffer>> idle;
        {
            std::scoped_lock lock(m_Mutex);
            idle.swap(m_Idle);
            m_IdleBytes = 0;
        }
    }

    size_t VulkanStagingPool::GetCapacity(const size_t size)
    {
        if (size > MAX_ROUNDED_CAPACITY)
            return size;

        return std::max(MIN_CAPACITY, std::bit_ceil(size));
    }
}
