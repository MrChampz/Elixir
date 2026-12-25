#include <gtest/gtest.h>

#include "VulkanTestContext.h"
#include <Engine/Aether/Modules/SetPositionBezierLoop.h>
#include <Engine/Graphics/Shader/ShaderLoader.h>
#include <Graphics/Vulkan/VulkanBuffer.h>
#include <cstring>
#include <algorithm>

using namespace Elixir;
using namespace Elixir::Vulkan;
using namespace Elixir::Aether::Modules;

TEST(VulkanShaderTest, BezierLoopMatchesCpuAcrossSegmentsAndCompensatesSpawnBatches)
{
    const auto context = VulkanTestContext::Get().GetGraphicsContext();
    ShaderLoader loader(context);
    const auto shader = loader.LoadShader(
        ELIXIR_TEST_SHADER_DIR,
        "BezierLoopValidation",
        EShaderStage::Compute
    );
    ASSERT_TRUE(shader);
    const auto pipeline = ComputePipeline::Create(context, {.Shader = shader});
    ASSERT_TRUE(pipeline);
    const std::vector<SBezierCurve> curves{
        {{0, 0, 0}, {1, 2, 3}, {2, -1, 2}, {3, 0, 1}},
        {{3, 0, 1}, {2, 4, -2}, {-1, 3, -1}, {0, 0, 0}}
    };
    const SetPositionBezierLoop module(curves, 4, -0.25f);
    ASSERT_TRUE(module.IsValid());
    SCompiledModuleData data;
    const std::vector<Elixir::Aether::Core::SCompiledParameter> bindings;
    ModuleCompileContext compiler(data, bindings, "Path", 1);
    module.Compile(compiler);
    ASSERT_TRUE(compiler.IsValid());
    data.CompactConstants();
    const auto operations = StorageBuffer::Create(
        context,
        data.Operations.size() * sizeof(Elixir::Aether::Core::SGPUOperation),
        data.Operations.data()
    );
    const auto operands = StorageBuffer::Create(
        context,
        data.Operands.size() * sizeof(uint32_t),
        data.Operands.data()
    );
    const auto constants = StorageBuffer::Create(
        context,
        data.Constants.size() * sizeof(uint32_t),
        data.Constants.data()
    );
    const auto parameters = StorageBuffer::Create(context, sizeof(uint32_t));
    std::array<glm::vec4, 96> results{};
    const auto output = StorageBuffer::Create(context, sizeof(results));
    auto info = StagingBuffer::CreateBufferInfo(sizeof(results), nullptr);
    info.Usage = EBufferUsage::TransferDst;
    const Ref<StagingBuffer> readback = CreateRef<VulkanStagingBuffer>(context, info);
    ASSERT_TRUE(operations && operands && constants && parameters && output && readback);
    shader->BindStorageBuffer("operations", operations);
    shader->BindStorageBuffer("operands", operands);
    shader->BindStorageBuffer("constants", constants);
    shader->BindStorageBuffer("parameters", parameters);
    shader->BindStorageBuffer("results", output);

    struct STestParameters
    {
        float Time;
        float SpawnRate = 8;
        uint32_t SpawnCount = 32;
        uint32_t Padding = 0;
    };
    for (const float time : {-4.0f, 0.0f, 0.24999999f, 0.25f, 1.9f, 4.0f, 9.0f})
    {
        SCOPED_TRACE(time);
        STestParameters pc{time};
        shader->SetPushConstant("pc", &pc, sizeof(pc));
        const auto uploaded = context->Upload([&](const Ref<CommandBuffer>& command)
        {
            output->Barrier(
                command,
                EPipelineStage::ComputeShader,
                EPipelineAccess::ShaderWrite
            );
            pipeline->Bind(command);
            shader->SetPushConstant(command, "pc", &pc, sizeof(pc));
            command->Dispatch(1);
            output->Barrier(command, EPipelineStage::Transfer, EPipelineAccess::TransferRead);
            output->Copy(command, readback);
        });
        ASSERT_TRUE(uploaded);
        std::memcpy(results.data(), readback->Map(), sizeof(results));
        readback->Unmap();
        for (uint32_t index = 0; index < pc.SpawnCount; ++index)
        {
            const float sampleTime = time - float(pc.SpawnCount - 1 - index) / pc.SpawnRate;
            const auto expected = module.Sample(sampleTime);
            ASSERT_TRUE(expected);
            const float positionError =
                glm::distance(glm::vec3(results[index * 3]), expected->Position);
            const float tangentError =
                glm::distance(glm::vec3(results[index * 3 + 1]), expected->Tangent);
            EXPECT_LT(positionError, 0.0001f);
            EXPECT_LT(tangentError, 0.0001f);
            EXPECT_EQ(results[index * 3 + 2], glm::vec4(0));
            EXPECT_FLOAT_EQ(results[index * 3].w, 1);
            EXPECT_FLOAT_EQ(results[index * 3 + 1].w, 0);
        }
        EXPECT_GT(glm::distance(glm::vec3(results[0]), glm::vec3(results[3])), 0.01f);
    }
}

