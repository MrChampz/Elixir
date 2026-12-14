#include <gtest/gtest.h>
#include "VulkanTestContext.h"
#include <Engine/Nedo/ExampleSolver.h>
#include <Engine/Nedo/SmokeSolver.h>
#include <cmath>
#include <array>
#include <Engine/Graphics/Pipeline/Pipeline.h>
#include <cstring>
#include <numeric>
#include <limits>
#include <glm/gtc/quaternion.hpp>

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
                solver->RecordSurface(command, {0, 1, 2}, false);
                command->Flush();
                completed &= solver->ReadPositions(positions);
                const auto& surface = solver->GetSurface();
                const auto normals =
                    ReadFloats(*context, surface.Normals, size_t(surface.VertexCount) * 4);
                ASSERT_EQ(normals.size(), size_t(surface.VertexCount) * 4);
                float minimumNormalLength = INFINITY, maximumNormalLength = 0;
                for (size_t vertex = 0; vertex < surface.VertexCount; ++vertex)
                {
                    const size_t offset = vertex * 4;
                    const glm::vec3 normal{
                        normals[offset],
                        normals[offset + 1],
                        normals[offset + 2]
                    };
                    ASSERT_TRUE(std::isfinite(normal.x) && std::isfinite(normal.y) &&
                                std::isfinite(normal.z));
                    minimumNormalLength = std::min(minimumNormalLength, glm::length(normal));
                    maximumNormalLength = std::max(maximumNormalLength, glm::length(normal));
                    ASSERT_EQ(normals[offset + 3], 0.0f);
                }
                EXPECT_NEAR(minimumNormalLength, 1.0f, .0001f);
                EXPECT_NEAR(maximumNormalLength, 1.0f, .0001f);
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

TEST(VulkanShaderTest, NedoThreeLayerSphereKeepsContactsAndSurfaceDensity)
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
                directory / "Examples/sphere3.nedoscene",
                directory / "tiny_nedo_v3_w32.f32.bin"
            );
            ASSERT_TRUE(solver);
            EXPECT_EQ(solver->GetAsset().GetVertexCount(), 8427u);
            EXPECT_EQ(solver->GetSurface().VertexCount, 33075u);
            EXPECT_EQ(solver->GetSurface().IndexCount, 64896u * 3);
            const auto indices = solver->GetAsset().GetIndices();
            const auto rest = solver->GetAsset().GetPositions();
            std::vector<glm::vec4> positions(solver->GetAsset().GetVertexCount());
            for (uint32_t frame = 0; frame < 600; ++frame)
            {
                ASSERT_TRUE(solver->Step(1.0f / 60));
                if (frame % 30 != 29)
                    continue;
                SCOPED_TRACE(frame);
                ASSERT_TRUE(solver->ReadPositions(positions));
                const auto sphere = solver->GetFrame().Sphere;
                for (const auto& position : positions)
                {
                    ASSERT_TRUE(std::isfinite(position.x) && std::isfinite(position.y) &&
                                std::isfinite(position.z));
                    ASSERT_GE(
                        glm::distance(glm::vec3(position), glm::vec3(sphere)),
                        sphere.w + .0041f
                    );
                }
                float maximumStretch = 0;
                for (size_t i = 0; i < indices.size(); i += 3)
                    for (uint32_t edge = 0; edge < 3; ++edge)
                    {
                        const uint32_t a = indices[i + edge];
                        const uint32_t b = indices[i + (edge + 1) % 3];
                        const glm::vec3 ra{rest[a * 4], rest[a * 4 + 1], rest[a * 4 + 2]};
                        const glm::vec3 rb{rest[b * 4], rest[b * 4 + 1], rest[b * 4 + 2]};
                        maximumStretch = std::max(
                            maximumStretch,
                            glm::distance(glm::vec3(positions[a]), glm::vec3(positions[b])) /
                                glm::distance(ra, rb)
                        );
                    }
                EXPECT_LT(maximumStretch, 1.6f);
                float minimumGap = INFINITY;
                uint32_t coveredRays = 0;
                for (int x = -2; x <= 2; ++x)
                    for (int z = -2; z <= 2; ++z)
                    {
                        const glm::vec3 ray{x * .15f, 1, z * .15f};
                        const auto direction = glm::normalize(ray);
                        std::array<float, 3> distances{INFINITY, INFINITY, INFINITY};
                        for (size_t face = 0; face < indices.size(); face += 3)
                        {
                            const uint32_t a = indices[face];
                            const auto origin = glm::vec3(positions[a]);
                            const auto edge1 =
                                glm::vec3(positions[indices[face + 1]]) - origin;
                            const auto edge2 =
                                glm::vec3(positions[indices[face + 2]]) - origin;
                            const auto cross = glm::cross(direction, edge2);
                            const float determinant = glm::dot(edge1, cross);
                            if (std::abs(determinant) < 1e-10f)
                                continue;
                            const auto offset = glm::vec3(sphere) - origin;
                            const float u = glm::dot(offset, cross) / determinant;
                            const auto q = glm::cross(offset, edge1);
                            const float v = glm::dot(direction, q) / determinant;
                            const float distance = glm::dot(edge2, q) / determinant;
                            if (u < -1e-5f || v < -1e-5f || u + v > 1.00001f ||
                                distance < sphere.w - .001f || distance > sphere.w + .07f)
                                continue;
                            const uint32_t layer = a / (8427u / 3);
                            distances[layer] = std::min(distances[layer], distance);
                        }
                        if (!std::isfinite(distances[0]) || !std::isfinite(distances[1]) ||
                            !std::isfinite(distances[2]))
                            continue;
                        ++coveredRays;
                        minimumGap = std::min(
                            minimumGap,
                            std::min(distances[1] - distances[0], distances[2] - distances[1])
                        );
                    }
                if (frame >= 119)
                {
                    EXPECT_GE(coveredRays, 20u);
                    EXPECT_GE(minimumGap, .006f);
                }
            }
        }
    ));
}

