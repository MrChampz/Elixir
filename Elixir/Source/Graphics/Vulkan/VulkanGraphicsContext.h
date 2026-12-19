#pragma once

#include <Engine/Core/Window.h>
#include <Engine/Core/DeletionQueue.h>
#include <Engine/Core/Executor/Executor.h>
#include <Engine/Graphics/GraphicsContext.h>
#include <Graphics/Vulkan/Converters.h>
#include <Graphics/Vulkan/VulkanDescriptorPool.h>

#include <vulkan/vulkan.h>
#include <vk_mem_alloc.h>

namespace Elixir::Vulkan
{
    class VulkanCommandBuffer;
    class VulkanCommandPoolManager;
    using Elixir::GraphicsContext;

    struct SFrameData
    {
        VkSemaphore SwapchainSemaphore;
        VkFence RenderFence;

        SDeletionQueue DeletionQueue;

        std::atomic<bool> InUseByRenderThread{false};

        SFrameData() = default;
        SFrameData(const SFrameData&) = delete;
        SFrameData(SFrameData&& other) noexcept
            : SwapchainSemaphore(other.SwapchainSemaphore), RenderFence(other.RenderFence),
              DeletionQueue(std::move(other.DeletionQueue)),
              InUseByRenderThread(other.InUseByRenderThread.load())
        {
            other.SwapchainSemaphore = VK_NULL_HANDLE;
            other.RenderFence = VK_NULL_HANDLE;
        }

        SFrameData& operator=(const SFrameData&) = delete;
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
        bool DeferResourceRelease(std::function<void()> task) const override;
        bool IsRenderThread() const override;
        bool IsFrameRecording() const override { return m_IsFrameRecording; }
        void WaitForSubmittedFrames() const override;

        void SetClearColor(const glm::vec4& color) override;

        void Resize(Extent2D extent) override;

        Ref<CommandBuffer> GetSecondaryCommandBuffer() const override;
        Ref<CommandBuffer> GetUploadCommandBuffer() const override;
        void EnqueueSecondaryCommandBuffer(const Ref<CommandBuffer>& cmd) const override;

        void WaitDeviceIdle() const override;

        /**
         * @brief Defers native image destruction until every frame that can use it has
         * completed.
         */
        void RetireImage(VkImageView imageView, VkImage image, VmaAllocation allocation) const;

        /**
         * @brief Defers native buffer destruction until every frame that can use it has
         * completed.
         * @param buffer Native buffer to destroy; a null handle is ignored.
         * @param allocation Memory allocation owned by the buffer.
         */
        void RetireBuffer(VkBuffer buffer, VmaAllocation allocation) const;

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

        SSwapchainImage& GetCurrentSwapchainImage() { return m_SwapchainImages[m_CurrentSwapchainImageIndex]; }
        VkFormat GetSwapchainImageFormat() const { return m_SwapchainImageFormat; }
        VkExtent3D GetSwapchainVulkanExtent() const { return Converters::GetExtent3D(m_SwapchainExtent); }

      private:
        void InitVulkan();
        void InitAllocator();
        void InitSwapchain();
        void InitCommandPoolManager();
        void InitSyncStructures();
        void InitDescriptors();

        void CreateSwapchain(const Extent3D& extent);
        void DestroySwapchain();
        void RecreateSwapchain();

        void ClearImage(const Ref<Image>& image) override;
        void CreateRenderTargets() override;

        void ResetFrameUsageState();

        /**
         * @brief Releases a native resource after pending frames, even during shutdown.
         * @param release Task that destroys the native resource.
         */
        void RetireResource(const std::function<void()>& release) const;

        /**
         * @brief Runs a release task once every frame currently in use has completed.
         * @param release Task that releases a resource.
         */
        void ReleaseAfterPendingFrames(std::function<void()> release) const;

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
        Ref<VulkanCommandBuffer> m_MainCommandBuffer;
        bool m_IsFrameRecording = false;

        mutable std::vector<SFrameData> m_Frames;
        VkClearColorValue m_ClearColor;

        SDeletionQueue m_DeletionQueue;

        Executor* m_Executor;
        std::atomic<bool> m_AcceptingFrames{true};
        std::counting_semaphore<2> m_FrameSemaphore{2};
    };
}