TEST(VulkanShaderTest, PathPrimitivesBroadcastDivideAndWrapVectorComponents)
{
    const auto context = VulkanTestContext::Get().GetGraphicsContext();
    ShaderLoader loader(context);
    const auto shader = loader.LoadShader(
        ELIXIR_TEST_SHADER_DIR,
        "BezierLoopValidation",
        EShaderStage::Compute
    );
    ASSERT_TRUE(shader);
    const auto pipeline = ComputePipeline::Create(context, {.Shader = shader});
    ASSERT_TRUE(pipeline);
    SCompiledModuleData data;
    const std::vector<Elixir::Aether::Core::SCompiledParameter> bindings;
    ModuleCompileContext compiler(data, bindings, "Primitives", 1);
    using namespace Elixir::Aether::Core;
    compiler.Emit(
        EOperationType::SetLiteral,
        EParticleAttribute::Temp1,
        { compiler.Value({7, -7, 9, 12}) }
    );
    compiler.Emit(EOperationType::Mul, EParticleAttribute::Temp1, { compiler.Scalar(2) });
    compiler.Emit(EOperationType::Div, EParticleAttribute::Temp1, { compiler.Scalar(4) });
    compiler.Emit(
        EOperationType::Frac,
        EParticleAttribute::Temp1,
        { compiler.Attribute(EParticleAttribute::Temp1, EOperandInput::Float4) }
    );
    compiler.Emit(
        EOperationType::CopyFromAttribute,
        EParticleAttribute::Position,
        { compiler.Attribute(EParticleAttribute::Temp1, EOperandInput::Float3) }
    );
    compiler.Emit(
        EOperationType::SetLiteral,
        EParticleAttribute::Temp2,
        { compiler.Value({3, -3, 5, 7}) }
    );
    compiler.Emit(
        EOperationType::Div,
        EParticleAttribute::Temp2,
        { compiler.Value({2, 2, 0, -2}) }
    );
    compiler.Emit(
        EOperationType::CopyFromAttribute,
        EParticleAttribute::Tangent,
        { compiler.Attribute(EParticleAttribute::Temp2, EOperandInput::Float3) }
    );
    compiler.Emit(
        EOperationType::Frac,
        EParticleAttribute::Temp3,
        { compiler.Scalar(-0.00000001f) }
    );
    compiler.Emit(
        EOperationType::CopyFromAttribute,
        EParticleAttribute::Velocity,
        { compiler.Attribute(EParticleAttribute::Temp3, EOperandInput::Float3) }
    );
    ASSERT_TRUE(compiler.IsValid());
    data.CompactConstants();
    const auto operations = StorageBuffer::Create(
        context,
        data.Operations.size() * sizeof(SGPUOperation),
        data.Operations.data()
    );
    const auto operands = StorageBuffer::Create(
        context,
        data.Operands.size() * sizeof(uint32_t),
        data.Operands.data()
    );
    const auto constants = StorageBuffer::Create(
        context,
        data.Constants.size() * sizeof(uint32_t),
        data.Constants.data()
    );
    const auto parameters = StorageBuffer::Create(context, sizeof(uint32_t));
    std::array<glm::vec4, 3> results{};
    const auto output = StorageBuffer::Create(context, sizeof(results));
    auto info = StagingBuffer::CreateBufferInfo(sizeof(results), nullptr);
    info.Usage = EBufferUsage::TransferDst;
    const Ref<StagingBuffer> readback = CreateRef<VulkanStagingBuffer>(context, info);
    ASSERT_TRUE(operations && operands && constants && parameters && output && readback);
    shader->BindStorageBuffer("operations", operations);
    shader->BindStorageBuffer("operands", operands);
    shader->BindStorageBuffer("constants", constants);
    shader->BindStorageBuffer("parameters", parameters);
    shader->BindStorageBuffer("results", output);
    struct STestParameters
    {
        float Time = 0;
        float SpawnRate = 1;
        uint32_t SpawnCount = 1;
        uint32_t Padding = 0;
    };
    STestParameters pc;
    const auto uploaded = context->Upload([&](const Ref<CommandBuffer>& command)
    {
        output->Barrier(command, EPipelineStage::ComputeShader, EPipelineAccess::ShaderWrite);
        pipeline->Bind(command);
        shader->SetPushConstant(command, "pc", &pc, sizeof(pc));
        command->Dispatch(1);
        output->Barrier(command, EPipelineStage::Transfer, EPipelineAccess::TransferRead);
        output->Copy(command, readback);
    });
    ASSERT_TRUE(uploaded);
    std::memcpy(results.data(), readback->Map(), sizeof(results));
    readback->Unmap();
    EXPECT_EQ(glm::vec3(results[0]), glm::vec3(0.5f));
    EXPECT_EQ(glm::vec3(results[1]), glm::vec3(1.5f, -1.5f, 0));
    EXPECT_FLOAT_EQ(results[2].x, 0.99999994f);
    EXPECT_EQ(glm::vec3(results[2].y, results[2].z, results[2].w), glm::vec3(0));
}