TEST(VulkanShaderTest, NedoCurtainRemainsStableThroughSphereReturn)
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
            const auto rest = solver->GetAsset().GetPositions();
            const auto indices = solver->GetAsset().GetIndices();
            std::vector<glm::vec4> positions(rest.size() / 4);
            for (uint32_t frame = 0; frame < 720; ++frame)
            {
                ASSERT_TRUE(solver->Step(1.0f / 60));
                SCOPED_TRACE(frame);
                ASSERT_TRUE(solver->ReadPositions(positions));
                float maximumStretch = 0;
                float minimumGap = INFINITY;
                for (size_t i = 0; i < indices.size(); i += 3)
                    for (uint32_t edge = 0; edge < 3; ++edge)
                    {
                        const uint32_t a = indices[i + edge];
                        const uint32_t b = indices[i + (edge + 1) % 3];
                        const glm::vec3 ra{rest[a * 4], rest[a * 4 + 1], rest[a * 4 + 2]};
                        const glm::vec3 rb{rest[b * 4], rest[b * 4 + 1], rest[b * 4 + 2]};
                        maximumStretch = std::max(
                            maximumStretch,
                            glm::distance(glm::vec3(positions[a]), glm::vec3(positions[b])) /
                                glm::distance(ra, rb)
                        );
                    }
                for (const auto& position : positions)
                {
                    ASSERT_TRUE(std::isfinite(position.x) && std::isfinite(position.y) &&
                                std::isfinite(position.z));
                    minimumGap = std::min(
                        minimumGap,
                        glm::distance(
                            glm::vec3(position),
                            glm::vec3(solver->GetFrame().Sphere)
                        ) - solver->GetFrame().Sphere.w
                    );
                }
                ASSERT_LT(maximumStretch, 2.5f);
                ASSERT_GE(minimumGap, .0041f);
                if (frame % 30 != 29)
                    continue;
                const auto command = context->GetUploadCommandBuffer();
                command->Begin();
                solver->RecordSurface(command, {0, 1, 2}, false);
                command->Flush();
                const auto& surface = solver->GetSurface();
                const auto normals =
                    ReadFloats(*context, surface.Normals, size_t(surface.VertexCount) * 4);
                ASSERT_EQ(normals.size(), size_t(surface.VertexCount) * 4);
                for (size_t vertex = 0; vertex < surface.VertexCount; ++vertex)
                {
                    const size_t offset = vertex * 4;
                    const glm::vec3 normal{
                        normals[offset],
                        normals[offset + 1],
                        normals[offset + 2]
                    };
                    ASSERT_TRUE(std::isfinite(normal.x) && std::isfinite(normal.y) &&
                                std::isfinite(normal.z));
                    ASSERT_NEAR(glm::length(normal), 1.0f, .0001f);
                }
            }
        }
    ));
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

