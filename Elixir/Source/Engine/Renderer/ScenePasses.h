#pragma once

#include <Engine/Renderer/RenderGraph/RenderGraphDefinitions.h>

namespace Elixir::Materials { class MaterialSystem; }

namespace Elixir::Renderer
{
    class PostProcessor;
    class RenderGraphBuilder;
    struct SSceneView;

    /**
     * @brief Adds the passes that draw a submitted scene and display it in an image.
     *
     * The graph creates the HDR color and depth images with the size of the output. The
     * passes replace every pixel of the output, even when there is nothing to draw. They are
     * culled unless a later pass reads the output or the caller marks it as an output of the
     * graph. An invalid output logs an error and adds no passes.
     *
     * @param graphBuilder Builder of the frame graph that receives the passes.
     * @param view View used to submit the scene, which supplies the background color.
     * @param materialSystem Material system that received the draws of the scene.
     * @param postProcessor Post processor that converts the scene to the output format.
     * @param output R8G8B8A8_SRGB image that receives the display-ready scene.
     * @pre materialSystem.BeginFrame was called for the current graphics frame.
     * @pre In one frame, each call uses its own material system and post processor.
     * @pre The graph executes in this frame.
     */
    ELIXIR_API void AddScenePasses(
        RenderGraphBuilder& graphBuilder,
        const SSceneView& view,
        Elixir::Materials::MaterialSystem& materialSystem,
        PostProcessor& postProcessor,
        SRGImageHandle output
    );
}
