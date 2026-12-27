#include "epch.h"
#include "Renderer.h"

#include <Engine/Graphics/Image.h>
#include <Engine/Graphics/Sampler.h>
#include <Engine/Graphics/Pipeline/PipelineBuilder.h>
#include <Engine/Materials/MaterialSystem.h>
#include <Engine/Materials/Rendering/MaterialRenderScene.h>
#include <Engine/Renderer/RenderGraph/RenderGraphBuilder.h>

namespace Elixir::Materials::Rendering
{
    using Elixir::Renderer::ERGInitialContents;
    using Elixir::Renderer::RenderGraphBuilder;
    using Elixir::Renderer::RenderGraphPassContext;
    using Elixir::Renderer::SRGDepthStencilRenderTarget;
    using Elixir::Renderer::SRGImageHandle;
    using Elixir::Renderer::SRGPassParameters;
    using Elixir::Renderer::SRGColorRenderTarget;

    Renderer::Renderer(
        const GraphicsContext* context,
        const uint32_t materialCapacity,
        const Ref<Image>& colorTarget,
        const Ref<Image>& depthTarget
    ) : m_MaterialCapacity(materialCapacity),
        m_Textures(context),
        m_ColorTarget(colorTarget),
        m_DepthTarget(depthTarget ? depthTarget : context->GetDepthStencilRenderTarget()),
        m_FrameSlots(*context),
        m_Context(context)
    {
        EE_CORE_ASSERT(context, "Material renderer requires a graphics context.")
        EE_CORE_ASSERT(m_ColorTarget, "Material renderer requires a color target.")
        EE_CORE_ASSERT(
            m_MaterialCapacity > 0,
            "Material renderer frame capacity must be greater than zero."
        )

        for (size_t i = 0; i < m_Samplers.size(); ++i)
        {
            SSamplerCreateInfo settings;

            if (i > 0)
            {
                settings.MinFilter = ESamplerFilter::Nearest;
                settings.MagFilter = ESamplerFilter::Nearest;
                settings.MipmapMode = ESamplerMipmapMode::Nearest;
            }

            if (i != 1)
            {
                settings.AddressModeU = ESamplerAddressMode::ClampToEdge;
                settings.AddressModeV = ESamplerAddressMode::ClampToEdge;
            }

            m_Samplers[i] = Sampler::Create(context, settings);
        }

        m_FrameSlots.ForEach([this, context](SFrameSlot& slot)
        {
            slot.MaterialBuffer = DynamicStorageBuffer::Create(
                context,
                sizeof(SMaterialFrameData) * m_MaterialCapacity
            );
        });
    }

    bool Renderer::SetRenderTargets(const Ref<Image>& color, const Ref<Image>& depth)
    {
        if (!color || !depth || !color->IsValid() || !depth->IsValid() ||
            !(color->GetUsage() & EImageUsage::ColorAttachment) ||
            !(depth->GetUsage() & EImageUsage::DepthStencilAttachment) ||
            color->GetType() != EImageType::_2D || depth->GetType() != EImageType::_2D ||
            color->GetExtent().Width != depth->GetExtent().Width ||
            color->GetExtent().Height != depth->GetExtent().Height)
        {
            EE_CORE_ERROR("Material rendering requires matching two-dimensional color and depth targets.");
            return false;
        }

        if (color->GetFormat() != m_ColorTarget->GetFormat() ||
            depth->GetFormat() != m_DepthTarget->GetFormat())
            m_Pipelines.clear();

        m_ColorTarget = color;
        m_DepthTarget = depth;

        return true;
    }

    void Renderer::BeginFrame()
    {
        EE_CORE_ASSERT(m_Context, "Material renderer graphics context is unavailable.")

        m_CurrentFrameNumber = m_Context->GetFrameNumber();
        m_Textures.BeginFrame(m_CurrentFrameNumber);
    }