namespace
{
    /** Samples signed separation of disconnected cloth layers above the box roof. */
    struct SRoofSeparation
    {
        uint32_t Samples = 0;
        /** Minimum signed upper-to-lower separation in meters. */
        float Gap = INFINITY;
    };

    /**
     * @brief Measures upper-to-lower cloth gaps without relying on matching vertex grids.
     * @param positions Current world-space render or physical positions.
     * @param indices Triangle vertices for both disconnected cloth layers.
     * @param frame Current animated box pose.
     */
    SRoofSeparation RoofSeparation(
        std::span<const glm::vec4> positions,
        std::span<const uint32_t> indices,
        const SExampleFrame& frame
    )
    {
        std::vector<uint32_t> parent(positions.size());
        std::iota(parent.begin(), parent.end(), 0);
        const auto root = [&](uint32_t i)
        {
            while (parent[i] != i)
            {
                parent[i] = parent[parent[i]];
                i = parent[i];
            }
            return i;
        };
        for (size_t i = 0; i < indices.size(); i += 3)
            for (uint32_t k = 1; k < 3; ++k)
            {
                const auto a = root(indices[i]), b = root(indices[i + k]);
                parent[std::max(a, b)] = std::min(a, b);
            }
        const auto lower = root(0);
        std::vector<glm::vec3> local;
        for (const auto& p : positions)
            local.push_back(
                glm::transpose(frame.BoxRotation) * (glm::vec3(p) - glm::vec3(frame.Box))
            );
        std::vector<glm::uvec3> roof;
        for (size_t i = 0; i < indices.size(); i += 3)
        {
            const glm::uvec3 ids{indices[i], indices[i + 1], indices[i + 2]};
            if (root(ids.x) == lower &&
                std::max({local[ids.x].y, local[ids.y].y, local[ids.z].y}) >
                    frame.BoxHalf.y * .7f)
                roof.push_back(ids);
        }
        SRoofSeparation result;
        const auto cross = [](glm::vec2 a, glm::vec2 b)
        {
            return a.x * b.y - a.y * b.x;
        };
        for (uint32_t i = 0; i < positions.size(); i += 3)
        {
            const auto p = local[i];
            if (root(i) == lower || std::abs(p.x) > frame.BoxHalf.x * .65f ||
                std::abs(p.z) > frame.BoxHalf.z * .65f || p.y < frame.BoxHalf.y * .7f)
                continue;
            for (const auto ids : roof)
            {
                const auto a = local[ids.x], b = local[ids.y], c = local[ids.z];
                if (p.x < std::min({a.x, b.x, c.x}) || p.x > std::max({a.x, b.x, c.x}) ||
                    p.z < std::min({a.z, b.z, c.z}) || p.z > std::max({a.z, b.z, c.z}))
                    continue;
                const glm::vec2 ab{b.x - a.x, b.z - a.z}, ac{c.x - a.x, c.z - a.z},
                    ap{p.x - a.x, p.z - a.z};
                const float determinant = cross(ab, ac);
                if (std::abs(determinant) < 1e-10f)
                    continue;
                const float v = cross(ap, ac) / determinant, w = cross(ab, ap) / determinant;
                const float u = 1 - v - w;
                if (std::min({u, v, w}) < -1e-5f)
                    continue;
                result.Gap = std::min(result.Gap, p.y - (u * a.y + v * b.y + w * c.y));
                ++result.Samples;
            }
        }
        return result;
    }

