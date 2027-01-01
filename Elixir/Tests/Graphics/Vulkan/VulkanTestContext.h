#pragma once

#include <Engine/Core/Executor/Executor.h>
#include <Engine/Core/Window.h>
#include <Engine/Renderer/Pools/ResourcePools.h>
#include <Graphics/Vulkan/VulkanGraphicsContext.h>

using namespace Elixir;

class VulkanTestContext final
{
public:
    static VulkanTestContext& Get()
    {
        static VulkanTestContext context;
        return context;
    }

    Vulkan::VulkanGraphicsContext* GetGraphicsContext() const
    {
        // Tests without a GPU in the same process replace the pools.
        if (!Elixir::Renderer::ResourcePools::IsInitialized(*m_Context))
            Elixir::Renderer::ResourcePools::Initialize(*m_Context);

        return static_cast<Vulkan::VulkanGraphicsContext*>(m_Context.get());
    }

    ~VulkanTestContext()
    {
        m_Context->DrainRenderQueue();
        Elixir::Renderer::ResourcePools::Shutdown();
    }

private:
    VulkanTestContext()
    {
        Memory::s_Malloc = CreateScope<SystemMalloc>();
        m_Window = Window::Create();
        m_Context = GraphicsContext::Create(
            EGraphicsAPI::Vulkan,
            &Executor::Get(),
            m_Window.get()
        );
        m_Context->Init();
    }

    Scope<Window> m_Window;
    Scope<GraphicsContext> m_Context;
};
