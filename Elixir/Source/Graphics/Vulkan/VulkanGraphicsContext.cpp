#include "epch.h"
#include "VulkanGraphicsContext.h"

#include <Engine/Graphics/ImagePool.h>
#include <Engine/Instrumentation/GraphicsStats.h>

#include <Graphics/SpirV/SpirVShaderBackend.h>
#include <Graphics/Vulkan/VulkanCommandBuffer.h>
#include <Graphics/Vulkan/VulkanCommandPool.h>
#include <Graphics/Vulkan/VulkanImage.h>
#include <Graphics/Vulkan/VulkanProfiler.h>
#include <Graphics/Vulkan/VulkanUploadQueue.h>
#include <Graphics/Vulkan/Converters.h>
#include <Graphics/Vulkan/Utils.h>

#include <VkBootstrap.h>

#define VMA_IMPLEMENTATION
#include <vk_mem_alloc.h>

#include <GLFW/glfw3.h>

#include <chrono>
#include <fstream>
#include <future>

namespace Elixir
{
    using namespace Vulkan;
    using namespace Vulkan::Converters;
    using namespace SpirV;

    namespace
    {
        thread_local const VulkanGraphicsContext* s_RenderThreadContext = nullptr;

        class SRenderThreadScope
        {
        public:
            explicit SRenderThreadScope(const VulkanGraphicsContext* context)
                : m_PreviousContext(s_RenderThreadContext)
            {
                s_RenderThreadContext = context;
            }

            ~SRenderThreadScope()
            {
                s_RenderThreadContext = m_PreviousContext;
            }

        private:
            const VulkanGraphicsContext* m_PreviousContext;
        };

        template <typename T>
        void LogError(vkb::Result<T> result, std::string preMessage = "")
        {
            if (!result)
            {
                const auto message = preMessage + result.error().message();
                EE_CORE_FATAL(message)
            }
        }

        void DumpAllocatorStats(
            const VmaAllocator allocator,
            const std::string& filename = "AllocatorStats.json"
        )
        {
            std::ofstream statsFile(filename);
            if (statsFile.is_open())
            {
                char* stats;
                vmaBuildStatsString(allocator, &stats, VK_TRUE);
                statsFile << stats;

                vmaFreeStatsString(allocator, stats);
                statsFile.close();

                EE_CORE_INFO("Allocator stats dumped to {0}.", filename);
            }
        }
    }

    /* VulkanGraphicsContext */

    VulkanGraphicsContext::VulkanGraphicsContext(
        const EGraphicsAPI api,
        Executor* executor,
        const Window* window
    ) : GraphicsContext(api, window),
        m_Executor(executor)
    {
        EE_PROFILE_ZONE_SCOPED()
        EE_CORE_ASSERT(executor, "Invalid executor!")
        EE_CORE_ASSERT(window, "Invalid window!")

        m_ShaderBackend = CreateScope<SpirVShaderBackend>();
    }

    VulkanGraphicsContext::~VulkanGraphicsContext()
    {
        EE_PROFILE_ZONE_SCOPED()
        Shutdown();
    }

    void VulkanGraphicsContext::Init()
    {
        EE_PROFILE_ZONE_SCOPED()

        InitVulkan();
        InitAllocator();
        InitSwapchain();
        InitCommandPoolManager();
        InitSyncStructures();
        InitDescriptors();
        InitProfiler();
        CreateRenderTargets();

        m_ImagePool = CreateScope<ImagePool>(*this);

        SetClearColor({ 0.0f, 0.0f, 0.0f, 1.0f });

        EE_CORE_INFO("Vulkan Renderer:")
		EE_CORE_INFO("  Vendor: {0}", DeviceUtils::GetVendorName(m_GPUProperties.vendorID));
		EE_CORE_INFO("  Renderer: {0}", std::string_view{ m_GPUProperties.deviceName })
		EE_CORE_INFO("  Version: {0}", DeviceUtils::GetApiVersion(m_GPUProperties.apiVersion));

        m_IsInitialized = true;
    }

    void VulkanGraphicsContext::Shutdown()
    {
        EE_PROFILE_ZONE_SCOPED()

        if (m_IsInitialized)
        {
            DrainRenderQueue();

            // The queue is idle after the drain, and the device still exists.
            m_Profiler.reset();

            m_UploadQueue.reset();
            m_CommandPoolManager.reset();

            m_ImagePool.reset();
            m_RenderTarget.reset();
            m_DepthStencilRenderTarget.reset();

            m_DescriptorPool.reset();
            m_BindlessDescriptorPool.reset();

            DumpAllocatorStats(m_Allocator);
            m_DeletionQueue.Flush();

            DestroySwapchain();

            for (int i = 0; i < m_FramesInFlight; i++)
            {
                vkDestroyFence(m_Device, m_Frames[i].RenderFence, nullptr);
                vkDestroySemaphore(m_Device, m_Frames[i].SwapchainSemaphore, nullptr);
            }

            vkDestroyDevice(m_Device, nullptr);

            vkb::destroy_debug_utils_messenger(m_Instance, m_DebugMessenger);
            vkDestroySurfaceKHR(m_Instance, m_Surface, nullptr);
            vkDestroyInstance(m_Instance, nullptr);

            m_IsInitialized = false;
        }
    }