    /**
     * @brief Measures the largest cloth edge length relative to its rest length.
     * @param positions Current physical vertices.
     * @param asset Original mesh topology and rest positions.
     */
    float MaximumClothStretch(std::span<const glm::vec4> positions, const ExampleAsset& asset)
    {
        const auto rest = asset.GetPositions();
        const auto triangles = asset.GetIndices();
        float maximum = 0;
        for (size_t corner = 0; corner < triangles.size(); ++corner)
        {
            const uint32_t a = triangles[corner];
            const uint32_t b = triangles[corner / 3 * 3 + (corner + 1) % 3];
            const glm::vec3 first{rest[a * 4], rest[a * 4 + 1], rest[a * 4 + 2]};
            const glm::vec3 second{rest[b * 4], rest[b * 4 + 1], rest[b * 4 + 2]};
            const float stretch = glm::length(glm::vec3(positions[a] - positions[b])) /
                                  glm::length(first - second);
            if (!std::isfinite(stretch))
                return INFINITY;
            maximum = std::max(maximum, stretch);
        }
        return maximum;
    }

    /**
     * @brief Reads the refined surface as float4 points.
     * @param context Owning graphics context on its rendering thread.
     * @param surface Current generated surface.
     */
    std::vector<glm::vec4> ReadSurface(
        const GraphicsContext& context,
        const SExampleSurface& surface
    )
    {
        const auto values =
            ReadFloats(context, surface.Positions, size_t(surface.VertexCount) * 4);
        std::vector<glm::vec4> result(values.size() / 4);
        std::memcpy(result.data(), values.data(), values.size() * sizeof(float));
        return result;
    }
}

TEST(VulkanShaderTest, NedoAnimatedBoxPreservesPhysicalAndRenderedLayerOrder)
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
                directory / "Examples/abd_box.nedoscene",
                directory / "tiny_nedo_v3_w32.f32.bin"
            );
            ASSERT_TRUE(solver);
            std::vector<glm::vec4> physical(solver->GetAsset().GetVertexCount());
            uint32_t physicalSamples = 0, surfaceSamples = 0;
            for (uint32_t frame = 1; frame <= 1200; ++frame)
            {
                ASSERT_TRUE(solver->Step(1.0f / 60));
                if (frame % 60 != 0)
                    continue;
                SCOPED_TRACE(frame);
                ASSERT_TRUE(solver->ReadPositions(physical));
                EXPECT_LT(MaximumClothStretch(physical, solver->GetAsset()), 2.0f);
                const auto coarse = RoofSeparation(
                    physical,
                    solver->GetAsset().GetIndices(),
                    solver->GetFrame()
                );
                physicalSamples += coarse.Samples;
                EXPECT_GT(coarse.Gap, .00025f);
                const auto command = context->GetUploadCommandBuffer();
                command->Begin();
                solver->RecordSurface(command, {0, 1, 2});
                command->Flush();
                const auto& surface = solver->GetSurface();
                const auto vertices = ReadSurface(*context, surface);
                const auto raw =
                    ReadFloats(*context, surface.TriangleVertices, surface.IndexCount);
                std::vector<uint32_t> indices(raw.size());
                std::memcpy(indices.data(), raw.data(), raw.size() * 4);
                const auto fine = RoofSeparation(vertices, indices, solver->GetFrame());
                surfaceSamples += fine.Samples;
                EXPECT_GT(fine.Gap, .00025f);
            }
            EXPECT_GT(physicalSamples, 20u);
            EXPECT_GT(surfaceSamples, 50u);
        }
    ));
}

