#pragma once

#include <Engine/Graphics/CommandBuffer.h>

namespace Elixir
{
    /**
     * @brief Times the GPU work recorded during its lifetime.
     *
     * Opens a profiler zone on construction and closes it on destruction. Zones nest. Only
     * the command buffer of the frame records zones; any other command buffer ignores them.
     */
    class GPUProfilerZone final
    {
    public:
        /**
         * @brief Opens the zone.
         * @param cmd Command buffer that records the work. It must outlive the zone.
         * @param name Name shown by the profiler, which copies it.
         * @pre The command buffer is recording, outside BeginRendering and EndRendering.
         */
        GPUProfilerZone(CommandBuffer& cmd, const std::string_view name) : m_CommandBuffer(cmd)
        {
            m_CommandBuffer.BeginZone(name);
        }

        /** @brief Closes the zone. */
        ~GPUProfilerZone() { m_CommandBuffer.EndZone(); }

        GPUProfilerZone(const GPUProfilerZone&) = delete;
        GPUProfilerZone& operator=(const GPUProfilerZone&) = delete;

    private:
        CommandBuffer& m_CommandBuffer;
    };
}
