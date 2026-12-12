#include <gtest/gtest.h>
#include <Engine/Nedo/FoldingPolicy.h>
#include <array>
#include <fstream>
#include <limits>

using namespace Elixir::Nedo;

TEST(NedoFoldingPolicyTest, MatchesUpstreamJavascriptActorEvaluation)
{
    const auto directory =
        std::filesystem::path(__FILE__).parent_path() / "../../../../Assets/Nedo/Examples";
    const auto actor = FoldingPolicy::Load(directory / "fold_policy.f32.bin");
    ASSERT_TRUE(actor);
    std::ifstream file(directory / "fold_policy.reference.bin", std::ios::binary);
    ASSERT_TRUE(file);
    char magic[4]{};
    uint32_t count = 0;
    file.read(magic, 4);
    file.read(reinterpret_cast<char*>(&count), 4);
    ASSERT_EQ(std::string_view(magic, 4), "TNPG");
    ASSERT_EQ(count, 2u);
    for (uint32_t i = 0; i < count; ++i)
    {
        std::array<float, 18> observation{};
        std::array<float, 6> expected{}, actual{};
        file.read(reinterpret_cast<char*>(observation.data()), sizeof(observation));
        file.read(reinterpret_cast<char*>(expected.data()), sizeof(expected));
        ASSERT_TRUE(file);
        ASSERT_TRUE(actor->Evaluate(observation, actual));
        for (uint32_t axis = 0; axis < 6; ++axis)
            EXPECT_NEAR(actual[axis], expected[axis], 0.000001f);
    }
    std::array<float, 18> observation{};
    std::array<float, 6> action{};
    EXPECT_FALSE(actor->Evaluate(std::span(observation).first(17), action));
    observation[0] = std::numeric_limits<float>::quiet_NaN();
    EXPECT_FALSE(actor->Evaluate(observation, action));
    EXPECT_FALSE(FoldingPolicy::Load(directory / "missing-policy.bin"));
}