TEST(VulkanShaderTest, NedoRigidFinalPoseDoesNotPierceClothOrItsRefinedTriangles)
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
                directory / "Examples/hammock2way.nedoscene",
                directory / "tiny_nedo_v3_w32.f32.bin"
            );
            ASSERT_TRUE(solver);
            EXPECT_EQ(solver->GetAsset().GetVertexCount(), 105u * 105u);
            EXPECT_EQ(solver->GetSurface().VertexCount, 1665u * 1665u);
            EXPECT_EQ(solver->GetSurface().IndexCount, 6u * 1664u * 1664u);
            std::vector<glm::vec4> physical(solver->GetAsset().GetVertexCount());
            float minimumCoarse = INFINITY, minimumFine = INFINITY;
            float minVertex = INFINITY, longestEdge = 0;
            float maximumContactOffset = 0, maximumVisibleGap = 0;
            uint32_t contactSamples = 0;
            for (uint32_t frame = 1; frame <= 600; ++frame)
            {
                ASSERT_TRUE(solver->Step(1.0f / 60));
                if (frame % 30 != 0)
                    continue;
                SCOPED_TRACE(frame);
                const auto body = ReadFloats(*context, solver->GetSurface().RigidBodies, 20);
                ASSERT_EQ(body.size(), 20u);
                const glm::vec3 center{body[0], body[1], body[2]},
                    half{body[16], body[17], body[18]};
                const glm::quat rotation(body[11], body[8], body[9], body[10]);
                const auto localGap = [&](glm::vec3 p)
                {
                    const auto q = glm::abs(p) - half;
                    return glm::length(glm::max(q, glm::vec3(0))) +
                           std::min(std::max({q.x, q.y, q.z}), 0.0f);
                };
                const auto gap = [&](glm::vec3 p)
                {
                    return localGap(glm::inverse(rotation) * (p - center));
                };
                ASSERT_TRUE(solver->ReadPositions(physical));
                const auto rest = solver->GetAsset().GetPositions();
                // The pinned cloth must stay near its rest region during prolonged contact.
                float maximumMovement = 0;
                for (size_t vertex = 0; vertex < physical.size(); ++vertex)
                {
                    const size_t offset = vertex * 4;
                    const glm::vec3 initial{rest[offset], rest[offset + 1], rest[offset + 2]};
                    const float movement = glm::distance(glm::vec3(physical[vertex]), initial);
                    maximumMovement = std::isfinite(movement)
                                          ? std::max(maximumMovement, movement)
                                          : INFINITY;
                }
                EXPECT_LT(maximumMovement, 2.0f);
                // Rigid projection briefly stretches individual contact edges. The denser
                // six-iteration reference reaches 4.94 during the same drop.
                EXPECT_LT(MaximumClothStretch(physical, solver->GetAsset()), 5.0f);
                for (const auto& p : physical)
                    minimumCoarse = std::min(minimumCoarse, gap(glm::vec3(p)));
                const auto command = context->GetUploadCommandBuffer();
                command->Begin();
                solver->RecordSurface(command, {0, 1, 2}, frame % 60 == 0);
                command->Flush();
                const auto& surface = solver->GetSurface();
                const auto vertices = ReadSurface(*context, surface);
                if (frame == 30)
                {
                    const auto normals = ReadFloats(
                        *context,
                        surface.Normals,
                        size_t(surface.VertexCount) * 4
                    );
                    ASSERT_EQ(normals.size(), size_t(surface.VertexCount) * 4);
                    float minimumLength = INFINITY, maximumLength = 0, maximumTilt = 0;
                    for (size_t vertex = 0; vertex < surface.VertexCount; ++vertex)
                    {
                        const size_t offset = vertex * 4;
                        const glm::vec3 normal{
                            normals[offset],
                            normals[offset + 1],
                            normals[offset + 2]
                        };
                        ASSERT_TRUE(std::isfinite(normal.x) && std::isfinite(normal.y) &&
                                    std::isfinite(normal.z));
                        minimumLength = std::min(minimumLength, glm::length(normal));
                        maximumLength = std::max(maximumLength, glm::length(normal));
                        maximumTilt = std::max(
                            maximumTilt,
                            normal.x * normal.x + normal.z * normal.z
                        );
                        ASSERT_EQ(normals[offset + 3], 0.0f);
                    }
                    EXPECT_NEAR(minimumLength, 1.0f, .0001f);
                    EXPECT_NEAR(maximumLength, 1.0f, .0001f);
                    EXPECT_GT(maximumTilt, .1f);
                }
                // Original IDs let us measure the visible contact gap independently of the
                // larger numerical collision envelope used by the solver.
                ASSERT_GE(vertices.size(), physical.size());
                uint32_t bottomContacts = 0;
                for (size_t vertex = 0; vertex < physical.size(); ++vertex)
                {
                    if (gap(glm::vec3(physical[vertex])) >= .011f)
                        continue;
                    ++contactSamples;
                    const auto local =
                        glm::inverse(rotation) * (glm::vec3(vertices[vertex]) - center);
                    const auto nearest = glm::clamp(local, -half, half);
                    const auto outward = rotation * (local - nearest);
                    if (outward.y < -.25f * glm::length(outward))
                        ++bottomContacts;
                    maximumVisibleGap = std::max(
                        maximumVisibleGap,
                        gap(glm::vec3(vertices[vertex]))
                    );
                    maximumContactOffset = std::max(
                        maximumContactOffset,
                        glm::distance(glm::vec3(vertices[vertex]), glm::vec3(physical[vertex]))
                    );
                }
                if (frame >= 180)
                    EXPECT_GT(bottomContacts, 0u);
                const auto raw =
                    ReadFloats(*context, surface.TriangleVertices, surface.IndexCount);
                std::vector<uint32_t> indices(raw.size());
                std::memcpy(indices.data(), raw.data(), raw.size() * 4);
                std::vector<glm::vec3> local(vertices.size());
                std::vector<float> distances(vertices.size());
                const auto inverse = glm::inverse(rotation);
                for (size_t vertex = 0; vertex < vertices.size(); ++vertex)
                {
                    local[vertex] = inverse * (glm::vec3(vertices[vertex]) - center);
                    distances[vertex] = localGap(local[vertex]);
                    minVertex = std::min(minVertex, distances[vertex]);
                }
                minimumFine = std::min(minimumFine, minVertex);
                for (size_t i = 0; i < indices.size(); i += 3)
                {
                    const auto ia = indices[i], ib = indices[i + 1], ic = indices[i + 2];
                    const auto a = local[ia], b = local[ib], c = local[ic];
                    const float edge = std::max(
                        {glm::distance(a, b), glm::distance(b, c), glm::distance(a, c)}
                    );
                    longestEdge = std::max(longestEdge, edge);
                    // Signed distance is 1-Lipschitz. These faces cannot reach the box.
                    if (std::min({distances[ia], distances[ib], distances[ic]}) > edge)
                        continue;
                    for (const auto p :
                         {(a + b) * .5f, (b + c) * .5f, (a + c) * .5f, (a + b + c) / 3.0f})
                        minimumFine = std::min(minimumFine, localGap(p));
                }
            }
            EE_CORE_INFO(
                "Cloth contact diagnostic: coarse {}, fine vertices {}, face samples {}, "
                "longest edge {}, render contact offset {}, visible contact gap {}.",
                minimumCoarse,
                minVertex,
                minimumFine,
                longestEdge,
                maximumContactOffset,
                maximumVisibleGap
            );
            EXPECT_GT(contactSamples, 0u);
            EXPECT_LT(maximumVisibleGap, .0012f);
            EXPECT_GT(minimumCoarse, .001f);
            EXPECT_GT(minimumFine, -.0001f);
        }
    ));
}

