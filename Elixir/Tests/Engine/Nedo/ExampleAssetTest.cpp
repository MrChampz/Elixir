#include <gtest/gtest.h>
#include <Engine/Nedo/ExampleAsset.h>
#include <filesystem>
#include <fstream>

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
