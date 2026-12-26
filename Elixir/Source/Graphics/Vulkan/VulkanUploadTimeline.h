#pragma once

#include <Engine/Core/Core.h>

#include <vulkan/vulkan.h>

namespace Elixir::Vulkan
{
    /**
     * @brief Timeline semaphore of one upload lane and the values whose work failed.
     *
     * The GPU signals the value of each successful batch. The host signals the value of a
     * failed batch, so its waiters continue and can then ask whether it failed.
     *
     * Any thread can call its functions.
     */
    class ELIXIR_API VulkanUploadTimeline final
    {
      public:
        /** First value of the timeline, so a point with this value is always complete. */
        static constexpr uint64_t COMPLETED_VALUE = 1;

        /** First value that a batch can signal. */
        static constexpr uint64_t FIRST_VALUE = COMPLETED_VALUE + 1;

        /**
         * @brief Create the timeline semaphore.
         * @param device Device that owns the semaphore; must outlive this object.
         */
        explicit VulkanUploadTimeline(VkDevice device);

        /**
         * @brief Destroy the timeline semaphore.
         * @pre The GPU completed every submission that uses it, and no thread waits for it.
         */
        ~VulkanUploadTimeline();

        VulkanUploadTimeline(const VulkanUploadTimeline&) = delete;
        VulkanUploadTimeline& operator=(const VulkanUploadTimeline&) = delete;

        /**
         * @brief Read the current value.
         * @return The last value that the GPU or the host signaled, or zero on error.
         */
        uint64_t GetReachedValue() const;

        /**
         * @brief Block until the timeline reaches a value.
         * @param value Value to wait for.
         * @return True when the wait succeeded, even for failed work.
         */
        bool Wait(uint64_t value) const;

        /**
         * @brief Signal a value from the host after its submission failed.
         *
         * Blocks until the GPU completes the batches submitted before it, so the timeline
         * never passes work that is still running. Retries while memory is exhausted, because
         * a value that is never signaled would block its waiters forever.
         *
         * @param value Value that no submission will signal.
         */
        void Fail(uint64_t value);

        /**
         * @brief Tell whether the work of a value failed.
         * @param value Value to look up.
         * @return True when its submission failed.
         */
        bool IsFailed(uint64_t value) const;

        /**
         * @brief Tell whether the semaphore was created.
         * @return False when its creation failed; the timeline cannot be used then.
         */
        bool IsValid() const { return m_Semaphore != VK_NULL_HANDLE; }

        /**
         * @brief Get the timeline semaphore.
         * @return The semaphore, or a null handle when its creation failed.
         */
        VkSemaphore GetSemaphore() const { return m_Semaphore; }

      private:
        VkDevice m_Device;
        VkSemaphore m_Semaphore = VK_NULL_HANDLE;

        /** Protects the values whose submission failed. */
        mutable std::mutex m_FailedMutex;
        std::vector<uint64_t> m_FailedValues;
    };
}