TEST(VulkanShaderTest, NedoLayeredClothRemainsStableWithSurfaceRecordedEveryFrame)
{
    const auto directory =
        std::filesystem::path(__FILE__).parent_path() / "../../../../Assets/Nedo";
    const auto context = VulkanTestContext::Get().GetGraphicsContext();
    ShaderLoader loader(context);
    Scope<ExampleSolver> solver;
    std::vector<glm::vec4> positions;
    ASSERT_TRUE(context->RunRenderTaskAndWait(
        [&]
        {
            solver = ExampleSolver::Create(
                *context,
                loader,
                directory / "Examples/abd_box.nedoscene",
                directory / "tiny_nedo_v3_w32.f32.bin"
            );
            ASSERT_TRUE(solver);
            positions.resize(solver->GetAsset().GetVertexCount());
        }
    ));
    ASSERT_TRUE(solver);
    for (uint32_t frame = 1; frame <= 600; ++frame)
    {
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
        if (frame % 60 != 0)
            continue;
        SCOPED_TRACE(frame);
        ASSERT_TRUE(context->RunRenderTaskAndWait(
            [&]
            {
                ASSERT_TRUE(solver->ReadPositions(positions));
                EXPECT_LT(MaximumClothStretch(positions, solver->GetAsset()), 2.0f);
            }
        ));
    }
}

