#include "epch.h"
#include "Detail/ExampleRuntime.h"

#include <cmath>
#include <cstring>

namespace Elixir::Nedo
{
    void ExampleSolver::State::Synchronize(const Ref<CommandBuffer>& command) const
    {
        command->MemoryBarrier(
            EPipelineStage::ComputeShader,
            EPipelineAccess::ShaderRead | EPipelineAccess::ShaderWrite,
            EPipelineStage::ComputeShader | EPipelineStage::DrawIndirect,
            EPipelineAccess::ShaderRead | EPipelineAccess::ShaderWrite |
                EPipelineAccess::IndirectCommandRead
        );
    }

    void ExampleSolver::State::Run(
        const Ref<CommandBuffer>& command,
        const char* name,
        uint32_t groups,
        void* data,
        size_t bytes,
        uint64_t indirect
    )
    {
        if (groups == 0 && indirect == UINT64_MAX)
            return;
        Synchronize(command);
        const auto& pipeline = Stages.find(name)->second;
        pipeline->Bind(command);
        if (bytes)
            pipeline->GetShader()->SetPushConstant(
                command,
                std::string_view(name) == "tet_grad" ? "tp" : "pc",
                data,
                bytes
            );
        if (indirect != UINT64_MAX)
            command->DispatchIndirect(Buffers.find("IndirectBuf")->second, indirect);
        else
            command->Dispatch(groups);
    }

    void ExampleSolver::State::Broadphase(const Ref<CommandBuffer>& command)
    {
        const auto& c = Asset.m_Counts;
        const auto both = [&](uint32_t op, uint32_t vtGroups, uint32_t eeGroups)
        {
            glm::uvec4 vt{op, 0, 0, 0}, ee{op, 1, 0, 0};
            Run(command, "broadphase_contact", vtGroups, &vt, sizeof(vt));
            if (EnableEE)
                Run(command, "broadphase_contact", eeGroups, &ee, sizeof(ee));
        };
        const auto scan = [&](uint32_t op, uint32_t which, uint32_t n)
        {
            glm::uvec4 parameters{op, which, n, (which & 1) * ScanStride};
            Run(command,
                "broadphase_contact",
                (n + 1023) / 1024,
                &parameters,
                sizeof(parameters));
        };
        both(0, (HashSize + 63) / 64, (HashSize + 63) / 64);
        both(1, (c[1] + 63) / 64, (c[3] + 63) / 64);
        both(2, (c[1] + 63) / 64, (c[3] + 63) / 64);
        scan(3, 0, HashSize);
        if (EnableEE)
            scan(3, 1, HashSize);
        scan(4, 0, HashSize);
        if (EnableEE)
            scan(4, 1, HashSize);
        both(5, (c[1] + 63) / 64, (c[3] + 63) / 64);
        both(6, (c[0] + 63) / 64, 0);
        if (EnableEE)
        {
            glm::uvec4 query{7, 1, 0, 0};
            Run(command, "broadphase_contact", (c[3] + 63) / 64, &query, sizeof(query));
        }
        glm::uvec4 check{8, 0, 0, 0};
        Run(command, "broadphase_contact", 1, &check, sizeof(check));
        for (uint32_t op = 0; op < 3; ++op)
        {
            glm::uvec4 vt{op == 0 ? 3u : op == 1 ? 4u : 9u, op == 2 ? 0u : 2u, c[0], 0};
            glm::uvec4 ee{
                op == 0   ? 3u
                : op == 1 ? 4u
                          : 10u,
                op == 2 ? 1u : 3u,
                c[3],
                ScanStride
            };
            if (op == 2)
            {
                vt.z = vt.w = ee.z = ee.w = 0;
            }
            Run(command, "broadphase_contact", 0, &vt, sizeof(vt), 32 + op * 16);
            if (EnableEE)
                Run(command, "broadphase_contact", 0, &ee, sizeof(ee), 80 + op * 16);
        }
        glm::uvec4 indirect{11, 0, 0, 0};
        Run(command, "broadphase_contact", 1, &indirect, sizeof(indirect));
        Synchronize(command);
    }

