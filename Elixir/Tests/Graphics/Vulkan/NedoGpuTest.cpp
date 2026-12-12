#include <gtest/gtest.h>
#include "VulkanTestContext.h"
#include <Engine/Nedo/Solver.h>
#include <filesystem>
#include <fstream>
#include <limits>
#include <chrono>
#include <cmath>
#include <cstring>

using namespace Elixir;
using namespace Elixir::Nedo;

namespace
{
    /** @brief Returns the bundled pretrained checkpoint path. */
    std::filesystem::path Weights()
    {
        return std::filesystem::path(__FILE__).parent_path() /
               "../../../../Assets/Nedo/tiny_nedo_v3_w32.f32.bin";
    }

    /**
     * @brief Reads an exact-size array from the little-endian reference fixture.
     * @tparam T Scalar or tightly packed vector element.
     * @param file Reference input stream.
     * @param values Destination elements.
     * @param count Number of elements to read.
     */
    template <typename T>
    bool ReadArray(std::ifstream& file, std::vector<T>& values, size_t count)
    {
        values.resize(count);
        file.read(reinterpret_cast<char*>(values.data()), count * sizeof(T));
        return bool(file);
    }
}

TEST(VulkanShaderTest, NedoMatchesPublishedTinyV3ForwardPasses)
{
    static_assert(sizeof(glm::vec3) == 12);
    static_assert(sizeof(glm::vec4) == 16);
    const auto fixture = std::filesystem::path(__FILE__).parent_path() /
                         "../../Assets/Nedo/ClothHang.reference.bin";
    std::ifstream file(fixture, std::ios::binary);
    ASSERT_TRUE(file);
    char magic[4];
    uint32_t counts[3];
    file.read(magic, sizeof(magic));
    file.read(reinterpret_cast<char*>(counts), sizeof(counts));
    ASSERT_EQ(std::string(magic, 4), "NED3");
    ASSERT_EQ(counts[0], 625u);
    ASSERT_EQ(counts[2], 2u);
    std::vector<glm::vec3> positions;
    std::vector<uint32_t> indices;
    std::vector<float> pins;
    ASSERT_TRUE(ReadArray(file, positions, counts[0]));
    ASSERT_TRUE(ReadArray(file, indices, counts[1]));
    ASSERT_TRUE(ReadArray(file, pins, counts[0]));
    const auto mesh = ClothMesh::Build(positions, indices, pins);
    ASSERT_TRUE(mesh);
    const auto context = VulkanTestContext::Get().GetGraphicsContext();
    ShaderLoader loader(context);
    Scope<Solver> solver;
    ASSERT_TRUE(context->RunRenderTaskAndWait(
        [&]
        {
            solver = Solver::Create(*context, loader, *mesh, Weights());
        }
    ));
    ASSERT_TRUE(solver);
    EXPECT_TRUE(HasAnyFlags(solver->GetPositions()->GetUsage(), EBufferUsage::TransferSrc));
    for (uint32_t set = 0; set < counts[2]; ++set)
    {
        std::vector<glm::vec4> gradient, previousGradient, previousUpdate, expected;
        std::vector<float> scale, expectedScale;
        ASSERT_TRUE(ReadArray(file, gradient, counts[0]));
        ASSERT_TRUE(ReadArray(file, previousGradient, counts[0]));
        ASSERT_TRUE(ReadArray(file, previousUpdate, counts[0]));
        ASSERT_TRUE(ReadArray(file, scale, 3));
        ASSERT_TRUE(ReadArray(file, expected, counts[0]));
        ASSERT_TRUE(ReadArray(file, expectedScale, 3));
        std::vector<glm::vec4> updates(counts[0]);
        glm::vec3 nextScale;
        bool inferred = false;
        ASSERT_TRUE(context->RunRenderTaskAndWait(
            [&]
            {
                inferred = solver->Infer(
                    gradient,
                    previousGradient,
                    previousUpdate,
                    glm::vec3(scale[0], scale[1], scale[2]),
                    updates,
                    nextScale
                );
            }
        ));
        ASSERT_TRUE(inferred);
        float maximumError = 0, maximumExpected = 0;
        for (size_t i = 0; i < updates.size(); ++i)
        {
            for (uint32_t axis = 0; axis < 3; ++axis)
            {
                ASSERT_TRUE(std::isfinite(updates[i][axis]));
                maximumError =
                    std::max(maximumError, std::abs(updates[i][axis] - expected[i][axis]));
                maximumExpected = std::max(maximumExpected, std::abs(expected[i][axis]));
            }
            EXPECT_EQ(updates[i].w, expected[i].w);
        }
        EXPECT_LT(maximumError / std::max(maximumExpected, 1e-8f), 0.005f);
        for (uint32_t axis = 0; axis < 3; ++axis)
            EXPECT_NEAR(nextScale[axis], expectedScale[axis], 0.005f);
    }
}

