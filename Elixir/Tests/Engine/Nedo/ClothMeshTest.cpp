#include <gtest/gtest.h>
#include <Engine/Nedo/ClothMesh.h>
#include <algorithm>
#include <numeric>
#include <limits>

using namespace Elixir::Nedo;

TEST(NedoMeshTest, BuildsMassPinsAndThreeGraphLevels)
{
    const auto mesh = ClothMesh::Grid(17, 2, 2);
    ASSERT_TRUE(mesh);
    EXPECT_EQ(mesh->GetPositions().size(), 289u);
    EXPECT_EQ(mesh->GetIndices().size(), 16u * 16u * 6u);
    float mass = 0;
    for (const auto vertex : mesh->GetPositions())
        mass += vertex.w;
    EXPECT_NEAR(mass, 4 * 0.15f, 0.00001f);
    EXPECT_EQ(std::ranges::count(mesh->GetPins(), 1), 2);
    const auto validate = [](const SGraph& graph)
    {
        ASSERT_FALSE(graph.Rows.empty());
        EXPECT_EQ(graph.Rows.front(), 0u);
        EXPECT_EQ(graph.Rows.back(), graph.Neighbors.size());
        for (uint32_t i = 0; i + 1 < graph.Rows.size(); ++i)
        {
            const auto first = graph.Neighbors.begin() + graph.Rows[i];
            const auto last = graph.Neighbors.begin() + graph.Rows[i + 1];
            EXPECT_TRUE(std::is_sorted(first, last));
            EXPECT_TRUE(std::binary_search(first, last, i));
        }
    };
    validate(mesh->GetGraph());
    validate(mesh->GetCoarse().Graph);
    validate(mesh->GetSuper().Graph);
    EXPECT_EQ(mesh->GetCoarse().Ids.size(), 289u);
    EXPECT_EQ(mesh->GetSuper().Ids.size(), mesh->GetCoarse().InverseSizes.size());
    for (const auto size : mesh->GetCoarse().InverseSizes)
        EXPECT_GE(size, 1.0f / 16);
}

TEST(NedoMeshTest, RejectsInvalidGeometryAndPinFlags)
{
    const std::vector<glm::vec3> positions{{0, 0, 0}, {1, 0, 0}, {0, 1, 0}};
    const std::vector<uint32_t> indices{0, 1, 2};
    const std::vector<float> pins{1, 0, 0};
    EXPECT_TRUE(ClothMesh::Build(positions, indices, pins));
    EXPECT_FALSE(ClothMesh::Build(positions, std::vector<uint32_t>{0, 1, 3}, pins));
    EXPECT_FALSE(ClothMesh::Build(positions, std::vector<uint32_t>{0, 0, 2}, pins));
    EXPECT_FALSE(ClothMesh::Build(positions, indices, std::vector<float>{1, 0}));
    EXPECT_FALSE(ClothMesh::Build(positions, indices, std::vector<float>{1, 0.5f, 0}));
    EXPECT_FALSE(ClothMesh::Build(positions, indices, pins, 0));
    EXPECT_FALSE(ClothMesh::Grid(1, 1, 1));
    EXPECT_FALSE(ClothMesh::Grid(129, 1, 1));
    EXPECT_FALSE(ClothMesh::Grid(3, -1, 1));
    EXPECT_FALSE(ClothMesh::Grid(3, 1, std::numeric_limits<float>::infinity()));
    const std::vector<uint32_t> nonManifold{0, 1, 2, 0, 1, 2, 0, 1, 2};
    EXPECT_FALSE(ClothMesh::Build(positions, nonManifold, pins));
}