    void VulkanGraphicsContext::ProcessEvent(Event&)
    {
        // Framebuffer resize work is queued by Application and runs on the rendering thread.
    }

    void VulkanGraphicsContext::RenderFrame(std::function<void()> callback)
    {
        EE_PROFILE_ZONE_SCOPED()

        // Don't accept new frames during shutdown
        if (!m_AcceptingFrames.load())
            return;

        m_FrameSemaphore.acquire();

        const bool success = EnqueueRenderTask([this, callback]()
        {
            // Submit before the frame so waiting threads do not depend on later frames.
            m_UploadQueue->SubmitPending();
            ReleaseReachedResources();

            if (!Prepare())
            {
                m_FrameSemaphore.release();
                return;
            }

            if (callback)
                callback();

            Submit();
            Present();

            m_FrameSemaphore.release();
        });

        if (!success)
        {
            m_FrameSemaphore.release();
        }
    }

    void VulkanGraphicsContext::DrainRenderQueue()
    {
        EE_PROFILE_ZONE_SCOPED()

        if (!m_IsInitialized)
            return;

        {
            // Tasks accepted before this point are already queued, so the pool runs them.
            std::scoped_lock lock(m_RenderQueueMutex);
            m_AcceptingFrames = false;
        }

        m_Executor->ShutdownRenderPool();

        // Stop the transfer thread before the device goes idle, so no work follows.
        m_UploadQueue->Shutdown();
        WaitDeviceIdle();
        m_UploadQueue->ReleaseAfterIdle();

        for (auto& release : std::exchange(m_SyncPointReleases, {}))
            m_DeferredReleases.Release(std::move(release.Task));

        m_DeferredReleases.FlushAllFrames();

        {
            // Another thread can still be running releases when the queue is drained again.
            std::unique_lock lock(m_RenderQueueMutex);
            while (m_IsRunningReleases)
                m_ReleasesCompleted.wait(lock);

            m_IsRenderQueueDrained = true;
            m_IsRunningReleases = true;
        }

        RunHeldReleases();
    }

    void VulkanGraphicsContext::RunHeldReleases() const
    {
        std::unique_lock lock(m_RenderQueueMutex);
        while (!m_HeldReleases.empty())
        {
            std::vector<std::function<void()>> releases;
            releases.swap(m_HeldReleases);

            // Releases can request other releases, so run and destroy them without the lock.
            lock.unlock();
            for (const auto& release : releases)
                release();
            releases.clear();
            lock.lock();
        }

        m_IsRunningReleases = false;
        m_ReleasesCompleted.notify_all();
    }

    bool VulkanGraphicsContext::EnqueueRenderTask(std::function<void()> task) const
    {
        if (!task)
            return false;

        std::scoped_lock lock(m_RenderQueueMutex);
        if (!m_AcceptingFrames.load())
            return false;

        const auto depth = m_RenderQueueDepth.fetch_add(1, std::memory_order_relaxed) + 1;
        GraphicsStats::RecordRenderQueueDepth(depth);

        m_Executor->Enqueue(EThreadName::Rendering, [this, task = std::move(task)]()
        {
            m_RenderQueueDepth.fetch_sub(1, std::memory_order_relaxed);
            SRenderThreadScope scope(this);
            task();
        });
        return true;
    }

    bool VulkanGraphicsContext::RunRenderTaskAndWait(std::function<void()> task) const
    {
        if (!task)
            return false;

        if (IsRenderThread())
        {
            task();
            return true;
        }

        const auto completion = CreateRef<std::promise<void>>();
        auto result = completion->get_future();
        if (!EnqueueRenderTask([task = std::move(task), completion]() mutable
        {
            try
            {
                task();
                completion->set_value();
            }
            catch (...)
            {
                completion->set_exception(std::current_exception());
            }
        }))
        {
            return false;
        }

        result.get();
        return true;
    }

    bool VulkanGraphicsContext::Upload(
        std::function<void(const Ref<CommandBuffer>&)> record
    ) const
    {
        if (!m_UploadQueue)
        {
            EE_CORE_ERROR("Could not upload because the graphics context is not initialized.")
            return false;
        }

        return m_UploadQueue->Upload(std::move(record));
    }

    SSyncPoint VulkanGraphicsContext::Upload(const SBufferUpload& upload) const
    {
        if (!m_UploadQueue)
        {
            EE_CORE_ERROR("Could not upload because the graphics context is not initialized.")
            return {};
        }

        return m_UploadQueue->Upload(upload);
    }

