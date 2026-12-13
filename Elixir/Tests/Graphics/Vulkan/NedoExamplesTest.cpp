#include <gtest/gtest.h>
#include "VulkanTestContext.h"
#include <Engine/Nedo/ExampleSolver.h>
#include <Engine/Nedo/SmokeSolver.h>
#include <cmath>
#include <cstring>

using namespace Elixir;
using namespace Elixir::Nedo;

namespace
{
    /**
     * @brief Reads a GPU diagnostic stream after completing submitted commands.
     * @param context Owning graphics context on its render thread.
     * @param source Transfer-readable source buffer.
     * @param count Number of float values to read.
     */
    std::vector<float>
    ReadFloats(const GraphicsContext& context, const Ref<Buffer>& source, size_t count)
    {
        context.WaitDeviceIdle();
        auto info = StagingBuffer::CreateBufferInfo(count * sizeof(float), nullptr);
        info.Usage = EBufferUsage::TransferDst;
        const auto staging = StagingBuffer::Create(&context, info);
        if (!staging || !staging->IsValid())
            return {};
        const auto command = context.GetUploadCommandBuffer();
        command->Begin();
        source->Barrier(command, EPipelineStage::Transfer, EPipelineAccess::TransferRead);
        SBufferCopy region{.Size = count * sizeof(float)};
        command->CopyBuffer(source, staging, std::span(&region, 1));
        command->Flush();
        const auto data = staging->Map();
        if (!data)
            return {};
        std::vector<float> values(count);
        std::memcpy(values.data(), data, count * sizeof(float));
        staging->Unmap();
        return values;
    }
}

TEST(VulkanShaderTest, NedoAllPresetsCreateAdvanceAndGenerateSurfaces)
{
    const auto directory =
        std::filesystem::path(__FILE__).parent_path() / "../../../../Assets/Nedo";
    const auto context = VulkanTestContext::Get().GetGraphicsContext();
    ShaderLoader loader(context);
    for (const auto& preset : GetExampleCatalog())
    {
        if (preset.Fluid)
            continue;
        SCOPED_TRACE(preset.Id);
        Scope<ExampleSolver> solver;
        bool completed = false;
        std::vector<glm::vec4> positions;
        ASSERT_TRUE(context->RunRenderTaskAndWait(
            [&]
            {
                solver = ExampleSolver::Create(
                    *context,
                    loader,
                    directory / "Examples" / (std::string(preset.Id) + ".nedoscene"),
                    directory / "tiny_nedo_v3_w32.f32.bin"
                );
                if (!solver)
                    return;
                positions.resize(solver->GetAsset().GetVertexCount());
                completed = true;
                for (uint32_t frame = 0; frame < 120; ++frame)
                    completed &= solver->Step(1.0f / 60);
                const auto command = context->GetUploadCommandBuffer();
                command->Begin();
                solver->RecordSurface(command, {0, 1, 2});
                command->Flush();
                completed &= solver->ReadPositions(positions);
                if (solver->GetSurface().RigidBodyCount)
                {
                    const auto bodies = ReadFloats(
                        *context,
                        solver->GetSurface().RigidBodies,
                        solver->GetSurface().RigidBodyCount * 20
                    );
                    ASSERT_FALSE(bodies.empty());
                    for (const auto value : bodies)
                        ASSERT_TRUE(std::isfinite(value));
                    const float halfHeight = bodies[19] > 1.5f ? bodies[17] : bodies[7];
                    EXPECT_GT(bodies[1] - halfHeight, solver->GetFrame().Floor + .01f);
                }
                const auto reset = context->GetUploadCommandBuffer();
                reset->Begin();
                solver->RecordReset(reset);
                reset->Flush();
                std::vector<glm::vec4> restored(positions.size());
                completed &= solver->ReadPositions(restored);
                const auto original = solver->GetAsset().GetPositions();
                for (size_t i = 0; i < restored.size(); ++i)
                    for (uint32_t axis = 0; axis < 4; ++axis)
                        EXPECT_FLOAT_EQ(restored[i][axis], original[i * 4 + axis]);
            }
        ));
        ASSERT_TRUE(solver);
        ASSERT_TRUE(completed);
        EXPECT_GT(solver->GetSurface().IndexCount, 0u);
        EXPECT_TRUE(solver->GetSurface().Positions->IsValid());
        float movement = 0;
        const auto rest = solver->GetAsset().GetPositions();
        for (size_t i = 0; i < positions.size(); ++i)
        {
            const glm::vec3 original(rest[i * 4], rest[i * 4 + 1], rest[i * 4 + 2]);
            movement = std::max(movement, glm::length(glm::vec3(positions[i]) - original));
        }
        if (solver->GetAsset().HasFeature(EExampleFeature::Rods))
        {
            const auto nodes = positions.size() / solver->GetAsset().GetStrandCount();
            float maximumStretch = 0;
            for (size_t i = 0; i < positions.size(); ++i)
            {
                const glm::vec3 original(rest[i * 4], rest[i * 4 + 1], rest[i * 4 + 2]);
                if (i % nodes == 0)
                {
                    const auto offset = original - glm::vec3(0, .34f, 0);
                    const float angle = 2 * .85f;
                    const glm::vec3 rotated{
                        offset.x * std::cos(angle) - offset.z * std::sin(angle),
                        offset.y,
                        offset.x * std::sin(angle) + offset.z * std::cos(angle)
                    };
                    EXPECT_LT(
                        glm::distance(
                            glm::vec3(positions[i]),
                            rotated + glm::vec3(0, .34f, 0)
                        ),
                        1e-4f
                    );
                }
                else
                {
                    const glm::vec3 previous(
                        rest[(i - 1) * 4],
                        rest[(i - 1) * 4 + 1],
                        rest[(i - 1) * 4 + 2]
                    );
                    maximumStretch = std::max(
                        maximumStretch,
                        glm::distance(glm::vec3(positions[i]), glm::vec3(positions[i - 1])) /
                            glm::distance(original, previous)
                    );
                }
            }
            EXPECT_LT(maximumStretch, 2.0f);
        }
        EXPECT_GT(movement, 1e-4f);
        EXPECT_LT(movement, 10.0f);
        for (const auto& value : positions)
        {
            for (uint32_t axis = 0; axis < 4; ++axis)
                ASSERT_TRUE(std::isfinite(value[axis]));
            EXPECT_GT(value.w, 0);
        }
    }
}