TEST(VulkanShaderTest, NedoClothKeepsPinsProjectsContactsAndResets)
{
    const auto mesh = ClothMesh::Grid(9, 1.5f, 1.8f);
    ASSERT_TRUE(mesh);
    const auto context = VulkanTestContext::Get().GetGraphicsContext();
    ShaderLoader loader(context);
    Scope<Solver> solver;
    SSettings settings;
    settings.Substeps = 2;
    settings.Iterations = 2;
    settings.Wind.w = 0;
    std::vector<glm::vec4> positions(mesh->GetPositions().size());
    bool completed = false;
    ASSERT_TRUE(context->RunRenderTaskAndWait(
        [&]
        {
            solver = Solver::Create(*context, loader, *mesh, Weights());
            if (!solver)
                return;
            completed = true;
            for (uint32_t frame = 0; frame < 30; ++frame)
                completed &= solver->Step(1.0f / 60, settings);
            completed &= solver->ReadPositions(positions);
        }
    ));
    ASSERT_TRUE(solver);
    EXPECT_TRUE(HasAnyFlags(solver->GetPositions()->GetUsage(), EBufferUsage::TransferSrc));
    ASSERT_TRUE(completed);
    float movement = 0;
    for (size_t i = 0; i < positions.size(); ++i)
    {
        for (uint32_t axis = 0; axis < 4; ++axis)
            ASSERT_TRUE(std::isfinite(positions[i][axis]));
        EXPECT_EQ(positions[i].w, mesh->GetPositions()[i].w);
        if (mesh->GetPins()[i] != 0)
            EXPECT_EQ(positions[i], mesh->GetPositions()[i]);
        else
        {
            movement = std::max(movement, mesh->GetPositions()[i].y - positions[i].y);
            EXPECT_GE(positions[i].y, settings.Floor - 0.0001f);
            EXPECT_GE(
                glm::distance(glm::vec3(positions[i]), glm::vec3(settings.Sphere)),
                settings.Sphere.w - 0.0001f
            );
        }
    }
    EXPECT_GT(movement, 0.01f);
    ASSERT_TRUE(context->RunRenderTaskAndWait(
        [&]
        {
            completed = solver->Reset() && solver->ReadPositions(positions);
            auto invalid = settings;
            invalid.Substeps = 0;
            EXPECT_FALSE(solver->Step(1.0f / 60, invalid));
            invalid = settings;
            invalid.StretchIterations = 0;
            EXPECT_FALSE(solver->Step(1.0f / 60, invalid));
            invalid.StretchIterations = 129;
            EXPECT_FALSE(solver->Step(1.0f / 60, invalid));
            invalid = settings;
            invalid.MaximumStretch = 0.99f;
            EXPECT_FALSE(solver->Step(1.0f / 60, invalid));
            invalid.MaximumStretch = 2.01f;
            EXPECT_FALSE(solver->Step(1.0f / 60, invalid));
            EXPECT_FALSE(solver->Step(std::numeric_limits<float>::quiet_NaN(), settings));
            EXPECT_FALSE(solver->RecordStep(nullptr, 1.0f / 60, settings));
            EXPECT_FALSE(Solver::Create(*context, loader, *mesh, "missing-nedo-weights.bin"));
        }
    ));
    ASSERT_TRUE(completed);
    for (size_t i = 0; i < positions.size(); ++i)
        EXPECT_EQ(positions[i], mesh->GetPositions()[i]);
}

TEST(VulkanShaderTest, NedoCanAdvanceInsideARecordingFrame)
{
    const auto mesh = ClothMesh::Grid(3, 1, 2);
    ASSERT_TRUE(mesh);
    const auto context = VulkanTestContext::Get().GetGraphicsContext();
    ShaderLoader loader(context);
    Scope<Solver> solver;
    ASSERT_TRUE(context->RunRenderTaskAndWait(
        [&]
        {
            solver = Solver::Create(*context, loader, *mesh, Weights());
        }
    ));
    ASSERT_TRUE(solver);
    bool recording = false, completed = false;
    context->RenderFrame(
        [&]
        {
            recording = context->IsFrameRecording();
            SSettings settings;
            settings.Substeps = settings.Iterations = 1;
            const auto command = context->GetSecondaryCommandBuffer();
            command->Begin();
            completed = solver->Reset() && solver->RecordStep(command, 1.0f / 60, settings);
            command->End();
            context->EnqueueSecondaryCommandBuffer(command);
        }
    );
    ASSERT_TRUE(context->RunRenderTaskAndWait(
        [&]
        {
            context->WaitDeviceIdle();
        }
    ));
    EXPECT_TRUE(recording);
    EXPECT_TRUE(completed);
}

