#include <gtest/gtest.h>
#include <Engine/Nedo/ExampleAsset.h>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <Engine/Core/UUID.h>

using namespace Elixir::Nedo;

namespace
{
    /** @brief Returns the repository's exported example directory. */
    std::filesystem::path Examples()
    {
        return std::filesystem::path(__FILE__).parent_path() /
               "../../../../Assets/Nedo/Examples";
    }
}

TEST(NedoExampleAssetTest, LoadsAllThirteenExportedPresets)
{
    const auto catalog = GetExampleCatalog();
    ASSERT_EQ(catalog.size(), 15u);
    for (const auto& item : catalog)
    {
        if (item.Fluid)
            continue;
        SCOPED_TRACE(item.Id);
        const auto asset =
            ExampleAsset::Load(Examples() / (std::string(item.Id) + ".nedoscene"));
        ASSERT_TRUE(asset);
        EXPECT_EQ(asset->GetId(), item.Id);
        EXPECT_GT(asset->GetVertexCount(), 0u);
        EXPECT_EQ(asset->GetPositions().size(), size_t(asset->GetVertexCount()) * 4);
        EXPECT_EQ(asset->GetIndices().size(), size_t(asset->GetFaceCount()) * 3);
    }
}

TEST(NedoExampleAssetTest, RetainsDistinctPhysicsForSolidsRodsAndCloth)
{
    const auto solid = ExampleAsset::Load(Examples() / "jelly.nedoscene");
    const auto rods = ExampleAsset::Load(Examples() / "hair_rods.nedoscene");
    const auto tear = ExampleAsset::Load(Examples() / "tear.nedoscene");
    const auto rigid = ExampleAsset::Load(Examples() / "hammock2way.nedoscene");
    ASSERT_TRUE(solid);
    ASSERT_TRUE(rods);
    ASSERT_TRUE(tear);
    ASSERT_TRUE(rigid);
    EXPECT_GT(solid->GetTetCount(), 0u);
    EXPECT_EQ(rods->GetFaceCount(), 0u);
    EXPECT_GT(rods->GetStrandCount(), 0u);
    EXPECT_TRUE(rods->HasFeature(EExampleFeature::Rods));
    EXPECT_TRUE(tear->HasFeature(EExampleFeature::Tearing));
    EXPECT_TRUE(rigid->HasFeature(EExampleFeature::RigidBodies));
}

TEST(NedoExampleAssetTest, RejectsMissingAndTruncatedFiles)
{
    EXPECT_FALSE(ExampleAsset::Load(Examples() / "missing.nedoscene"));
    const auto path = std::filesystem::temp_directory_path() / "nedo-example-truncated.bin";
    {
        std::ofstream file(path, std::ios::binary);
        file.write("TNEX", 4);
    }
    EXPECT_FALSE(ExampleAsset::Load(path));
    std::error_code error;
    std::filesystem::remove(path, error);
}

TEST(NedoExampleAssetTest, DenseSamplingPreservesClothAndHairMass)
{
    const auto cloth = ExampleAsset::Load(Examples() / "sphere3.nedoscene");
    const auto hair = ExampleAsset::Load(Examples() / "hair_rods.nedoscene");
    ASSERT_TRUE(cloth);
    ASSERT_TRUE(hair);
    const auto coupled = ExampleAsset::Load(Examples() / "hammock2way.nedoscene");
    ASSERT_TRUE(coupled);
    const auto positions = cloth->GetPositions();
    const auto indices = cloth->GetIndices();
    double area = 0, mass = 0;
    const auto point = [&](uint32_t i)
    {
        return glm::dvec3(positions[i * 4], positions[i * 4 + 1], positions[i * 4 + 2]);
    };
    for (size_t i = 0; i < indices.size(); i += 3)
        area += glm::length(
                    glm::cross(
                        point(indices[i + 1]) - point(indices[i]),
                        point(indices[i + 2]) - point(indices[i])
                    )
                ) *
                .5;
    for (size_t i = 3; i < positions.size(); i += 4)
        mass += positions[i];
    EXPECT_NEAR(mass, area * .22, 1e-5);
    double hairMass = 0;
    const auto strands = hair->GetPositions();
    for (size_t i = 3; i < strands.size(); i += 4)
        hairMass += strands[i];
    // The original 96-strand, 20-node preset has this total mass in kilograms.
    EXPECT_NEAR(hairMass, 1.9008, 1e-5);
    double coupledMass = 0;
    const auto coupledPositions = coupled->GetPositions();
    for (size_t i = 3; i < coupledPositions.size(); i += 4)
        coupledMass += coupledPositions[i];
    EXPECT_NEAR(coupledMass, .29232, 1e-5);
}

TEST(NedoExampleAssetTest, ValidatesOptionalRigidSurfaceRadius)
{
    std::ifstream source(Examples() / "abd_box.nedoscene", std::ios::binary);
    ASSERT_TRUE(source);
    std::vector<char> bytes(std::istreambuf_iterator<char>{source}, {});
    ASSERT_GT(bytes.size(), 4u);
    bytes.resize(bytes.size() - 4);
    const auto path = std::filesystem::temp_directory_path() /
                      ("nedo-rigid-radius-" + Elixir::UUID().ToString() + ".bin");
    const std::string key = "rigidSurfaceRadius";
    const std::vector<std::vector<float>> cases{{}, {-.001f}, {.001f, .002f}, {.001f}};
    for (size_t index = 0; index < cases.size(); ++index)
    {
        SCOPED_TRACE(index);
        const auto& values = cases[index];
        std::ofstream file(path, std::ios::binary);
        ASSERT_TRUE(file);
        file.write(bytes.data(), std::streamsize(bytes.size()));
        const auto word = [&](uint32_t value)
        {
            file.write(reinterpret_cast<const char*>(&value), sizeof(value));
        };
        word(uint32_t(key.size()));
        file.write(key.data(), std::streamsize(key.size()));
        word(1);
        word(uint32_t(values.size()));
        if (!values.empty())
            file.write(
                reinterpret_cast<const char*>(values.data()),
                std::streamsize(values.size() * sizeof(float))
            );
        word(0);
        file.close();
        ASSERT_TRUE(file);
        EXPECT_EQ(bool(ExampleAsset::Load(path)), index == 3);
    }
    std::error_code error;
    std::filesystem::remove(path, error);
}
