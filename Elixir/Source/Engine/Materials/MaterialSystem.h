#pragma once

#include <Engine/Materials/MaterialProxyCache.h>
#include <Engine/Materials/MaterialProxyResolver.h>
#include <Engine/Materials/Rendering/MaterialRenderScene.h>
#include <Engine/Materials/Rendering/Renderer.h>

namespace Elixir
{
    class Image;
    class ShaderLoader;
}

namespace Elixir::Renderer { class RenderGraphBuilder; }

namespace Elixir::Materials
{
    using namespace Rendering;

    /**
     * @brief Configures the initial storage used for frame material data.
     */
    struct SMaterialSystemConfig
    {
        /** @brief Initial number of material entries supported by a frame snapshot. */
        uint32_t InitialFrameCapacity = 256;
    };

    /**
     * @brief Resolves material instances for rendering.
     */
    class ELIXIR_API MaterialSystem final
    {
    public:
        /**
         * @brief Creates a material system.
         * @param context Graphics context used by the material renderer.
         * @param config Initial frame-data storage configuration.
         * @param shaderLoader Loader used to obtain material shaders.
         * @pre context and shaderLoader are valid.
         * @pre config.InitialFrameCapacity is greater than zero.
         */
        MaterialSystem(
            const GraphicsContext* context,
            SMaterialSystemConfig config,
            const ShaderLoader* shaderLoader
        );

        /** @brief Starts material collection for the current graphics frame. */
        void BeginFrame();

        /**
         * @brief Adds a scene to the current material frame.
         * @param scene Frame-local material draw data.
         * @pre BeginFrame was called for the current graphics frame.
         */
        void Submit(MaterialRenderScene scene);

        /**
         * @brief Adds the passes that draw all scenes submitted for the current frame.
         *
         * The passes are culled unless a later pass reads the color target or the caller
         * marks it as an output. The first pass applies the load action of the color target
         * even when there is nothing to draw. An invalid target handle logs an error and adds
         * no passes.
         *
         * The draws read their geometry without declaring it. When passes of this graph write
         * it, first add them and call RenderGraphBuilder::UseExternalAccess.
         *
         * @param graphBuilder Builder of the frame graph that receives the passes.
         * @param sceneColor Render target of the materials. Its load action applies before
         * the first draw.
         * @param sceneDepth Depth-stencil target cleared before the first draw. It has the
         * same size as sceneColor.
         * @pre An external color target has TransferSrc usage and General layout when a
         * material samples the scene color.
         * @pre BeginFrame was called for the current graphics frame.
         * @pre The graph executes in this frame, before the next BeginFrame.
         */
        void AddPasses(
            Elixir::Renderer::RenderGraphBuilder& graphBuilder,
            const Elixir::Renderer::SRGRenderTarget& sceneColor,
            Elixir::Renderer::SRGImageHandle sceneDepth
        );

        /**
         * @brief Returns the work recorded for the last frame.
         * @return Counts of materials, batches, and draws. Batches and draws are counted while
         * the graph executes.
         */
        const SRenderResult& GetLastRenderResult() const;

    private:
        /**
         * @brief Resolves material proxies for one scene.
         * @param scene Scene that provides material render items.
         * @return Scene items with immutable material proxies.
         */
        SPreparedScene PrepareScene(const MaterialRenderScene& scene);

        /**
         * @brief Resolves an instance into a render-ready material proxy.
         * @param instance Material instance to resolve.
         * @return The render proxy, or null when the instance cannot be resolved.
         */
        Ref<const MaterialRenderProxy> ResolveMaterialProxy(
            const Ref<MaterialInstance>& instance
        );

        MaterialProxyResolver m_ProxyResolver;
        MaterialProxyCache m_ProxyCache;
        Scope<Renderer> m_Renderer;

        std::vector<MaterialRenderScene> m_SubmittedScenes;

        bool m_IsCollectingFrame = false;
    };
}
