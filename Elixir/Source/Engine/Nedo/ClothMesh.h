#pragma once

#include <Engine/Core/Core.h>
#include <glm/glm.hpp>
#include <optional>
#include <span>
#include <vector>

namespace Elixir::Nedo
{
    /** Stores a sorted adjacency graph, including one self-loop per node. */
    struct SGraph
    {
        /** Offsets into Neighbors, with one terminal offset after the last node. */
        std::vector<uint32_t> Rows;
        std::vector<uint32_t> Neighbors;
    };

    /** Groups adjacent nodes for one learned V-cycle level. */
    struct SHierarchy
    {
        /** Parent cluster for each node of the preceding level. */
        std::vector<uint32_t> Ids;
        std::vector<float> InverseSizes;
        SGraph Graph;
    };

    class Solver;

    /** Owns immutable cloth topology, rest geometry, masses, pins, and V-cycle graphs. */
    class ELIXIR_API ClothMesh final
    {
        friend class Solver;

      public:
        /**
         * @brief Prepares a manifold triangle mesh for neural cloth simulation.
         * @param positions Rest positions in meters.
         * @param indices Triangle vertex indices, with three indices per face.
         * @param pinned One zero or one flag per vertex; one fixes the vertex at rest.
         * @param density Surface mass density in kilograms per square meter.
         * @return Prepared topology, or no value for invalid geometry or parameters.
         */
        static std::optional<ClothMesh> Build(
            std::span<const glm::vec3> positions,
            std::span<const uint32_t> indices,
            std::span<const float> pinned,
            float density = 0.15f
        );

        /**
         * @brief Creates a horizontal square sheet with two fixed corners.
         * @param side Vertex count along each edge, between 2 and 128.
         * @param width Sheet width in meters.
         * @param height Initial height above the ground in meters.
         * @return Prepared sheet, or no value for invalid dimensions.
         */
        static std::optional<ClothMesh> Grid(uint32_t side, float width, float height);

        /** @brief Returns rest positions with vertex mass in the fourth component. */
        std::span<const glm::vec4> GetPositions() const { return m_Positions; }
        /** @brief Returns the triangle indices used for drawing. */
        std::span<const uint32_t> GetIndices() const { return m_Indices; }
        /** @brief Returns the per-vertex pin flags. */
        std::span<const float> GetPins() const { return m_Pins; }
        /** @brief Returns the fine adjacency graph. */
        const SGraph& GetGraph() const { return m_Graph; }
        /** @brief Returns the first clustering level. */
        const SHierarchy& GetCoarse() const { return m_Coarse; }
        /** @brief Returns the second clustering level. */
        const SHierarchy& GetSuper() const { return m_Super; }

      private:
        std::vector<glm::vec4> m_Positions;
        std::vector<uint32_t> m_Indices;
        std::vector<float> m_Pins;
        std::vector<glm::uvec4> m_Faces, m_Hinges;
        std::vector<glm::vec4> m_FaceDm;
        std::vector<float> m_Areas;
        /** Geometric bending weight and signed rest dihedral angle. */
        std::vector<glm::vec2> m_HingeData;
        std::vector<uint32_t> m_FaceRows, m_HingeRows;
        std::vector<glm::uvec2> m_FaceEntries, m_HingeEntries;
        /** Nearest fixed anchor and rest geodesic distance; negative w disables a tether. */
        std::vector<glm::vec4> m_Tethers;
        /** Edges grouped into batches with no shared vertices. */
        std::vector<glm::uvec2> m_StretchEdges;
        /** Offset and count for each independent edge batch. */
        std::vector<glm::uvec2> m_StretchBatches;
        SGraph m_Graph;
        SHierarchy m_Coarse, m_Super;
    };
}