    SSyncPoint VulkanGraphicsContext::Upload(const SBufferFill& fill) const
    {
        if (!m_UploadQueue)
        {
            EE_CORE_ERROR("Could not upload because the graphics context is not initialized.")
            return {};
        }

        return m_UploadQueue->Upload(fill);
    }

    SSyncPoint VulkanGraphicsContext::Upload(const SImageUpload& upload) const
    {
        if (!m_UploadQueue)
        {
            EE_CORE_ERROR("Could not upload because the graphics context is not initialized.")
            return {};
        }

        return m_UploadQueue->Upload(upload);
    }

    bool VulkanGraphicsContext::IsComplete(const SSyncPoint point) const
    {
        return m_UploadQueue && m_UploadQueue->IsComplete(point);
    }

    bool VulkanGraphicsContext::Wait(const SSyncPoint point) const
    {
        return m_UploadQueue && m_UploadQueue->Wait(point);
    }

    bool VulkanGraphicsContext::DeferResourceRelease(std::function<void()> task) const
    {
        if (!task) return false;

        // Uploads published before this call can still write the resource.
        SUploadSyncPoints syncPoints;
        if (m_UploadQueue)
            syncPoints = m_UploadQueue->GetLastPublishedSyncPoints();

        const auto release = [this, syncPoints](std::function<void()> releaseTask)
        {
            if (!m_UploadQueue || m_UploadQueue->IsReached(syncPoints))
            {
                m_DeferredReleases.Release(std::move(releaseTask));
                return;
            }

            m_SyncPointReleases.push_back({
                .Graphics = syncPoints.Graphics,
                .Transfer = syncPoints.Transfer,
                .Task = std::move(releaseTask),
            });
        };

        if (IsRenderThread())
        {
            release(std::move(task));
            return true;
        }

        const auto enqueued = EnqueueRenderTask([release, task]()
        {
            release(task);
        });

        if (enqueued) return true;

        {
            std::scoped_lock lock(m_RenderQueueMutex);
            m_HeldReleases.push_back(std::move(task));

            // The queue closes before its last frames complete, so hold the task until then.
            // Releases can share state, so only one thread runs them at a time.
            if (!m_IsRenderQueueDrained || m_IsRunningReleases)
                return true;

            m_IsRunningReleases = true;
        }

        RunHeldReleases();
        return true;
    }

    bool VulkanGraphicsContext::IsRenderThread() const
    {
        return s_RenderThreadContext == this;
    }

    void VulkanGraphicsContext::SetClearColor(const glm::vec4& color)
    {
        EE_PROFILE_ZONE_SCOPED()
        m_ClearColor = {{ color.r, color.g, color.b, color.a }};
    }

    void VulkanGraphicsContext::Resize(const Extent2D extent)
    {
        EE_PROFILE_ZONE_SCOPED()
        if (extent.Width <= 0 || extent.Height <= 0) return;

        m_SwapchainExtent = extent;
        m_SwapchainRecreateRequested = true;

        m_RenderTarget->Resize(extent);
        m_DepthStencilRenderTarget->Resize(extent);
    }

    Ref<CommandBuffer> VulkanGraphicsContext::GetSecondaryCommandBuffer(
        const std::string_view name
    ) const
    {
        return m_CommandPoolManager->GetSecondaryCommandBuffer(name);
    }

    Ref<CommandBuffer> VulkanGraphicsContext::GetPrimaryCommandBuffer() const
    {
        return m_CommandPoolManager->GetPrimaryCommandBuffer();
    }

    void VulkanGraphicsContext::EnqueueSecondaryCommandBuffer(const Ref<CommandBuffer>& cmd) const
    {
        m_CommandPoolManager->EnqueueSecondaryCommandBuffer(cmd);
    }

    void VulkanGraphicsContext::ExecuteSecondaryCommandBuffers() const
    {
        const auto cmd = GetFrameCommandBuffer();
        if (!cmd) return;

        m_CommandPoolManager->FlushSecondaryCommandBuffers(cmd);
    }

    Ref<CommandBuffer> VulkanGraphicsContext::GetFrameCommandBuffer() const
    {
        if (!IsRenderThread() || !m_IsFrameRecording)
        {
            EE_CORE_ERROR("The frame command buffer is only available while a frame records.")
            return nullptr;
        }

        return m_FrameCommandBuffer;
    }

    bool VulkanGraphicsContext::IsFrameCommandBuffer(const VulkanCommandBuffer* cmd) const
    {
        return IsRenderThread() && m_IsFrameRecording && m_FrameCommandBuffer.get() == cmd;
    }

    void VulkanGraphicsContext::WaitDeviceIdle() const
    {
        EE_PROFILE_ZONE_SCOPED()
        std::scoped_lock lock(m_GraphicsQueueMutex, m_TransferQueueMutex);
        VK_CHECK_RESULT(vkDeviceWaitIdle(m_Device));
    }

    std::mutex& VulkanGraphicsContext::GetQueueMutex(const EQueueType queue) const
    {
        if (queue == EQueueType::Transfer && m_TransferQueue != m_GraphicsQueue)
            return m_TransferQueueMutex;

        return m_GraphicsQueueMutex;
    }

