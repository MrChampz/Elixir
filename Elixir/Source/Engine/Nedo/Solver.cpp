#include "epch.h"
#include "Solver.h"

#include <algorithm>
#include <cmath>
#include <fstream>

namespace Elixir::Nedo
{
    namespace
    {
        /** Matches the 96-byte physics push-constant block. */
        struct SPhysicsParameters
        {
            glm::uvec4 Counts;
            glm::vec4 Time, Material, Sphere, Wind, Limits;
        };

        /**
         * @brief Checks every component before passing values to the neural network.
         * @param values Float vectors to validate.
         */
        bool Finite(std::span<const glm::vec4> values)
        {
            for (const auto value : values)
                for (uint32_t axis = 0; axis < 4; ++axis)
                    if (!std::isfinite(value[axis]))
                        return false;
            return true;
        }
    }

    Scope<Solver> Solver::Create(
        const GraphicsContext& context,
        const ShaderLoader& loader,
        const ClothMesh& mesh,
        const std::filesystem::path& weights,
        const std::filesystem::path& shaders
    )
    {
        if (mesh.m_Positions.empty() || !context.IsRenderThread())
        {
            EE_CORE_ERROR("NeDO creation needs prepared topology and the rendering thread.");
            return nullptr;
        }
        std::ifstream file(weights, std::ios::binary | std::ios::ate);
        constexpr size_t WeightCount = 13'384;
        if (!file || file.tellg() != std::streamoff(WeightCount * sizeof(float)))
        {
            EE_CORE_ERROR("NeDO needs the width-32 v3 FP32 checkpoint: {}", weights.string());
            return nullptr;
        }
        std::vector<float> values(WeightCount);
        file.seekg(0);
        file.read(reinterpret_cast<char*>(values.data()), values.size() * sizeof(float));
        bool valid = bool(file);
        for (const auto value : values)
            valid &= std::isfinite(value);
        if (!valid)
        {
            EE_CORE_ERROR("NeDO model weights are truncated or nonfinite.");
            return nullptr;
        }
        Scope<Solver> solver(new Solver(context));
        const auto n = uint32_t(mesh.m_Positions.size());
        const auto c = uint32_t(mesh.m_Coarse.InverseSizes.size());
        const auto s = uint32_t(mesh.m_Super.InverseSizes.size());
        solver
            ->m_Counts = {n, uint32_t(mesh.m_Faces.size()), uint32_t(mesh.m_Hinges.size()), 0};
        solver->m_NeuralCounts = {n, (n + 63) / 64, c, s};
        if ((n + 63) / 64 > context.GetMaxComputeWorkGroupCount().x)
        {
            EE_CORE_ERROR("NeDO mesh exceeds the compute dispatch limit.");
            return nullptr;
        }
        const auto add =
            [&](const std::string& name, size_t bytes, const void* source = nullptr)
        {
            bytes = std::max<size_t>(bytes, 16);
            if (bytes > context.GetMaxStorageBufferRange())
            {
                valid = false;
                return;
            }
            // Empty arrays have a valid dummy allocation but no source bytes to copy.
            auto info = DynamicStorageBuffer::CreateBufferInfo(bytes, source);
            info.Usage |= EBufferUsage::TransferSrc;
            const auto buffer = DynamicStorageBuffer::Create(&context, info);
            valid &= buffer && buffer->IsValid();
            solver->m_Buffers.emplace(name, buffer);
        };
        const auto upload =
            [&]<typename T>(const std::string& name, const std::vector<T>& data)
        {
            if (data.empty())
                add(name, 16);
            else
            {
                // Upload through exact-size storage to avoid reading beyond small arrays.
                auto padded = data;
                while (padded.size() * sizeof(T) < 16)
                    padded.emplace_back();
                add(name, padded.size() * sizeof(T), padded.data());
            }
        };
        solver->m_StretchBatches = mesh.m_StretchBatches;
        upload("stretch_edges", mesh.m_StretchEdges);
        upload("tethers", mesh.m_Tethers);
        upload("weights", values);
        upload("rest", mesh.m_Positions);
        upload("pins", mesh.m_Pins);
        upload("faces", mesh.m_Faces);
        upload("face_dm", mesh.m_FaceDm);
        upload("areas", mesh.m_Areas);
        upload("hinges", mesh.m_Hinges);
        upload("hinge_data", mesh.m_HingeData);
        upload("face_rows", mesh.m_FaceRows);
        upload("face_entries", mesh.m_FaceEntries);
        upload("hinge_rows", mesh.m_HingeRows);
        upload("hinge_entries", mesh.m_HingeEntries);
        upload("csr_row_ptr", mesh.m_Graph.Rows);
        upload("csr_neighbors", mesh.m_Graph.Neighbors);
        upload("cluster_id", mesh.m_Coarse.Ids);
        upload("cluster_inv_size", mesh.m_Coarse.InverseSizes);
        upload("coarse_row_ptr", mesh.m_Coarse.Graph.Rows);
        upload("coarse_neighbors", mesh.m_Coarse.Graph.Neighbors);
        upload("super_id", mesh.m_Super.Ids);
        upload("super_inv_size", mesh.m_Super.InverseSizes);
        upload("super_row_ptr", mesh.m_Super.Graph.Rows);
        upload("super_neighbors", mesh.m_Super.Graph.Neighbors);
        for (const auto* name :
             {"positions",
              "velocities",
              "inertial",
              "candidate",
              "grad_in",
              "raw_grad",
              "last_grad",
              "last_update",
              "update_out",
              "dir_buf"})
            add(name, size_t(n) * 16);
        for (const auto* name : {"h0_buf", "v_buf"})
            add(name, size_t(n) * 32 * 4);
        add("face_gradient", mesh.m_Faces.size() * 3 * 16);
        add("hinge_gradient", mesh.m_Hinges.size() * 4 * 16);
        add("log_scale", 32);
        // The trailing float4 stores the global encoder scale.
        add("reduce_stats", (((n + 63) / 64) + 1) * 16);
        add("pool_acc", 32 * 4);
        for (const auto* name : {"coarse_acc", "coarse_h", "coarse_out"})
            add(name, size_t(c) * 32 * 4);
        for (const auto* name : {"super_acc", "super_h", "super_out"})
            add(name, size_t(s) * 32 * 4);
        if (!valid)
        {
            EE_CORE_ERROR("NeDO buffers exceed device limits or could not be created.");
            return nullptr;
        }
        for (const auto* name :
             {"Reset",
              "Prepare",
              "ClothGradient",
              "Gather",
              "Accept",
              "Stretch",
              "Finish",
              "nedo_reduce",
              "nedo_normalize",
              "nedo_encode",
              "nedo_restrict",
              "nedo_coarse1",
              "nedo_coarse2",
              "nedo_prolong",
              "nedo_update",
              "nedo_finish",
              "super_clear",
              "super_restrict",
              "super_hop1",
              "super_hop2",
              "super_prolong"})
        {
            const auto shader = loader.LoadShader(shaders, name, EShaderStage::Compute);
            if (!shader)
                return nullptr;
            for (const auto& [binding, buffer] : solver->m_Buffers)
                if (shader->HasBinding(binding))
                    shader->BindStorageBuffer(binding, buffer);
            const auto pipeline = ComputePipeline::Create(&context, {.Shader = shader});
            if (!pipeline)
                return nullptr;
            solver->m_Stages.emplace(name, pipeline);
        }
        const bool reset = solver->Reset();
        if (!reset)
            return nullptr;
        EE_CORE_INFO(
            "Initialized Tiny-NeDO v3: {} vertices, {} clusters, {} super-clusters.",
            n,
            c,
            s
        );
        return solver;
    }