TEST(VulkanShaderTest, NedoRigidFloorUsesTheFinalOrientedBoxExtent)
{
    const auto context = VulkanTestContext::Get().GetGraphicsContext();
    ShaderLoader loader(context);
    ASSERT_TRUE(context->RunRenderTaskAndWait(
        [&]
        {
            /** Matches the shader's 48-byte rigid-body uniform block. */
            struct SRigidParameters
            {
                uint32_t Vertices = 0, Bodies = 1;
                float DeltaSeconds = 1.0f / 120, Gravity = 9.81f;
                float ContactRadius = .011f, Stiffness = 8500, Friction = 0, Floor = 0;
                float Restitution = 0, LinearDamping = 0, AngularDamping = 0, ImpulseGain = 1;
            } parameters;
            static_assert(sizeof(SRigidParameters) == 48);
            const auto uniforms =
                UniformBuffer::Create(context, sizeof(parameters), &parameters);
            std::array<uint32_t, 32> zeros{};
            const auto scratch =
                DynamicStorageBuffer::Create(context, sizeof(zeros), zeros.data());
            ASSERT_TRUE(uniforms && uniforms->IsValid());
            ASSERT_TRUE(scratch && scratch->IsValid());
            const auto shader = loader.LoadShader(
                "./Shaders/Nedo/Examples",
                "rigid_couple",
                EShaderStage::Compute
            );
            ASSERT_TRUE(shader);
            shader->BindConstantBuffer("rp", uniforms);
            for (const auto* name :
                 {"RigidAccBuf", "PosCurrBuf", "CandidateBuf", "VelCurrBuf", "GradAccBuf"})
                shader->BindStorageBuffer(name, scratch);
            const auto pipeline = ComputePipeline::Create(context, {.Shader = shader});
            ASSERT_TRUE(pipeline);
            const glm::vec3 half{.14f, .095f, .14f};
            for (const auto rotation :
                 {glm::quat(1, 0, 0, 0),
                  glm::normalize(glm::quat(.95f, .14f, .24f, -.09f)),
                  glm::angleAxis(glm::radians(70.0f), glm::vec3(1, 0, 0))})
            {
                const std::array<glm::vec4, 5> body{
                    glm::vec4(0, 2, 0, 1),
                    glm::vec4(0, 0, 0, .14f),
                    glm::vec4(rotation.x, rotation.y, rotation.z, rotation.w),
                    glm::vec4(0, 0, 0, 1),
                    glm::vec4(half, 2)
                };
                auto info = DynamicStorageBuffer::CreateBufferInfo(sizeof(body), body.data());
                info.Usage |= EBufferUsage::TransferSrc;
                const auto bodies = DynamicStorageBuffer::Create(context, info);
                ASSERT_TRUE(bodies && bodies->IsValid());
                shader->BindStorageBuffer("RigidBodyBuf", bodies);
                const auto command = context->GetUploadCommandBuffer();
                command->Begin();
                bodies->Barrier(
                    command,
                    EPipelineStage::ComputeShader,
                    EPipelineAccess::ShaderRead | EPipelineAccess::ShaderWrite
                );
                scratch->Barrier(
                    command,
                    EPipelineStage::ComputeShader,
                    EPipelineAccess::ShaderRead | EPipelineAccess::ShaderWrite
                );
                pipeline->Bind(command);
                glm::uvec4 operation{3, 0, 0, 0};
                shader->SetPushConstant(command, "pc", &operation, sizeof(operation));
                for (uint32_t step = 0; step < 480; ++step)
                {
                    command->Dispatch(1);
                    command->MemoryBarrier(
                        EPipelineStage::ComputeShader,
                        EPipelineAccess::ShaderRead | EPipelineAccess::ShaderWrite,
                        EPipelineStage::ComputeShader,
                        EPipelineAccess::ShaderRead | EPipelineAccess::ShaderWrite
                    );
                }
                command->Flush();
                const auto values = ReadFloats(*context, bodies, 20);
                ASSERT_EQ(values.size(), 20u);
                const glm::vec3 center{values[0], values[1], values[2]};
                const glm::quat finalRotation(values[11], values[8], values[9], values[10]);
                float lowest = INFINITY;
                for (uint32_t corner = 0; corner < 8; ++corner)
                {
                    const glm::vec3 sign{
                        corner & 1 ? 1.0f : -1.0f,
                        corner & 2 ? 1.0f : -1.0f,
                        corner & 4 ? 1.0f : -1.0f
                    };
                    lowest = std::min(lowest, (center + finalRotation * (sign * half)).y);
                }
                EXPECT_NEAR(lowest, 0.0f, .00001f);
                EXPECT_NEAR(values[5], 0.0f, .00001f);
            }
        }
    ));
}

