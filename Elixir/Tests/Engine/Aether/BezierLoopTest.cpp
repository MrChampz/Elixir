#include <gtest/gtest.h>

#include <Engine/Aether/Modules/SetPositionBezierLoop.h>
#include <Engine/Aether/Core/Operations/SamplePath.h>
#include <Engine/Aether/Core/OperationRegistry.h>
#include <Engine/Aether/Effect/ModuleRegistry.h>
#include <Engine/Aether/Effect/Effect.h>
#include <bit>
#include <filesystem>
#include <limits>

using namespace Elixir;
using namespace Elixir::Aether;
using namespace Elixir::Aether::Modules;

namespace
{
    /** @brief Returns unequal-length straight segments with nonuniform cubic parameters. */
    std::vector<SBezierCurve> Rectangle()
    {
        const std::array<glm::vec3, 4> corners{
            glm::vec3(0), glm::vec3(3, 0, 0), glm::vec3(3, 1, 1), glm::vec3(0, 1, 1)
        };
        std::vector<SBezierCurve> curves;
        for (size_t index = 0; index < corners.size(); ++index)
        {
            const auto start = corners[index];
            curves.push_back({start, start, start, corners[(index + 1) % corners.size()]});
        }
        return curves;
    }

    /**
     * @brief Creates the registered module while keeping JSON storage alive.
     * @param json Serialized module fields.
     * @param context Parser that receives any error.
     */
    Scope<Module> Parse(std::string_view json, Effect::ModuleParseContext& context)
    {
        simdjson::ondemand::parser parser;
        const simdjson::padded_string storage{json};
        auto document = parser.iterate(storage);
        simdjson::ondemand::object object;
        if (document.get_object().get(object)) return nullptr;
        return Effect::ModuleRegistry::Create("SetPositionBezierLoop", context, object);
    }
}

TEST(BezierLoopTest, SamplesByDistanceAcrossUnequalSegmentsInThreeDimensions)
{
    const float perimeter = 6 + 2 * std::sqrt(2.0f);
    const SetPositionBezierLoop module(Rectangle(), perimeter);
    ASSERT_TRUE(module.IsValid());
    for (const float distance : {0.25f, 0.5f, 1.0f, 1.5f, 2.0f, 2.5f})
    {
        const auto sample = module.Sample(distance);
        ASSERT_TRUE(sample);
        EXPECT_NEAR(sample->Position.x, distance, 0.003f);
        EXPECT_NEAR(sample->Position.y, 0, 0.00001f);
        EXPECT_NEAR(sample->Tangent.x, 1, 0.00001f);
    }
    const auto elevated = module.Sample(3 + std::sqrt(2.0f) / 2);
    ASSERT_TRUE(elevated);
    EXPECT_NEAR(elevated->Position.x, 3, 0.00001f);
    EXPECT_NEAR(elevated->Position.y, 0.5f, 0.003f);
    EXPECT_NEAR(elevated->Position.z, 0.5f, 0.003f);
    EXPECT_NEAR(glm::length(elevated->Tangent), 1, 0.00001f);
}

TEST(BezierLoopTest, WrapsNegativeTimesAndOffsetsAndKeepsStationaryTangentsFinite)
{
    const SetPositionBezierLoop plain(Rectangle(), 4);
    const SetPositionBezierLoop offset(Rectangle(), 4, -0.5f);
    for (const float time : {-8.0f, -4.0f, -0.5f, -0.00000001f, 0.0f, 0.5f, 4.0f, 8.0f})
    {
        const auto first = plain.Sample(time);
        const auto wrapped = plain.Sample(time + 4);
        const auto shifted = offset.Sample(time + 0.5f);
        ASSERT_TRUE(first && wrapped && shifted);
        EXPECT_LT(glm::distance(first->Position, wrapped->Position), 0.00001f);
        EXPECT_LT(glm::distance(first->Position, shifted->Position), 0.00001f);
        EXPECT_NEAR(glm::length(first->Tangent), 1, 0.00001f);
    }
    EXPECT_FALSE(plain.Sample(std::numeric_limits<float>::infinity()));
}

TEST(BezierLoopTest, RejectsInvalidPathsAndStopsCompilation)
{
    std::vector<std::vector<SBezierCurve>> invalidPaths{
        {}, Rectangle(), Rectangle(), Rectangle(), {{}}
    };
    invalidPaths[1].back().End.x += 0.1f;
    invalidPaths[2].back().ControlA.x = std::numeric_limits<float>::quiet_NaN();
    invalidPaths[3][0] = {};
    for (const auto& curves : invalidPaths)
    {
        const SetPositionBezierLoop module(curves, 4);
        EXPECT_FALSE(module.IsValid());
        EXPECT_FALSE(module.Sample(0));
        SCompiledModuleData data;
        const std::vector<Core::SCompiledParameter> parameters;
        ModuleCompileContext context(data, parameters, "Path", 1);
        module.Compile(context);
        EXPECT_FALSE(context.IsValid());
        EXPECT_TRUE(data.Operations.empty());
    }
    EXPECT_FALSE(SetPositionBezierLoop(Rectangle(), 0).IsValid());
    EXPECT_FALSE(SetPositionBezierLoop(Rectangle(), -1).IsValid());
    const SetPositionBezierLoop invalidOffset(
        Rectangle(),
        1,
        std::numeric_limits<float>::infinity()
    );
    EXPECT_FALSE(invalidOffset.IsValid());
}

