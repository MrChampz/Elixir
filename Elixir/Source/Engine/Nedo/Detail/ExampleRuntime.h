#pragma once

#include <Engine/Nedo/ExampleSolver.h>
#include <Engine/Nedo/FoldingPolicy.h>
#include "ExampleNetwork.h"
#include <Engine/Graphics/Image.h>
#include <Engine/Graphics/Sampler.h>

namespace Elixir::Nedo
{
    /** Internal resources shared by the preset physics, animation, and render passes. */
    struct ExampleSolver::State
    {
        /**
         * @brief Retains validated preset data and the owning graphics context.
         * @param context Initialized context.
         * @param asset Validated scene data to own.
         */
        State(const GraphicsContext& context, ExampleAsset asset)
            : Context(context), Asset(std::move(asset))
        {
        }
        /**
         * @brief Creates buffers, pipelines, uniforms, and the optional actor.
         * @param loader Shader loader for Context.
         * @param weights Neural checkpoint path.
         * @param shaders Neural and example shader root.
         * @param actor Folding policy path next to the scene asset.
         */
        bool Initialize(
            const ShaderLoader& loader,
            const std::filesystem::path& weights,
            const std::filesystem::path& shaders,
            const std::filesystem::path& actor
        );
        /**
         * @brief Records a direct or indirect physics stage with a memory dependency.
         * @param command Recording command buffer.
         * @param name Shader stage identifier.
         * @param groups Number of direct workgroups; zero skips direct work.
         * @param data Optional push-constant bytes.
         * @param bytes Push-constant byte count.
         * @param indirect Byte offset in IndirectBuf, or UINT64_MAX for direct dispatch.
         */
        void
        Run(const Ref<CommandBuffer>& command,
            const char* name,
            uint32_t groups,
            void* data = nullptr,
            size_t bytes = 0,
            uint64_t indirect = UINT64_MAX);
        /**
         * @brief Makes compute writes visible to compute and indirect dispatch reads.
         * @param command Recording command buffer.
         */
        void Synchronize(const Ref<CommandBuffer>& command) const;
        /**
         * @brief Records deterministic VT/EE hashing, scans, queries, and overflow rebuilds.
         * @param command Recording command buffer.
         */
        void Broadphase(const Ref<CommandBuffer>& command);
        /**
         * @brief Updates collider motion, root targets, and the trained folding actor.
         * @param seconds Elapsed simulation time to advance.
         */
        void Animate(float seconds);
        /**
         * @brief Prepares frame uniforms and optionally uploads the retired physics slots.
         * @param seconds Duration of the recorded simulation step.
         * @param wind Whether preset wind is enabled.
         * @param uploadPhysics Updates retired physics slots when true; otherwise only
         * caches contacts.
         */
        void UniformsForStep(float seconds, bool wind, bool uploadPhysics = true);
        /**
         * @brief Creates render streams and gather-based normal pipelines.
         * @param loader Shader loader for Context.
         * @param shaders Example shader directory.
         */
        bool
        InitializeSurface(const ShaderLoader& loader, const std::filesystem::path& shaders);
        /**
         * @brief Allocates named storage with capacity checks and explicit transfer usage.
         * @param name GLSL or HLSL resource name.
         * @param bytes Number of requested bytes, padded to at least sixteen.
         * @param source Optional initial data matching the padded capacity.
         * @param usage Optional extra buffer usage flags.
         */
        bool Allocate(
            const std::string& name,
            size_t bytes,
            const void* source = nullptr,
            EBufferUsage usage = EBufferUsage::StorageBuffer
        );
        const GraphicsContext& Context;
        ExampleAsset Asset;
        Scope<Detail::ExampleNetwork> Network;
        std::unordered_map<std::string, Ref<DynamicStorageBuffer>> Buffers;
        std::unordered_map<std::string, Ref<ComputePipeline>> Stages;
        std::unordered_map<std::string, Ref<ComputePipeline>> SurfaceStages;
        std::vector<std::unordered_map<std::string, Ref<UniformBuffer>>> UniformSlots;
        std::vector<Ref<DynamicStorageBuffer>> PinSlots;
        /** Separate retired slots prevent paused surface draws from aliasing physics uniforms.
         */
        std::vector<std::array<Ref<UniformBuffer>, 2>> SurfaceUniformSlots;
        std::array<uint32_t, 32> SurfaceDat{};
        std::array<uint32_t, 388> SurfaceCaps{};
        /**
         * @brief Adds contact-aware tessellation around boxes and coupled rigid bodies.
         * @param loader Shader loader for the owning context.
         * @param shaders Example shader directory.
         */
        bool InitializeCollisionSurface(
            const ShaderLoader& loader,
            const std::filesystem::path& shaders
        );
        /**
         * @brief Creates physical-mesh normals for surfaces without contact subdivisions.
         * @param loader Shader loader for the owning context.
         * @param shaders Example shader directory.
         */
        bool InitializePhysicalNormals(
            const ShaderLoader& loader,
            const std::filesystem::path& shaders
        );
        /**
         * @brief Gathers smooth normals on the selected source mesh.
         * @param command Recording command buffer on the render thread.
         * @param positions World-space positions of the selected source mesh.
         */
        void RecordSmoothNormals(
            const Ref<CommandBuffer>& command,
            const Ref<Buffer>& positions
        );
        /** One ordered refinement pass and its output vertex stream. */
        struct SCollisionSurfaceStage
        {
            Ref<ComputePipeline> Pipeline;
            Ref<DynamicStorageBuffer> Positions;
            /** Unit world-space normals interpolated from the preceding level. */
            Ref<DynamicStorageBuffer> Normals;
            uint32_t VertexCount = 0;
        };
        std::vector<SCollisionSurfaceStage> CollisionSurfaceStages;
        uint32_t BaseSurfaceVertexCount = 0;
        /** Gathers source-mesh normals before surface refinement. */
        Ref<ComputePipeline> SmoothNormalPipeline;
        Ref<DynamicStorageBuffer> BaseSurfaceNormals;
        uint32_t NormalSourceVertexCount = 0;
        /** Selects normal gathering before the first render subdivision. */
        bool NormalsBeforeRefinement = false;
        /**
         * Base triangle and CSR streams plus face areas, retained for normal gathering.
         */
        std::array<Ref<DynamicStorageBuffer>, 4> BaseNormalInputs;
        Ref<Image> VoxelImage;
        Ref<Sampler> VoxelSampler;
        std::optional<FoldingPolicy> Policy;
        SExampleSurface Surface;
        SExampleFrame Frame;
        uint32_t HashSize = 1024, ScanStride = 1, MaxVtPairs = 0, MaxEePairs = 0;
        uint32_t Substeps = 2, Iterations = 8, EpisodeStep = 0;
        uint32_t PullVertex = UINT32_MAX;
        uint32_t ClothLayers = 1;
        /** Visual rigid-body contact envelope in meters, independent of solver clearance. */
        float RigidSurfaceRadius = 0;
        /** Start and count for each set of vertex-disjoint strain edges. */
        std::vector<glm::uvec2> StrainRanges;
        glm::vec3 PullTarget{}, SphereVelocity{}, BoxVelocity{};
        /** CPU actor pin targets are copied only into the retired current frame slot. */
        std::vector<glm::vec4> PinTargets;
        bool EnableEE = false, FineSurface = false;
        bool ManualSphere = false, ManualBox = false, HeldSphere = false, HeldBox = false;
    };
}
