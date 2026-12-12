#pragma once

#include <Engine/Core/Core.h>
#include <filesystem>
#include <optional>
#include <span>
#include <vector>

namespace Elixir::Nedo
{
    /** Evaluates the pretrained tinyNeDO PPO cloth-folding actor on the CPU. */
    class ELIXIR_API FoldingPolicy final
    {
      public:
        /**
         * @brief Loads a portable TNPL actor checkpoint without training dependencies.
         * @param path Path to fold_policy.f32.bin.
         * @return The validated actor, or no value after logging invalid input.
         */
        static std::optional<FoldingPolicy> Load(const std::filesystem::path& path);
        /**
         * @brief Computes six gripper displacements from eighteen observations.
         * @param observation Actor input vector in the upstream observation order.
         * @param action Destination for six world-space gripper displacement components.
         * @return True for valid sizes and finite inputs.
         */
        bool Evaluate(std::span<const float> observation, std::span<float> action) const;

      private:
        /** @brief Creates empty actor storage for the validating factory. */
        FoldingPolicy() = default;
        struct SLayer
        {
            uint32_t Inputs = 0, Outputs = 0;
            /** Output-major weights, followed separately by one bias per output. */
            std::vector<float> Weights, Biases;
        };
        float m_ActionScale = 0;
        std::vector<SLayer> m_Layers;
    };
}