TEST(BezierLoopTest, RejectsCollapsedPhasesWithoutPublishingPartialTables)
{
    const std::vector<SBezierCurve> curves{
        {{0, 0, 0}, {0, 0, 0}, {0, 0, 0}, {1e10f, 0, 0}},
        {{1e10f, 0, 0}, {1e10f, 0, 0}, {1e10f, 0, 0}, {0, 0, 0}},
        {{0, 0, 0}, {0, 0, 0}, {0, 0, 0}, {0.001f, 0, 0}},
        {{0.001f, 0, 0}, {0.001f, 0, 0}, {0.001f, 0, 0}, {0, 0, 0}}
    };
    const SetPositionBezierLoop module(curves, 4);
    EXPECT_FALSE(module.IsValid());
    EXPECT_FALSE(module.Sample(0));
    SCompiledModuleData data;
    const std::vector<Core::SCompiledParameter> parameters;
    ModuleCompileContext context(data, parameters, "Path", 1);
    module.Compile(context);
    EXPECT_FALSE(context.IsValid());
    EXPECT_TRUE(data.Operations.empty());
}

TEST(BezierLoopTest, RejectsInvalidTimingDuringCompilation)
{
    const float infinity = std::numeric_limits<float>::infinity();
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const std::array<glm::vec2, 6> timings{
        glm::vec2(0, 0), glm::vec2(-1, 0), glm::vec2(infinity, 0),
        glm::vec2(nan, 0), glm::vec2(1, infinity), glm::vec2(1, nan)
    };
    for (const auto timing : timings)
    {
        const SetPositionBezierLoop module(Rectangle(), timing.x, timing.y);
        EXPECT_FALSE(module.IsValid());
        EXPECT_FALSE(module.Sample(0));
        SCompiledModuleData data;
        const std::vector<Core::SCompiledParameter> parameters;
        ModuleCompileContext context(data, parameters, "Path", 1);
        module.Compile(context);
        EXPECT_FALSE(context.IsValid());
        EXPECT_TRUE(data.Operations.empty());
    }
}

TEST(BezierLoopTest, CompilesDistanceTablesThatSurviveLiteralCompaction)
{
    const SetPositionBezierLoop module(Rectangle(), 4, -1);
    SCompiledModuleData data;
    const std::vector<Core::SCompiledParameter> parameters;
    ModuleCompileContext context(data, parameters, "Path", 1);
    module.Compile(context);
    ASSERT_TRUE(context.IsValid());
    ASSERT_EQ(data.Operations.size(), 13u);
    EXPECT_EQ(data.Operations[0].Type, Core::EOperationType::CopyFromAttribute);
    EXPECT_EQ(data.Operations[1].Type, Core::EOperationType::Add);
    EXPECT_EQ(data.Operations[2].Type, Core::EOperationType::Div);
    EXPECT_EQ(data.Operations[3].Type, Core::EOperationType::Frac);
    EXPECT_EQ(data.Operations.back().Type, Core::EOperationType::SetLiteral);
    EXPECT_EQ(data.Operations.back().Target, Core::EParticleAttribute::Velocity);
    const auto time = data.Operands[data.Operations[0].OperandOffset];
    EXPECT_EQ(Core::GetOperandSource(time), Core::EOperandSource::DynamicInput);
    EXPECT_EQ(time & Core::OperandIndexMask, uint32_t(Core::EDynamicInput::EmissionTime));
    data.CompactConstants();
    for (const auto& operation : data.Operations)
    {
        if (operation.Type != Core::EOperationType::SamplePath) continue;
        ASSERT_EQ(operation.OperandCount, 15u);
        float previous = 0;
        for (uint32_t index = 0; index < 32; ++index)
        {
            const auto reference = data.Operands[operation.OperandOffset +
                Core::Operations::SamplePath::Inputs::Distances + index / 4];
            const auto word = (reference & Core::OperandIndexMask) + index % 4;
            ASSERT_LT(word, data.Constants.size());
            const float distance = std::bit_cast<float>(data.Constants[word]);
            EXPECT_GE(distance, previous);
            previous = distance;
        }
        EXPECT_FLOAT_EQ(previous, 1);
    }
}