    Solver::~Solver()
    {
        const auto wait = [this]
        {
            m_Context.WaitDeviceIdle();
        };
        const bool completed = m_Context.RunRenderTaskAndWait(wait);
        if (!completed)
            m_Context.WaitDeviceIdle();
    }

    void Solver::PrepareBuffers(const Ref<CommandBuffer>& command)
    {
        for (const auto& [binding, buffer] : m_Buffers)
            buffer->Barrier(
                command,
                EPipelineStage::ComputeShader,
                EPipelineAccess::ShaderRead | EPipelineAccess::ShaderWrite
            );
    }

    void Solver::Dispatch(
        const Ref<CommandBuffer>& command,
        const std::string& name,
        uint32_t count,
        void* parameters,
        size_t bytes,
        uint32_t groupSize
    )
    {
        command->MemoryBarrier(
            EPipelineStage::ComputeShader,
            EPipelineAccess::ShaderRead | EPipelineAccess::ShaderWrite,
            EPipelineStage::ComputeShader,
            EPipelineAccess::ShaderRead | EPipelineAccess::ShaderWrite
        );
        const auto& pipeline = m_Stages.find(name)->second;
        pipeline->Bind(command);
        const auto& shader = pipeline->GetShader();
        shader->SetPushConstant(
            command,
            name.starts_with("nedo_") || name.starts_with("super_") ? "u_nedo" : "pc",
            parameters,
            bytes
        );
        command->Dispatch((count + groupSize - 1) / groupSize);
    }