    bool ExampleSolver::RecordStep(const Ref<CommandBuffer>& command, float seconds, bool wind)
    {
        auto& s = *m_State;
        if (!command || !s.Context.IsRenderThread() || !std::isfinite(seconds) ||
            seconds < 1e-5f || seconds > 0.1f)
        {
            EE_CORE_ERROR("Invalid NeDO example step duration, command, or calling thread.");
            return false;
        }
        if (s.Policy && s.EpisodeStep >= 180)
            RecordReset(command);
        s.Animate(seconds);
        s.UniformsForStep(seconds, wind);
        for (const auto& [name, buffer] : s.Buffers)
            buffer->Barrier(
                command,
                EPipelineStage::ComputeShader,
                EPipelineAccess::ShaderRead | EPipelineAccess::ShaderWrite
            );
        const auto& c = s.Asset.m_Counts;
        const uint32_t n = c[0], f = c[1], h = c[2], t = c[4];
        const uint32_t vertices = (n + 63) / 64, faces = (f + 63) / 64;
        const uint32_t hinges = (h + 63) / 64, faceHinges = (std::max(f, h) + 63) / 64;
        const uint32_t bodies = s.Surface.RigidBodyCount;
        const uint32_t rodCount =
            uint32_t(s.Asset.m_Unsigned.find("rodSegs")->second.size() / 2);
        const uint32_t bendCount =
            uint32_t(s.Asset.m_Unsigned.find("rodBends")->second.size() / 4);
        struct SRodParameters
        {
            glm::uvec4 Counts;
            glm::vec4 Camera;
        };
        SRodParameters rods{{0, c[9], c[10], 0}, {0, 0, 0, 0}};
        glm::uvec4 rigidClear{0, 0, 0, 0}, rigidCouple{1, 0, 0, 0};
        glm::uvec4 rigidProject{2, 0, 0, 0}, rigidIntegrate{3, 0, 0, 0};
        glm::uvec4 voxelGradient{0, 0, 0, 0}, voxelProject{1, 0, 0, 0};
        uint32_t init = 0, predict = 0, accept = 1, vtPredict = 1, eePredict = 2;
        uint32_t vtUpdate = 3, eeUpdate = 4, tetCount = t, vertexCount = n;
        const auto project = [&]
        {
            if (bodies)
                s.Run(command, "rigid_couple", vertices, &rigidProject, sizeof(rigidProject));
            if (c[11])
                s.Run(command, "voxel_sdf", vertices, &voxelProject, sizeof(voxelProject));
        };
        for (uint32_t sub = 0; sub < s.Substeps; ++sub)
        {
            s.Run(command, "physics_prepare", vertices);
            if (f)
                s.Broadphase(command);
            s.Run(command, "dat_truncate", vertices, &init, sizeof(init));
            if (f)
            {
                s.Run(command, "dat_truncate", 0, &vtPredict, sizeof(vtPredict), 0);
                if (s.EnableEE)
                    s.Run(command, "dat_truncate", 0, &eePredict, sizeof(eePredict), 16);
            }
            s.Run(command, "dat_ops", vertices, &predict, sizeof(predict));
            project();
            for (uint32_t iteration = 0; iteration < s.Iterations; ++iteration)
            {
                s.Run(command, "physics_vertex_grad", vertices);
                if (bodies)
                    s.Run(
                        command,
                        "rigid_couple",
                        (bodies * 8 + 63) / 64,
                        &rigidClear,
                        sizeof(rigidClear)
                    );
                s.Run(command, "physics_cloth_grad", faceHinges);
                s.Run(command, "tet_grad", (t + 63) / 64, &tetCount, sizeof(tetCount));
                if (rodCount)
                    s.Run(
                        command,
                        "rod_grad",
                        (std::max(rodCount, bendCount) + 63) / 64,
                        &rods,
                        sizeof(rods)
                    );
                if (f)
                {
                    glm::uvec4 vt{12, 0, 0, 0}, ee{13, 1, 0, 0};
                    s.Run(command, "broadphase_contact", 0, &vt, sizeof(vt), 0);
                    if (s.EnableEE)
                        s.Run(command, "broadphase_contact", 0, &ee, sizeof(ee), 16);
                }
                if (bodies)
                    s.Run(
                        command,
                        "rigid_couple",
                        vertices,
                        &rigidCouple,
                        sizeof(rigidCouple)
                    );
                if (c[11])
                    s.Run(
                        command,
                        "voxel_sdf",
                        vertices,
                        &voxelGradient,
                        sizeof(voxelGradient)
                    );
                s.Run(command, "grad_resolve", vertices, &vertexCount, sizeof(vertexCount));
                s.Network->Record(command);
                s.Run(command, "dat_truncate", vertices, &init, sizeof(init));
                if (f)
                {
                    s.Run(command, "dat_truncate", 0, &vtUpdate, sizeof(vtUpdate), 0);
                    if (s.EnableEE)
                        s.Run(command, "dat_truncate", 0, &eeUpdate, sizeof(eeUpdate), 16);
                }
                s.Run(command, "dat_ops", vertices, &accept, sizeof(accept));
                project();
            }
            if (bodies)
                s.Run(
                    command,
                    "rigid_couple",
                    (bodies + 63) / 64,
                    &rigidIntegrate,
                    sizeof(rigidIntegrate)
                );
            // Contacts must use the rigid body's final pose, before committing cloth velocity.
            uint32_t analyticProject = 4;
            s.Run(command, "dat_ops", vertices, &analyticProject, sizeof(analyticProject));
            project();
            if (!s.StrainRanges.empty())
            {
                // Sphere layers keep their order with one final contact sweep per substep.
                const uint32_t layerInterval = s.Asset.GetId() == "sphere3" ? 8u : 2u;
                for (uint32_t sweep = 0; sweep < 8; ++sweep)
                {
                    for (auto range : s.StrainRanges)
                    {
                        s.Run(
                            command,
                            "strain_project",
                            (range.y + 63) / 64,
                            &range,
                            sizeof(range)
                        );
                    }
                    s.Run(
                        command,
                        "dat_ops",
                        vertices,
                        &analyticProject,
                        sizeof(analyticProject)
                    );
                    if ((sweep + 1) % layerInterval != 0)
                        continue;
                    for (uint32_t layer = 1; layer < s.ClothLayers; ++layer)
                    {
                        glm::uvec4 contact{14, layer, 0, 0};
                        s.Run(
                            command,
                            "broadphase_contact",
                            vertices,
                            &contact,
                            sizeof(contact)
                        );
                    }
                }
            }
            s.Run(command, "finish_step", vertices);
            if (s.Asset.HasFeature(EExampleFeature::Tearing) ||
                s.Asset.HasFeature(EExampleFeature::Plasticity))
            {
                glm::uvec4 facePass{0, 0, 0, 0}, hingePass{1, 0, 0, 0};
                s.Run(command, "tear_plastic", faces, &facePass, sizeof(facePass));
                s.Run(command, "tear_plastic", hinges, &hingePass, sizeof(hingePass));
            }
        }
        return true;
    }