    VkResult VulkanGraphicsContext::SubmitToGraphicsQueue(
        const SGraphicsSubmitPrefix& prefix,
        const std::span<const VkCommandBuffer> commands,
        const std::span<const VkSemaphoreSubmitInfo> waits,
        const std::span<const VkSemaphoreSubmitInfo> signals,
        const VkFence fence
    ) const
    {
        EE_PROFILE_ZONE_SCOPED()

        std::vector<VkCommandBufferSubmitInfo> commandInfos;
        commandInfos.reserve(commands.size() + 1);

        const auto addCommand = [&commandInfos](const VkCommandBuffer command)
        {
            VkCommandBufferSubmitInfo info = {};
            info.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO;
            info.commandBuffer = command;

            commandInfos.push_back(info);
        };

        if (prefix.Acquires)
        {
            const auto acquires = std::static_pointer_cast<VulkanCommandBuffer>(
                prefix.Acquires
            );
            addCommand(acquires->GetVulkanCommandBuffer());
        }

        for (const auto command : commands)
            addCommand(command);

        std::vector waitInfos(waits.begin(), waits.end());

        if (prefix.TransferValue != 0)
        {
            VkSemaphoreSubmitInfo transferWait = {};
            transferWait.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO;
            transferWait.semaphore = m_UploadQueue->GetSemaphore(EQueueType::Transfer);
            transferWait.value = prefix.TransferValue;
            transferWait.stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;

            waitInfos.push_back(transferWait);
        }

        VkSubmitInfo2 submitInfo = {};
        submitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2;
        submitInfo.waitSemaphoreInfoCount = static_cast<uint32_t>(waitInfos.size());
        submitInfo.pWaitSemaphoreInfos = waitInfos.data();
        submitInfo.commandBufferInfoCount = static_cast<uint32_t>(commandInfos.size());
        submitInfo.pCommandBufferInfos = commandInfos.data();
        submitInfo.signalSemaphoreInfoCount = static_cast<uint32_t>(signals.size());
        submitInfo.pSignalSemaphoreInfos = signals.data();

        VkResult result;
        {
            std::scoped_lock lock(GetQueueMutex(EQueueType::Graphics));
            result = vkQueueSubmit2(m_GraphicsQueue, 1, &submitInfo, fence);
        }

        // The images still belong to the transfer queue, so a later submission acquires them.
        if (result != VK_SUCCESS)
            m_UploadQueue->RestoreAcquires();

        return result;
    }

    bool VulkanGraphicsContext::SubmitGraphicsAndWait(const VkCommandBuffer command) const
    {
        EE_PROFILE_ZONE_SCOPED()
        EE_CORE_ASSERT(IsRenderThread(), "Only the rendering thread can submit graphics work.")

        VkFenceCreateInfo fenceInfo = {};
        fenceInfo.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;

        VkFence fence = VK_NULL_HANDLE;
        const auto fenceResult = vkCreateFence(m_Device, &fenceInfo, nullptr, &fence);
        if (fenceResult != VK_SUCCESS)
        {
            EE_CORE_ERROR("Upload fence failed: {0}.", Utils::GetErrorString(fenceResult))
            return false;
        }

        const auto prefix = m_UploadQueue->PrepareGraphicsSubmit();
        const auto submitResult = SubmitToGraphicsQueue(
            prefix,
            { &command, 1 },
            {},
            {},
            fence
        );

        bool completed = submitResult == VK_SUCCESS;
        if (completed)
        {
            GraphicsStats::RecordUploadSubmit();

            EE_PROFILE_ZONE_SCOPED_NAMED("Wait Upload Fence")
            const auto start = std::chrono::steady_clock::now();
            const auto waitResult = vkWaitForFences(m_Device, 1, &fence, VK_TRUE, UINT64_MAX);
            GraphicsStats::RecordUploadFenceWait(std::chrono::steady_clock::now() - start);

            completed = waitResult == VK_SUCCESS;
            if (!completed)
                EE_CORE_ERROR("Upload wait failed: {0}.", Utils::GetErrorString(waitResult))
        }
        else
        {
            EE_CORE_ERROR("Upload submit failed: {0}.", Utils::GetErrorString(submitResult))
        }

        vkDestroyFence(m_Device, fence, nullptr);

        // A failed submission never runs the acquires, so they can be reused as well.
        m_UploadQueue->RecycleCommand(prefix.Acquires);

        return completed;
    }

    void VulkanGraphicsContext::ReleaseReachedResources() const
    {
        if (m_SyncPointReleases.empty() || !m_UploadQueue)
            return;

        std::vector<std::function<void()>> reached;
        std::erase_if(m_SyncPointReleases, [this, &reached](SSyncPointRelease& release)
        {
            const SUploadSyncPoints syncPoints = {
                .Graphics = release.Graphics,
                .Transfer = release.Transfer,
            };

            if (!m_UploadQueue->IsReached(syncPoints))
                return false;

            reached.push_back(std::move(release.Task));
            return true;
        });

        // Releases can request other releases, so pass them on after the list changed.
        for (auto& task : reached)
            m_DeferredReleases.Release(std::move(task));
    }

