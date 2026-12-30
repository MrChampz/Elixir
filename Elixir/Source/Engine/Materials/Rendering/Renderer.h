#pragma once

#include <Engine/Graphics/Buffer.h>
#include <Engine/Graphics/FrameSlotState.h>
#include <Engine/Graphics/Pipeline/Pipeline.h>
#include <Engine/Materials/Rendering/FrameTable.h>
#include <Engine/Materials/Rendering/MaterialRenderProxy.h>
#include <Engine/Materials/Rendering/TextureRegistry.h>
#include <Engine/Renderer/RenderGraph/RenderGraphDefinitions.h>

namespace Elixir
{
    class Image;
    class ShaderLoader;
}

namespace Elixir::Materials { struct SMaterialSystemConfig; }
namespace Elixir::Renderer { class RenderGraphBuilder; }

namespace Elixir::Materials::Rendering
{
    class MaterialRenderScene;
    struct SRenderItem;

    /**
     * @brief Identifies a material render pass.
     */
    enum class EMaterialPass : uint8_t
    {
        Surface,
        ParticleSprite,
        ParticleRibbon,
        ParticleMesh,
        ParticleStrand,
    };

    /**
     * @brief Identifies a compiled material program.
     *
     * The identity is suitable for grouping render items that use the same shader.
     */
    struct SProgramKey
    {
        /** Opaque identity of the compiled shader program. */
        const void* Identity = nullptr;

        /** @brief Checks whether this key identifies a program. */
        explicit operator bool() const { return Identity != nullptr; }

        /** @brief Compares two program keys. */
        bool operator==(const SProgramKey&) const = default;
    };

    /**
     * @brief Associates a scene draw with resolved material data.
     */
    struct SResolvedRenderItem
    {
        /** Source draw item owned by the render scene. */
        const SRenderItem* Item = nullptr;

        /** Immutable material data resolved by MaterialSystem. */
        Ref<const MaterialRenderProxy> Proxy;
    };

    /** @brief Stores material proxies resolved for one render scene. */
    struct SPreparedScene
    {
        /** Scene that owns geometry and source draw items. */
        const MaterialRenderScene* Scene = nullptr;

        /** Draw items with their already resolved material proxies. */
        std::vector<SResolvedRenderItem> Items;
    };

    /**
     * @brief Reports the work recorded by a material renderer.
     */
    struct SRenderResult
    {
        /** Number of unique materials uploaded for the rendered frame. */
        uint32_t MaterialCount = 0;

        /** Number of material batches rendered. */
        uint32_t BatchCount = 0;

        /** Number of draw commands recorded. */
        uint32_t DrawCount = 0;
    };

    /**
     * @brief Describes the vertex input layout for a material pipeline.
     */
    struct SPipelineRequest
    {
        /** Stable key that identifies the vertex layout. */
        uint64_t VertexLayoutKey = 0;

        /** Vertex layout used to create the graphics pipeline. */
        const BufferLayout* VertexLayout = nullptr;
    };

    /** @brief Describes the formats of the targets that a material pipeline draws to. */
    struct STargetFormats
    {
        /** Format of the image that receives the color output. */
        EImageFormat RenderTarget = EImageFormat::Undefined;

        /** Format of the depth-stencil image, or Undefined without one. */
        EDepthStencilImageFormat DepthStencil = EDepthStencilImageFormat::Undefined;

        /** @brief Compares two sets of target formats. */
        bool operator==(const STargetFormats&) const = default;
    };

    /** @brief Associates a constant buffer with a shader binding name. */
    struct SConstantBufferBinding
    {
        /** Name of the binding in the shader. */
        std::string Name;

        /** Constant buffer to bind. */
        Ref<UniformBuffer> Buffer;
    };

    /** @brief Associates a storage buffer with a shader binding name. */
    struct SStorageBufferBinding
    {
        /** Name of the binding in the shader. */
        std::string Name;

        /** Storage buffer to bind. */
        Ref<Buffer> Buffer;
    };

    /** @brief Associates a texture with a shader binding name. */
    struct STextureBinding
    {
        /** Name of the binding in the shader. */
        std::string Name;

        /** Texture to bind. */
        Ref<Texture> Texture;
    };

    /** @brief Associates a sampler with a shader binding name. */
    struct SSamplerBinding
    {
        /** Name of the binding in the shader. */
        std::string Name;

        /** Sampler to bind. */
        Ref<Sampler> Sampler;
    };

