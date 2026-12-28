#include "epch.h"
#include "MaterialSystem.h"

namespace Elixir::Materials
{
    MaterialSystem::MaterialSystem(
        const GraphicsContext* context,
        const SMaterialSystemConfig config,
        const ShaderLoader* shaderLoader,
        const Ref<Image>& colorTarget,
        const Ref<Image>& depthTarget
    ) : m_ProxyResolver(shaderLoader),
        m_ProxyCache(m_ProxyResolver),
        m_Renderer(CreateScope<Renderer>(
            context,
            config.InitialFrameCapacity,
            colorTarget,
            depthTarget
        )) {}

    bool MaterialSystem::SetRenderTargets(const Ref<Image>& color, const Ref<Image>& depth)
    {
        return m_Renderer->SetRenderTargets(color, depth);
    }

    void MaterialSystem::BeginFrame()
    {
        m_SubmittedScenes.clear();
        m_ProxyCache.PruneExpired();
        m_Renderer->BeginFrame();
        m_IsCollectingFrame = true;
    }

    void MaterialSystem::Submit(MaterialRenderScene scene)
    {
        EE_CORE_ASSERT(
            m_IsCollectingFrame,
            "Material scenes must be submitted after BeginFrame."
        )
        m_SubmittedScenes.push_back(std::move(scene));
    }

    void MaterialSystem::AddPasses(
        Elixir::Renderer::RenderGraphBuilder& graphBuilder,
        const Elixir::Renderer::SRGImageHandle sceneColor
    )
    {
        EE_CORE_ASSERT(m_IsCollectingFrame, "Material rendering requires BeginFrame.")

        std::vector<SPreparedScene> scenes;
        scenes.reserve(m_SubmittedScenes.size());

        for (const auto& scene : m_SubmittedScenes)
            scenes.push_back(PrepareScene(scene));

        m_IsCollectingFrame = false;
        m_Renderer->AddPasses(graphBuilder, sceneColor, scenes);
    }

    const SRenderResult& MaterialSystem::GetLastRenderResult() const
    {
        return m_Renderer->GetLastRenderResult();
    }

    SPreparedScene MaterialSystem::PrepareScene(const MaterialRenderScene& scene)
    {
        SPreparedScene prepared{
            .Scene = &scene,
        };

        for (const auto& item : scene.GetItems())
        {
            const auto& proxy = ResolveMaterialProxy(item.Material);
            if (!proxy) continue;

            prepared.Items.push_back({
                .Item = &item,
                .Proxy = proxy,
            });
        }

        return prepared;
    }

    Ref<const MaterialRenderProxy> MaterialSystem::ResolveMaterialProxy(
        const Ref<MaterialInstance>& instance
    )
    {
        return m_ProxyCache.Resolve(instance);
    }
}