    bool ExampleSolver::Step(float seconds, bool wind)
    {
        if (!m_State->Context.IsRenderThread())
        {
            EE_CORE_ERROR("Synchronous example steps require the rendering thread.");
            return false;
        }
        // Diagnostic calls can run outside Prepare, so retire all host-uniform readers first.
        m_State->Context.WaitDeviceIdle();
        const auto command = m_State->Context.GetUploadCommandBuffer();
        command->Begin();
        const bool recorded = RecordStep(command, seconds, wind);
        command->Flush();
        return recorded;
    }

    void ExampleSolver::RecordReset(const Ref<CommandBuffer>& command)
    {
        auto& s = *m_State;
        if (!command || !s.Context.IsRenderThread())
        {
            EE_CORE_ERROR(
                "NeDO example reset requires a recording command on the render thread."
            );
            return;
        }
        for (const auto& [name, buffer] : s.Buffers)
            buffer->Barrier(
                command,
                EPipelineStage::ComputeShader,
                EPipelineAccess::ShaderRead | EPipelineAccess::ShaderWrite
            );
        const auto& c = s.Asset.m_Counts;
        glm::uvec4 counts{c[0], c[1], c[2], s.Surface.RigidBodyCount};
        const uint32_t total = std::max({c[0], c[1], c[2], counts.w * 5});
        s.Run(command, "reset_example", (total + 63) / 64, &counts, sizeof(counts));
        s.ManualSphere = s.ManualBox = s.HeldSphere = s.HeldBox = false;
        s.Frame.Seconds = 0;
        s.EpisodeStep = 0;
        s.PullVertex = UINT32_MAX;
        s.SphereVelocity = s.BoxVelocity = glm::vec3(0);
        const auto& sphere = s.Asset.m_Floats.find("sphere")->second;
        s.Frame.Sphere = {sphere[0], sphere[1], sphere[2], sphere[3]};
        const auto& box = s.Asset.m_Floats.find("box")->second;
        s.Frame
            .Box = {box[0], box[1], box[2], s.Asset.HasFeature(EExampleFeature::Box) ? 1 : 0};
        if (s.Policy)
        {
            const auto& flags = s.Asset.m_Unsigned.find("features")->second;
            const auto& p = s.Asset.m_Floats.find("positions")->second;
            for (uint32_t i = 0; i < 2; ++i)
            {
                const size_t vertex = flags[12 + i];
                s.Frame.Grippers[i] = {p[vertex * 4], p[vertex * 4 + 1], p[vertex * 4 + 2]};
            }
        }
        s.Animate(0);
    }

