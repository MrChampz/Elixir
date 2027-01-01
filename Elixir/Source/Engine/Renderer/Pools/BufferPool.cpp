#include "epch.h"
#include "BufferPool.h"

namespace Elixir::Renderer
{
    namespace
    {
        /**
         * @brief Checks whether no user holds a buffer of the pool.
         * @param buffer Buffer stored in the pool, which holds one reference to it.
         */
        bool IsAvailable(const Ref<SPooledBuffer>& buffer)
        {
            return buffer.use_count() == 1;
        }
    }

    BufferPool::BufferPool(const GraphicsContext& context)
      : m_Context(context) {}

    void BufferPool::BeginFrame()
    {
        ++m_Frame;

        std::erase_if(m_Buffers, [this](const Ref<SPooledBuffer>& buffer)
        {
            return IsAvailable(buffer) && m_Frame - buffer->LastUsedFrame > UNUSED_FRAMES;
        });
    }

    Ref<SPooledBuffer> BufferPool::Acquire(const SPooledBufferInfo& info)
    {
        if (info.Size == 0 || info.Size % sizeof(uint32_t) != 0)
        {
            EE_CORE_ERROR("A pooled buffer requires a size that is a multiple of four.")
            return nullptr;
        }

        for (const auto& pooled : m_Buffers)
        {
            if (!IsAvailable(pooled) || pooled->Info != info)
                continue;

            pooled->LastUsedFrame = m_Frame;
            return pooled;
        }

        auto buffer = CreateBuffer(info);

        if (!buffer || !buffer->IsValid())
            return nullptr;

        const auto pooled = CreateRef<SPooledBuffer>();
        pooled->Buffer = std::move(buffer);
        pooled->Info = info;
        pooled->LastUsedFrame = m_Frame;

        m_Buffers.push_back(pooled);
        return pooled;
    }

    Ref<Buffer> BufferPool::CreateBuffer(const SPooledBufferInfo& info) const
    {
        const SBufferCreateInfo createInfo{
            .Buffer = SBuffer(info.Size),

            // A transfer fills every new buffer with zeros.
            .Usage = info.Usage | EBufferUsage::TransferDst,
            .AllocationInfo = { .PreferredFlags = EMemoryProperty::DeviceLocal }
        };
        return Buffer::Create(&m_Context, createInfo);
    }
}
