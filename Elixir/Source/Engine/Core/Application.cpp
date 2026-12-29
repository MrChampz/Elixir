#include "Application.h"

#include "Engine/GUI/Button.h"
#include "Engine/GUI/Canvas.h"
#include "Engine/GUI/HorizontalBox.h"
#include "Engine/Icon/IconManager.h"
#include "Engine/GUI/Overlay.h"
#include "Engine/GUI/TextBlock.h"
#include "Engine/GUI/TextField.h"

#include <Engine/Core/Platform.h>
#include <Engine/Input/InputManager.h>
#include <Engine/Input/InputCodes.h>
#include <Engine/Font/FontManager.h>
#include <Engine/Graphics/Image.h>
#include <Engine/Graphics/TextureLoader.h>
#include <Engine/Graphics/PostProcessor.h>
#include <Engine/Renderer/RenderGraph/RenderGraphBuilder.h>
#include <Engine/Materials/MaterialSystem.h>
#include <Engine/Materials/MaterialRegistry.h>
#include <Engine/Mesh/MeshLoaderRegistry.h>
#include <Engine/Animation/AnimationManager.h>
#include <Engine/Aether/Manager.h>

namespace Elixir
{
    Application* Application::s_Application = nullptr;

    Application::Application() : m_Executor(Executor::Get())
    {
        EE_PROFILE_ZONE_SCOPED()

        EE_CORE_ASSERT(!s_Application, "Application already exists!")
        s_Application = this;

        m_Window = Window::Create();
        m_Window->SetEventCallback(EE_BIND_EVENT_FN(Application::OnEvent));

        Platform::Initialize(m_Window.get());

        m_GraphicsContext = GraphicsContext::Create(EGraphicsAPI::Vulkan, &m_Executor, m_Window.get());
        m_GraphicsContext->Init();
        CreateSceneTarget(m_GraphicsContext->GetSwapchainExtent());

        m_ShaderLoader = CreateScope<ShaderLoader>(m_GraphicsContext.get());
        m_PostProcessor = CreateRef<PostProcessor>(
            m_GraphicsContext.get(),
            m_ShaderLoader.get(),
            m_SceneTarget->GetExtent()
        );

        TextureLoader::Initialize(m_GraphicsContext.get());
        FontManager::Initialize(m_GraphicsContext.get());
        IconManager::Initialize(m_GraphicsContext.get());

        m_MaterialRegistry = CreateScope<MaterialRegistry>();
        m_MaterialSystem = CreateScope<MaterialSystem>(
            m_GraphicsContext.get(),
            SMaterialSystemConfig{ .InitialFrameCapacity = 256 },
            m_ShaderLoader.get()
        );

        MeshLoaderRegistry::Initialize(*m_GraphicsContext);

        m_GUIManager = CreateScope<GUI::Manager>();
        m_GUIManager->Initialize(
            m_GraphicsContext.get(),
            m_ShaderLoader.get(),
            m_Window->GetFramebufferExtent() // TODO: Get from Ctx->GetRenderTargetExtent()..
        );

        m_AetherManager = CreateScope<Aether::Manager>(
            m_GraphicsContext.get(),
            m_ShaderLoader.get(),
            *m_MaterialRegistry,
            *m_MaterialSystem
        );

        const auto buttonBg = TextureLoader::Load("./Assets/Button_Background.png");

        const auto panel = CreateRef<GUI::Canvas>();
        //panel->SetBackground({ 1.0f, 0.0f, 0.0f, 1.0f });
        panel->SetPadding({ 10, 20, 10, 10 });
        const auto button = CreateRef<GUI::Button>("Hello World until 2020");
        button->SetCornerRadius(EStyleLayer::Normal, 4.0);
        button->SetBackgroundTexture(EStyleLayer::Normal, std::dynamic_pointer_cast<Texture2D>(buttonBg));
        button->SetPadding({ 20.0f, 0.0f });

        const auto button2 = CreateRef<GUI::Button>();
        button2->SetBackgroundColor(EStyleLayer::Normal, { 1.0f, 1.0f, 1.0f, 1.0f });
        button2->SetBackgroundColor(EStyleLayer::Hovered, { 0.8f, 0.8f, 1.0f, 1.0f });
        //button2->SetCornerRadius(12);
        button2->SetInsetShadow(EStyleLayer::Normal, { 10, 10    , 2, 0.3 });
        button2->SetDropShadow(EStyleLayer::Normal, { 20, 20, 10, 1 });
        button2->SetOutline(EStyleLayer::Normal, { { 1, 1, 0, 1 }, 5.0f });
        button2->OnMouseEnter([&]() { EE_CORE_INFO("Mouse entered button!"); });
        button2->OnMouseLeave([&]() { EE_CORE_INFO("Mouse left button!"); });
        button2->OnMouseDown([&]() { EE_CORE_INFO("Mouse down on button!"); });
        button2->OnMouseUp([&]() { EE_CORE_INFO("Mouse up on button!"); });
        button2->OnClick([&]() { EE_CORE_INFO("Button clicked!"); });

        const auto txt2 = CreateRef<GUI::TextBlock>("Button Button");
        txt2->SetColor({ 0.0, 1.0f, 0.0f, 1.0f });
        button2->SetContent(txt2)
            .SetHorizontalAlignment(EHorizontalAlignment::Right)
            .SetVerticalAlignment(EVerticalAlignment::Center)
            .SetMargin({ 10, 20, 10, 10 });

        const auto button3 = CreateRef<GUI::Button>();
        button3->SetBackgroundColor(EStyleLayer::Normal, { 1.0f, 1.0f, 1.0f, 1.0f });
        button3->SetBackgroundTexture(EStyleLayer::Normal, std::dynamic_pointer_cast<Texture2D>(buttonBg));
        button3->SetCornerRadius(EStyleLayer::Normal, 12);

        const auto font2 = FontManager::Load("./Assets/Fonts/PlayfairDisplay-Regular.ttf");
        const auto txt = CreateRef<GUI::TextBlock>("Everyone, A pretty text block..");
        txt->SetFontSize(90.0f);
        txt->SetColor({ 0.0f, 1.0f, 0.0f, 1.0f });
        txt->SetFont(font2);
        const auto input = CreateRef<GUI::TextField>("Type here...");

        panel->AddChild(button)
            .SetAnchors(GUI::SAnchors::TopLeft())
            .SetPosition({ 10, 10 })
            .SetSize({ 100, 40 });

        panel->AddChild(button2)
            .SetAnchors(GUI::SAnchors::MiddleCenter())
            .SetAlignment({ 0.5f, 0.5f })
            .SetPosition({ 300, 0 });

        panel->AddChild(button3)
            .SetAnchors(GUI::SAnchors::MiddleCenter())
            .SetSize({ 200, 60 })
            .SetAlignment({ 0.5f, 2.0f });

        panel->AddChild(txt)
            .SetAnchors(GUI::SAnchors::BottomRight())
            .SetAlignment({ 1.0f, 1.0f })
            .SetSize({ 500, 90 })
            .SetPosition({ -500, -10 });

        panel->AddChild(input)
            .SetAnchors(GUI::SAnchors::BottomLeft())
            .SetAlignment({ 0.0f, 1.0f })
            .SetPosition({ 10, -10 });

        // FPS / frame-time overlay, pinned to the top-left corner (added last so it draws on top).
        m_StatsText = CreateRef<GUI::TextBlock>("FPS: --  |  -- ms");
        m_StatsText->SetFontSize(20.0f);
        m_StatsText->SetColor({ 1.0f, 1.0f, 0.0f, 1.0f });
        panel->AddChild(m_StatsText)
            .SetAnchors(GUI::SAnchors::TopLeft())
            .SetPosition({ 10, 10 })
            .SetSize({ 280, 24 });

        //m_GUIManager->SetRoot(panel);
    }

