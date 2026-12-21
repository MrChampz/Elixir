#include "epch.h"
#include "GraphicsContext.h"

#include <Engine/Graphics/CommandBuffer.h>
#include <Graphics/Vulkan/VulkanGraphicsContext.h>

namespace Elixir
{
    void GraphicsContext::Clear()
    {
        ClearImage(m_RenderTarget);
    }

    void GraphicsContext::Clear(const Ref<Image>& image)
    {
        ClearImage(image);
    }

    Ref<CommandBuffer> GraphicsContext::GetSecondaryCommandBuffer(const char* name) const
    {
        if (!name || name[0] == '\0') name = CommandBuffer::DEFAULT_SECONDARY_NAME;
        return AcquireSecondaryCommandBuffer(name);
    }

    float GraphicsContext::GetDPIScale() const
    {
        return m_Window->GetDPIScale();
    }

    Scope<GraphicsContext> GraphicsContext::Create(const EGraphicsAPI api, Executor* executor, const Window* window)
    {
        switch (api)
        {
            case EGraphicsAPI::Vulkan:
                return CreateScope<Vulkan::VulkanGraphicsContext>(api, executor, window);
            default:
                EE_CORE_ASSERT(false, "Unknown GraphicsAPI!")
                return nullptr;
        }
    }
}