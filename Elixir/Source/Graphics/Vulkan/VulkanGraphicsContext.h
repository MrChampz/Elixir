#pragma once

#include <condition_variable>
#include <mutex>

#include <Engine/Core/Window.h>
#include <Engine/Core/DeletionQueue.h>
#include <Engine/Core/Executor/Executor.h>
#include <Engine/Graphics/DeferredReleaseQueue.h>
#include <Engine/Graphics/GraphicsContext.h>
#include <Graphics/Vulkan/Converters.h>
#include <Graphics/Vulkan/VulkanDescriptorPool.h>

#include <vulkan/vulkan.h>
#include <vk_mem_alloc.h>

namespace vkb
{
    struct Device;
}

namespace Elixir::Vulkan
{
    class VulkanCommandBuffer;
    class VulkanCommandPoolManager;
    class VulkanProfiler;
    class VulkanUploadQueue;
    struct SGraphicsSubmitPrefix;
    using Elixir::GraphicsContext;

    struct SFrameData
    {
        VkSemaphore SwapchainSemaphore = VK_NULL_HANDLE;
        VkFence RenderFence = VK_NULL_HANDLE;
    };

    struct SSwapchainImage
    {
        VkImage Image = VK_NULL_HANDLE;
        VkImageView View = VK_NULL_HANDLE;
        VkSemaphore RenderSemaphore = VK_NULL_HANDLE;
    };

    class ELIXIR_API VulkanGraphicsContext final : public GraphicsContext
    {
      public:
        explicit VulkanGraphicsContext(EGraphicsAPI api, Executor* executor, const Window* window);
        ~VulkanGraphicsContext() override;

        void Init() override;
        void Shutdown() override;

        void ProcessEvent(Event& event) override;

        void RenderFrame(std::function<void()> callback) override;
        void DrainRenderQueue() override;
        bool EnqueueRenderTask(std::function<void()> task) const override;
        bool RunRenderTaskAndWait(std::function<void()> task) const override;

        bool Upload(std::function<void(const Ref<CommandBuffer>&)> record) const override;
        SSyncPoint Upload(const SBufferUpload& upload) const override;
        SSyncPoint Upload(const SBufferFill& fill) const override;
        SSyncPoint Upload(const SImageUpload& upload) const override;
        bool IsComplete(SSyncPoint point) const override;
        bool Wait(SSyncPoint point) const override;

        /**
         * @brief Runs a resource-release task after submitted frames complete.
         *
         * The task also waits for every upload published before the call. During shutdown,
         * the task waits until the rendering thread stops. After that, it runs on the calling
         * thread, or on the thread that is already running releases. Two tasks never run at
         * the same time.
         *
         * @param task Resource-release task.
         * @return False only when the task is empty.
         */
        bool DeferResourceRelease(std::function<void()> task) const override;

        bool IsRenderThread() const override;
        bool IsFrameRecording() const override { return m_IsFrameRecording; }
        void WaitForSubmittedFrames() const override;

        void SetClearColor(const glm::vec4& color) override;

        void Resize(Extent2D extent) override;

        Ref<CommandBuffer> GetSecondaryCommandBuffer(
            std::string_view name = {}
        ) const override;

        /**
         * @brief Get a primary command buffer for work submitted outside a frame.
         *
         * Use Upload() from other threads. CommandBuffer::Flush() submits this command buffer
         * and is only valid on the rendering thread.
         *
         * @return A primary command buffer that belongs to the calling thread.
         */
        Ref<CommandBuffer> GetPrimaryCommandBuffer() const;

        void EnqueueSecondaryCommandBuffer(const Ref<CommandBuffer>& cmd) const override;

        void ExecuteSecondaryCommandBuffers() const override;
        Ref<CommandBuffer> GetFrameCommandBuffer() const override;

        /**
         * @brief Checks whether a command buffer is the primary one of the current frame.
         * @param cmd Command buffer to check.
         * @return False on any thread other than the rendering thread.
         */
        bool IsFrameCommandBuffer(const VulkanCommandBuffer* cmd) const;

        void WaitDeviceIdle() const override;

        Extent3D GetSwapchainExtent() const override { return m_SwapchainExtent;}

        /** @brief Get the device limit for one storage-buffer descriptor range. */
        uint64_t GetMaxStorageBufferRange() const override
        {
            return m_GPUProperties.limits.maxStorageBufferRange;
        }