    Application::~Application()
    {
        EE_PROFILE_ZONE_SCOPED()
        MeshLoaderRegistry::Shutdown();
        IconManager::Shutdown();
        FontManager::Shutdown();
        Platform::Shutdown();
        m_Running = false;
    }

    constexpr auto EE_PROFILE_MAIN_LOOP = "Main Loop";
    constexpr auto EE_PROFILE_RUN_LOOP = "Run Loop";

    void Application::Run()
    {
        EE_PROFILE_ZONE_SCOPED()

        while (m_Running)
        {
            EE_PROFILE_ZONE_SCOPED_NAMED(EE_PROFILE_RUN_LOOP)

            const auto frameTime = m_Timer.GetLastFrameTime();

            m_Profiler.OnUpdate(frameTime); // TODO: Refactor to Update
            m_Window->Update();

            if (InputManager::IsKeyPressed(EE_KEY_ESCAPE))
            {
                auto event = WindowCloseEvent();
                OnWindowClose(event);
            }

            if (!m_Running)
                break;

            if (m_Minimized)
            {
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
                continue;
            }

            m_Window->ShowFPSAndFrameTime(m_Profiler.GetFPS(), frameTime);

            m_StatsAccumulator += frameTime.GetSeconds();
            if (m_StatsText && m_StatsAccumulator >= 0.25f)
            {
                m_StatsAccumulator = 0.0f;
                m_StatsText->SetText(
                    std::format("FPS: {}  |  {:.2f} ms", m_Profiler.GetFPS(), frameTime.GetMilliseconds())
                );
            }

            OnGUI(frameTime);
            m_GUIManager->ArrangeLayout(m_Window->GetWindowExtent()); // TODO: Remove from here and handle only when resizing
            m_GUIManager->Update(frameTime);

            Prepare(frameTime);
            if (!m_Running)
                break;

            AnimationManager::Get().Update(frameTime);

            const auto guiFrame = m_GUIManager->CaptureFrame();

            m_GraphicsContext->RenderFrame([this, frameTime, guiFrame]()
            {
                RenderFrame(frameTime, guiFrame);
            });

            EE_PROFILE_FRAME_MARK_NAMED(EE_PROFILE_MAIN_LOOP)
        }

        m_GraphicsContext->DrainRenderQueue();
        EE_CORE_INFO("Finished running app!")
    }