TEST(VulkanShaderTest, NedoSmokeEmitsAdvectsAndResetsBothDimensions)
{
    const auto directory =
        std::filesystem::path(__FILE__).parent_path() / "../../../../Assets/Nedo";
    const auto context = VulkanTestContext::Get().GetGraphicsContext();
    ShaderLoader loader(context);
    for (bool volume : {false, true})
    {
        SCOPED_TRACE(volume);
        Scope<SmokeSolver> solver;
        std::vector<glm::vec4> fields;
        ASSERT_TRUE(context->RunRenderTaskAndWait(
            [&]
            {
                solver = SmokeSolver::Create(
                    *context,
                    loader,
                    volume,
                    directory / "tiny_nedo_v3_smoke_joint_w32.f32.bin"
                );
                if (!solver)
                    return;
                const auto size = solver->GetDimensions();
                fields.resize(size_t(size.x) * size.y * size.z);
                for (uint32_t i = 0; i < 60; ++i)
                    EXPECT_TRUE(solver->Step(0, volume ? 4 : 6));
                EXPECT_TRUE(solver->ReadFields(fields));
            }
        ));
        ASSERT_TRUE(solver);
        double density = 0;
        for (const auto& f : fields)
        {
            ASSERT_TRUE(std::isfinite(f.x));
            ASSERT_TRUE(std::isfinite(f.y));
            EXPECT_GE(f.x, 0);
            EXPECT_LE(f.x, 2.4f);
            density += f.x;
        }
        EXPECT_GT(density, 10);
        ASSERT_TRUE(context->RunRenderTaskAndWait(
            [&]
            {
                const auto command = context->GetUploadCommandBuffer();
                command->Begin();
                solver->RecordReset(command);
                command->Flush();
                EXPECT_TRUE(solver->ReadFields(fields));
            }
        ));
        for (const auto& f : fields)
            EXPECT_EQ(f, glm::vec4(0));
    }
}

TEST(VulkanShaderTest, NedoTearsUnderPullAndResetRestoresFaces)
{
    const auto directory =
        std::filesystem::path(__FILE__).parent_path() / "../../../../Assets/Nedo";
    const auto context = VulkanTestContext::Get().GetGraphicsContext();
    ShaderLoader loader(context);
    ASSERT_TRUE(context->RunRenderTaskAndWait(
        [&]
        {
            const auto solver = ExampleSolver::Create(
                *context,
                loader,
                directory / "Examples/tear.nedoscene",
                directory / "tiny_nedo_v3_w32.f32.bin"
            );
            ASSERT_TRUE(solver);
            solver->SetPull(solver->GetAsset().GetVertexCount() / 2, {0, 1.8f, 0});
            for (uint32_t i = 0; i < 180; ++i)
                ASSERT_TRUE(solver->Step(1.0f / 60));
            const auto areas = ReadFloats(
                *context,
                solver->GetSurface().FaceAreas,
                solver->GetAsset().GetFaceCount()
            );
            ASSERT_FALSE(areas.empty());
            EXPECT_GT(std::count(areas.begin(), areas.end(), 0.0f), 0);
            const auto command = context->GetUploadCommandBuffer();
            command->Begin();
            solver->RecordReset(command);
            command->Flush();
            const auto restored =
                ReadFloats(*context, solver->GetSurface().FaceAreas, areas.size());
            for (const auto value : restored)
                EXPECT_GT(value, 0);
        }
    ));
}

