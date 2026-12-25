#pragma once

#include <Engine/Core/Core.h>

namespace Elixir { class StagingBuffer; }

namespace Elixir::Vulkan
{
    class VulkanGraphicsContext;

    /**
     * @brief Reuses host-visible staging buffers between uploads.
     *
     * Buffers are grouped by capacity: a power of two of at least 64 KiB, or the exact size
     * for large uploads. Idle buffers are kept up to a memory limit. All functions are
     * thread-safe.
     */
    class VulkanStagingPool final
    {
      public:
        /** Idle bytes kept for reuse by default. */
        static constexpr size_t DEFAULT_MAX_IDLE_BYTES = 64ull * 1024 * 1024;

        /**
         * @brief Create an empty pool.
         * @param context Graphics context that creates the buffers; must outlive the pool.
         * @param maxIdleBytes Largest number of idle bytes kept for reuse.
         */
        explicit VulkanStagingPool(
            const VulkanGraphicsContext& context,
            size_t maxIdleBytes = DEFAULT_MAX_IDLE_BYTES
        );

        VulkanStagingPool(const VulkanStagingPool&) = delete;
        VulkanStagingPool& operator=(const VulkanStagingPool&) = delete;

        /**
         * @brief Get a staging buffer that holds a copy of the data.
         * @param data Bytes to copy into the buffer; must not be empty.
         * @return A buffer whose first bytes hold the data, or null when creation fails.
         */
        Ref<StagingBuffer> Acquire(std::span<const Byte> data);

        /**
         * @brief Return a buffer that no GPU work uses anymore.
         * @param buffer Buffer from Acquire; null is ignored.
         */
        void Recycle(Ref<StagingBuffer> buffer);

        /**
         * @brief Release every idle buffer.
         */
        void Clear();

      private:
        /**
         * @brief Get the capacity class of a request.
         * @param size Requested size in bytes.
         * @return The capacity of the buffer that serves the request.
         */
        static size_t GetCapacity(size_t size);

        const VulkanGraphicsContext& m_GraphicsContext;
        const size_t m_MaxIdleBytes;

        std::mutex m_Mutex;
        std::multimap<size_t, Ref<StagingBuffer>> m_Idle;
        size_t m_IdleBytes = 0;
    };
}