TEST(VulkanShaderTest, NedoDenseClothDoesNotStretchOverTime)
{
    const auto mesh = ClothMesh::Grid(97, 2, 2.2f);
    ASSERT_TRUE(mesh);
    const auto context = VulkanTestContext::Get().GetGraphicsContext();
    ShaderLoader loader(context);
    Scope<Solver> solver;
    SSettings settings;
    settings.Substeps = 2;
    settings.Iterations = 2;
    settings.StretchIterations = 32;
    settings.MaximumStretch = 1.05f;
    std::vector<glm::vec4> positions(mesh->GetPositions().size());
    bool completed = false;
    float maximumStretch = 1;
    float movement = 0;
    ASSERT_TRUE(context->RunRenderTaskAndWait(
        [&]
        {
            solver = Solver::Create(*context, loader, *mesh, Weights());
            if (!solver)
                return;
            completed = true;
            const auto start = std::chrono::steady_clock::now();
            for (uint32_t frame = 0; frame < 600; ++frame)
            {
                completed &= solver->Step(1.0f / 60, settings);
                if ((frame + 1) % 10 != 0)
                    continue;
                completed &= solver->ReadPositions(positions);
                for (size_t i = 0; i < positions.size(); ++i)
                {
                    for (uint32_t axis = 0; axis < 4; ++axis)
                        EXPECT_TRUE(std::isfinite(positions[i][axis]));
                    EXPECT_EQ(positions[i].w, mesh->GetPositions()[i].w);
                    if (mesh->GetPins()[i] > 0.5f)
                        EXPECT_EQ(positions[i], mesh->GetPositions()[i]);
                    else
                    {
                        const float drop = mesh->GetPositions()[i].y - positions[i].y;
                        movement = std::max(movement, drop);
                        EXPECT_GE(positions[i].y, settings.Floor - 0.0001f);
                        EXPECT_GE(
                            glm::distance(glm::vec3(positions[i]), glm::vec3(settings.Sphere)),
                            settings.Sphere.w - 0.0001f
                        );
                    }
                }
                const auto indices = mesh->GetIndices();
                float stretch = 1;
                for (size_t face = 0; face < indices.size(); face += 3)
                    for (uint32_t edge = 0; edge < 3; ++edge)
                    {
                        const auto a = indices[face + edge];
                        const auto b = indices[face + (edge + 1) % 3];
                        const float restLength = glm::distance(
                            glm::vec3(mesh->GetPositions()[a]),
                            glm::vec3(mesh->GetPositions()[b])
                        );
                        const auto first = glm::vec3(positions[a]);
                        const auto second = glm::vec3(positions[b]);
                        const float currentLength = glm::distance(first, second);
                        stretch = std::max(stretch, currentLength / restLength);
                    }
                maximumStretch = std::max(maximumStretch, stretch);
            }
            const auto elapsed = std::chrono::steady_clock::now() - start;
            const auto milliseconds = std::chrono::duration<double, std::milli>(elapsed);
            RecordProperty("MillisecondsPerStep", milliseconds.count() / 600);
        }
    ));
    ASSERT_TRUE(completed);
    RecordProperty("MaximumEdgeStretch", maximumStretch);
    EXPECT_GT(movement, 0.1f);
    EXPECT_LT(maximumStretch, 1.25f);
}

