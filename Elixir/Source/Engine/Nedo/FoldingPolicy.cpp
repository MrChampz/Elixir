#include "epch.h"
#include "FoldingPolicy.h"

#include <array>
#include <bit>
#include <cmath>
#include <fstream>

namespace Elixir::Nedo
{
    std::optional<FoldingPolicy> FoldingPolicy::Load(const std::filesystem::path& path)
    {
        std::ifstream file(path, std::ios::binary | std::ios::ate);
        const auto invalid = [&]() -> std::optional<FoldingPolicy>
        {
            EE_CORE_ERROR("Invalid tinyNeDO folding policy checkpoint: {}", path.string());
            return std::nullopt;
        };
        if (!file || file.tellg() < 24 || file.tellg() > 1024 * 1024 ||
            std::endian::native != std::endian::little)
            return invalid();
        const auto size = file.tellg();
        file.seekg(0);
        char magic[4]{};
        uint32_t version = 0, count = 0, observations = 0, actions = 0;
        FoldingPolicy result;
        file.read(magic, 4);
        file.read(reinterpret_cast<char*>(&version), 4);
        file.read(reinterpret_cast<char*>(&count), 4);
        file.read(reinterpret_cast<char*>(&result.m_ActionScale), 4);
        file.read(reinterpret_cast<char*>(&observations), 4);
        file.read(reinterpret_cast<char*>(&actions), 4);
        if (!file || std::string_view(magic, 4) != "TNPL" || version != 1 || count == 0 ||
            count > 8 || observations != 18 || actions != 6 ||
            !std::isfinite(result.m_ActionScale) || result.m_ActionScale <= 0 ||
            result.m_ActionScale > 1)
            return invalid();
        uint32_t previous = observations;
        for (uint32_t i = 0; i < count; ++i)
        {
            SLayer layer;
            file.read(reinterpret_cast<char*>(&layer.Inputs), 4);
            file.read(reinterpret_cast<char*>(&layer.Outputs), 4);
            if (!file || layer.Inputs != previous || layer.Outputs == 0 || layer.Outputs > 64)
                return invalid();
            layer.Weights.resize(size_t(layer.Inputs) * layer.Outputs);
            layer.Biases.resize(layer.Outputs);
            file.read(reinterpret_cast<char*>(layer.Weights.data()), layer.Weights.size() * 4);
            file.read(reinterpret_cast<char*>(layer.Biases.data()), layer.Biases.size() * 4);
            if (!file)
                return invalid();
            for (const auto value : layer.Weights)
                if (!std::isfinite(value))
                    return invalid();
            for (const auto value : layer.Biases)
                if (!std::isfinite(value))
                    return invalid();
            previous = layer.Outputs;
            result.m_Layers.push_back(std::move(layer));
        }
        if (previous != actions || file.tellg() != size)
            return invalid();
        return result;
    }

    bool FoldingPolicy::Evaluate(
        std::span<const float> observation,
        std::span<float> action
    ) const
    {
        if (observation.size() != 18 || action.size() != 6)
        {
            EE_CORE_ERROR("The folding actor requires eighteen observations and six actions.");
            return false;
        }
        std::array<float, 64> input{}, output{};
        for (size_t i = 0; i < observation.size(); ++i)
        {
            if (!std::isfinite(observation[i]))
            {
                EE_CORE_ERROR("The folding actor received a nonfinite observation.");
                return false;
            }
            input[i] = observation[i];
        }
        for (size_t i = 0; i < m_Layers.size(); ++i)
        {
            const auto& layer = m_Layers[i];
            for (uint32_t o = 0; o < layer.Outputs; ++o)
            {
                double sum = layer.Biases[o];
                for (uint32_t k = 0; k < layer.Inputs; ++k)
                    sum += double(layer.Weights[size_t(o) * layer.Inputs + k]) * input[k];
                output[o] =
                    float(std::tanh(sum) * (i + 1 == m_Layers.size() ? m_ActionScale : 1));
            }
            input = output;
        }
        std::copy_n(input.begin(), action.size(), action.begin());
        return true;
    }
}
