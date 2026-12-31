#pragma once

#include <Engine/Core/Core.h>
#include <Engine/Core/CoreTypes.h>

#include <string_view>

#include <vulkan/vulkan.h>
#include <vk_mem_alloc.h>

namespace Elixir::Vulkan
{
    /**
     * Records GPU timing zones on the graphics queue and plots VMA memory.
     *
     * The profiler is internal to the Vulkan backend. Without EE_PROFILE every function does
     * nothing, and the class layout stays the same in every build. Use it only on the
     * rendering thread, and only with the primary command buffer of the frame.
     */
    class VulkanProfiler final
    {
      public:
        /**
         * @brief Create the GPU timing context for the graphics queue.
         *
         * Record and submit a temporary command buffer to calibrate timestamps, then wait for
         * the queue to go idle.
         *
         * @param gpu Physical device that owns the queue.
         * @param device Logical device.
         * @param queue Graphics queue that runs the frame command buffers.
         * @param queueFamily Family index of the graphics queue.
         */
        VulkanProfiler(
            VkPhysicalDevice gpu,
            VkDevice device,
            VkQueue queue,
            uint32_t queueFamily
        );
        ~VulkanProfiler();

        VulkanProfiler(const VulkanProfiler&) = delete;
        VulkanProfiler& operator=(const VulkanProfiler&) = delete;

        /**
         * @brief Check whether GPU zones are recorded.
         * @return True when profiling is enabled and the GPU timing context exists.
         */
        bool IsActive() const;

        /**
         * @brief Read finished timestamps and open the GPU zone for the frame.
         * @param cmd Primary command buffer of the frame. Recording must have started.
         */
        void BeginFrame(VkCommandBuffer cmd);

        /** @brief Close the GPU zone for the frame. Call it before the command buffer ends. */
        void EndFrame();

        /**
         * @brief Open a GPU zone with a name chosen at run time.
         *
         * Zones nest. Close each zone with EndZone, in reverse order. The number of zones in
         * a frame is limited, and the profiler does not show those over the limit.
         *
         * @param cmd Primary command buffer that records the zone.
         * @param name Zone name. The profiler copies it.
         */
        void BeginZone(VkCommandBuffer cmd, std::string_view name);

        /** @brief Close the most recent zone opened with BeginZone. */
        void EndZone();

        /**
         * @brief Plot the usage and budget of every VMA memory heap.
         * @param allocator Allocator to read the heap budgets from.
         */
        void PlotMemoryBudgets(VmaAllocator allocator);

      private:
        struct SState;
        Scope<SState> m_State;
    };

    /** Opens a GPU zone on construction and closes it on destruction. */
    class VulkanProfilerZone final
    {
      public:
        /**
         * @brief Open a GPU zone when the profiler is active.
         * @param profiler Profiler that records the zone. It can be null.
         * @param cmd Primary command buffer that records the zone.
         * @param name Zone name. The profiler copies it.
         */
        VulkanProfilerZone(
            VulkanProfiler* profiler,
            VkCommandBuffer cmd,
            std::string_view name
        );
        ~VulkanProfilerZone();

        VulkanProfilerZone(const VulkanProfilerZone&) = delete;
        VulkanProfilerZone& operator=(const VulkanProfilerZone&) = delete;

      private:
        VulkanProfiler* m_Profiler;
    };
}
