#include "epch.h"
#include "VulkanProfiler.h"

#ifdef EE_PROFILE
#include <tracy/TracyVulkan.hpp>
#endif

namespace Elixir::Vulkan
{
#ifdef EE_PROFILE
    namespace
    {
        constexpr auto CONTEXT_NAME = "Graphics Queue";

        /**
         * Zones recorded in one frame, not counting the frame zone. Each one takes two of the
         * queries that Tracy shares between frames: 4096 on macOS. Tracy aborts when they run
         * out, and it can release them several frames later.
         */
        constexpr size_t MAX_ZONES_PER_FRAME = 384;

        /** Source location of the frame zone. Tracy keeps a pointer to it. */
        constexpr tracy::SourceLocationData FRAME_LOCATION{
            "Frame",
            "VulkanProfiler::BeginFrame",
            __FILE__,
            static_cast<uint32_t>(__LINE__),
            0
        };

        /** Persistent plot names for each VMA heap. Tracy keeps pointers to them. */
        struct SHeapPlotNames
        {
            std::string Usage;
            std::string Budget;
        };

        /**
         * @brief Get the plot names of a heap, creating and configuring them once.
         * @param heap Index of the memory heap.
         * @return Names that stay valid until the process ends.
         */
        const SHeapPlotNames& GetHeapPlotNames(const uint32_t heap)
        {
            static std::array<SHeapPlotNames, VK_MAX_MEMORY_HEAPS> names = []
            {
                std::array<SHeapPlotNames, VK_MAX_MEMORY_HEAPS> result;
                for (uint32_t i = 0; i < result.size(); ++i)
                {
                    result[i].Usage = std::format("VMA/Heap {} Usage", i);
                    result[i].Budget = std::format("VMA/Heap {} Budget", i);
                    EE_PROFILE_PLOT_MEMORY(result[i].Usage.c_str())
                    EE_PROFILE_PLOT_MEMORY(result[i].Budget.c_str())
                }
                return result;
            }();

            return names[heap];
        }
    }

    struct VulkanProfiler::SState
    {
        VkDevice Device = VK_NULL_HANDLE;
        tracy::VkCtx* Context = nullptr;
        Scope<tracy::VkCtxScope> FrameZone;

        /** Open zones. A zone over the frame limit is null, so EndZone still matches it. */
        std::vector<Scope<tracy::VkCtxScope>> Zones;

        /** Zones opened since the frame began. */
        size_t FrameZoneCount = 0;
    };

    VulkanProfiler::VulkanProfiler(
        const VkPhysicalDevice gpu,
        const VkDevice device,
        const VkQueue queue,
        const uint32_t queueFamily
    ) : m_State(CreateScope<SState>())
    {
        EE_PROFILE_ZONE_SCOPED()
        m_State->Device = device;

        VkCommandPoolCreateInfo poolInfo{};
        poolInfo.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
        // Tracy begins the same command buffer several times, so it must be resettable.
        poolInfo.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT |
            VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        poolInfo.queueFamilyIndex = queueFamily;

        VkCommandPool pool = VK_NULL_HANDLE;
        if (vkCreateCommandPool(device, &poolInfo, nullptr, &pool) != VK_SUCCESS)
        {
            EE_CORE_ERROR("GPU profiling is off: the temporary command pool was not created.")
            return;
        }

        VkCommandBufferAllocateInfo allocInfo{};
        allocInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
        allocInfo.commandPool = pool;
        allocInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        allocInfo.commandBufferCount = 1;

        VkCommandBuffer cmd = VK_NULL_HANDLE;
        if (vkAllocateCommandBuffers(device, &allocInfo, &cmd) != VK_SUCCESS)
        {
            EE_CORE_ERROR("GPU profiling is off: the temporary command buffer failed.")
            vkDestroyCommandPool(device, pool, nullptr);
            return;
        }

        // Use the non-calibrated form: the device time domain needs no extension functions.
        m_State->Context = tracy::CreateVkContext(gpu, device, queue, cmd, nullptr, nullptr);
        if (m_State->Context)
        {
            const auto length = static_cast<uint16_t>(std::strlen(CONTEXT_NAME));
            m_State->Context->Name(CONTEXT_NAME, length);
        }

        // The context waits for the queue to go idle, so the command buffer is no longer used.
        vkFreeCommandBuffers(device, pool, 1, &cmd);
        vkDestroyCommandPool(device, pool, nullptr);
    }