    /**
     * @brief Groups external buffers required by a material pass.
     */
    struct SExternalResources
    {
        /** Constant buffers to bind. The caller keeps the array alive. */
        std::span<const SConstantBufferBinding> ConstantBuffers;

        /** Storage buffers to bind. The caller keeps the array alive. */
        std::span<const SStorageBufferBinding> StorageBuffers;

        /** Textures to bind. The caller keeps the array alive. */
        std::span<const STextureBinding> Textures;

        /** Samplers to bind. The caller keeps the array alive. */
        std::span<const SSamplerBinding> Samplers;

        /**
         * @brief Returns the number of external resource bindings.
         * @return Total number of constant and storage buffer bindings.
         */
        uint32_t GetResourceCount() const
        {
            return (uint32_t)(
                ConstantBuffers.size() +
                StorageBuffers.size() +
                Textures.size() +
                Samplers.size()
            );
        }
    };

    /**
     * @brief Describes the resources required to prepare one material pass.
     */
    struct SPassRequest
    {
        /** Material pass to prepare. */
        EMaterialPass Pass = EMaterialPass::Surface;

        /** Resolved material data for the pass. */
        const MaterialRenderProxy* Material = nullptr;

        /** Pipeline requirements for the pass. */
        SPipelineRequest Pipeline;

        /** Formats of the targets bound while the pass draws. */
        STargetFormats Targets;

        /** External buffers required by the pass. */
        SExternalResources ExternalResources;

        /** Per-frame buffer that stores resolved material data. */
        Ref<DynamicStorageBuffer> MaterialBuffer;

        /** Copy of the scene behind the draws, or null when the pass does not sample it. */
        Ref<Image> SceneColorCopy;

        /** Push constants applied before the first draw. */
        std::span<const std::byte> InitialPushConstants;
    };

    /**
     * @brief Stores a prepared shader and graphics pipeline.
     */
    struct SPreparedPass
    {
        /** Shader prepared for the material pass. */
        Ref<Shader> Shader;

        /** Graphics pipeline prepared for the material pass. */
        Ref<GraphicsPipeline> Pipeline;

        /** @brief Checks whether the shader and pipeline are available. */
        explicit operator bool() const { return Shader && Pipeline; }
    };

    /**
     * @brief Owns frame material resources and records material draw commands.
     *
     * The renderer owns texture bindings, per-frame material buffers, descriptor
     * bindings, and graphics pipelines.
     */
    class ELIXIR_API Renderer final
    {
    public:
        /**
         * @brief Creates a material renderer.
         * @param context Graphics context used to create pipelines.
         * @param materialCapacity Maximum unique materials supported by one frame.
         * @pre context remains valid for the renderer lifetime.
         */
        Renderer(const GraphicsContext* context, uint32_t materialCapacity);

        /** @brief Selects resources for the current graphics frame. */
        void BeginFrame();

        /**
         * @brief Adds the passes that draw all resolved material scenes, in order.
         *
         * An invalid target handle logs an error and adds no passes. Materials that sample
         * the scene color need a color target with TransferSrc usage and General layout. With
         * any other target, their surfaces are skipped with an error.
         *
         * @param graphBuilder Builder of the frame graph that receives the passes. It needs an
         * image pool when a material samples the scene color.
         * @param sceneColor Render target that the materials draw over.
         * @param sceneDepth Depth-stencil target cleared before the first draw. It has the
         * same size as sceneColor.
         * @param scenes Scenes with material proxies resolved by MaterialSystem.
         * @pre The material render scenes stay valid until the graph executes in this frame.
         */
        void AddPasses(
            Elixir::Renderer::RenderGraphBuilder& graphBuilder,
            Elixir::Renderer::SRGImageHandle sceneColor,
            Elixir::Renderer::SRGImageHandle sceneDepth,
            std::span<const SPreparedScene> scenes
        );

        /**
         * @brief Returns the work recorded for the last frame.
         * @return Counts of materials, batches, and draws. Batches and draws are counted while
         * the graph executes.
         */
        const SRenderResult& GetLastRenderResult() const { return m_LastResult; }

        /**
         * @brief Returns the program key for a material pass.
         * @param pass Material pass.
         * @param material Resolved material data.
         * @return Program key, or no value if the material does not support the pass.
         */
        static std::optional<SProgramKey> GetProgramKey(
            EMaterialPass pass,
            const MaterialRenderProxy& material
        );

