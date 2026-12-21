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

namespace Elixir::Vulkan
{
    class VulkanCommandBuffer;
    class VulkanCommandPoolManager;
    class VulkanProfiler;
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

        /**
         * @brief Runs a resource-release task after submitted frames complete.
         *
         * During shutdown, the task waits until the rendering thread stops. After that, it runs
         * on the calling thread, or on the thread that is already running releases. Two tasks
         * never run at the same time.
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
        Ref<CommandBuffer> GetUploadCommandBuffer() const override;
        void EnqueueSecondaryCommandBuffer(const Ref<CommandBuffer>& cmd) const override;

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
        VkQueue GetGraphicsQueue() const { return m_GraphicsQueue; }
        uint32_t GetGraphicsQueueFamily() const { return m_GraphicsQueueFamily; }
        VkQueue GetTransferQueue() const { return m_TransferQueue; }
        uint32_t GetTransferQueueFamily() const { return m_TransferQueueFamily; }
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

        VkQueue m_GraphicsQueue;
        uint32_t m_GraphicsQueueFamily;

        VkQueue m_TransferQueue;
        uint32_t m_TransferQueueFamily;

        VmaAllocator m_Allocator;
        Ref<VulkanDescriptorPool> m_DescriptorPool;
        Ref<VulkanBindlessDescriptorPool> m_BindlessDescriptorPool;

        Scope<VulkanCommandPoolManager> m_CommandPoolManager;
        Scope<VulkanProfiler> m_Profiler;
        Ref<VulkanCommandBuffer> m_MainCommandBuffer;
        bool m_IsFrameRecording = false;

        std::vector<SFrameData> m_Frames;
        mutable DeferredReleaseQueue m_DeferredReleases{FRAMES};
        VkClearColorValue m_ClearColor;

        SDeletionQueue m_DeletionQueue;

        Executor* m_Executor;
        std::atomic<bool> m_AcceptingFrames{true};

        /** Protects render task admission and the releases held during shutdown. */
        mutable std::mutex m_RenderQueueMutex;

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