    VulkanProfiler::~VulkanProfiler()
    {
        if (!m_State) return;

        EE_CORE_ASSERT(!m_State->FrameZone, "A GPU frame zone is still open.")
        EE_CORE_ASSERT(m_State->Zones.empty(), "A GPU zone is still open.")
        m_State->Zones.clear();
        m_State->FrameZone.reset();

        if (m_State->Context)
        {
            tracy::DestroyVkContext(m_State->Context);
            m_State->Context = nullptr;
        }
    }

    bool VulkanProfiler::IsActive() const
    {
        return m_State && m_State->Context;
    }

    void VulkanProfiler::BeginFrame(const VkCommandBuffer cmd)
    {
        if (!IsActive()) return;

        EE_CORE_ASSERT(!m_State->FrameZone, "The previous GPU frame zone was not closed.")

        m_State->FrameZoneCount = 0;
        m_State->Context->Collect(cmd);
        m_State->FrameZone = CreateScope<tracy::VkCtxScope>(
            m_State->Context,
            &FRAME_LOCATION,
            cmd,
            true
        );
    }

    void VulkanProfiler::EndFrame()
    {
        if (!IsActive()) return;
        m_State->FrameZone.reset();
    }

    void VulkanProfiler::BeginZone(const VkCommandBuffer cmd, const std::string_view name)
    {
        if (!IsActive()) return;

        if (m_State->FrameZoneCount >= MAX_ZONES_PER_FRAME)
        {
            m_State->Zones.push_back(nullptr);
            return;
        }

        ++m_State->FrameZoneCount;

        const auto file = __FILE__;
        const auto function = "VulkanProfiler::BeginZone";
        m_State->Zones.push_back(
            CreateScope<tracy::VkCtxScope>(
                m_State->Context,
                static_cast<uint32_t>(__LINE__),
                file,
                std::strlen(file),
                function,
                std::strlen(function),
                name.data(),
                name.size(),
                cmd,
                true
            )
        );
    }

    void VulkanProfiler::EndZone()
    {
        if (!IsActive() || m_State->Zones.empty()) return;
        m_State->Zones.pop_back();
    }

    void VulkanProfiler::PlotMemoryBudgets(const VmaAllocator allocator)
    {
        if (!allocator) return;

        const VkPhysicalDeviceMemoryProperties* properties = nullptr;
        vmaGetMemoryProperties(allocator, &properties);
        if (!properties) return;

        std::array<VmaBudget, VK_MAX_MEMORY_HEAPS> budgets{};
        vmaGetHeapBudgets(allocator, budgets.data());

        const auto count =
            std::min<uint32_t>(properties->memoryHeapCount, VK_MAX_MEMORY_HEAPS);
        for (uint32_t heap = 0; heap < count; ++heap)
        {
            const auto& names = GetHeapPlotNames(heap);
            EE_PROFILE_PLOT(names.Usage.c_str(), static_cast<int64_t>(budgets[heap].usage))
            EE_PROFILE_PLOT(names.Budget.c_str(), static_cast<int64_t>(budgets[heap].budget))
        }
    }
#else
    struct VulkanProfiler::SState {};

    VulkanProfiler::VulkanProfiler(VkPhysicalDevice, VkDevice, VkQueue, uint32_t) {}

    VulkanProfiler::~VulkanProfiler() = default;

    bool VulkanProfiler::IsActive() const { return false; }

    void VulkanProfiler::BeginFrame(VkCommandBuffer) {}

    void VulkanProfiler::EndFrame() {}

    void VulkanProfiler::BeginZone(VkCommandBuffer, std::string_view) {}

    void VulkanProfiler::EndZone() {}

    void VulkanProfiler::PlotMemoryBudgets(VmaAllocator) {}
#endif

    /* VulkanProfilerZone */

    VulkanProfilerZone::VulkanProfilerZone(
        VulkanProfiler* profiler,
        const VkCommandBuffer cmd,
        const std::string_view name
    ) : m_Profiler(profiler && profiler->IsActive() ? profiler : nullptr)
    {
        if (m_Profiler)
            m_Profiler->BeginZone(cmd, name);
    }

    VulkanProfilerZone::~VulkanProfilerZone()
    {
        if (m_Profiler)
            m_Profiler->EndZone();
    }
}