        /**
         * @brief Returns the material usage required by a render pass.
         * @param pass Material pass.
         * @return Corresponding material usage.
         */
        static EMaterialUsage GetUsage(EMaterialPass pass);

        /**
         * @brief Returns the draw order for a material pass.
         *
         * Lower values are rendered first.
         *
         * @param pass Material pass.
         * @return Render-order value for the pass.
         */
        static uint32_t GetPassOrder(EMaterialPass pass);

    private:
        // Selects the shader variant that implements a material render pass.
        static Compilation::EMaterialShaderVariant GetShaderVariant(EMaterialPass pass);

        /** Identifies the type of a cached descriptor binding. */
        enum class EDescriptorBindingType : uint8_t
        {
            ConstantBuffer,
            StorageBuffer,
            Texture,
            Sampler,
        };

        /** Describes one descriptor binding used by a shader. */
        struct SDescriptorBinding
        {
            /** Name of the binding in the shader. */
            std::string Name;

            /** Kind of resource that the binding holds. */
            EDescriptorBindingType Type = EDescriptorBindingType::ConstantBuffer;

            bool operator==(const SDescriptorBinding&) const = default;
        };

        /** Stores the descriptor bindings established for a shader. */
        struct SDescriptorBindingState
        {
            /** Material pass that uses the shader. */
            EMaterialPass Pass = EMaterialPass::ParticleSprite;

            /** Bindings supplied from outside the material. */
            std::vector<SDescriptorBinding> ExternalResources;

            bool operator==(const SDescriptorBindingState&) const = default;
        };

        /** Identifies a cached graphics pipeline. */
        struct SPipelineKey
        {
            /** Material pass that draws. */
            EMaterialPass Pass = EMaterialPass::ParticleSprite;

            /** Shading model of the material. */
            EMaterialShadingModel ShadingModel = EMaterialShadingModel::Lit;

            /** Blend mode of the material. */
            EMaterialBlendMode BlendMode = EMaterialBlendMode::Opaque;

            /** Shader that the pipeline runs. */
            const Shader* Shader = nullptr;

            /** Stable key that identifies the vertex layout. */
            uint64_t VertexLayoutKey = 0;

            /** Whether the material draws both sides of each face. */
            bool DoubleSided = false;

            /** Formats of the targets that the pipeline draws to. */
            STargetFormats Targets;

            bool operator==(const SPipelineKey&) const = default;
        };

        /** Hashes a graphics pipeline key. */
        struct SPipelineKeyHasher
        {
            size_t operator()(const SPipelineKey& key) const
            {
                size_t hash = Hash::Hash<uint32_t>(static_cast<uint32_t>(key.Pass));
                Hash::HashCombine(hash, Hash::Hash<uint32_t>((uint32_t)key.ShadingModel));
                Hash::HashCombine(hash, Hash::Hash<uint32_t>((uint32_t)key.BlendMode));
                Hash::HashCombine(hash, Hash::Hash<const Shader*>(key.Shader));
                Hash::HashCombine(hash, Hash::Hash<uint64_t>(key.VertexLayoutKey));
                Hash::HashCombine(hash, Hash::Hash<bool>(key.DoubleSided));

                const auto& targets = key.Targets;
                Hash::HashCombine(hash, Hash::Hash<uint32_t>((uint32_t)targets.RenderTarget));
                Hash::HashCombine(hash, Hash::Hash<uint32_t>((uint32_t)targets.DepthStencil));

                return hash;
            }
        };

        /** Stores data needed to record one material draw. */
        struct SPreparedRenderItem
        {
            /** Source draw item owned by the render scene. */
            const SRenderItem* Item = nullptr;

            /** Resolved data of the material. */
            Ref<const MaterialRenderProxy> Proxy;

            /** Index of the material in the frame material table. */
            uint32_t MaterialIndex = UINT32_MAX;
        };

        /** Stores frame-table indices assigned to one render scene. */
        struct SPreparedRenderScene
        {
            /** Scene that owns geometry and source draw items. */
            const MaterialRenderScene* Scene = nullptr;

            /** Draw items with their material indices. */
            std::vector<SPreparedRenderItem> Items;
        };

        /** Stores resources that are safe to reuse for one graphics frame slot. */
        struct SFrameSlot
        {
            /** Buffer that stores the material data of the frame. */
            Ref<DynamicStorageBuffer> MaterialBuffer;
        };