TEST(VulkanShaderTest, NedoRecordedStepsMatchSynchronousTrajectory)
{
    const auto mesh = ClothMesh::Grid(97, 2, 2.2f);
    ASSERT_TRUE(mesh);
    const auto context = VulkanTestContext::Get().GetGraphicsContext();
    ShaderLoader loader(context);
    Scope<Solver> solver;
    SSettings settings;
    settings.Substeps = settings.Iterations = 2;
    settings.StretchIterations = 32;
    settings.MaximumStretch = 1.05f;
    std::vector<glm::vec4> expected(mesh->GetPositions().size());
    std::vector<glm::vec4> actual(expected.size());
    bool completed = false;
    ASSERT_TRUE(context->RunRenderTaskAndWait(
        [&]
        {
            solver = Solver::Create(*context, loader, *mesh, Weights());
            if (!solver)
                return;
            completed = true;
            for (uint32_t frame = 0; frame < 60; ++frame)
                completed &= solver->Step(1.0f / 60, settings);
            completed &= solver->ReadPositions(expected) && solver->Reset();
        }
    ));
    ASSERT_TRUE(completed);
    for (uint32_t frame = 0; frame < 60; ++frame)
        context->RenderFrame(
            [&]
            {
                const auto command = context->GetSecondaryCommandBuffer();
                command->Begin();
                completed &= solver->RecordStep(command, 1.0f / 60, settings);
                command->End();
                context->EnqueueSecondaryCommandBuffer(command);
            }
        );
    ASSERT_TRUE(context->RunRenderTaskAndWait(
        [&]
        {
            completed &= solver->ReadPositions(actual);
        }
    ));
    ASSERT_TRUE(completed);
    float maximumError = 0;
    for (size_t i = 0; i < actual.size(); ++i)
    {
        const float error = glm::distance(glm::vec3(actual[i]), glm::vec3(expected[i]));
        maximumError = std::max(maximumError, error);
        EXPECT_EQ(actual[i].w, expected[i].w);
    }
    RecordProperty("MaximumPositionError", maximumError);
    EXPECT_LT(maximumError, 0.00001f);
}

TEST(VulkanShaderTest, NedoSurfacePreservesGridSamplesAndFiniteNormals)
{
    constexpr uint32_t Side = 5, RenderSide = 9;
    std::vector<glm::vec4> positions;
    for (uint32_t z = 0; z < Side; ++z)
        for (uint32_t x = 0; x < Side; ++x)
            positions.emplace_back(float(x), 0.1f * std::sin(float(x + z)), float(z), 1);
    std::vector<glm::vec4> result(RenderSide * RenderSide * 2);
    const auto context = VulkanTestContext::Get().GetGraphicsContext();
    ShaderLoader loader(context);
    bool completed = false;
    ASSERT_TRUE(context->RunRenderTaskAndWait(
        [&]
        {
            const auto input = StorageBuffer::Create(
                context,
                positions.size() * sizeof(glm::vec4),
                positions.data()
            );
            const auto output = StorageBuffer::Create(
                context,
                result.size() * sizeof(glm::vec4)
            );
            const auto shader = loader.LoadShader(
                "./Shaders/Nedo",
                "ClothSurface",
                EShaderStage::Compute
            );
            if (!input || !output || !shader)
                return;
            shader->BindStorageBuffer("positions", input);
            shader->BindStorageBuffer("surface", output);
            const auto pipeline = ComputePipeline::Create(context, {.Shader = shader});
            auto info = StagingBuffer::CreateBufferInfo(
                result.size() * sizeof(glm::vec4),
                nullptr
            );
            info.Usage = EBufferUsage::TransferDst;
            const auto staging = StagingBuffer::Create(context, info);
            if (!pipeline || !staging || !staging->IsValid())
                return;
            const auto command = context->GetUploadCommandBuffer();
            command->Begin();
            input->Barrier(
                command,
                EPipelineStage::ComputeShader,
                EPipelineAccess::ShaderRead
            );
            output->Barrier(
                command,
                EPipelineStage::ComputeShader,
                EPipelineAccess::ShaderWrite
            );
            pipeline->Bind(command);
            glm::uvec4 dimensions{Side, RenderSide, 0, 0};
            shader->SetPushConstant(
                command,
                "surfaceParameters",
                &dimensions,
                sizeof(dimensions)
            );
            command->Dispatch((RenderSide * RenderSide + 63) / 64);
            output->Barrier(command, EPipelineStage::Transfer, EPipelineAccess::TransferRead);
            output->Copy(command, staging);
            command->Flush();
            std::memcpy(result.data(), staging->Map(), result.size() * sizeof(glm::vec4));
            staging->Unmap();
            completed = true;
        }
    ));
    ASSERT_TRUE(completed);
    for (const auto value : result)
        for (uint32_t axis = 0; axis < 4; ++axis)
            ASSERT_TRUE(std::isfinite(value[axis]));
    for (uint32_t i = 0; i < RenderSide * RenderSide; ++i)
        EXPECT_NEAR(glm::length(glm::vec3(result[i * 2 + 1])), 1, 0.00001f);
    for (uint32_t z = 0; z < Side; ++z)
        for (uint32_t x = 0; x < Side; ++x)
        {
            const auto actual = glm::vec3(result[(z * 2 * RenderSide + x * 2) * 2]);
            const auto expected = glm::vec3(positions[z * Side + x]);
            EXPECT_LT(glm::distance(actual, expected), 0.00001f);
        }
}