    SRenderResult Renderer::RenderFrame(const std::span<const SPreparedScene> scenes)
    {
        EE_PROFILE_ZONE_SCOPED_NAMED("Materials::Renderer::RenderFrame")
        SRenderResult result{};

        EE_CORE_ASSERT(m_ColorTarget, "Material rendering requires a color target.")

        EE_CORE_ASSERT(
            m_CurrentFrameNumber == m_Context->GetFrameNumber(),
            "Material rendering requires BeginFrame for the current graphics frame."
        )

        if (scenes.empty())
        {
            m_Textures.EndFrame();
            return result;
        }

        if (m_Textures.GetFallbackIndex() == UINT32_MAX)
        {
            EE_CORE_ERROR("Material fallback texture registration failed.")
            m_Textures.EndFrame();
            return result;
        }

        FrameTable materialTable{
            m_MaterialCapacity,
            m_Textures.GetFallbackIndex(),
            [this](const Ref<Texture>& texture)
            {
                return m_Textures.Resolve(texture);
            }
        };

        std::vector<SPreparedRenderScene> preparedScenes;
        preparedScenes.reserve(scenes.size());

        for (const auto& scene : scenes)
            preparedScenes.push_back(PrepareScene(scene, materialTable));

        m_Textures.EndFrame();

        if (!materialTable.GetData().empty())
        {
            GetActiveMaterialBuffer()->UpdateData(
                materialTable.GetData().data(),
                materialTable.GetData().size() * sizeof(SMaterialFrameData)
            );
        }

        result.MaterialCount = materialTable.GetCount();

        RenderGraphBuilder builder;
        AddPasses(builder, preparedScenes, result);

        const auto graph = std::move(builder).Build();
        if (!graph)
            return result;

        const auto cmd = m_Context->GetSecondaryCommandBuffer("Materials");
        cmd->Begin();

        graph->Execute(cmd);

        cmd->End();
        m_Context->EnqueueSecondaryCommandBuffer(cmd);

        return result;
    }

    void Renderer::AddPasses(
        RenderGraphBuilder& builder,
        const std::span<const SPreparedRenderScene> scenes,
        SRenderResult& result
    )
    {
        // Sort background-dependent surfaces across all submissions, not just within one scene.
        struct SOrderedItem
        {
            const MaterialRenderScene* Scene;
            SPreparedRenderItem Prepared;
        };

        std::vector<SOrderedItem> transparentItems;

        // Draws of the next pass, in recording order.
        std::vector<SPreparedRenderScene> draws;
        bool needsSceneColorCopy = false;

        for (const auto& scene : scenes)
        {
            SPreparedRenderScene opaque{ .Scene = scene.Scene };
            for (const auto& item : scene.Items)
            {
                const bool needsBackground = RequiresSceneColorCopy(item);
                needsSceneColorCopy |= needsBackground;

                if (needsBackground ||
                    item.Proxy->GetBlendMode() == EMaterialBlendMode::Translucent ||
                    item.Proxy->GetBlendMode() == EMaterialBlendMode::Additive)
                    transparentItems.push_back({ scene.Scene, item });
                else
                    opaque.Items.push_back(item);
            }

            draws.push_back(std::move(opaque));
        }

        std::ranges::stable_sort(
            transparentItems,
            [](const SOrderedItem& left, const SOrderedItem& right)
            {
                return left.Prepared.Item->SortDepth > right.Prepared.Item->SortDepth;
            }
        );

        const auto sceneColor = builder.RegisterExternalImage("Scene Color", m_ColorTarget);
        const auto sceneDepth = builder.RegisterExternalImage(
            "Scene Depth",
            m_DepthTarget,
            ERGInitialContents::None
        );
        builder.MarkOutput(sceneColor);

        SRGImageHandle sceneColorCopy;
        const bool hasSceneColorCopy = needsSceneColorCopy && PrepareSceneColorCopy();
        if (hasSceneColorCopy)
        {
            sceneColorCopy = builder.RegisterExternalImage(
                "Scene Color Copy",
                m_FrameSlots.GetCurrent().SceneColorCopy,
                ERGInitialContents::None
            );
        }

        std::string name = "Opaque";
        SRGPassParameters parameters{
            .Color = SRGColorRenderTarget{ sceneColor },
            .DepthStencil = SRGDepthStencilRenderTarget{ sceneDepth, ELoadAction::Clear }
        };

        // Adds the pass that records the draws collected so far.
        const auto addDrawPass = [&]
        {
            auto execute = [this, &result, draws = std::move(draws)](
                const RenderGraphPassContext& context
            )
            {
                for (const auto& scene : draws)
                {
                    const auto recorded = RecordScene(context.GetCommandBuffer(), scene);
                    result.BatchCount += recorded.BatchCount;
                    result.DrawCount += recorded.DrawCount;
                }
            };
            builder.AddPass(name, parameters, std::move(execute));
            draws.clear();
        };

        for (const auto& item : transparentItems)
        {
            if (RequiresSceneColorCopy(item.Prepared))
            {
                if (!hasSceneColorCopy) continue;

                addDrawPass();

                // Each layer sees opaque geometry and all transparent layers already behind it.
                builder.AddPass(
                    "Copy Scene Color",
                    {
                        .Images = {
                            { sceneColor, EResourceAccess::TransferSrc },
                            { sceneColorCopy, EResourceAccess::TransferDst }
                        }
                    },
                    [sceneColor, sceneColorCopy](const RenderGraphPassContext& context)
                    {
                        const auto source = context.GetImage(sceneColor);
                        const auto copy = context.GetImage(sceneColorCopy);
                        if (source && copy)
                            source->Copy(context.GetCommandBuffer(), copy);
                    }
                );

                name = "Transparent";
                parameters.Images = {{ sceneColorCopy, EResourceAccess::ShaderReadGraphics }};
                parameters.DepthStencil->LoadAction = ELoadAction::Load;
            }

            draws.push_back({ .Scene = item.Scene, .Items = { item.Prepared } });
        }

        addDrawPass();
    }