namespace
{
    /**
     * @brief Runs a compiled program with known attribute values and returns its outputs.
     * @param data Compiled operations and their operand and constant tables.
     * @param time Phase supplied to Temp0 and EmissionTime.
     * @param alive Initial Position.w and stored particle liveness.
     */
    std::optional<std::array<glm::vec4, 6>> RunPathRegression(
        const SCompiledModuleData& data,
        float time,
        float alive
    )
    {
        const auto context = VulkanTestContext::Get().GetGraphicsContext();
        ShaderLoader loader(context);
        const auto shader = loader.LoadShader(
            ELIXIR_TEST_SHADER_DIR,
            "PathRegressionValidation",
            EShaderStage::Compute
        );
        if (!shader) return std::nullopt;
        const auto pipeline = ComputePipeline::Create(context, {.Shader = shader});
        if (!pipeline) return std::nullopt;
        const auto operations = StorageBuffer::Create(
            context,
            data.Operations.size() * sizeof(Elixir::Aether::Core::SGPUOperation),
            data.Operations.data()
        );
        const auto operands = StorageBuffer::Create(
            context,
            data.Operands.size() * sizeof(uint32_t),
            data.Operands.data()
        );
        const auto constants = StorageBuffer::Create(
            context,
            data.Constants.size() * sizeof(uint32_t),
            data.Constants.data()
        );
        const auto parameters = StorageBuffer::Create(context, sizeof(uint32_t));
        std::array<glm::vec4, 6> results{};
        const auto output = StorageBuffer::Create(context, sizeof(results));
        auto info = StagingBuffer::CreateBufferInfo(sizeof(results), nullptr);
        info.Usage = EBufferUsage::TransferDst;
        const Ref<StagingBuffer> readback = CreateRef<VulkanStagingBuffer>(context, info);
        if (!operations || !operands || !constants || !parameters || !output || !readback)
            return std::nullopt;
        shader->BindStorageBuffer("operations", operations);
        shader->BindStorageBuffer("operands", operands);
        shader->BindStorageBuffer("constants", constants);
        shader->BindStorageBuffer("parameters", parameters);
        shader->BindStorageBuffer("results", output);
        struct STestParameters
        {
            float Time;
            float Alive;
        };
        STestParameters pc{time, alive};
        const auto uploaded = context->Upload([&](const Ref<CommandBuffer>& command)
        {
            output->Barrier(
                command,
                EPipelineStage::ComputeShader,
                EPipelineAccess::ShaderWrite
            );
            pipeline->Bind(command);
            shader->SetPushConstant(command, "pc", &pc, sizeof(pc));
            command->Dispatch(1);
            output->Barrier(command, EPipelineStage::Transfer, EPipelineAccess::TransferRead);
            output->Copy(command, readback);
        });
        if (!uploaded) return std::nullopt;
        std::memcpy(results.data(), readback->Map(), sizeof(results));
        readback->Unmap();
        return results;
    }
}

TEST(VulkanShaderTest, NumericPathPrimitivesPreservePositionLiveness)
{
    using namespace Elixir::Aether::Core;
    for (const auto type : {EOperationType::Div, EOperationType::Frac})
    {
        SCompiledModuleData data;
        const std::vector<SCompiledParameter> bindings;
        ModuleCompileContext compiler(data, bindings, "Liveness", 1);
        const auto operand = type == EOperationType::Div
            ? compiler.Vector(glm::vec3(2, 0, 2))
            : compiler.Attribute(EParticleAttribute::Position, EOperandInput::Float3);
        compiler.Emit(type, EParticleAttribute::Position, {operand});
        compiler.Emit(
            EOperationType::Div,
            EParticleAttribute::Temp1,
            { compiler.Value({2, 2, 0, 2}) }
        );
        compiler.Emit(
            EOperationType::Frac,
            EParticleAttribute::Color,
            { compiler.Attribute(EParticleAttribute::Color, EOperandInput::Float4) }
        );
        ASSERT_TRUE(compiler.IsValid());
        data.CompactConstants();
        for (const float alive : {0.0f, 1.0f})
        {
            SCOPED_TRACE(uint32_t(type));
            SCOPED_TRACE(alive);
            const auto results = RunPathRegression(data, 0, alive);
            ASSERT_TRUE(results);
            const auto expected = type == EOperationType::Div
                ? glm::vec3(1.625f, 0, 2.875f) : glm::vec3(0.25f, 0.5f, 0.75f);
            EXPECT_EQ(glm::vec3((*results)[0]), expected);
            EXPECT_FLOAT_EQ((*results)[0].w, alive);
            EXPECT_FLOAT_EQ((*results)[5].x, alive);
            EXPECT_EQ((*results)[3], glm::vec4(0.25f, 0.5f, 0.75f, 0.5f));
            EXPECT_EQ((*results)[4], glm::vec4(1.5f, -2, 0, 3));
        }
    }
}