TEST(BezierLoopTest, ParsesRegisteredModulesAndRejectsMalformedFields)
{
    constexpr std::string_view valid = R"({"duration":4,"startOffset":-1,"curves":[
        {"start":[0,0,0],"controlA":[1,2,3],"controlB":[-1,2,3],"end":[0,0,0]}]})";
    Effect::ModuleParseContext context;
    const auto module = Parse(valid, context);
    ASSERT_TRUE(module) << context.GetError();
    EXPECT_NE(dynamic_cast<const SetPositionBezierLoop*>(module.get()), nullptr);
    for (const auto json : {
        R"({"duration":0,"curves":[]})",
        R"({"duration":1,"curves":[]})",
        R"({"duration":-1,"curves":[{"start":[0,0,0],"controlA":[1,2,3],
            "controlB":[-1,2,3],"end":[0,0,0]}]})",
        R"({"duration":1,"curves":[{"start":[0,0,0],"controlA":[1,2,3],
            "controlB":[-1,2,3],"end":[1,0,0]}]})",
        R"({"duration":1,"curves":{}})",
        R"({"duration":1,"curves":[5]})",
        R"({"duration":1,"curves":[{"start":[0,0]}]})",
        R"({"duration":1,"curves":[{"start":[0,0,0],"controlA":[0,0,0],
            "controlB":[0,0,0],"end":[0,0,0]}]})"
    })
    {
        Effect::ModuleParseContext invalid;
        EXPECT_FALSE(Parse(json, invalid));
        EXPECT_TRUE(invalid.Failed());
        EXPECT_FALSE(invalid.GetError().empty());
    }
}

TEST(BezierLoopTest, LoadsInfinityExampleThroughEffectParser)
{
    const auto asset = std::filesystem::path(__FILE__).parent_path() /
        "../../../../Assets/VFX/BezierInfinityRibbon.json";
    const auto effect = Effect::LoadEffectFile(asset);
    ASSERT_TRUE(effect);
    const auto* emitter = effect->FindEmitter("InfinityTrail");
    ASSERT_NE(emitter, nullptr);
    EXPECT_EQ(emitter->GetRenderMode(), Core::EParticleRenderMode::Ribbon);
}

TEST(BezierLoopTest, PathPrimitivesSupportSpawnAndUpdate)
{
    for (const auto type : {
        Core::EOperationType::Add,
        Core::EOperationType::Mul,
        Core::EOperationType::Div,
        Core::EOperationType::Frac,
        Core::EOperationType::SamplePath
    })
    {
        const auto* operation = Core::FindOperation(type);
        ASSERT_NE(operation, nullptr);
        EXPECT_TRUE(operation->GetDefinition().SupportsSpawn);
        EXPECT_TRUE(operation->GetDefinition().SupportsUpdate);
    }
}

TEST(BezierLoopTest, NormalizesNonzeroTangentsIndependentlyOfPathScale)
{
    for (const float scale : {0.000001f, 0.0001f, 1.0f, 1e12f})
    {
        SCOPED_TRACE(scale);
        const std::vector<SBezierCurve> curves{
            {{0, 0, 0}, {0, scale, 0}, {scale, scale, 0}, {0, 0, 0}}
        };
        const SetPositionBezierLoop module(curves, 1);
        ASSERT_TRUE(module.IsValid());
        const auto sample = module.Sample(0);
        ASSERT_TRUE(sample);
        EXPECT_NEAR(sample->Tangent.x, 0, 0.000001f);
        EXPECT_NEAR(sample->Tangent.y, 1, 0.000001f);
        EXPECT_NEAR(sample->Tangent.z, 0, 0.000001f);
    }
}

TEST(BezierLoopTest, KeepsChordAndAxisFallbacksForStationaryTangents)
{
    const float scale = 0.0001f;
    const std::vector<SBezierCurve> chordCurves{
        {{0, 0, 0}, {0, 0, 0}, {0, 0, 0}, {0, scale, 0}},
        {{0, scale, 0}, {0, scale, 0}, {0, scale, 0}, {0, 0, 0}}
    };
    const SetPositionBezierLoop chord(chordCurves, 1);
    ASSERT_TRUE(chord.IsValid());
    const auto chordSample = chord.Sample(0);
    ASSERT_TRUE(chordSample);
    EXPECT_EQ(chordSample->Tangent, glm::vec3(0, 1, 0));

    const std::vector<SBezierCurve> axisCurves{
        {{0, 0, 0}, {0, 0, 0}, {scale, scale, 0}, {0, 0, 0}}
    };
    const SetPositionBezierLoop axis(axisCurves, 1);
    ASSERT_TRUE(axis.IsValid());
    const auto axisSample = axis.Sample(0);
    ASSERT_TRUE(axisSample);
    EXPECT_EQ(axisSample->Tangent, glm::vec3(1, 0, 0));
}