    bool ExampleSolver::ReadPositions(std::span<glm::vec4> positions) const
    {
        const auto& s = *m_State;
        if (!s.Context.IsRenderThread() || positions.size() != s.Asset.GetVertexCount())
        {
            EE_CORE_ERROR(
                "Example readback requires one position per vertex on the render thread."
            );
            return false;
        }
        auto info = StagingBuffer::CreateBufferInfo(positions.size_bytes(), nullptr);
        info.Usage = EBufferUsage::TransferDst;
        const auto staging = StagingBuffer::Create(&s.Context, info);
        if (!staging || !staging->IsValid())
            return false;
        const auto command = s.Context.GetUploadCommandBuffer();
        command->Begin();
        const auto& source = s.Buffers.find("PosCurrBuf")->second;
        source->Barrier(command, EPipelineStage::Transfer, EPipelineAccess::TransferRead);
        source->Copy(command, staging);
        command->Flush();
        const auto mapped = staging->Map();
        if (!mapped)
            return false;
        std::memcpy(positions.data(), mapped, positions.size_bytes());
        staging->Unmap();
        return true;
    }

    std::optional<SExamplePick> ExampleSolver::Pick(
        const glm::vec3& origin,
        const glm::vec3& direction,
        float radius
    ) const
    {
        if (!std::isfinite(radius) || radius <= 0 || !std::isfinite(glm::length(origin)) ||
            !std::isfinite(glm::length(direction)) || glm::length(direction) < 1e-6f)
            return std::nullopt;
        std::vector<glm::vec4> positions(m_State->Asset.GetVertexCount());
        if (!ReadPositions(positions))
            return std::nullopt;
        const auto ray = glm::normalize(direction);
        const auto& pins = m_State->Asset.m_Floats.find("pinned")->second;
        std::optional<SExamplePick> result;
        for (uint32_t i = 0; i < positions.size(); ++i)
        {
            if (pins[i] > 0.5f)
                continue;
            const auto point = glm::vec3(positions[i]);
            const float along = glm::dot(point - origin, ray);
            const float distance = glm::distance(point, origin + along * ray);
            if (along > 0 && distance < radius && (!result || along < result->Distance))
                result = SExamplePick{i, point, along};
        }
        return result;
    }

    void ExampleSolver::SetPull(uint32_t vertex, const glm::vec3& target)
    {
        if (!m_State->Context.IsRenderThread() ||
            (vertex != UINT32_MAX && vertex >= m_State->Asset.GetVertexCount()) ||
            !std::isfinite(glm::length(target)))
        {
            EE_CORE_ERROR("Invalid NeDO pinch-pull target or calling thread.");
            return;
        }
        m_State->PullVertex = vertex;
        m_State->PullTarget = target;
    }
    void ExampleSolver::SetCollider(
        EExampleCollider collider,
        const glm::vec3& position,
        const glm::vec3& velocity,
        bool held
    )
    {
        auto& s = *m_State;
        if (!s.Context.IsRenderThread() || !std::isfinite(glm::length(position)) ||
            !std::isfinite(glm::length(velocity)))
        {
            EE_CORE_ERROR("Invalid analytic collider input or calling thread.");
            return;
        }
        const bool sphere = collider == EExampleCollider::Sphere;
        if ((sphere && s.Frame.Sphere.w <= 0) || (!sphere && s.Frame.Box.w <= 0))
            return;
        auto& center = sphere ? s.Frame.Sphere : s.Frame.Box;
        const float height = sphere ? s.Frame.Sphere.w : s.Frame.BoxHalf.y;
        center = glm::vec4(position, center.w);
        center.y = std::max(center.y, s.Frame.Floor + height);
        if (sphere)
        {
            s.ManualSphere = true;
            s.HeldSphere = held;
            s.SphereVelocity = velocity;
        }
        else
        {
            s.ManualBox = true;
            s.HeldBox = held;
            s.BoxVelocity = velocity;
        }
    }

}