TEST(VulkanShaderTest, PathTangentsPreservePositionLivenessAndIgnorePathScale)
{
    using namespace Elixir::Aether::Core;
    for (const float scale : {0.000001f, 0.0001f, 1.0f, 1e12f})
    {
        const std::vector<SBezierCurve> curves{
            {{0, 0, 0}, {0, scale, 0}, {scale, scale, 0}, {0, 0, 0}}
        };
        const SetPositionBezierLoop module(curves, 1);
        ASSERT_TRUE(module.IsValid());
        SCompiledModuleData data;
        const std::vector<SCompiledParameter> bindings;
        ModuleCompileContext compiler(data, bindings, "Tangent", 1);
        module.Compile(compiler);
        ASSERT_TRUE(compiler.IsValid());
        const auto found = std::ranges::find(
            data.Operations,
            EParticleAttribute::Tangent,
            &SGPUOperation::Target
        );
        ASSERT_NE(found, data.Operations.end());
        const auto sample = *found;
        data.Operations = {sample};
        data.CompactConstants();
        for (const auto target : {
            EParticleAttribute::Position,
            EParticleAttribute::Tangent,
            EParticleAttribute::Temp1
        })
        {
            data.Operations[0].Target = target;
            for (const float alive : {0.0f, 1.0f})
            {
                SCOPED_TRACE(scale);
                SCOPED_TRACE(uint32_t(target));
                SCOPED_TRACE(alive);
                const auto results = RunPathRegression(data, 0, alive);
                ASSERT_TRUE(results);
                const auto outputIndex = target == EParticleAttribute::Position ? 0u
                    : target == EParticleAttribute::Tangent ? 1u : 4u;
                EXPECT_NEAR((*results)[outputIndex].x, 0, 0.000001f);
                EXPECT_NEAR((*results)[outputIndex].y, 1, 0.000001f);
                EXPECT_NEAR((*results)[outputIndex].z, 0, 0.000001f);
                const float expectedW = target == EParticleAttribute::Position ? alive : 0;
                EXPECT_FLOAT_EQ((*results)[outputIndex].w, expectedW);
                EXPECT_FLOAT_EQ((*results)[0].w, alive);
                EXPECT_FLOAT_EQ((*results)[5].x, alive);
                EXPECT_EQ((*results)[2], glm::vec4(4, 5, 6, 0));
            }
        }
    }
}

TEST(VulkanShaderTest, PathStationaryTangentsUseChordThenAxis)
{
    using namespace Elixir::Aether::Core;
    const float scale = 0.0001f;
    const std::vector<std::vector<SBezierCurve>> paths{
        {
            {{0, 0, 0}, {0, 0, 0}, {0, 0, 0}, {0, scale, 0}},
            {{0, scale, 0}, {0, scale, 0}, {0, scale, 0}, {0, 0, 0}}
        },
        {{{0, 0, 0}, {0, 0, 0}, {scale, scale, 0}, {0, 0, 0}}}
    };
    for (size_t index = 0; index < paths.size(); ++index)
    {
        const SetPositionBezierLoop module(paths[index], 1);
        ASSERT_TRUE(module.IsValid());
        SCompiledModuleData data;
        const std::vector<SCompiledParameter> bindings;
        ModuleCompileContext compiler(data, bindings, "Stationary", 1);
        module.Compile(compiler);
        ASSERT_TRUE(compiler.IsValid());
        data.CompactConstants();
        const auto results = RunPathRegression(data, 0, 1);
        ASSERT_TRUE(results);
        const auto expected = index == 0 ? glm::vec3(0, 1, 0) : glm::vec3(1, 0, 0);
        EXPECT_EQ(glm::vec3((*results)[1]), expected);
        EXPECT_FLOAT_EQ((*results)[5].x, 1);
    }
}