    bool Renderer::RequiresSceneColorCopy(const SPreparedRenderItem& item)
    {
        if (!item.Item || !item.Proxy)
            return false;

        if (item.Proxy->GetShadingModel() == EMaterialShadingModel::Transmission)
            return true;

        const auto compiled = item.Proxy->GetCompiledMaterial();
        if (!compiled) return false;

        const auto& shader = compiled->GetShader(GetShaderVariant(item.Item->Pass));
        return shader && shader->HasBinding("sceneColorTexture");
    }

    bool Renderer::PrepareSceneColorCopy()
    {
        if (!(m_ColorTarget->GetUsage() & EImageUsage::TransferSrc) ||
            m_ColorTarget->GetLayout() != EImageLayout::General)
        {
            EE_CORE_ERROR(
                "Scene-color sampling requires a color target with TransferSrc usage and "
                "General layout."
            )
            return false;
        }

        auto& image = m_FrameSlots.GetCurrent().SceneColorCopy;
        const auto extent = m_ColorTarget->GetExtent();

        if (!image ||
            image->GetExtent().Width != extent.Width ||
            image->GetExtent().Height != extent.Height ||
            image->GetFormat() != m_ColorTarget->GetFormat())
        {
            auto replacement = Image::Create(
                m_Context,
                {
                    .Width = extent.Width,
                    .Height = extent.Height,
                    .Depth = 1,
                    .Type = EImageType::_2D,
                    .Format = m_ColorTarget->GetFormat(),
                    .Usage = EImageUsage::Sampled | EImageUsage::TransferDst,
                    .InitialLayout = EImageLayout::General,
                }
            );

            if (!replacement || !replacement->IsValid())
            {
                EE_CORE_ERROR("Could not allocate transmission scene color.")
                return false;
            }

            image = std::move(replacement);
        }

        return true;
    }

    std::optional<SProgramKey> Renderer::GetProgramKey(
        const EMaterialPass pass,
        const MaterialRenderProxy& material
    )
    {
        const auto usage = GetUsage(pass);
        const auto compiled = material.GetCompiledMaterial();
        if (!compiled || compiled->GetUsage() != usage)
            return std::nullopt;

        const auto& shader = compiled->GetShader(GetShaderVariant(pass));
        if (!shader)
            return std::nullopt;

        return SProgramKey{ .Identity = shader.get() };
    }