    void Solver::RecordInference(const Ref<CommandBuffer>& command)
    {
        const auto run = [&](const char* name, uint32_t count, uint32_t groupSize = 64)
        {
            Dispatch(command, name, count, &m_NeuralCounts, sizeof(m_NeuralCounts), groupSize);
        };
        run("nedo_reduce", m_Counts.x);
        run("nedo_normalize", 64);
        run("nedo_encode", m_Counts.x);
        run("nedo_restrict", m_Counts.x);
        run("nedo_coarse1", m_NeuralCounts.z);
        run("super_clear", m_NeuralCounts.w * 32);
        run("super_restrict", m_NeuralCounts.z);
        run("super_hop1", m_NeuralCounts.w);
        run("super_hop2", m_NeuralCounts.w);
        run("super_prolong", m_NeuralCounts.z);
        run("nedo_coarse2", m_NeuralCounts.z);
        run("nedo_prolong", m_Counts.x);
        run("nedo_update", m_Counts.x, 256);
        run("nedo_finish", m_Counts.x);
    }

    bool Solver::Reset()
    {
        if (!m_Context.IsRenderThread())
        {
            EE_CORE_ERROR("NeDO reset must run on the rendering thread.");
            return false;
        }
        m_Context.WaitDeviceIdle();
        SPhysicsParameters parameters{m_Counts};
        const auto command = m_Context.GetUploadCommandBuffer();
        command->Begin();
        PrepareBuffers(command);
        Dispatch(command, "Reset", m_Counts.x, &parameters, sizeof(parameters));
        m_Buffers.find("positions")
            ->second
            ->Barrier(command, EPipelineStage::VertexShader, EPipelineAccess::ShaderRead);
        command->Flush();
        return true;
    }

    bool Solver::Step(float seconds, const SSettings& settings)
    {
        if (!m_Context.IsRenderThread())
        {
            EE_CORE_ERROR("NeDO step must run on the rendering thread.");
            return false;
        }
        const auto command = m_Context.GetUploadCommandBuffer();
        command->Begin();
        const bool recorded = RecordStep(command, seconds, settings);
        command->Flush();
        return recorded;
    }

    bool Solver::RecordStep(
        const Ref<CommandBuffer>& command,
        float seconds,
        const SSettings& settings
    )
    {
        const std::array scalars{
            settings.Gravity,
            settings.Damping,
            settings.Shear,
            settings.Bulk,
            settings.Bending,
            settings.Floor,
            settings.MaximumDisplacement,
            settings.MaximumStretch
        };
        bool finite = std::isfinite(seconds);
        for (const auto value : scalars)
            finite &= std::isfinite(value);
        const std::array vectors{settings.Sphere, settings.Wind};
        finite &= Finite(vectors);
        if (!command || !m_Context.IsRenderThread() || !finite ||
            seconds < 1e-5f || seconds > 0.1f ||
            settings.Substeps == 0 || settings.Substeps > 16 || settings.Iterations == 0 ||
            settings.Iterations > 64 || settings.StretchIterations == 0 ||
            settings.StretchIterations > 128 || settings.MaximumStretch < 1 ||
            settings.MaximumStretch > 2 || settings.Damping < 0 || settings.Shear <= 0 ||
            settings.Bulk <= 0 || settings.Bending < 0 || settings.MaximumDisplacement <= 0 ||
            settings.Sphere.w < 0 || settings.Wind.w < 0)
        {
            EE_CORE_ERROR("Invalid NeDO step settings or calling thread.");
            return false;
        }
        SPhysicsParameters parameters{
            m_Counts,
            {seconds / settings.Substeps,
             settings.Gravity,
             settings.Damping,
             settings.MaximumDisplacement},
            {settings.Shear, settings.Bulk, settings.Bending, settings.Floor},
            settings.Sphere,
            settings.Wind,
            {settings.MaximumStretch, 0, 0, 0}
        };
        PrepareBuffers(command);
        for (uint32_t step = 0; step < settings.Substeps; ++step)
        {
            Dispatch(command, "Prepare", m_Counts.x, &parameters, sizeof(parameters));
            for (uint32_t iteration = 0; iteration < settings.Iterations; ++iteration)
            {
                Dispatch(
                    command,
                    "ClothGradient",
                    std::max(m_Counts.y, m_Counts.z),
                    &parameters,
                    sizeof(parameters)
                );
                Dispatch(command, "Gather", m_Counts.x, &parameters, sizeof(parameters));
                RecordInference(command);
                Dispatch(command, "Accept", m_Counts.x, &parameters, sizeof(parameters));
            }
            for (uint32_t sweep = 0; sweep < settings.StretchIterations; ++sweep)
                for (const auto batch : m_StretchBatches)
                {
                    parameters.Counts.x = batch.y;
                    parameters.Counts.w = batch.x;
                    Dispatch(command, "Stretch", batch.y, &parameters, sizeof(parameters));
                }
            parameters.Counts = m_Counts;
            Dispatch(command, "Finish", m_Counts.x, &parameters, sizeof(parameters));
        }
        m_Buffers.find("positions")
            ->second
            ->Barrier(command, EPipelineStage::VertexShader, EPipelineAccess::ShaderRead);
        return true;
    }