        /** @brief Get the device limit for one constant-buffer descriptor range. */
        uint64_t GetMaxConstantBufferRange() const
        {
            return m_GPUProperties.limits.maxUniformBufferRange;
        }

        /** @brief Get the device limits for compute workgroup counts along X, Y, and Z. */
        glm::uvec3 GetMaxComputeWorkGroupCount() const override
        {
            const auto& counts = m_GPUProperties.limits.maxComputeWorkGroupCount;
            return { counts[0], counts[1], counts[2] };
        }

        SFrameData& GetCurrentFrame() { return m_Frames[GetFrameIndex()]; }

        VkInstance GetInstance() const { return m_Instance; }
        VkPhysicalDevice GetGPU() const { return m_GPU; }
        VkDevice GetDevice() const { return m_Device; }

        /**
         * @brief Get the queue that submits and presents frames.
         * @return The graphics queue; only the rendering thread can submit to it.
         */
        VkQueue GetGraphicsQueue() const { return m_GraphicsQueue; }

        uint32_t GetGraphicsQueueFamily() const { return m_GraphicsQueueFamily; }

        /**
         * @brief Get the queue that runs transfer uploads.
         *
         * Without a transfer family other than the graphics family, or when the
         * EE_DISABLE_TRANSFER_QUEUE environment variable is 1, this is the graphics queue.
         *
         * @return The transfer queue; lock GetQueueMutex(EQueueType::Transfer) to use it.
         */
        VkQueue GetTransferQueue() const { return m_TransferQueue; }

        uint32_t GetTransferQueueFamily() const { return m_TransferQueueFamily; }

        /**
         * @brief Get the mutex that guards a queue.
         *
         * Lock it around every submission, presentation, and wait on the queue. A queue
         * shared by several types has one mutex.
         *
         * @param queue Type of the queue.
         * @return The mutex of that queue.
         */
        std::mutex& GetQueueMutex(EQueueType queue) const;

        /**
         * @brief Get the queue families that share every buffer.
         * @return One family, or the graphics and transfer families when they differ.
         */
        std::span<const uint32_t> GetBufferQueueFamilies() const
        {
            return m_BufferQueueFamilies;
        }

        /**
         * @brief Submit commands to the graphics queue after the pending upload work.
         *
         * Run the image acquires of the prefix first and wait for its transfer value. If the
         * submission fails, the next one runs those acquires.
         *
         * @param prefix Result of VulkanUploadQueue::PrepareGraphicsSubmit.
         * @param commands Primary command buffers to run after the prefix.
         * @param waits Other semaphores to wait for.
         * @param signals Semaphores to signal.
         * @param fence Fence to signal, or a null handle.
         * @return The result of the submission.
         */
        VkResult SubmitToGraphicsQueue(
            const SGraphicsSubmitPrefix& prefix,
            std::span<const VkCommandBuffer> commands,
            std::span<const VkSemaphoreSubmitInfo> waits,
            std::span<const VkSemaphoreSubmitInfo> signals,
            VkFence fence
        ) const;

        /**
         * @brief Submit one command buffer to the graphics queue and wait for the GPU.
         * @param command Ended primary command buffer.
         * @return True when the submission and the wait succeed.
         * @pre Call on the rendering thread.
         */
        bool SubmitGraphicsAndWait(VkCommandBuffer command) const;

        /**
         * @brief Get the upload queue.
         * @return The queue, or null before Init and after Shutdown.
         */
        VulkanUploadQueue* GetUploadQueue() const { return m_UploadQueue.get(); }

        VmaAllocator GetAllocator() const { return m_Allocator; }
        Ref<VulkanDescriptorPool> GetDescriptorPool() const { return m_DescriptorPool; }
        Ref<VulkanBindlessDescriptorPool> GetBindlessDescriptorPool() const { return m_BindlessDescriptorPool; }

        /**
         * @brief Get the GPU profiler of the graphics queue.
         * @return The profiler, or null before Init and after Shutdown.
         */
        VulkanProfiler* GetProfiler() const { return m_Profiler.get(); }

        SSwapchainImage& GetCurrentSwapchainImage() { return m_SwapchainImages[m_CurrentSwapchainImageIndex]; }
        VkFormat GetSwapchainImageFormat() const { return m_SwapchainImageFormat; }
        VkExtent3D GetSwapchainVulkanExtent() const { return Converters::GetExtent3D(m_SwapchainExtent); }

