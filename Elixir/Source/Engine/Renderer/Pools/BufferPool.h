#pragma once

#include <Engine/Graphics/Buffer.h>

namespace Elixir::Renderer
{
    /** @brief Describes a buffer of a pool. */
    struct SPooledBufferInfo
    {
        /** Size in bytes, a non-zero multiple of four. */
        size_t Size = 0;

        /** How the GPU can use the buffer. */
        EBufferUsage Usage = (EBufferUsage)0;

        /**
         * @brief Compares two descriptions.
         * @param other Description to compare with.
         */
        bool operator==(const SPooledBufferInfo& other) const
        {
            return Size == other.Size && Usage == other.Usage;
        }
    };

    /** @brief Keeps one buffer of a pool in use while its user holds a reference to it. */
    struct SPooledBuffer
    {
        /** Buffer that the pool created. */
        Ref<Buffer> Buffer;

        /** Description requested when the pool created the buffer. */
        SPooledBufferInfo Info;

        /** Pool frame of the last request that received the buffer. */
        uint64_t LastUsedFrame = 0;
    };

    /**
     * @brief Reuses GPU buffers whose contents are needed only for a short time.
     *
     * A buffer is available again once its user releases the SPooledBuffer. The next user can
     * receive it while the GPU still runs earlier work with it, so that user must record a
     * barrier that waits for the earlier work before the first access.
     *
     * @thread_safety Use this object and its buffers on the rendering thread. Destroy it
     * there, or after that thread stops.
     */
    class ELIXIR_API BufferPool
    {
      public:
        /** Number of frames that an unused buffer stays in the pool. */
        static constexpr uint64_t UNUSED_FRAMES = 3;

        /**
         * @brief Creates an empty pool.
         * @param context Graphics context that creates the buffers.
         */
        explicit BufferPool(const GraphicsContext& context);

        virtual ~BufferPool() = default;

        /**
         * @brief Starts a frame and releases the buffers that recent frames did not use.
         *
         * ResourcePools calls it once per frame.
         */
        void BeginFrame();

        /**
         * @brief Finds an available buffer or creates one in device-local memory.
         *
         * The contents of the buffer are undefined.
         *
         * @param info Description that the buffer must match.
         * @return The buffer, which is in use until the caller releases the reference, or null
         * when it cannot be created.
         */
        Ref<SPooledBuffer> Acquire(const SPooledBufferInfo& info);

        /** @brief Returns the number of buffers in the pool, including those in use. */
        size_t GetBufferCount() const { return m_Buffers.size(); }

        BufferPool(const BufferPool&) = delete;
        BufferPool& operator=(const BufferPool&) = delete;

      private:
        /**
         * @brief Allocates a buffer. Tests override it to run without a GPU.
         * @param info Description of the buffer.
         */
        virtual Ref<Buffer> CreateBuffer(const SPooledBufferInfo& info) const;

        const GraphicsContext& m_Context;
        std::vector<Ref<SPooledBuffer>> m_Buffers;
        uint64_t m_Frame = 0;
    };
}
