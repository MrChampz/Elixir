#pragma once

#include <Engine/Core/Core.h>
#include <Engine/Core/Window.h>
#include <Engine/Core/Timer.h>
#include <Engine/Core/FrameProfiler.h>
#include <Engine/Core/Executor/Executor.h>
#include <Engine/Event/Event.h>
#include <Engine/Event/WindowEvent.h>
#include <Engine/Graphics/GraphicsContext.h>
#include <Engine/GUI/Manager.h>
#include <Engine/Renderer/SceneView.h>

namespace Elixir
{
    namespace Renderer
    {
        class PostProcessor;
        class RenderGraphBuilder;
    }

    namespace Aether { class Manager; }
    namespace GUI { class TextBlock; }

    namespace Materials
    {
        class MaterialSystem;
        class MaterialRegistry;
    }
}

namespace Elixir
{
    using namespace Elixir::Renderer;
    using namespace Elixir::Materials;

    class ELIXIR_API Application
    {
    public:
        Application();
        virtual ~Application();

        void Run();

        virtual void OnGUI(Timestep frameTime) {}

        // Runs on the application thread before its render task is queued.
        // Implementations must not record GPU commands from this method.
        virtual void Prepare(Timestep frameTime) {}

        /**
         * @brief Create the view that the frame renders the scene from.
         *
         * The application calls this method on its thread, after Prepare, and passes a copy
         * of the view to the rendering thread. Later changes of the camera do not affect
         * the frame.
         *
         * @return The view of the frame. The default view has identity matrices and a black
         * background.
         */
        virtual SSceneView CreateView() const { return {}; }

        /**
         * @brief Submit world rendering on the rendering thread.
         *
         * The application adds its material, post-process, and GUI passes after this call.
         * The graph executes after every pass was added, so commands recorded directly by
         * this method run before all of its passes.
         *
         * @param frameTime Elapsed application frame time captured for this callback.
         * @param view View created by CreateView for this frame.
         * @param graphBuilder Builder of the frame graph. Resources used by its passes must
         * stay valid until the graph executes, after this method returns.
         * @pre Consume retained animation results instead of reading mutable playback state.
         */
        virtual void Render(
            Timestep frameTime,
            const SSceneView& view,
            RenderGraphBuilder& graphBuilder
        ) {}

        virtual void OnEvent(Event& event);

        const Window* GetWindow() const { return m_Window.get(); }

        MaterialSystem& GetMaterialSystem();
        const MaterialSystem& GetMaterialSystem() const;

        MaterialRegistry& GetMaterialRegistry();
        const MaterialRegistry& GetMaterialRegistry() const;

        Aether::Manager& GetAetherManager();
        const Aether::Manager& GetAetherManager() const;

        static Application& Get() { return *s_Application; }

    protected:
        /** Format of the HDR image that world renderers draw to. */
        static constexpr auto SCENE_COLOR_FORMAT = EImageFormat::R16G16B16A16_SFLOAT;

        /** Format of the depth image that world renderers test against. */
        static constexpr auto SCENE_DEPTH_FORMAT = EImageFormat::D32_SFLOAT;

        bool OnWindowClose(WindowCloseEvent& event);
        bool OnWindowResize(WindowResizeEvent& event);
        bool OnFramebufferResize(const FramebufferResizeEvent& event);

        /**
         * @brief Build and execute the single render graph of a frame.
         *
         * When the graph cannot be built, log an error and execute none of its passes.
         *
         * @param frameTime Elapsed application frame time captured for this frame.
         * @param view View that the frame renders the scene from.
         * @param guiFrame GUI commands captured for this frame, or null.
         */
        void RenderFrame(
            Timestep frameTime,
            const SSceneView& view,
            const Ref<const GUI::RenderBatch>& guiFrame
        );

        Executor& m_Executor;
        Scope<Window> m_Window;
        Scope<GraphicsContext> m_GraphicsContext;

        Scope<ShaderLoader> m_ShaderLoader;
        Scope<GUI::Manager> m_GUIManager;

        Scope<MaterialSystem> m_MaterialSystem;
        Scope<MaterialRegistry> m_MaterialRegistry;

        Scope<Aether::Manager> m_AetherManager;

        Scope<PostProcessor> m_PostProcessor;

        Timer m_Timer;
        FrameProfiler m_Profiler;

        // Top-left FPS / frame-time overlay, refreshed a few times a second.
        Ref<GUI::TextBlock> m_StatsText;
        float m_StatsAccumulator = 0.0f;

        bool m_Running = true;
        bool m_Minimized = false;

    private:
        static Application* s_Application;
    };

    // NOTE: To be defined in the client
    extern Application* CreateApplication();
}
