#include "epch.h"
#include "ClothMesh.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <map>
#include <queue>
#include <limits>
#include <set>

namespace Elixir::Nedo
{
    namespace
    {
        /**
         * @brief Packs sorted adjacency sets into CSR storage.
         * @param sets Neighbor sets in node order.
         */
        SGraph Pack(const std::vector<std::set<uint32_t>>& sets)
        {
            SGraph graph;
            for (const auto& neighbors : sets)
            {
                graph.Rows.push_back(uint32_t(graph.Neighbors.size()));
                graph.Neighbors
                    .insert(graph.Neighbors.end(), neighbors.begin(), neighbors.end());
            }
            graph.Rows.push_back(uint32_t(graph.Neighbors.size()));
            return graph;
        }

        /**
         * @brief Groups neighboring nodes into deterministic clusters of at most 16 nodes.
         * @param graph Graph to coarsen, including self-loops.
         */
        SHierarchy Coarsen(const SGraph& graph)
        {
            SHierarchy level;
            const auto count = uint32_t(graph.Rows.size() - 1);
            level.Ids.assign(count, UINT32_MAX);
            for (uint32_t seed = 0; seed < count; ++seed)
            {
                if (level.Ids[seed] != UINT32_MAX)
                    continue;
                const auto cluster = uint32_t(level.InverseSizes.size());
                std::vector<uint32_t> queue{seed};
                level.Ids[seed] = cluster;
                for (size_t head = 0; head < queue.size() && queue.size() < 16; ++head)
                {
                    const auto node = queue[head];
                    for (auto edge = graph.Rows[node]; edge < graph.Rows[node + 1]; ++edge)
                    {
                        const auto neighbor = graph.Neighbors[edge];
                        if (level.Ids[neighbor] != UINT32_MAX)
                            continue;
                        level.Ids[neighbor] = cluster;
                        queue.push_back(neighbor);
                        if (queue.size() == 16)
                            break;
                    }
                }
                level.InverseSizes.push_back(1.0f / float(queue.size()));
            }
            std::vector<std::set<uint32_t>> sets(level.InverseSizes.size());
            for (uint32_t node = 0; node < count; ++node)
                for (auto edge = graph.Rows[node]; edge < graph.Rows[node + 1]; ++edge)
                    sets[level.Ids[node]].insert(level.Ids[graph.Neighbors[edge]]);
            level.Graph = Pack(sets);
            return level;
        }

        /**
         * @brief Packs per-vertex element references for race-free gradient gathering.
         * @param lists Element identifiers and local vertex slots.
         * @param rows Destination CSR offsets.
         * @param entries Destination element references.
         */
        void PackEntries(
            const std::vector<std::vector<glm::uvec2>>& lists,
            std::vector<uint32_t>& rows,
            std::vector<glm::uvec2>& entries
        )
        {
            for (const auto& list : lists)
            {
                rows.push_back(uint32_t(entries.size()));
                entries.insert(entries.end(), list.begin(), list.end());
            }
            rows.push_back(uint32_t(entries.size()));
        }
    }

