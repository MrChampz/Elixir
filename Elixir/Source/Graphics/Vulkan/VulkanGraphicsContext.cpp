#include "epch.h"
#include "VulkanGraphicsContext.h"

#include <Graphics/SpirV/SpirVShaderBackend.h>
#include <Graphics/Vulkan/VulkanCommandBuffer.h>
#include <Graphics/Vulkan/VulkanCommandPool.h>
#include <Graphics/Vulkan/VulkanImage.h>
#include <Graphics/Vulkan/VulkanProfiler.h>
#include <Graphics/Vulkan/Converters.h>
#include <Graphics/Vulkan/Utils.h>

#include <VkBootstrap.h>

#define VMA_IMPLEMENTATION
#include <vk_mem_alloc.h>

#include <GLFW/glfw3.h>

#include <Engine/Instrumentation/GraphicsStats.h>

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

            m_CommandPoolManager.reset();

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

        if (!EnqueueRenderTask([this, callback]()
        {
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
        }))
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

        WaitDeviceIdle();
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

    bool VulkanGraphicsContext::DeferResourceRelease(std::function<void()> task) const
    {
        if (!task) return false;

        if (IsRenderThread())
        {
            m_DeferredReleases.Release(std::move(task));
            return true;
        }

        const auto enqueued = EnqueueRenderTask([this, task]()
        {
            m_DeferredReleases.Release(task);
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

    Ref<CommandBuffer> VulkanGraphicsContext::AcquireSecondaryCommandBuffer(
        const std::string_view name
    ) const
    {
        return m_CommandPoolManager->GetSecondaryCommandBuffer(name);
    }

    Ref<CommandBuffer> VulkanGraphicsContext::GetUploadCommandBuffer() const
    {
        // TODO: Change to transfer upload queue!
        return m_CommandPoolManager->GetPrimaryCommandBuffer();
    }

    void VulkanGraphicsContext::EnqueueSecondaryCommandBuffer(const Ref<CommandBuffer>& cmd) const
    {
        m_CommandPoolManager->EnqueueSecondaryCommandBuffer(cmd);
    }

    void VulkanGraphicsContext::WaitDeviceIdle() const
    {
        EE_PROFILE_ZONE_SCOPED()
        VK_CHECK_RESULT(vkDeviceWaitIdle(m_Device));
    }

    void VulkanGraphicsContext::WaitForSubmittedFrames() const
    {
        EE_CORE_ASSERT(IsRenderThread(), "Submitted frame fences must be waited on the rendering thread.")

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

        const auto range = Initializers::ImageSubresourceRange(EImageAspect::Color);
        vkCmdClearColorImage(
            m_MainCommandBuffer->GetVulkanCommandBuffer(),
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
            .Usage = EImageUsage::ColorAttachment | EImageUsage::TransferSrc |
                EImageUsage::TransferDst,
            .InitialLayout = EImageLayout::General,
        };
        m_RenderTarget = Image::Create(this, colorInfo);

        const SImageCreateInfo depthInfo{
            .Width = m_SwapchainExtent.Width,
            .Height = m_SwapchainExtent.Height,
            .Type = EImageType::_2D,
            .Format = EImageFormat::D32_SFLOAT,
            .Usage = EImageUsage::Sampled | EImageUsage::DepthStencilAttachment |
                EImageUsage::TransferSrc | EImageUsage::TransferDst,
            .InitialLayout = EImageLayout::DepthAttachment,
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
        m_MainCommandBuffer = std::static_pointer_cast<VulkanCommandBuffer>(cmd);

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

        m_MainCommandBuffer->Begin();
        m_Profiler->BeginFrame(m_MainCommandBuffer->GetVulkanCommandBuffer());
        m_IsFrameRecording = true;

        m_RenderTarget->Transition(m_MainCommandBuffer, EImageLayout::General);

        return true;
    }

    void VulkanGraphicsContext::Submit()
    {
        EE_PROFILE_ZONE_SCOPED()

        const auto& swapchain = GetCurrentSwapchainImage();

        m_CommandPoolManager->FlushSecondaryCommandBuffers(m_MainCommandBuffer);

        VulkanProfilerZone zone(
            m_Profiler.get(),
            m_MainCommandBuffer->GetVulkanCommandBuffer(),
            "Present Copy"
        );

        m_RenderTarget->Transition(m_MainCommandBuffer, EImageLayout::TransferSrc);

        CommandUtils::TransitionImage(
            m_MainCommandBuffer->GetVulkanCommandBuffer(),
            swapchain.Image,
            VK_IMAGE_LAYOUT_UNDEFINED,
            VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            VK_IMAGE_ASPECT_COLOR_BIT
        );

        CommandUtils::CopyImageToImage(
            m_MainCommandBuffer->GetVulkanCommandBuffer(),
            TryToGetVulkanImage(m_RenderTarget.get())->GetVulkanImage(),
            swapchain.Image,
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
            m_MainCommandBuffer->GetVulkanCommandBuffer(),
            swapchain.Image,
            VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
            VK_IMAGE_ASPECT_COLOR_BIT
        );

        m_Profiler->EndFrame();
        m_MainCommandBuffer->End();
        m_MainCommandBuffer->Submit(
            frame.SwapchainSemaphore,
            swapchain.RenderSemaphore,
            frame.RenderFence
        );
        m_IsFrameRecording = false;

        m_CommandPoolManager->RecycleCommandBuffer(m_MainCommandBuffer);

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