TEST(VulkanShaderTest, NedoFoldingActorMovesPinsAndRestartsItsEpisode)
{
    const auto directory =
        std::filesystem::path(__FILE__).parent_path() / "../../../../Assets/Nedo";
    const auto context = VulkanTestContext::Get().GetGraphicsContext();
    ShaderLoader loader(context);
    ASSERT_TRUE(context->RunRenderTaskAndWait(
        [&]
        {
            const auto solver = ExampleSolver::Create(
                *context,
                loader,
                directory / "Examples/rl_fold.nedoscene",
                directory / "tiny_nedo_v3_w32.f32.bin"
            );
            ASSERT_TRUE(solver);
            const auto start = solver->GetFrame().Grippers;
            for (uint32_t i = 0; i < 96; ++i)
                ASSERT_TRUE(solver->Step(1.0f / 60));
            const auto folded = solver->GetFrame().Grippers;
            EXPECT_GT(glm::length(folded[0] - start[0]), .1f);
            EXPECT_GT(glm::length(folded[1] - start[1]), .1f);
            for (uint32_t i = 96; i < 180; ++i)
                ASSERT_TRUE(solver->Step(1.0f / 60));
            EXPECT_EQ(solver->GetFrame().Grippers, folded);
            ASSERT_TRUE(solver->Step(1.0f / 60));
            EXPECT_LT(glm::length(solver->GetFrame().Grippers[0] - start[0]), .07f);
            std::vector<glm::vec4> positions(solver->GetAsset().GetVertexCount());
            ASSERT_TRUE(solver->ReadPositions(positions));
            EXPECT_NEAR(
                glm::distance(glm::vec3(positions[0]), solver->GetFrame().Grippers[0]),
                0,
                1e-5f
            );
            EXPECT_NEAR(
                glm::distance(glm::vec3(positions[930]), solver->GetFrame().Grippers[1]),
                0,
                1e-5f
            );
        }
    ));
}

TEST(VulkanShaderTest, NedoRecordedExamplesMatchSynchronousSteps)
{
    const auto directory =
        std::filesystem::path(__FILE__).parent_path() / "../../../../Assets/Nedo";
    const auto context = VulkanTestContext::Get().GetGraphicsContext();
    ShaderLoader loader(context);
    Scope<ExampleSolver> solver;
    std::vector<glm::vec4> expected, actual;
    ASSERT_TRUE(context->RunRenderTaskAndWait(
        [&]
        {
            solver = ExampleSolver::Create(
                *context,
                loader,
                directory / "Examples/hammock2way.nedoscene",
                directory / "tiny_nedo_v3_w32.f32.bin"
            );
            ASSERT_TRUE(solver);
            expected.resize(solver->GetAsset().GetVertexCount());
            actual.resize(expected.size());
            for (uint32_t i = 0; i < 60; ++i)
                ASSERT_TRUE(solver->Step(1.0f / 60));
            ASSERT_TRUE(solver->ReadPositions(expected));
            const auto command = context->GetUploadCommandBuffer();
            command->Begin();
            solver->RecordReset(command);
            command->Flush();
        }
    ));
    ASSERT_TRUE(solver);
    for (uint32_t i = 0; i < 60; ++i)
        context->RenderFrame(
            [&]
            {
                const auto command = context->GetSecondaryCommandBuffer();
                command->Begin();
                EXPECT_TRUE(solver->RecordStep(command, 1.0f / 60));
                solver->RecordSurface(command, {0, 1, 2});
                command->End();
                context->EnqueueSecondaryCommandBuffer(command);
            }
        );
    ASSERT_TRUE(context->RunRenderTaskAndWait(
        [&]
        {
            EXPECT_TRUE(solver->ReadPositions(actual));
        }
    ));
    for (size_t i = 0; i < actual.size(); ++i)
        EXPECT_LT(glm::distance(actual[i], expected[i]), 1e-5f);
}

TEST(VulkanShaderTest, NedoAnalyticColliderCanBeHeldThrownAndReset)
{
    const auto directory =
        std::filesystem::path(__FILE__).parent_path() / "../../../../Assets/Nedo";
    const auto context = VulkanTestContext::Get().GetGraphicsContext();
    ShaderLoader loader(context);
    ASSERT_TRUE(context->RunRenderTaskAndWait(
        [&]
        {
            const auto solver = ExampleSolver::Create(
                *context,
                loader,
                directory / "Examples/curtain.nedoscene",
                directory / "tiny_nedo_v3_w32.f32.bin"
            );
            ASSERT_TRUE(solver);
            const auto original = solver->GetFrame().Sphere;
            const glm::vec3 position{.2f, .8f, .1f};
            solver->SetCollider(EExampleCollider::Sphere, position, {1, 0, 0}, true);
            ASSERT_TRUE(solver->Step(1.0f / 60));
            EXPECT_EQ(glm::vec3(solver->GetFrame().Sphere), position);
            solver->SetCollider(EExampleCollider::Sphere, position, {1, 0, 0}, false);
            ASSERT_TRUE(solver->Step(1.0f / 60));
            EXPECT_GT(solver->GetFrame().Sphere.x, position.x);
            EXPECT_LT(solver->GetFrame().Sphere.y, position.y);
            const auto command = context->GetUploadCommandBuffer();
            command->Begin();
            solver->RecordReset(command);
            command->Flush();
            EXPECT_EQ(solver->GetFrame().Sphere, original);
        }
    ));
}