    EMaterialUsage Renderer::GetUsage(const EMaterialPass pass)
    {
        switch (pass)
        {
            case EMaterialPass::Surface:        return EMaterialUsage::Surface;
            case EMaterialPass::ParticleSprite:
            case EMaterialPass::ParticleRibbon:
            case EMaterialPass::ParticleStrand:
            case EMaterialPass::ParticleMesh:   return EMaterialUsage::Particle;
        }

        EE_CORE_ASSERT(false, "Material pass does not have a material usage.")
        return EMaterialUsage::Particle;
    }

    Compilation::EMaterialShaderVariant Renderer::GetShaderVariant(const EMaterialPass pass)
    {
        switch (pass)
        {
            case EMaterialPass::Surface:
                return Compilation::EMaterialShaderVariant::Surface;
            case EMaterialPass::ParticleSprite:
                return Compilation::EMaterialShaderVariant::ParticleSprite;
            case EMaterialPass::ParticleRibbon:
                return Compilation::EMaterialShaderVariant::ParticleRibbon;
            case EMaterialPass::ParticleMesh:
                return Compilation::EMaterialShaderVariant::ParticleMesh;
            case EMaterialPass::ParticleStrand:
                return Compilation::EMaterialShaderVariant::ParticleStrand;
        }

        EE_CORE_ASSERT(false, "Material pass does not have a shader variant.")
        return Compilation::EMaterialShaderVariant::ParticleSprite;
    }

    uint32_t Renderer::GetPassOrder(const EMaterialPass pass)
    {
        switch (pass)
        {
            case EMaterialPass::Surface:        return 0;
            case EMaterialPass::ParticleSprite: return 3;
            case EMaterialPass::ParticleRibbon: return 2;
            case EMaterialPass::ParticleStrand:
            case EMaterialPass::ParticleMesh:   return 1;
        }

        return UINT32_MAX;
    }

    Renderer::SPreparedRenderScene Renderer::PrepareScene(
        const SPreparedScene& scene,
        FrameTable& materialTable
    )
    {
        SPreparedRenderScene prepared{
            .Scene = scene.Scene,
        };

        if (!scene.Scene) return prepared;

        for (const auto& resolved : scene.Items)
        {
            if (!resolved.Item || !resolved.Proxy) continue;

            const auto materialIndex = materialTable.Add(*resolved.Proxy);
            if (!materialIndex)
            {
                EE_CORE_ERROR("Material frame capacity exceeded or texture registration failed.")
                continue;
            }

            prepared.Items.push_back({
                .Item = resolved.Item,
                .Proxy = resolved.Proxy,
                .MaterialIndex = *materialIndex,
            });
        }

        return prepared;
    }