    std::optional<ClothMesh> ClothMesh::Build(
        std::span<const glm::vec3> positions,
        std::span<const uint32_t> indices,
        std::span<const float> pinned,
        float density
    )
    {
        if (positions.empty() || positions.size() > 65'536 || indices.empty() ||
            indices.size() % 3 || indices.size() > 1'000'000 ||
            pinned.size() != positions.size() || !std::isfinite(density) || density <= 0)
        {
            EE_CORE_ERROR("Invalid NeDO cloth dimensions, pins, or density.");
            return std::nullopt;
        }
        ClothMesh mesh;
        mesh.m_Indices.assign(indices.begin(), indices.end());
        mesh.m_Pins.assign(pinned.begin(), pinned.end());
        for (size_t i = 0; i < positions.size(); ++i)
        {
            const auto p = positions[i];
            if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z) ||
                glm::any(glm::greaterThan(glm::abs(p), glm::vec3(1e6f))) ||
                (pinned[i] != 0 && pinned[i] != 1))
            {
                EE_CORE_ERROR("NeDO cloth needs finite positions and zero-or-one pin flags.");
                return std::nullopt;
            }
            mesh.m_Positions.emplace_back(p, 0);
        }
        std::vector<std::set<uint32_t>> adjacency(positions.size());
        std::vector<std::vector<glm::uvec2>> faceLists(positions.size());
        std::vector<std::vector<glm::uvec2>> hingeLists(positions.size());
        std::map<std::pair<uint32_t, uint32_t>, std::vector<glm::uvec2>> edges;
        for (uint32_t i = 0; i < positions.size(); ++i)
            adjacency[i].insert(i);
        for (size_t offset = 0; offset < indices.size(); offset += 3)
        {
            const glm::uvec3 f(indices[offset], indices[offset + 1], indices[offset + 2]);
            if (glm::any(glm::greaterThanEqual(f, glm::uvec3(positions.size()))))
            {
                EE_CORE_ERROR("NeDO triangle index is outside its vertex array.");
                return std::nullopt;
            }
            const auto a = positions[f.y] - positions[f.x];
            const auto b = positions[f.z] - positions[f.x];
            const float length = glm::length(a);
            const float height = length > 0 ? glm::length(glm::cross(a, b)) / length : 0;
            const float area = 0.5f * length * height;
            if (length < 1e-8f || height < 1e-8f || !std::isfinite(area * density))
            {
                EE_CORE_ERROR("NeDO cloth contains a degenerate or oversized triangle.");
                return std::nullopt;
            }
            const float projection = glm::dot(a / length, b);
            mesh.m_FaceDm
                .emplace_back(1 / length, 0, -projection / (length * height), 1 / height);
            const auto face = uint32_t(mesh.m_Faces.size());
            mesh.m_Faces.emplace_back(f, 0);
            mesh.m_Areas.push_back(area);
            for (uint32_t slot = 0; slot < 3; ++slot)
            {
                const auto u = f[slot], v = f[(slot + 1) % 3], opposite = f[(slot + 2) % 3];
                mesh.m_Positions[u].w += area * density / 3;
                faceLists[u].emplace_back(face, slot);
                adjacency[u].insert(v);
                adjacency[v].insert(u);
                edges[{std::min(u, v), std::max(u, v)}].emplace_back(opposite, face);
            }
        }
        std::vector<std::set<uint32_t>> vertexColors(positions.size());
        std::vector<std::vector<glm::uvec2>> stretchColors;
        for (const auto& [edge, sides] : edges)
        {
            uint32_t color = 0;
            while (vertexColors[edge.first].contains(color) ||
                   vertexColors[edge.second].contains(color))
                ++color;
            if (color == stretchColors.size())
                stretchColors.emplace_back();
            stretchColors[color].emplace_back(edge.first, edge.second);
            vertexColors[edge.first].insert(color);
            vertexColors[edge.second].insert(color);
        }
        for (const auto& batch : stretchColors)
        {
            mesh.m_StretchBatches.emplace_back(mesh.m_StretchEdges.size(), batch.size());
            mesh.m_StretchEdges.insert(mesh.m_StretchEdges.end(), batch.begin(), batch.end());
        }
        for (const auto& [edge, sides] : edges)
        {
            if (sides.size() > 2)
            {
                EE_CORE_ERROR("NeDO cloth contains a non-manifold edge.");
                return std::nullopt;
            }
            if (sides.size() != 2)
                continue;
            const glm::uvec4 hinge(sides[0].x, sides[1].x, edge.first, edge.second);
            const auto a = positions[hinge.z] - positions[hinge.x];
            const auto b = positions[hinge.w] - positions[hinge.x];
            const auto c = positions[hinge.w] - positions[hinge.y];
            const auto d = positions[hinge.z] - positions[hinge.y];
            const auto n1 = glm::normalize(glm::cross(a, b));
            const auto n2 = glm::normalize(glm::cross(c, d));
            const auto tangent = glm::normalize(positions[hinge.w] - positions[hinge.z]);
            const float angle =
                std::atan2(glm::dot(tangent, glm::cross(n1, n2)), glm::dot(n1, n2));
            const float length2 = glm::dot(
                positions[hinge.w] - positions[hinge.z],
                positions[hinge.w] - positions[hinge.z]
            );
            const float weight =
                3 * length2 / (mesh.m_Areas[sides[0].y] + mesh.m_Areas[sides[1].y]);
            const auto index = uint32_t(mesh.m_Hinges.size());
            mesh.m_Hinges.push_back(hinge);
            mesh.m_HingeData.emplace_back(weight, angle);
            for (uint32_t slot = 0; slot < 4; ++slot)
                hingeLists[hinge[slot]].emplace_back(index, slot);
        }
        for (const auto p : mesh.m_Positions)
        {
            if (p.w <= 0 || !std::isfinite(p.w))
            {
                EE_CORE_ERROR("Every NeDO vertex must belong to a triangle with finite mass.");
                return std::nullopt;
            }
        }
        PackEntries(faceLists, mesh.m_FaceRows, mesh.m_FaceEntries);
        PackEntries(hingeLists, mesh.m_HingeRows, mesh.m_HingeEntries);
        mesh.m_Graph = Pack(adjacency);
        std::vector<float> distances(positions.size(), std::numeric_limits<float>::infinity());
        std::vector<uint32_t> anchors(positions.size(), UINT32_MAX);
        using Entry = std::pair<float, uint32_t>;
        std::priority_queue<Entry, std::vector<Entry>, std::greater<Entry>> queue;
        for (uint32_t i = 0; i < positions.size(); ++i)
            if (pinned[i] > 0.5f)
            {
                distances[i] = 0;
                anchors[i] = i;
                queue.emplace(0, i);
            }
        while (!queue.empty())
        {
            const auto [distance, vertex] = queue.top();
            queue.pop();
            if (distance != distances[vertex])
                continue;
            for (const auto neighbor : adjacency[vertex])
            {
                const float edgeLength = glm::distance(positions[vertex], positions[neighbor]);
                const float next = distance + edgeLength;
                if (next >= distances[neighbor])
                    continue;
                distances[neighbor] = next;
                anchors[neighbor] = anchors[vertex];
                queue.emplace(next, neighbor);
            }
        }
        for (uint32_t i = 0; i < positions.size(); ++i)
        {
            const auto tether = anchors[i] == UINT32_MAX
                ? glm::vec4(0, 0, 0, -1)
                : glm::vec4(positions[anchors[i]], distances[i]);
            mesh.m_Tethers.push_back(tether);
        }
        mesh.m_Coarse = Coarsen(mesh.m_Graph);
        mesh.m_Super = Coarsen(mesh.m_Coarse.Graph);
        return mesh;
    }

    std::optional<ClothMesh> ClothMesh::Grid(uint32_t side, float width, float height)
    {
        if (side < 2 || side > 128 || !std::isfinite(width) || width <= 0 ||
            !std::isfinite(height))
        {
            EE_CORE_ERROR("Invalid NeDO cloth grid dimensions.");
            return std::nullopt;
        }
        std::vector<glm::vec3> positions;
        std::vector<uint32_t> indices;
        std::vector<float> pins(side * side, 0);
        pins[0] = pins[side - 1] = 1;
        for (uint32_t z = 0; z < side; ++z)
            for (uint32_t x = 0; x < side; ++x)
                positions.emplace_back(
                    width * (float(x) / (side - 1) - 0.5f),
                    height,
                    width * (float(z) / (side - 1) - 0.5f)
                );
        for (uint32_t z = 0; z + 1 < side; ++z)
            for (uint32_t x = 0; x + 1 < side; ++x)
            {
                const auto a = z * side + x, b = a + 1, c = a + side, d = c + 1;
                indices.insert(indices.end(), {a, c, b, b, c, d});
            }
        return Build(positions, indices, pins);
    }
}
