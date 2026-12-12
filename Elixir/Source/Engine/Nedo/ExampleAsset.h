#pragma once

#include <Engine/Core/Core.h>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>
#include <glm/glm.hpp>

namespace Elixir::Nedo
{
    /** Identifies optional behavior in an exported tinyNeDO preset. */
    enum class EExampleFeature : uint32_t
    {
        Capsules = 1 << 0,
        RigidBodies = 1 << 1,
        Tearing = 1 << 2,
        Plasticity = 1 << 3,
        FoldingPolicy = 1 << 4,
        Rods = 1 << 5,
        SpinningSphere = 1 << 6,
        SwingingSphere = 1 << 7,
        DroppingSphere = 1 << 8,
        Box = 1 << 9,
        AnimatedBox = 1 << 10,
        EdgeEdgeContacts = 1 << 11
    };

    /** Names an example available in the Editor scene selector. */
    struct SExampleInfo
    {
        /** Stable asset basename and preset identifier. */
        const char* Id;
        const char* Title;
        /** Uses the Eulerian smoke solver instead of a deformable mesh. */
        bool Fluid = false;
        /** Selects a three-dimensional fluid grid. */
        bool Volume = false;
    };

    /** @brief Returns the complete native and browser example catalog. */
    ELIXIR_API std::span<const SExampleInfo> GetExampleCatalog();

    class ExampleSolver;
    namespace Detail
    {
        class ExampleNetwork;
    }

    /** Owns validated, portable topology and material data for one tinyNeDO example. */
    class ELIXIR_API ExampleAsset final
    {
        friend class ExampleSolver;
        friend class Detail::ExampleNetwork;

      public:
        /**
         * @brief Loads and validates a version-one TNEX scene asset.
         * @param path Exported .nedoscene file.
         * @return The prepared asset, or no value after logging invalid input.
         */
        static std::optional<ExampleAsset> Load(const std::filesystem::path& path);
        /** @brief Returns the stable upstream preset identifier. */
        const std::string& GetId() const { return m_Id; }
        /** @brief Returns the human-readable example title. */
        const std::string& GetTitle() const { return m_Title; }
        /** @brief Returns the number of simulated vertices. */
        uint32_t GetVertexCount() const { return m_Counts[0]; }
        /** @brief Returns the number of surface triangles. */
        uint32_t GetFaceCount() const { return m_Counts[1]; }
        /** @brief Returns the number of volumetric tetrahedra. */
        uint32_t GetTetCount() const { return m_Counts[4]; }
        /** @brief Returns the number of hair or rod strands. */
        uint32_t GetStrandCount() const { return m_Counts[9]; }
        /**
         * @brief Reports whether the example enables a specific behavior.
         * @param feature Behavior to test.
         */
        bool HasFeature(EExampleFeature feature) const
        {
            return (m_Features & uint32_t(feature)) != 0;
        }
        /** @brief Returns rest xyz and mass for every simulation vertex. */
        std::span<const float> GetPositions() const
        {
            return m_Floats.find("positions")->second;
        }
        /** @brief Returns the triangle index stream for the coarse render mesh. */
        std::span<const uint32_t> GetIndices() const
        {
            return m_Unsigned.find("triIndices")->second;
        }

      private:
        /** @brief Creates empty storage while the factory validates a scene. */
        ExampleAsset() = default;
        /** @brief Checks all lengths, indices, material values, and graph relationships. */
        bool Validate() const;
        std::string m_Id, m_Title;
        /** Validated counts in the version-one TNEX field order. */
        std::vector<uint32_t> m_Counts;
        uint32_t m_Features = 0;
        std::unordered_map<std::string, std::vector<float>> m_Floats;
        std::unordered_map<std::string, std::vector<uint32_t>> m_Unsigned;
        std::unordered_map<std::string, std::vector<uint16_t>> m_Halves;
    };
}