    uint32_t VulkanGraphicsContext::SelectTransferQueueFamily(const vkb::Device& device) const
    {
        const char* disabled = std::getenv("EE_DISABLE_TRANSFER_QUEUE");
        if (disabled && std::string_view(disabled) == "1")
            return m_GraphicsQueueFamily;

        const auto transferFamily = device.get_queue_index(vkb::QueueType::transfer);
        if (transferFamily) return transferFamily.value();

        const auto& families = device.queue_families;
        for (uint32_t i = 0; i < families.size(); ++i)
        {
            const bool hasGraphics = (families[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) != 0;
            if (hasGraphics && i != m_GraphicsQueueFamily)
                return i;
        }

        return m_GraphicsQueueFamily;
    }

    void VulkanGraphicsContext::WaitForSubmittedFrames() const
    {
        EE_CORE_ASSERT(
            IsRenderThread(),
            "Submitted frame fences must be waited on the rendering thread."
        )

        if (m_UploadQueue && !m_SyncPointReleases.empty())
        {
            SUploadSyncPoints syncPoints;
            auto& graphicsValue = syncPoints.Graphics.Value;
            auto& transferValue = syncPoints.Transfer.Value;

            for (const auto& release : m_SyncPointReleases)
            {
                graphicsValue = std::max(graphicsValue, release.Graphics.Value);
                transferValue = std::max(transferValue, release.Transfer.Value);
            }

            m_UploadQueue->WaitFor(syncPoints);
            ReleaseReachedResources();
        }

        for (uint32_t i = 0; i < m_Frames.size(); ++i)
        {
            if (!m_DeferredReleases.IsFramePending(i))
                continue;

            VK_CHECK_RESULT(
                vkWaitForFences(
                    m_Device,
                    1,
                    &m_Frames[i].RenderFence,
                    VK_TRUE, UINT64_MAX
                )
            );

            m_DeferredReleases.FlushFrame(i);
        }
    }

    void VulkanGraphicsContext::InitVulkan()
    {
        EE_PROFILE_ZONE_SCOPED()

        vkb::InstanceBuilder builder;

        auto instanceResult = builder
            .set_app_name("Elixir Engine")
            .request_validation_layers(m_UseValidationLayers)
            .set_debug_callback(DeviceUtils::DebugCallback)
            .require_api_version(1, 3, 0)
            .build();

        LogError(instanceResult, "Vulkan instance creation failed: ");

        const vkb::Instance vkbInstance = instanceResult.value();
        m_Instance = vkbInstance.instance;
        m_DebugMessenger = vkbInstance.debug_messenger;

        VK_CHECK_RESULT(
            glfwCreateWindowSurface(
                m_Instance,
                static_cast<GLFWwindow*>(m_Window->GetHandle()),
                nullptr,
                &m_Surface
            )
        );

        // Vulkan core features
        VkPhysicalDeviceFeatures features{};
        features.fillModeNonSolid = true;

        // Vulkan 1.3 features.
		VkPhysicalDeviceVulkan13Features features13{};
		features13.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES;
		features13.dynamicRendering = true;
		features13.synchronization2 = true;

		// Vulkan 1.2 features.
		VkPhysicalDeviceVulkan12Features features12{};
		features12.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;
		features12.bufferDeviceAddress = true;
		features12.descriptorIndexing = true;
        features12.descriptorBindingPartiallyBound = true;
        features12.runtimeDescriptorArray = true;
        features12.descriptorBindingSampledImageUpdateAfterBind = true;
        features12.descriptorBindingUniformBufferUpdateAfterBind = true;
        features12.descriptorBindingUpdateUnusedWhilePending = true;
        features12.timelineSemaphore = true;

        vkb::PhysicalDeviceSelector selector{ vkbInstance };
		auto physicalDeviceResult = selector
			.set_minimum_version(1, 3)
			.set_required_features_13(features13)
			.set_required_features_12(features12)
            .set_required_features(features)
			.set_surface(m_Surface)
			.select();

        LogError(physicalDeviceResult, "Vulkan physical device selection failed: ");

        vkb::PhysicalDevice gpu = physicalDeviceResult.value();

		vkb::DeviceBuilder deviceBuilder{ gpu };
        auto deviceResult = deviceBuilder.build();

        LogError(deviceResult, "Vulkan device creation failed: ");

		vkb::Device vkbDevice = deviceResult.value();

		m_Device = vkbDevice.device;
		m_GPU = gpu.physical_device;
		m_GPUProperties = gpu.properties;

		auto graphicsQueue = vkbDevice.get_queue(vkb::QueueType::graphics);
        LogError(graphicsQueue);
        m_GraphicsQueue = graphicsQueue.value();

        auto graphicsQueueFamily = vkbDevice.get_queue_index(vkb::QueueType::graphics);
        LogError(graphicsQueueFamily);
		m_GraphicsQueueFamily = graphicsQueueFamily.value();

        // The device builder creates one queue in every family.
        m_TransferQueueFamily = SelectTransferQueueFamily(vkbDevice);
        if (m_TransferQueueFamily == m_GraphicsQueueFamily)
            m_TransferQueue = m_GraphicsQueue;
        else
            vkGetDeviceQueue(m_Device, m_TransferQueueFamily, 0, &m_TransferQueue);

        m_BufferQueueFamilies = { m_GraphicsQueueFamily };
        if (m_TransferQueueFamily != m_GraphicsQueueFamily)
            m_BufferQueueFamilies.push_back(m_TransferQueueFamily);

        EE_CORE_INFO(
            "Vulkan queues: graphics family {0}, transfer family {1}.",
            m_GraphicsQueueFamily,
            m_TransferQueueFamily
        )
    }

    void VulkanGraphicsContext::InitAllocator()
    {
        EE_PROFILE_ZONE_SCOPED()

        VmaAllocatorCreateInfo info = {};
        info.physicalDevice = m_GPU;
        info.device = m_Device;
        info.instance = m_Instance;
        info.flags = VMA_ALLOCATOR_CREATE_BUFFER_DEVICE_ADDRESS_BIT;

        vmaCreateAllocator(&info, &m_Allocator);

        m_DeletionQueue.Push([&]()
        {
            vmaDestroyAllocator(m_Allocator);
        });
    }

    void VulkanGraphicsContext::InitSwapchain()
    {
        EE_PROFILE_ZONE_SCOPED()
        m_SwapchainExtent = m_Window->GetFramebufferExtent();
        CreateSwapchain(m_SwapchainExtent);
    }

    void VulkanGraphicsContext::InitCommandPoolManager()
    {
        EE_PROFILE_ZONE_SCOPED()
        m_CommandPoolManager = CreateScope<VulkanCommandPoolManager>(this);
        m_UploadQueue = CreateScope<VulkanUploadQueue>(*this);
    }

    void VulkanGraphicsContext::InitSyncStructures()
    {
        EE_PROFILE_ZONE_SCOPED()

        VkFenceCreateInfo fenceInfo = {};
        fenceInfo.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
        fenceInfo.pNext = nullptr;
        fenceInfo.flags = VK_FENCE_CREATE_SIGNALED_BIT;

        VkSemaphoreCreateInfo semaphoreInfo = {};
        semaphoreInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
        semaphoreInfo.pNext = nullptr;

        m_Frames.resize(m_FramesInFlight);
        for (int i = 0; i < m_FramesInFlight; i++)
        {
            VK_CHECK_RESULT(
                vkCreateFence(
                    m_Device,
                    &fenceInfo,
                    nullptr,
                    &m_Frames[i].RenderFence
                )
            );

            VK_CHECK_RESULT(
                vkCreateSemaphore(
                    m_Device,
                    &semaphoreInfo,
                    nullptr,
                    &m_Frames[i].SwapchainSemaphore
                )
            );
        }
    }

    void VulkanGraphicsContext::InitDescriptors()
    {
        EE_PROFILE_ZONE_SCOPED()

        std::vector<SDescriptorPoolSizeRatio> sizes =
        {
            { VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 0.4 },
            { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 0.1 },
            { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 0.2 },
            { VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 0.2 },
            { VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 0.05 },
            { VK_DESCRIPTOR_TYPE_SAMPLER, 0.05 }
        };

        m_DescriptorPool = CreateRef<VulkanDescriptorPool>(*this, 512 * FRAMES, sizes);
        m_BindlessDescriptorPool = CreateRef<VulkanBindlessDescriptorPool>(*this);
    }

    void VulkanGraphicsContext::InitProfiler()
    {
        EE_PROFILE_ZONE_SCOPED()
        m_Profiler = CreateScope<VulkanProfiler>(
            m_GPU,
            m_Device,
            m_GraphicsQueue,
            m_GraphicsQueueFamily
        );
    }

    void VulkanGraphicsContext::CreateSwapchain(const Extent3D& extent)
    {
        EE_PROFILE_ZONE_SCOPED()

        if (extent.Width == 0 || extent.Height == 0) return;

        m_SwapchainImageFormat = VK_FORMAT_R8G8B8A8_UNORM;
        constexpr auto colorSpace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;

        vkb::SwapchainBuilder builder{ m_GPU, m_Device, m_Surface };

        auto result = builder
            .set_desired_format({ .format = m_SwapchainImageFormat, .colorSpace = colorSpace })
            .set_desired_present_mode(VK_PRESENT_MODE_FIFO_KHR)
            .set_desired_extent(extent.Width, extent.Height)
            .add_image_usage_flags(VK_IMAGE_USAGE_TRANSFER_DST_BIT)
            .build();

        LogError(result, "Swapchain creation failed: ");

        const auto swapchain = result.value();
        m_Swapchain = swapchain.swapchain;
        m_SwapchainExtent = {
            swapchain.extent.width,
            swapchain.extent.height,
            1u
        };

        const auto images = result.value().get_images().value();
        const auto views = result.value().get_image_views().value();

        m_SwapchainImages.resize(images.size());

        const auto semaphoreInfo = Initializers::SemaphoreCreateInfo();
        for (int i = 0; i < images.size(); i++)
        {
            VkSemaphore semaphore;
            VK_CHECK_RESULT(
                vkCreateSemaphore(
                    m_Device,
                    &semaphoreInfo,
                    nullptr,
                    &semaphore
                )
            );

            m_SwapchainImages[i] = {
                .Image = images[i],
                .View = views[i],
                .RenderSemaphore = semaphore
            };
        }

        m_CurrentSwapchainImageIndex = 0;
    }

    void VulkanGraphicsContext::DestroySwapchain()
    {
        EE_PROFILE_ZONE_SCOPED()

        for (const auto& [_, view, semaphore] : m_SwapchainImages)
        {
            vkDestroySemaphore(m_Device, semaphore, nullptr);
            vkDestroyImageView(m_Device, view, nullptr);
        }

        m_SwapchainImages.clear();
        vkDestroySwapchainKHR(m_Device, m_Swapchain, nullptr);
        m_Swapchain = VK_NULL_HANDLE;
    }

    void VulkanGraphicsContext::RecreateSwapchain()
    {
        EE_PROFILE_ZONE_SCOPED()

        WaitDeviceIdle();
        DestroySwapchain();
        CreateSwapchain(m_SwapchainExtent);
        m_SwapchainRecreateRequested = false;
    }

    void VulkanGraphicsContext::ClearImage(const Ref<Image>& image)
    {
        EE_PROFILE_ZONE_SCOPED()
        EE_CORE_ASSERT(image, "An target image is required for clearing.")

        // The previous frame can still be using the image.
        image->Barrier(m_FrameCommandBuffer.get());

        const auto range = Initializers::ImageSubresourceRange(EImageAspect::Color);
        vkCmdClearColorImage(
            m_FrameCommandBuffer->GetVulkanCommandBuffer(),
            TryToGetVulkanImage(image.get())->GetVulkanImage(),
            VK_IMAGE_LAYOUT_GENERAL,
            &m_ClearColor,
            1,
            &range
        );
    }

    void VulkanGraphicsContext::CreateRenderTargets()
    {
        const SImageCreateInfo colorInfo{
            .Width = m_SwapchainExtent.Width,
            .Height = m_SwapchainExtent.Height,
            .Type = EImageType::_2D,
            .Format = EImageFormat::R8G8B8A8_SRGB,
            .Usage = EImageUsage::RenderTarget | EImageUsage::TransferSrc |
                EImageUsage::TransferDst,
            .InitialLayout = EImageLayout::General,
        };
        m_RenderTarget = Image::Create(this, colorInfo);

        const SImageCreateInfo depthInfo{
            .Width = m_SwapchainExtent.Width,
            .Height = m_SwapchainExtent.Height,
            .Type = EImageType::_2D,
            .Format = EImageFormat::D32_SFLOAT,
            .Usage = EImageUsage::Sampled | EImageUsage::DepthStencil |
                EImageUsage::TransferSrc | EImageUsage::TransferDst,
            .InitialLayout = EImageLayout::DepthWrite,
        };
        m_DepthStencilRenderTarget = Image::Create(this, depthInfo);
    }

    bool VulkanGraphicsContext::Prepare()
    {
        EE_PROFILE_ZONE_SCOPED()

        const auto& frame = GetCurrentFrame();
        const auto frameIndex = GetFrameIndex();

        // Flush dirty descriptors
        m_BindlessDescriptorPool->FlushDescriptors();

        if (m_DeferredReleases.IsFramePending(frameIndex))
        {
            {
                EE_PROFILE_ZONE_SCOPED_NAMED("Wait Frame Fence")
                const auto start = std::chrono::steady_clock::now();

                // Wait until the gpu has finished rendering the last frame.
                // Timeout of 1 second.
                VK_CHECK_RESULT(
                    vkWaitForFences(
                        m_Device,
                        1,
                        &frame.RenderFence,
                        VK_TRUE,
                        UINT64_MAX
                    )
                );

                GraphicsStats::RecordFrameFenceWait(std::chrono::steady_clock::now() - start);
            }

            m_DeferredReleases.FlushFrame(frameIndex);
        }

        VK_CHECK_RESULT(vkResetFences(m_Device, 1, &frame.RenderFence));

        if (m_SwapchainRecreateRequested)
            RecreateSwapchain();

        m_CommandPoolManager->Recycle();

        const auto cmd = m_CommandPoolManager->GetPrimaryCommandBuffer();
        m_FrameCommandBuffer = std::static_pointer_cast<VulkanCommandBuffer>(cmd);

        VkResult result;
        {
            EE_PROFILE_ZONE_SCOPED_NAMED("Acquire Swapchain Image")
            result = vkAcquireNextImageKHR(
                m_Device,
                m_Swapchain,
                UINT64_MAX,
                frame.SwapchainSemaphore,
                VK_NULL_HANDLE,
                &m_CurrentSwapchainImageIndex
            );
        }

        if (result == VK_ERROR_OUT_OF_DATE_KHR)
        {
            m_SwapchainRecreateRequested = true;
            return false;
        }

        if (result != VK_SUBOPTIMAL_KHR)
            VK_CHECK_RESULT(result);

        m_DeferredReleases.MarkFramePending(frameIndex);

        m_FrameCommandBuffer->Begin();
        m_Profiler->BeginFrame(m_FrameCommandBuffer->GetVulkanCommandBuffer());
        m_ImagePool->BeginFrame();

        m_RenderTarget->Transition(m_FrameCommandBuffer, EImageLayout::General);
        m_IsFrameRecording = true;

        return true;
    }

    void VulkanGraphicsContext::Submit()
    {
        EE_PROFILE_ZONE_SCOPED()

        const auto& swapchain = GetCurrentSwapchainImage();

        m_CommandPoolManager->FlushSecondaryCommandBuffers(m_FrameCommandBuffer);

        VulkanProfilerZone zone(
            m_Profiler.get(),
            m_FrameCommandBuffer->GetVulkanCommandBuffer(),
            "Present Copy"
        );

        m_RenderTarget->Transition(m_FrameCommandBuffer, EImageLayout::TransferSrc);

        CommandUtils::TransitionImage(
            m_FrameCommandBuffer->GetVulkanCommandBuffer(),
            swapchain.Image,
            VK_IMAGE_LAYOUT_UNDEFINED,
            VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            VK_IMAGE_ASPECT_COLOR_BIT
        );

        CommandUtils::CopyImageToImage(
            m_FrameCommandBuffer->GetVulkanCommandBuffer(),
            TryToGetVulkanImage(m_RenderTarget.get())->GetVulkanImage(),
            VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            swapchain.Image,
            VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            GetExtent3D(m_RenderTarget->GetExtent()),
            GetExtent3D(m_SwapchainExtent)
        );
    }

    constexpr auto EE_PROFILE_RENDER = "Render";

    void VulkanGraphicsContext::Present()
    {
        EE_PROFILE_ZONE_SCOPED()

        auto& frame = GetCurrentFrame();
        const auto& swapchain = GetCurrentSwapchainImage();

        CommandUtils::TransitionImage(
            m_FrameCommandBuffer->GetVulkanCommandBuffer(),
            swapchain.Image,
            VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
            VK_IMAGE_ASPECT_COLOR_BIT
        );

        m_Profiler->EndFrame();
        m_FrameCommandBuffer->End();

        const auto prefix = m_UploadQueue->PrepareGraphicsSubmit();
        m_FrameCommandBuffer->Submit(
            prefix,
            frame.SwapchainSemaphore,
            swapchain.RenderSemaphore,
            frame.RenderFence
        );
        m_IsFrameRecording = false;

        m_CommandPoolManager->RecycleCommandBuffer(prefix.Acquires);
        m_CommandPoolManager->RecycleCommandBuffer(m_FrameCommandBuffer);

        VkPresentInfoKHR presentInfo = {};
        presentInfo.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
        presentInfo.pNext = nullptr;
        presentInfo.pSwapchains = &m_Swapchain;
        presentInfo.swapchainCount = 1;
        presentInfo.pWaitSemaphores = &swapchain.RenderSemaphore;
        presentInfo.waitSemaphoreCount = 1;
        presentInfo.pImageIndices = &m_CurrentSwapchainImageIndex;

        VkResult result;
        {
            EE_PROFILE_ZONE_SCOPED_NAMED("Queue Present")
            std::scoped_lock lock(GetQueueMutex(EQueueType::Graphics));
            result = vkQueuePresentKHR(m_GraphicsQueue, &presentInfo);
        }

        if (result == VK_ERROR_OUT_OF_DATE_KHR)
        {
            m_SwapchainRecreateRequested = true;
            // Submission already signalled RenderFence. Keep this frame tracked until its
            // fence is waited so deferred resource releases cannot destroy in-use images.
            return;
        }

        if (result != VK_SUBOPTIMAL_KHR)
            VK_CHECK_RESULT(result);

        m_FrameNumber++;

        GraphicsStats::PublishFrame(m_RenderQueueDepth.load(std::memory_order_relaxed));
        m_Profiler->PlotMemoryBudgets(m_Allocator);

        EE_PROFILE_FRAME_MARK_NAMED(EE_PROFILE_RENDER)
    }
}