TEST(VulkanShaderTest, NedoGlobalNormalizationHandlesStridedPartsAndExtremeGradients)
{
    const auto context = VulkanTestContext::Get().GetGraphicsContext();
    ShaderLoader loader(context);
    ASSERT_TRUE(context->RunRenderTaskAndWait(
        [&]
        {
            constexpr uint32_t Parts = 137;
            glm::uvec4 counts{Parts * 64 - 17, Parts, 0, 0};
            const auto shader =
                loader.LoadShader("./Shaders/Nedo", "nedo_normalize", EShaderStage::Compute);
            ASSERT_TRUE(shader);
            const auto pipeline = ComputePipeline::Create(context, {.Shader = shader});
            ASSERT_TRUE(pipeline);
            const std::array amplitudes{0.0f, 1e-20f, 1.0f, 1e20f};
            for (uint32_t sample = 0; sample <= amplitudes.size(); ++sample)
            {
                SCOPED_TRACE(sample);
                std::vector<glm::vec4> stats(Parts + 1, glm::vec4(0));
                double maximum = 0, freeCount = 0;
                for (uint32_t part = 0; part < Parts; ++part)
                {
                    const bool pinned = sample == amplitudes.size() || part % 7 == 0;
                    const float free = pinned ? 0 : part == Parts - 1 ? 47 : 64;
                    const float amplitude = amplitudes[std::min<size_t>(sample, 3)];
                    const float peak = pinned ? 0 : amplitude * (1 + part % 13) / 13;
                    stats[part] = {peak, free * (.5f + (part % 11) * .1f), free, 0};
                    maximum = std::max(maximum, double(peak));
                    freeCount += free;
                }
                double square = 0;
                for (uint32_t part = 0; part < Parts; ++part)
                {
                    const double ratio = maximum > 0 ? stats[part].x / maximum : 0;
                    square += stats[part].y * ratio * ratio;
                }
                const double expected = std::max(
                    maximum * std::sqrt(square / std::max(3 * freeCount, 1.0)),
                    double(std::numeric_limits<float>::min())
                );
                auto info = DynamicStorageBuffer::CreateBufferInfo(
                    stats.size() * sizeof(glm::vec4),
                    stats.data()
                );
                info.Usage |= EBufferUsage::TransferSrc;
                const auto buffer = DynamicStorageBuffer::Create(context, info);
                ASSERT_TRUE(buffer && buffer->IsValid());
                shader->BindStorageBuffer("reduce_stats", buffer);
                const auto command = context->GetUploadCommandBuffer();
                command->Begin();
                buffer->Barrier(
                    command,
                    EPipelineStage::ComputeShader,
                    EPipelineAccess::ShaderRead | EPipelineAccess::ShaderWrite
                );
                pipeline->Bind(command);
                shader->SetPushConstant(command, "u_nedo", &counts, sizeof(counts));
                command->Dispatch(1);
                command->Flush();
                const auto result = ReadFloats(*context, buffer, stats.size() * 4);
                ASSERT_EQ(result.size(), stats.size() * 4);
                EXPECT_NEAR(result[Parts * 4] / expected, 1.0, 2e-6);
            }
        }
    ));
}
