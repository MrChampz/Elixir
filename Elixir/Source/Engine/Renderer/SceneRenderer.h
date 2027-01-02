#pragma once

#include <Engine/Mesh/StaticMeshRenderer.h>
#include <Engine/Renderer/PostProcessor.h>
#include <Engine/Renderer/RenderGraph/RenderGraphDefinitions.h>

namespace Elixir::Renderer
{
    class RenderGraphBuilder;
    class Scene;
    struct SSceneView;

    /**
     * @brief Draws a scene from one view and displays it in an image.
     *
     * The renderer draws one view in each frame. Use one renderer and one material system
     * for each view that a frame shows. Several renderers can draw the same scene.
     */
    class ELIXIR_API SceneRenderer final
    {
    public:
        /**
         * @brief Creates a scene renderer.
         * @param context Graphics context used to create GPU resources.
         * @param shaderLoader Loader used to obtain post-process shaders.
         * @param materialSystem Material system that draws the objects.
         * @param geometryPool Pool that contains the meshes of every scene to draw.
         * @pre All arguments outlive this renderer.
         */
        SceneRenderer(
            const GraphicsContext& context,
            const ShaderLoader* shaderLoader,
            MaterialSystem& materialSystem,
            const GeometryPool& geometryPool
        );

        /**
         * @brief Adds the passes that draw a scene and display it in an image.
         *
         * The passes skip the objects that are outside the view. They also draw everything
         * already submitted to the material system in this frame, such as skeletal meshes and
         * particles. They replace every pixel of the output, even when there is nothing to
         * draw. They are culled unless a later pass reads the output or the caller marks it
         * as an output of the graph. An invalid output logs an error and adds no passes.
         *
         * @param graphBuilder Builder of the frame graph that receives the passes.
         * @param scene Scene to draw. Its objects need an environment to be drawn.
         * @param view Point of view and background color.
         * @param output R8G8B8A8_SRGB image that receives the display-ready scene.
         * @pre The caller runs on the rendering thread.
         * @pre The material system began the current frame.
         * @pre The graph executes in this frame, and this is the only call in the frame.
         */
        void Render(
            RenderGraphBuilder& graphBuilder,
            const Scene& scene,
            const SSceneView& view,
            SRGImageHandle output
        );

        /** @brief Returns the post-process settings used by future calls to Render. */
        SPostProcessSettings& GetPostProcessSettings()
        {
            return m_PostProcessor.GetSettings();
        }

    private:
        /**
         * @brief Submits the objects that a view can see to the material system.
         * @param scene Scene that contains the objects.
         * @param view View used to select, draw and sort them.
         */
        void SubmitObjects(const Scene& scene, const SSceneView& view);

        MaterialSystem& m_MaterialSystem;
        StaticMeshRenderer m_StaticMeshRenderer;
        PostProcessor m_PostProcessor;
    };
}
