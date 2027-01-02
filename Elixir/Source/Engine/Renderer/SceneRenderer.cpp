#include "epch.h"
#include "SceneRenderer.h"

#include <Engine/Materials/MaterialSystem.h>
#include <Engine/Renderer/Scene.h>
#include <Engine/Renderer/SceneView.h>
#include <Engine/Renderer/RenderGraph/RenderGraphBuilder.h>

namespace Elixir::Renderer
{
    namespace
    {
        constexpr auto SceneColorFormat = EImageFormat::R16G16B16A16_SFLOAT;
        constexpr auto SceneDepthFormat = EImageFormat::D32_SFLOAT;
    }

    SceneRenderer::SceneRenderer(
        const GraphicsContext& context,
        const ShaderLoader* shaderLoader,
        MaterialSystem& materialSystem,
        const GeometryPool& geometryPool
    ) : m_MaterialSystem(materialSystem),
        m_StaticMeshRenderer(context, materialSystem, geometryPool),
        m_PostProcessor(context, shaderLoader) {}

    void SceneRenderer::Render(
        RenderGraphBuilder& graphBuilder,
        const Scene& scene,
        const SSceneView& view,
        const SRGImageHandle output
    )
    {
        const auto outputInfo = graphBuilder.GetImageInfo(output);
        if (!outputInfo)
        {
            EE_CORE_ERROR("Scene rendering requires an output image.")
            return;
        }

        SubmitObjects(scene, view);

        const auto sceneColor = graphBuilder.CreateImage(
            "Scene Color",
            { .Extent = outputInfo->Extent, .Format = SceneColorFormat }
        );
        const auto sceneDepth = graphBuilder.CreateImage(
            "Scene Depth",
            { .Extent = outputInfo->Extent, .Format = SceneDepthFormat }
        );

        m_MaterialSystem.AddPasses(
            graphBuilder,
            {
                .Image = sceneColor,
                .LoadAction = ELoadAction::Clear,
                .ClearColor = view.BackgroundColor
            },
            sceneDepth
        );
        m_PostProcessor.AddPasses(graphBuilder, sceneColor, output);
    }

    void SceneRenderer::SubmitObjects(const Scene& scene, const SSceneView& view)
    {
        EE_PROFILE_ZONE_SCOPED_NAMED("SceneRenderer::SubmitObjects")

        const auto& data = scene.GetData();
        if (data.Objects.empty() || !data.Lighting.Environment.Environment)
            return;

        m_StaticMeshRenderer.BeginFrame(view, data.Lighting);

        for (size_t i = 0; i < data.Objects.size(); ++i)
        {
            if (!view.ViewFrustum.Intersects(data.Bounds[i]))
                continue;

            // Slots of removed objects stay empty until another object uses them.
            const auto& object = data.Objects[i];
            if (object.Mesh)
                m_StaticMeshRenderer.Render(object.Mesh, glm::mat4(object.Transform));
        }

        m_StaticMeshRenderer.EndFrame();
    }
}