    SRenderResult Renderer::RecordScene(
        const Ref<CommandBuffer>& cmd,
        const SPreparedRenderScene& scene
    )
    {
        SRenderResult result{};

        if (!cmd || !scene.Scene) return result;

        std::vector<SBatch> batches;
        std::vector<const SPreparedRenderItem*> translucentItems;

        for (const auto& prepared : scene.Items)
        {
            if (!prepared.Item || !prepared.Proxy) continue;

            const auto& item = *prepared.Item;

            if (prepared.Proxy->GetBlendMode() == EMaterialBlendMode::Translucent ||
                prepared.Proxy->GetBlendMode() == EMaterialBlendMode::Additive)
            {
                translucentItems.push_back(&prepared);
                continue;
            }

            const auto* geometry = scene.Scene->FindGeometry(item.GeometryIndex);
            EE_CORE_ASSERT(geometry, "Material render item geometry is unavailable.");
            if (!geometry) continue;

            const auto program = GetProgramKey(item.Pass, *prepared.Proxy);
            EE_CORE_ASSERT(program, "Material render item does not support its requested pass.")
            if (!program) continue;

            const SBatchKey key{
                .Pass = item.Pass,
                .BlendMode = prepared.Proxy->GetBlendMode(),
                .DoubleSided = prepared.Proxy->IsDoubleSided(),
                .GeometryIndex = item.GeometryIndex,
                .Indexed = item.IndexedDraw.has_value(),
                .Program = *program
            };

            auto batch = std::ranges::find_if(
                batches,
                [&key](const SBatch& candidate)
                {
                    return candidate.Key == key;
                }
            );

            if (batch == batches.end())
            {
                batches.push_back({ .Key = key });
                batch = std::prev(batches.end());
            }

            batch->Items.push_back(&prepared);
        }

        std::ranges::stable_sort(
            batches,
            [](const SBatch& left, const SBatch& right)
            {
                if (left.Key.Pass != right.Key.Pass)
                    return GetPassOrder(left.Key.Pass) < GetPassOrder(right.Key.Pass);

                if (left.Key.BlendMode != right.Key.BlendMode)
                    return left.Key.BlendMode < right.Key.BlendMode;

                if (left.Key.GeometryIndex != right.Key.GeometryIndex)
                    return left.Key.GeometryIndex < right.Key.GeometryIndex;

                return std::less<const void*>{}(
                    left.Key.Program.Identity,
                    right.Key.Program.Identity
                );
            }
        );

        std::ranges::stable_sort(
            translucentItems,
            [](const SPreparedRenderItem* left, const SPreparedRenderItem* right)
            {
                return left->Item->SortDepth > right->Item->SortDepth;
            }
        );

        for (const auto& prepared : translucentItems)
        {
            const auto& item = *prepared->Item;
            const auto* geometry = scene.Scene->FindGeometry(item.GeometryIndex);
            EE_CORE_ASSERT(geometry, "Material render item geometry is unavailable.")
            if (!geometry) continue;

            const auto program = GetProgramKey(item.Pass, *prepared->Proxy);
            EE_CORE_ASSERT(program, "Material render item does not support its requested pass.")
            if (!program) continue;

            batches.push_back({
                .Key = {
                    .Pass = item.Pass,
                    .BlendMode = prepared->Proxy->GetBlendMode(),
                    .DoubleSided = prepared->Proxy->IsDoubleSided(),
                    .GeometryIndex = item.GeometryIndex,
                    .Indexed = item.IndexedDraw.has_value(),
                    .Program = *program,
                },
                .Items = { prepared },
            });
        }

        for (const auto& batch : batches)
        {
            if (batch.Items.empty()) continue;

            const auto* geometry = scene.Scene->FindGeometry(batch.Key.GeometryIndex);
            if (!geometry) continue;

            const auto& first = *batch.Items.front();
            const auto prepared = PreparePass({
                .Pass = batch.Key.Pass,
                .Material = first.Proxy.get(),
                .Pipeline = geometry->Pipeline,
                .ExternalResources = {
                    .ConstantBuffers = geometry->ConstantBuffers,
                    .StorageBuffers = geometry->StorageBuffers,
                    .Textures = geometry->Textures,
                    .Samplers = geometry->Samplers,
                },
                .MaterialBuffer = GetActiveMaterialBuffer(),
                .InitialPushConstants = std::span{
                    first.Item->PushConstants.Data.data(),
                    first.Item->PushConstants.Size
                },
            });
            if (!prepared) continue;

            ++result.BatchCount;
            prepared->Pipeline->Bind(cmd);

            for (const auto& binding : geometry->VertexBuffers)
            {
                cmd->BindBuffer<VertexBuffer>(
                    binding.Buffer,
                    std::span<uint64_t>{},
                    1,
                    binding.Binding
                );
            }

            if (batch.Key.Indexed)
            {
                cmd->BindIndexBuffer(geometry->IndexBuffer, geometry->IndexType);
            }

            for (const auto* resolved : batch.Items)
            {
                const auto constants = resolved->Item->PushConstants.Resolve(
                    resolved->MaterialIndex
                );

                prepared->Shader->SetPushConstant(
                    cmd,
                    "pc",
                    const_cast<std::byte*>(constants.data()),
                    resolved->Item->PushConstants.Size
                );

                if (const auto& indexed = resolved->Item->IndexedDraw)
                {
                    cmd->DrawIndexed(
                        indexed->IndexCount,
                        resolved->Item->Draw.InstanceCount,
                        indexed->FirstIndex,
                        indexed->VertexOffset,
                        resolved->Item->Draw.FirstInstance
                    );
                }
                else
                {
                    cmd->Draw(
                        resolved->Item->Draw.VertexCount,
                        resolved->Item->Draw.InstanceCount,
                        resolved->Item->Draw.FirstVertex,
                        resolved->Item->Draw.FirstInstance
                    );
                }

                ++result.DrawCount;
            }
        }

        return result;
    }