    bool Solver::Read(const std::string& name, void* output, size_t bytes)
    {
        const auto found = m_Buffers.find(name);
        if (!m_Context.IsRenderThread() || !output || found == m_Buffers.end() || bytes == 0 ||
            bytes > found->second->GetSize())
            return false;
        auto info = StagingBuffer::CreateBufferInfo(bytes, nullptr);
        info.Usage = EBufferUsage::TransferDst;
        const auto staging = StagingBuffer::Create(&m_Context, info);
        if (!staging || !staging->IsValid())
            return false;
        const auto command = m_Context.GetUploadCommandBuffer();
        command->Begin();
        found->second
            ->Barrier(command, EPipelineStage::Transfer, EPipelineAccess::TransferRead);
        found->second->Copy(command, staging);
        command->Flush();
        std::memcpy(output, staging->Map(), bytes);
        staging->Unmap();
        return true;
    }

    bool Solver::ReadPositions(std::span<glm::vec4> positions)
    {
        if (positions.size() != m_Counts.x)
        {
            EE_CORE_ERROR("NeDO readback needs one output position per vertex.");
            return false;
        }
        return Read("positions", positions.data(), positions.size_bytes());
    }

    bool Solver::Infer(
        std::span<const glm::vec4> gradients,
        std::span<const glm::vec4> previousGradients,
        std::span<const glm::vec4> previousUpdates,
        const glm::vec3& logScale,
        std::span<glm::vec4> updates,
        glm::vec3& nextLogScale
    )
    {
        const std::array scales{glm::vec4(logScale, 0)};
        if (!m_Context.IsRenderThread() || gradients.size() != m_Counts.x ||
            previousGradients.size() != m_Counts.x || previousUpdates.size() != m_Counts.x ||
            updates.size() != m_Counts.x || !Finite(gradients) || !Finite(previousGradients) ||
            !Finite(previousUpdates) || !Finite(scales))
        {
            EE_CORE_ERROR("Invalid NeDO inference input sizes, values, or calling thread.");
            return false;
        }
        m_Context.WaitDeviceIdle();
        m_Buffers.find("grad_in")->second->UpdateData(
            gradients.data(),
            gradients.size_bytes()
        );
        m_Buffers.find("last_grad")
            ->second->UpdateData(previousGradients.data(), previousGradients.size_bytes());
        m_Buffers.find("last_update")
            ->second->UpdateData(previousUpdates.data(), previousUpdates.size_bytes());
        const std::array history{glm::vec4(logScale, 0), glm::vec4(logScale, 0)};
        m_Buffers.find("log_scale")->second->UpdateData(history.data(), sizeof(history));
        const auto command = m_Context.GetUploadCommandBuffer();
        command->Begin();
        PrepareBuffers(command);
        RecordInference(command);
        command->Flush();
        glm::vec4 next[2]{};
        const bool readUpdates = Read("update_out", updates.data(), updates.size_bytes());
        const bool readScale = Read("log_scale", next, sizeof(next));
        nextLogScale = glm::vec3(next[1]);
        return readUpdates && readScale;
    }
}