      private:
        /**
         * @brief Runs the held releases until none remain.
         * @pre The caller set m_IsRunningReleases and does not hold m_RenderQueueMutex.
         */
        void RunHeldReleases() const;

        /** @brief Pass on the releases whose uploads completed, on the rendering thread. */
        void ReleaseReachedResources() const;

        /**
         * @brief Pick the queue family for transfer uploads.
         * @param device Device whose queue families are considered.
         * @return A family other than the graphics family, or the graphics family.
         */
        uint32_t SelectTransferQueueFamily(const vkb::Device& device) const;

        void InitVulkan();
        void InitAllocator();
        void InitSwapchain();
        void InitCommandPoolManager();
        void InitSyncStructures();
        void InitDescriptors();

        /** @brief Create the GPU profiler for the graphics queue. */
        void InitProfiler();

        void CreateSwapchain(const Extent3D& extent);
        void DestroySwapchain();
        void RecreateSwapchain();

        void ClearImage(const Ref<Image>& image) override;
        void CreateRenderTargets() override;

        bool Prepare();
        void Submit();
        void Present();

        bool m_IsInitialized = false;

#ifdef EE_DEBUG
        bool m_UseValidationLayers = true;
#else
        bool m_UseValidationLayers = false;
#endif

        VkInstance m_Instance;
        VkDebugUtilsMessengerEXT m_DebugMessenger;
        VkPhysicalDevice m_GPU;
        VkPhysicalDeviceProperties m_GPUProperties;
        VkDevice m_Device;
        VkSurfaceKHR m_Surface;

        VkSwapchainKHR m_Swapchain;
        VkFormat m_SwapchainImageFormat;
        Extent3D m_SwapchainExtent;
        std::vector<SSwapchainImage> m_SwapchainImages;
        uint32_t m_CurrentSwapchainImageIndex = 0;
        bool m_SwapchainRecreateRequested = false;

        std::vector<uint32_t> m_BufferQueueFamilies;

        VkQueue m_GraphicsQueue;
        uint32_t m_GraphicsQueueFamily;
        mutable std::mutex m_GraphicsQueueMutex;

        VkQueue m_TransferQueue;
        uint32_t m_TransferQueueFamily;
        mutable std::mutex m_TransferQueueMutex;

        VmaAllocator m_Allocator;
        Ref<VulkanDescriptorPool> m_DescriptorPool;
        Ref<VulkanBindlessDescriptorPool> m_BindlessDescriptorPool;

        Scope<VulkanCommandPoolManager> m_CommandPoolManager;
        Scope<VulkanProfiler> m_Profiler;
        Scope<VulkanUploadQueue> m_UploadQueue;
        Ref<VulkanCommandBuffer> m_FrameCommandBuffer;
        bool m_IsFrameRecording = false;

        std::vector<SFrameData> m_Frames;
        mutable DeferredReleaseQueue m_DeferredReleases{FRAMES};
        VkClearColorValue m_ClearColor;

        SDeletionQueue m_DeletionQueue;

        Executor* m_Executor;
        std::atomic<bool> m_AcceptingFrames{true};

        /** Protects render task admission and the releases held during shutdown. */
        mutable std::mutex m_RenderQueueMutex;

        /** Release that waits for uploads before the frames that use the resource. */
        struct SSyncPointRelease
        {
            SSyncPoint Graphics;
            SSyncPoint Transfer;
            std::function<void()> Task;
        };

        /** Releases whose uploads run; used only by the rendering thread. */
        mutable std::vector<SSyncPointRelease> m_SyncPointReleases;

        /** Releases requested after the queue closed that have not started yet. */
        mutable std::vector<std::function<void()>> m_HeldReleases;
        bool m_IsRenderQueueDrained = false;

        /** True while one thread runs the held releases. Other threads only add to them. */
        mutable bool m_IsRunningReleases = false;
        mutable std::condition_variable m_ReleasesCompleted;

        /** Render tasks that EnqueueRenderTask accepted and that have not started yet. */
        mutable std::atomic<uint32_t> m_RenderQueueDepth{0};

        std::counting_semaphore<2> m_FrameSemaphore{2};
    };
}
