#pragma once

#include <Engine/Graphics/CommandBuffer.h>
#include <Graphics/Vulkan/VulkanGraphicsContext.h>

namespace Elixir::Vulkan
{
    class VulkanCommandPool
    {
      public:
        explicit VulkanCommandPool(
            const VulkanGraphicsContext* context,
            uint32_t queueFamily,
            bool transient
        );
        ~VulkanCommandPool();

        /**
         * @brief Get a command buffer, reused or newly created.
         * @param level Level of the command buffer.
         * @return A command buffer that is ready to begin.
         * @pre Call on the thread that owns this pool.
         */
        Ref<CommandBuffer> GetCommandBuffer(ECommandBufferLevel level);

        /**
         * @brief Make command buffers available again.
         *
         * The thread that owns this pool resets each one when it reuses it.
         *
         * @param commands Command buffers of this pool that the GPU completed.
         */
        void Recycle(const std::vector<Ref<CommandBuffer>>& commands);

        VkCommandPool GetVulkanCommandPool() const { return m_Pool; }

      protected:
        void CreateCommandPool();

        std::mutex m_Mutex;
        bool m_Transient = false;
        uint32_t m_QueueFamily = 0;
        VkCommandPool m_Pool = VK_NULL_HANDLE;

        std::vector<std::vector<Ref<CommandBuffer>>> m_RecycledCommands;

        const VulkanGraphicsContext* m_GraphicsContext;
    };

    using CommandBufferLookup = std::vector<std::pair<VulkanCommandPool*, std::vector<Ref<CommandBuffer>>>>;

    class VulkanCommandPoolManager
    {
      public:
        explicit VulkanCommandPoolManager(const VulkanGraphicsContext* context);
        ~VulkanCommandPoolManager();

        VulkanCommandPool* GetCommandPool();

        /**
         * @brief Get a command buffer from the pool of the calling thread.
         * @param level Level of the command buffer.
         * @return A command buffer that is ready to begin.
         */
        Ref<CommandBuffer> GetCommandBuffer(ECommandBufferLevel level);

        /**
         * Enqueue CommandBuffer to be recycled.
         * @param cmd CommandBuffer to be recycled.
         */
        void RecycleCommandBuffer(const Ref<CommandBuffer>& cmd);

        /**
         * Recycles pending command buffers.
         * Should be called after render fence signal.
         */
        void Recycle();

      protected:
        CommandBufferLookup CollectUsedForRecycle(
            const std::vector<Ref<CommandBuffer>>& used
        );

        uint32_t m_GraphicsQueueFamily = 0;
        uint32_t m_TransferQueueFamily = 0;

        std::mutex m_MapMutex;
        std::unordered_map<std::thread::id, Scope<VulkanCommandPool>> m_CommandPools;
        static thread_local VulkanCommandPool* s_ThreadPool;

        std::mutex m_UploadMutex;
        Scope<VulkanCommandPool> m_UploadPool;
        std::queue<std::pair<VkFence, Ref<CommandBuffer>>> m_UploadQueue;

        std::mutex m_CommandsMutex;

        /**
         * Collection of CommandBuffers queued for recycling.
         * The vector is indexed by frame index.
         */
        std::vector<std::vector<Ref<CommandBuffer>>> m_PendingRecycles;

        const VulkanGraphicsContext* m_GraphicsContext;
    };
}