        struct SBatchKey
        {
            /** Material pass that draws. */
            EMaterialPass Pass = EMaterialPass::ParticleSprite;

            /** Blend mode of the material. */
            EMaterialBlendMode BlendMode = EMaterialBlendMode::Opaque;

            /** Whether the material draws both sides of each face. */
            bool DoubleSided = false;

            /** Index of the geometry in the render scene. */
            uint32_t GeometryIndex = UINT32_MAX;

            /** Whether the draws use an index buffer. */
            bool Indexed = false;

            /** Compiled program of the material. */
            SProgramKey Program;

            bool operator==(const SBatchKey&) const = default;
        };

        struct SBatch
        {
            /** State shared by every draw of the batch. */
            SBatchKey Key;

            /** Draws in recording order. */
            std::vector<const SPreparedRenderItem*> Items;
        };

        /** Builds render items for one scene using the frame material table. */
        static SPreparedRenderScene PrepareScene(
            const SPreparedScene& scene,
            FrameTable& materialTable
        );

        /**
         * @brief Records draw commands for a scene with prepared material indices.
         * @param cmd Command buffer that is rendering to the targets.
         * @param scene Scene with prepared material indices.
         * @param targets Formats of the bound targets.
         * @param sceneColorCopy Copy that the draws can sample, or null without one.
         */
        SRenderResult RecordScene(
            const Ref<CommandBuffer>& cmd,
            const SPreparedRenderScene& scene,
            const STargetFormats& targets,
            const Ref<Image>& sceneColorCopy
        );

        /**
         * @brief Reports whether a draw samples a copy of its background.
         * @param item Prepared draw and compiled material.
         */
        static bool RequiresSceneColorCopy(const SPreparedRenderItem& item);

        /**
         * @brief Checks whether the graph can copy a color target.
         * @param colorTarget External color target, or null for one that the graph creates.
         * @return False after logging an error when the color target cannot be copied.
         */
        static bool CanCopySceneColor(const Ref<Image>& colorTarget);

        /**
         * @brief Adds the passes that draw scenes with prepared material indices, in order.
         * @param graphBuilder Builder of the frame graph that receives the passes.
         * @param sceneColor Render target of the passes.
         * @param sceneDepth Depth-stencil target of the passes.
         * @param scenes Scenes with prepared material indices.
         * @pre Both handles belong to graphBuilder.
         */
        void AddScenePasses(
            Elixir::Renderer::RenderGraphBuilder& graphBuilder,
            Elixir::Renderer::SRGImageHandle sceneColor,
            Elixir::Renderer::SRGImageHandle sceneDepth,
            std::span<const SPreparedRenderScene> scenes
        );

        /** Prepares a shader and graphics pipeline for a material pass. */
        std::optional<SPreparedPass> PreparePass(const SPassRequest& request);

        /** Returns the buffer for the active graphics frame slot. */
        const Ref<DynamicStorageBuffer>& GetActiveMaterialBuffer() const;

        /**
         * @brief Returns a cached pipeline or creates one for the request.
         * @param pass Material pass that uses the pipeline.
         * @param shadingModel Shading model of the material.
         * @param blendMode Blend mode of the material.
         * @param shader Shader compiled for the pass.
         * @param doubleSided Whether the pipeline draws both faces.
         * @param request Vertex layout of the geometry.
         * @param targets Formats of the targets that the pipeline draws to.
         */
        Ref<GraphicsPipeline> GetPipeline(
            EMaterialPass pass,
            EMaterialShadingModel shadingModel,
            EMaterialBlendMode blendMode,
            const Ref<Shader>& shader,
            bool doubleSided,
            const SPipelineRequest& request,
            const STargetFormats& targets
        );

        /** Binds and validates the descriptor resources for a shader. */
        bool BindDescriptorResources(const Ref<Shader>& shader, const SPassRequest& request);

        uint32_t m_MaterialCapacity = 0;

        TextureRegistry m_Textures;
        std::array<Ref<Sampler>, 3> m_Samplers;
        std::unordered_map<SPipelineKey, Ref<GraphicsPipeline>, SPipelineKeyHasher> m_Pipelines;
        std::unordered_map<const Shader*, SDescriptorBindingState> m_DescriptorBindings;

        FrameSlotState<SFrameSlot> m_FrameSlots;
        uint64_t m_CurrentFrameNumber = UINT64_MAX;
        SRenderResult m_LastResult;

        const GraphicsContext* m_Context = nullptr;
    };
}