    void Application::RenderFrame(
        const Timestep frameTime,
        const Ref<const GUI::RenderBatch>& guiFrame
    )
    {
        EE_PROFILE_ZONE_SCOPED_NAMED("Application::RenderFrame")

        RenderGraphBuilder graphBuilder;

        const auto sceneColor = graphBuilder.RegisterExternalImage(
            "Scene Color",
            m_SceneTarget
        );
        const auto sceneDepth = graphBuilder.RegisterExternalImage(
            "Scene Depth",
            m_GraphicsContext->GetDepthStencilRenderTarget(),
            ERGInitialContents::None
        );
        const auto output = graphBuilder.RegisterExternalImage(
            "Output",
            m_GraphicsContext->GetRenderTarget()
        );

        m_MaterialSystem->BeginFrame();
        m_GraphicsContext->Clear(m_SceneTarget);

        Render(frameTime, graphBuilder);

        m_MaterialSystem->AddPasses(graphBuilder, sceneColor, sceneDepth);
        m_PostProcessor->AddPasses(graphBuilder, sceneColor, output);
        m_GUIManager->AddPasses(graphBuilder, output, guiFrame);

        graphBuilder.MarkOutput(output);

        // The builder already logged the reason when it cannot produce a graph.
        const auto graph = std::move(graphBuilder).Build();
        if (!graph)
        {
            EE_CORE_ERROR("Application skipped the passes of a frame without a render graph.")
            return;
        }

        // The passes read the results of the skinning and simulation commands.
        m_GraphicsContext->ExecuteSecondaryCommandBuffers();

        const auto cmd = m_GraphicsContext->GetFrameCommandBuffer();
        if (!cmd) return;

        graph->Execute(cmd);
    }

