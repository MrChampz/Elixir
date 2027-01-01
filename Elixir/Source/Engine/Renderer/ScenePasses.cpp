#include "epch.h"
#include "ScenePasses.h"

#include <Engine/Materials/MaterialSystem.h>
#include <Engine/Renderer/PostProcessor.h>
#include <Engine/Renderer/SceneView.h>
#include <Engine/Renderer/RenderGraph/RenderGraphBuilder.h>

namespace Elixir::Renderer
{
    namespace
    {
        constexpr auto SceneColorFormat = EImageFormat::R16G16B16A16_SFLOAT;
        constexpr auto SceneDepthFormat = EImageFormat::D32_SFLOAT;
    }

    void AddScenePasses(
        RenderGraphBuilder& graphBuilder,
        const SSceneView& view,
        Elixir::Materials::MaterialSystem& materialSystem,
        PostProcessor& postProcessor,
        const SRGImageHandle output
    )
    {
        const auto outputInfo = graphBuilder.GetImageInfo(output);
        if (!outputInfo)
        {
            EE_CORE_ERROR("Scene passes require an output image.")
            return;
        }

        const auto sceneColor = graphBuilder.CreateImage(
            "Scene Color",
            { .Extent = outputInfo->Extent, .Format = SceneColorFormat }
        );
        const auto sceneDepth = graphBuilder.CreateImage(
            "Scene Depth",
            { .Extent = outputInfo->Extent, .Format = SceneDepthFormat }
        );

        materialSystem.AddPasses(
            graphBuilder,
            {
                .Image = sceneColor,
                .LoadAction = ELoadAction::Clear,
                .ClearColor = view.BackgroundColor
            },
            sceneDepth
        );
        postProcessor.AddPasses(graphBuilder, sceneColor, output);
    }
}
