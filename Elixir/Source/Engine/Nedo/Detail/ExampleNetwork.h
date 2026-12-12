#pragma once

#include <Engine/Nedo/ExampleAsset.h>
#include <Engine/Graphics/Buffer.h>
#include <Engine/Graphics/GraphicsContext.h>
#include <Engine/Graphics/Shader/ShaderLoader.h>

namespace Elixir::Nedo::Detail
{
    /** Validated adjacency and restriction arrays for a three-level network. */
    struct SNetworkGraph
    {
        uint32_t Vertices = 0, Clusters = 0, Supers = 0;
        std::unordered_map<std::string, std::vector<uint32_t>> Unsigned;
        std::unordered_map<std::string, std::vector<float>> Floats;
    };

    /** Owns the existing FP32 network resources for arbitrary validated scene topology. */
    class ExampleNetwork final
    {
      public:
        /**
         * @brief Creates the three-level neural V-cycle used by example physics kernels.
         * @param context Initialized context on its rendering thread.
         * @param loader Shader loader for that context.
         * @param asset Validated example graph and hierarchy.
         * @param weights Published width-32 v3 FP32 checkpoint.
         * @param shaders Existing NeDO neural shader directory.
         */
        static Scope<ExampleNetwork> Create(
            const GraphicsContext& context,
            const ShaderLoader& loader,
            const ExampleAsset& asset,
            const std::filesystem::path& weights,
            const std::filesystem::path& shaders
        );
        /**
         * @brief Creates the same network from an internally validated fluid grid.
         * @param context Initialized context on its rendering thread.
         * @param loader Shader loader for the context.
         * @param graph Three-level graph with self-inclusive CSR rows.
         * @param weights Published FP32 checkpoint.
         * @param shaders Existing neural shader directory.
         */
        static Scope<ExampleNetwork> Create(
            const GraphicsContext& context,
            const ShaderLoader& loader,
            const SNetworkGraph& graph,
            const std::filesystem::path& weights,
            const std::filesystem::path& shaders
        );
        /**
         * @brief Records one complete learned V-cycle without submitting or waiting.
         * @param command Recording graphics-queue command buffer.
         */
        void Record(const Ref<CommandBuffer>& command) const;
        /**
         * @brief Returns a named neural input, output, or history buffer.
         * @param name Valid resource identifier from the neural shader bindings.
         */
        Ref<DynamicStorageBuffer> Get(const std::string& name) const;

      private:
        glm::uvec4 m_Counts{};
        std::unordered_map<std::string, Ref<DynamicStorageBuffer>> m_Buffers;
        std::unordered_map<std::string, Ref<ComputePipeline>> m_Stages;
    };
}