    std::optional<SPreparedPass> Renderer::PreparePass(const SPassRequest& request)
    {
        if (!request.Material || !request.Pipeline.VertexLayout || !request.MaterialBuffer)
            return std::nullopt;

        const auto program = GetProgramKey(request.Pass, *request.Material);
        if (!program)
            return std::nullopt;

        const auto compiled = request.Material->GetCompiledMaterial();
        const auto& shader = compiled->GetShader(GetShaderVariant(request.Pass));

        if (!BindDescriptorResources(shader, request))
            return std::nullopt;

        if (!request.InitialPushConstants.empty())
        {
            shader->SetPushConstant(
                "pc",
                const_cast<void*>(static_cast<const void*>(request.InitialPushConstants.data())),
                request.InitialPushConstants.size()
            );
        }

        return SPreparedPass{
            .Shader = shader,
            .Pipeline = GetPipeline(
                request.Pass,
                request.Material->GetShadingModel(),
                request.Material->GetBlendMode(),
                shader,
                request.Material->IsDoubleSided(),
                request.Pipeline
            ),
        };
    }

    const Ref<DynamicStorageBuffer>& Renderer::GetActiveMaterialBuffer() const
    {
        EE_CORE_ASSERT(m_Context, "Material renderer graphics context is unavailable.")
        return m_FrameSlots.GetCurrent().MaterialBuffer;
    }

    Ref<GraphicsPipeline> Renderer::GetPipeline(
        const EMaterialPass pass,
        const EMaterialShadingModel shadingModel,
        const EMaterialBlendMode blendMode,
        const Ref<Shader>& shader,
        const bool doubleSided,
        const SPipelineRequest& request
    )
    {
        const SPipelineKey key{
            .Pass = pass,
            .ShadingModel = shadingModel,
            .BlendMode = blendMode,
            .Shader = shader.get(),
            .VertexLayoutKey = request.VertexLayoutKey,
            .DoubleSided = doubleSided,
        };

        if (const auto found = m_Pipelines.find(key); found != m_Pipelines.end())
            return found->second;

        const auto depthTarget = m_DepthTarget;

        const auto colorFormat = m_ColorTarget->GetFormat();
        const auto depthFormat = (EDepthStencilImageFormat)depthTarget->GetFormat();

        PipelineBuilder builder;
        builder.SetShader(shader);
        builder.SetInputTopology(EPrimitiveTopology::TriangleList);
        builder.SetPolygonMode(EPolygonMode::Fill);
        builder.SetColorAttachmentFormat(colorFormat);
        builder.SetDepthAttachmentFormat(depthFormat);
        builder.SetBufferLayout(*request.VertexLayout);
        builder.DisableBlending();

        switch (pass)
        {
            case EMaterialPass::Surface:
            case EMaterialPass::ParticleMesh:
            case EMaterialPass::ParticleStrand:
                builder.SetCullMode(
                    doubleSided ? ECullMode::None : ECullMode::Back,
                    EFrontFace::CounterClockwise
                );
                break;
            case EMaterialPass::ParticleSprite:
            case EMaterialPass::ParticleRibbon:
                builder.SetCullMode(ECullMode::None, EFrontFace::CounterClockwise);
                builder.DisableDepthTest();
                break;
        }

        if (blendMode == EMaterialBlendMode::Translucent)
            builder.EnableAlphaBlending();
        else if (blendMode == EMaterialBlendMode::Additive)
            builder.EnableAdditiveBlending();

        auto info = builder.GetCreateInfo();

        if (pass == EMaterialPass::Surface || pass == EMaterialPass::ParticleMesh || pass == EMaterialPass::ParticleStrand)
        {
            const auto depthWrite = blendMode != EMaterialBlendMode::Translucent &&
                blendMode != EMaterialBlendMode::Additive &&
                shadingModel != EMaterialShadingModel::Transmission;

            info.DepthStencil.DepthTestEnable = true;
            info.DepthStencil.DepthWriteEnable = depthWrite;
            info.DepthStencil.DepthCompareOp = ECompareOp::LessOrEqual;
        }

        const auto pipeline = GraphicsPipeline::Create(m_Context, info);
        m_Pipelines.emplace(key, pipeline);
        return pipeline;
    }