    void Application::OnEvent(Event& event)
    {
        EventDispatcher dispatcher(event);
        dispatcher.Dispatch<WindowCloseEvent>(EE_BIND_EVENT_FN(Application::OnWindowClose));
        dispatcher.Dispatch<WindowResizeEvent>(EE_BIND_EVENT_FN(Application::OnWindowResize));
        dispatcher.Dispatch<FramebufferResizeEvent>(EE_BIND_EVENT_FN(Application::OnFramebufferResize));

        m_GraphicsContext->ProcessEvent(event);
        ::InputManager::OnEvent(event);
        m_GUIManager->ProcessEvent(event);
    }

    MaterialSystem& Application::GetMaterialSystem()
    {
        EE_CORE_ASSERT(m_MaterialSystem, "Application material system is unavailable.")
        return *m_MaterialSystem;
    }

    const MaterialSystem& Application::GetMaterialSystem() const
    {
        EE_CORE_ASSERT(m_MaterialSystem, "Application material system is unavailable.")
        return *m_MaterialSystem;
    }

    MaterialRegistry& Application::GetMaterialRegistry()
    {
        return *m_MaterialRegistry;
    }

    const MaterialRegistry& Application::GetMaterialRegistry() const
    {
        return *m_MaterialRegistry;
    }

    Aether::Manager& Application::GetAetherManager()
    {
        EE_CORE_ASSERT(m_AetherManager, "Application Aether manager is unavailable.")
        return *m_AetherManager;
    }

    const Aether::Manager& Application::GetAetherManager() const
    {
        EE_CORE_ASSERT(m_AetherManager, "Application Aether manager is unavailable.")
        return *m_AetherManager;
    }

    bool Application::OnWindowClose(WindowCloseEvent& event)
    {
        m_Running = false;
        return true;
    }

    bool Application::OnWindowResize(WindowResizeEvent& event)
    {
        EE_CORE_INFO("{0}", event)

        if (event.GetWidth() == 0 || event.GetHeight() == 0)
        {
            m_Minimized = true;
            return false;
        }

        m_Minimized = false;

        return false;
    }

    bool Application::OnFramebufferResize(const FramebufferResizeEvent& event)
    {
        const Extent2D extent = event.GetExtent();
        if (extent.Width == 0 || extent.Height == 0)
            return false;

        // TODO: When GLFW is replaced with native window backends, defer target recreation
        // until each platform reports that its live resize operation has finished.
        m_GraphicsContext->EnqueueRenderTask([
            context = m_GraphicsContext.get(),
            sceneTarget = m_SceneTarget,
            postProcessor = m_PostProcessor,
            extent
        ]()
        {
            context->Resize(extent);
            sceneTarget->Resize({ extent.Width, extent.Height, 1 });
            postProcessor->Resize({ extent.Width, extent.Height, 1 });
        });

        return false;
    }

    void Application::CreateSceneTarget(const Extent3D& extent)
    {
        m_SceneTarget = Image::Create(m_GraphicsContext.get(), {
            .Width = extent.Width,
            .Height = extent.Height,
            .Depth = extent.Depth,
            .Type = EImageType::_2D,
            .Format = EImageFormat::R16G16B16A16_SFLOAT,
            .Usage = EImageUsage::RenderTarget | EImageUsage::Sampled |
                EImageUsage::TransferSrc | EImageUsage::TransferDst,
            .InitialLayout = EImageLayout::General,
        });
        EE_CORE_ASSERT(m_SceneTarget, "Application could not create the HDR scene target.")
    }
}