    bool Renderer::BindDescriptorResources(
        const Ref<Shader>& shader,
        const SPassRequest& request
    )
    {
        SDescriptorBindingState state{
            .Pass = request.Pass,
        };

        state.ExternalResources.reserve(
            request.ExternalResources.GetResourceCount()
        );

        for (const auto& binding : request.ExternalResources.ConstantBuffers)
        {
            state.ExternalResources.push_back({
                .Name = std::string(binding.Name),
                .Type = EDescriptorBindingType::ConstantBuffer,
            });
        }

        for (const auto& binding : request.ExternalResources.StorageBuffers)
        {
            state.ExternalResources.push_back({
                .Name = std::string(binding.Name),
                .Type = EDescriptorBindingType::StorageBuffer,
            });
        }

        for (const auto& binding : request.ExternalResources.Textures)
        {
            state.ExternalResources.push_back({
                .Name = std::string(binding.Name),
                .Type = EDescriptorBindingType::Texture
            });
        }

        for (const auto& binding : request.ExternalResources.Samplers)
        {
            state.ExternalResources.push_back({
                .Name = std::string(binding.Name),
                .Type = EDescriptorBindingType::Sampler
            });
        }

        const auto found = m_DescriptorBindings.find(shader.get());
        if (found != m_DescriptorBindings.end())
        {
            if (found->second != state)
            {
                EE_CORE_ERROR("Material shader descriptor bindings changed after initialization.")
                return false;
            }
        }
        else
        {
            m_DescriptorBindings.emplace(shader.get(), std::move(state));
        }

        for (const auto& binding : request.ExternalResources.ConstantBuffers)
            shader->BindConstantBuffer(binding.Name, binding.Buffer);

        for (const auto& binding : request.ExternalResources.StorageBuffers)
            shader->BindStorageBuffer(binding.Name, binding.Buffer);

        for (const auto& binding : request.ExternalResources.Textures)
            shader->BindTexture(binding.Name, binding.Texture);

        for (const auto& binding : request.ExternalResources.Samplers)
            shader->BindSampler(binding.Name, binding.Sampler);

        if (shader->HasBinding("sceneColorTexture"))
        {
            const auto& sceneColorCopy = m_FrameSlots.GetCurrent().SceneColorCopy;
            if (!sceneColorCopy) return false;

            shader->BindImage("sceneColorTexture", sceneColorCopy);
            shader->BindSampler("sceneColorSampler", m_Textures.GetSampler());
        }

        if (shader->HasBinding("materials"))
            shader->BindStorageBuffer("materials", request.MaterialBuffer);
        if (shader->HasBinding("sprites"))
            shader->BindImageSet("sprites", m_Textures.GetImageSet());
        if (shader->HasBinding("spriteSampler"))
            shader->BindSampler("spriteSampler", m_Textures.GetSampler());
        if (shader->HasBinding("textures"))
            shader->BindImageSet("textures", m_Textures.GetImageSet());
        if (shader->HasBinding("texSampler"))
            shader->BindSampler("texSampler", m_Textures.GetSampler());

        constexpr std::array samplerNames{
            "linearClamp",
            "pointWrap",
            "pointClamp"
        };

        for (size_t i = 0; i < samplerNames.size(); ++i)
        {
            if (shader->HasBinding(samplerNames[i]))
                shader->BindSampler(samplerNames[i], m_Samplers[i]);
        }

        return true;
    }
}
