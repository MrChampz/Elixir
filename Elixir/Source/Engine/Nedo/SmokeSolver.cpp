#include "epch.h"
#include "SmokeSolver.h"
#include "Detail/ExampleNetwork.h"
#include <cmath>
#include <cstring>

namespace Elixir::Nedo
{
    namespace
    {
        /**
         * @brief Appends a self-inclusive grid CSR graph.
         * @param graph Destination hierarchy.
         * @param size Grid dimensions.
         * @param rows Destination row-offset field name.
         * @param neighbors Destination neighbor field name.
         */
        void Grid(
            Detail::SNetworkGraph& graph,
            glm::uvec3 size,
            const char* rows,
            const char* neighbors
        )
        {
            auto& r = graph.Unsigned[rows];
            auto& ns = graph.Unsigned[neighbors];
            const auto index = [size](glm::uvec3 c)
            {
                return (c.z * size.y + c.y) * size.x + c.x;
            };
            for (uint32_t z = 0; z < size.z; ++z)
                for (uint32_t y = 0; y < size.y; ++y)
                    for (uint32_t x = 0; x < size.x; ++x)
                    {
                        const glm::uvec3 c{x, y, z};
                        r.push_back(uint32_t(ns.size()));
                        ns.push_back(index(c));
                        if (x)
                            ns.push_back(index(c - glm::uvec3(1, 0, 0)));
                        if (x + 1 < size.x)
                            ns.push_back(index(c + glm::uvec3(1, 0, 0)));
                        if (y)
                            ns.push_back(index(c - glm::uvec3(0, 1, 0)));
                        if (y + 1 < size.y)
                            ns.push_back(index(c + glm::uvec3(0, 1, 0)));
                        if (z)
                            ns.push_back(index(c - glm::uvec3(0, 0, 1)));
                        if (z + 1 < size.z)
                            ns.push_back(index(c + glm::uvec3(0, 0, 1)));
                    }
            r.push_back(uint32_t(ns.size()));
        }
        /**
         * @brief Builds the exact upstream restriction mapping for a regular grid.
         * @param graph Destination hierarchy.
         * @param fine Fine grid dimensions.
         * @param step Cluster width on each axis.
         * @param ids Restriction field name.
         * @param inverse Inverse cluster-size field name.
         * @return Coarse grid dimensions.
         */
        glm::uvec3 Restrict(
            Detail::SNetworkGraph& graph,
            glm::uvec3 fine,
            uint32_t step,
            const char* ids,
            const char* inverse
        )
        {
            const glm::uvec3 coarse = (fine + step - 1u) / step;
            auto& mapping = graph.Unsigned[ids];
            auto& inv = graph.Floats[inverse];
            inv.resize(size_t(coarse.x) * coarse.y * coarse.z, 0);
            for (uint32_t z = 0; z < fine.z; ++z)
                for (uint32_t y = 0; y < fine.y; ++y)
                    for (uint32_t x = 0; x < fine.x; ++x)
                    {
                        const auto c = glm::uvec3(x, y, z) / step;
                        const auto index = (c.z * coarse.y + c.y) * coarse.x + c.x;
                        mapping.push_back(index);
                        inv[index] += 1;
                    }
            for (auto& value : inv)
                value = 1 / value;
            return coarse;
        }
    }

    struct SmokeSolver::State
    {
        /**
         * @brief Stores the owning context and grid shape.
         * @param context Context that outlives the solver.
         * @param size Grid dimensions.
         */
        State(const GraphicsContext& context, glm::uvec3 size) : Context(context), Size(size)
        {
        }
        const GraphicsContext& Context;
        glm::uvec3 Size;
        Scope<Detail::ExampleNetwork> Network;
        std::unordered_map<std::string, Ref<DynamicStorageBuffer>> Buffers;
        std::unordered_map<std::string, Ref<ComputePipeline>> Stages;
        std::vector<Ref<UniformBuffer>> Uniforms;
        struct SParameters
        {
            glm::uvec4 Size;
            glm::vec4 Physics;
            float Time = 0, Wind = 0, LogScale = -2.302585093f;
            uint32_t Is3D = 0;
            glm::vec4 Obstacle, Brush, Impulse;
            /** Grid-to-reference ratio used to preserve world-space flow speed. */
            glm::vec4 Resolution{1, 0, 0, 0};
        } Parameters{};
        /**
         * @brief Binds this frame's immutable uniform slot.
         * @param wind Horizontal wind intensity.
         */
        void Upload(float wind)
        {
            Parameters.Wind = wind;
            const auto uniform = Uniforms[Context.GetFrameIndex()];
            uniform->UpdateData(&Parameters, sizeof(Parameters));
            for (const auto& [name, stage] : Stages)
                if (stage->GetShader()->HasBinding("sp"))
                    stage->GetShader()->BindConstantBuffer("sp", uniform);
        }
        /**
         * @brief Records one fluid kernel with a global compute dependency.
         * @param command Recording command buffer.
         * @param name Kernel identifier.
         */
        void Run(const Ref<CommandBuffer>& command, const char* name)
        {
            command->MemoryBarrier(
                EPipelineStage::ComputeShader,
                EPipelineAccess::ShaderRead | EPipelineAccess::ShaderWrite,
                EPipelineStage::ComputeShader,
                EPipelineAccess::ShaderRead | EPipelineAccess::ShaderWrite
            );
            Stages.find(name)->second->Bind(command);
            command->Dispatch((Parameters.Size.w + 63) / 64);
        }
    };

    SmokeSolver::SmokeSolver(Scope<State> state) : m_State(std::move(state)) {}
    SmokeSolver::~SmokeSolver()
    {
        const bool waited = m_State->Context.RunRenderTaskAndWait(
            [&]
            {
                m_State->Context.WaitDeviceIdle();
            }
        );
        if (!waited)
            m_State->Context.WaitDeviceIdle();
    }

    Scope<SmokeSolver> SmokeSolver::Create(
        const GraphicsContext& context,
        const ShaderLoader& loader,
        bool volume,
        const std::filesystem::path& weights,
        const std::filesystem::path& shaders
    )
    {
        if (!context.IsRenderThread())
        {
            EE_CORE_ERROR("Smoke creation requires the rendering thread.");
            return nullptr;
        }
        const glm::uvec3 size = volume ? glm::uvec3(40) : glm::uvec3(192, 192, 1);
        auto state = CreateScope<State>(context, size);
        auto& s = *state;
        Detail::SNetworkGraph graph;
        Grid(graph, size, "csrRowPtr", "csrNeighbors");
        const auto coarse =
            Restrict(graph, size, volume ? 2 : 4, "clusterId", "clusterInvSize");
        Grid(graph, coarse, "coarseRowPtr", "coarseNeighbors");
        const auto super = Restrict(graph, coarse, volume ? 2 : 4, "superId", "superInvSize");
        Grid(graph, super, "superRowPtr", "superNeighbors");
        graph.Vertices = size.x * size.y * size.z;
        graph.Clusters = coarse.x * coarse.y * coarse.z;
        graph.Supers = super.x * super.y * super.z;
        s.Network = Detail::ExampleNetwork::Create(context, loader, graph, weights, shaders);
        if (!s.Network)
            return nullptr;
        for (const auto* name :
             {"grad_in", "raw_grad", "last_grad", "last_update", "update_out", "log_scale"})
            s.Buffers.emplace(name, s.Network->Get(name));
        for (const auto* name :
             {"flags", "velA", "velB", "fieldA", "fieldB", "vort", "pressure", "rhs"})
        {
            const bool scalar = std::string_view(name) == "flags" ||
                                std::string_view(name) == "pressure" ||
                                std::string_view(name) == "rhs";
            std::vector<uint32_t> zero(size_t(graph.Vertices) * (scalar ? 1 : 4), 0);
            auto info = DynamicStorageBuffer::CreateBufferInfo(zero.size() * 4, zero.data());
            info.Usage |= EBufferUsage::TransferSrc;
            const auto buffer = DynamicStorageBuffer::Create(&context, info);
            if (!buffer || !buffer->IsValid())
                return nullptr;
            s.Buffers.emplace(name, buffer);
        }
        s.Parameters.Size = glm::uvec4(size, graph.Vertices);
        s.Parameters.Physics =
            volume ? glm::vec4(.52f, .72f, .92f, .976f) : glm::vec4(.72f, .85f, .55f, .994f);
        s.Parameters.Is3D = volume ? 1 : 0;
        s.Parameters.Resolution.x = volume ? 1.25f : 1.5f;
        s.Parameters.Physics.z *= s.Parameters.Resolution.x;
        s.Parameters.Obstacle = {.5f, .48f, .5f, volume ? .125f : .082f};
        s.Parameters.Brush = {.5f, .5f, .5f, 0};
        s.Parameters.Impulse = {0, 0, 0, volume ? .11f : .052f};
        for (uint32_t i = 0; i < context.GetFramesInFlight(); ++i)
        {
            auto uniform =
                UniformBuffer::Create(&context, sizeof(State::SParameters), &s.Parameters);
            if (!uniform || !uniform->IsValid())
                return nullptr;
            s.Uniforms.push_back(uniform);
        }
        for (const auto* name :
             {"masks",
              "advect",
              "vorticity",
              "confine",
              "divergence",
              "poisson",
              "apply",
              "project",
              "commit",
              "reset"})
        {
            const auto shader = loader.LoadShader(
                shaders / "Examples",
                std::string("smoke_") + name,
                EShaderStage::Compute
            );
            if (!shader)
                return nullptr;
            for (const auto& [binding, buffer] : s.Buffers)
                if (shader->HasBinding(binding))
                    shader->BindStorageBuffer(binding, buffer);
            if (shader->HasBinding("sp"))
                shader->BindConstantBuffer("sp", s.Uniforms.front());
            auto stage = ComputePipeline::Create(&context, {.Shader = shader});
            if (!stage)
                return nullptr;
            s.Stages.emplace(name, stage);
        }
        return Scope<SmokeSolver>(new SmokeSolver(std::move(state)));
    }

    bool SmokeSolver::RecordStep(
        const Ref<CommandBuffer>& command,
        float wind,
        uint32_t iterations
    )
    {
        auto& s = *m_State;
        if (!command || !s.Context.IsRenderThread() || !std::isfinite(wind) ||
            iterations < 4 || iterations > 20)
        {
            EE_CORE_ERROR("Invalid smoke step inputs or calling thread.");
            return false;
        }
        s.Parameters.Time += 1.0f / 60;
        s.Upload(wind);
        for (const auto& [name, buffer] : s.Buffers)
            buffer->Barrier(
                command,
                EPipelineStage::ComputeShader,
                EPipelineAccess::ShaderRead | EPipelineAccess::ShaderWrite
            );
        for (const auto* name : {"masks", "advect", "vorticity", "confine", "divergence"})
            s.Run(command, name);
        for (uint32_t i = 0; i < iterations; ++i)
        {
            s.Run(command, "poisson");
            s.Network->Record(command);
            s.Run(command, "apply");
        }
        s.Run(command, "project");
        s.Run(command, "commit");
        s.Parameters.Impulse.x *= .5f;
        s.Parameters.Impulse.y *= .5f;
        s.Parameters.Impulse.z *= .5f;
        return true;
    }

    bool SmokeSolver::Step(float wind, uint32_t iterations)
    {
        if (!m_State->Context.IsRenderThread())
        {
            EE_CORE_ERROR("Synchronous smoke steps require the rendering thread.");
            return false;
        }
        m_State->Context.WaitDeviceIdle();
        const auto command = m_State->Context.GetUploadCommandBuffer();
        command->Begin();
        const bool completed = RecordStep(command, wind, iterations);
        command->Flush();
        return completed;
    }

    void SmokeSolver::RecordReset(const Ref<CommandBuffer>& command)
    {
        if (!command || !m_State->Context.IsRenderThread())
        {
            EE_CORE_ERROR("Smoke reset requires a recording command on the rendering thread.");
            return;
        }
        m_State->Parameters.Time = 0;
        const bool volume = m_State->Size.z > 1;
        m_State->Parameters.Obstacle = {.5f, .48f, .5f, volume ? .125f : .082f};
        m_State->Parameters.Brush = {.5f, .5f, .5f, 0};
        m_State->Parameters.Impulse = {0, 0, 0, volume ? .11f : .052f};
        m_State->Upload(0);
        m_State->Run(command, "reset");
    }

    void SmokeSolver::SetBrush(
        const glm::vec3& position,
        const glm::vec3& impulse,
        bool active
    )
    {
        if (!m_State->Context.IsRenderThread() || !std::isfinite(glm::length(position)) ||
            !std::isfinite(glm::length(impulse)))
        {
            EE_CORE_ERROR("Invalid smoke brush input or calling thread.");
            return;
        }
        m_State->Parameters.Brush =
            glm::vec4(glm::clamp(position, glm::vec3(0), glm::vec3(1)), active ? 1 : 0);
        m_State->Parameters.Impulse = glm::vec4(impulse, m_State->Parameters.Impulse.w);
    }

    void SmokeSolver::SetObstacle(const glm::vec3& center)
    {
        if (!m_State->Context.IsRenderThread() || !std::isfinite(glm::length(center)))
        {
            EE_CORE_ERROR("Invalid smoke obstacle center or calling thread.");
            return;
        }
        const float margin = m_State->Parameters.Obstacle.w + .04f;
        m_State->Parameters.Obstacle = glm::vec4(
            glm::clamp(center, glm::vec3(margin), glm::vec3(1 - margin)),
            m_State->Parameters.Obstacle.w
        );
    }

    bool SmokeSolver::ReadFields(std::span<glm::vec4> fields) const
    {
        const auto& s = *m_State;
        if (!s.Context.IsRenderThread() || fields.size() != s.Parameters.Size.w)
        {
            EE_CORE_ERROR(
                "Smoke readback requires one field per cell on the rendering thread."
            );
            return false;
        }
        s.Context.WaitDeviceIdle();
        auto info = StagingBuffer::CreateBufferInfo(fields.size_bytes(), nullptr);
        info.Usage = EBufferUsage::TransferDst;
        const auto buffer = StagingBuffer::Create(&s.Context, info);
        if (!buffer || !buffer->IsValid())
            return false;
        const auto command = s.Context.GetUploadCommandBuffer();
        command->Begin();
        auto source = s.Buffers.find("fieldA")->second;
        source->Barrier(command, EPipelineStage::Transfer, EPipelineAccess::TransferRead);
        command->CopyBuffer(source, buffer);
        command->Flush();
        const auto data = buffer->Map();
        if (!data)
            return false;
        std::memcpy(fields.data(), data, fields.size_bytes());
        buffer->Unmap();
        return true;
    }
    Ref<Buffer> SmokeSolver::GetFields() const
    {
        return m_State->Buffers.find("fieldA")->second;
    }
    Ref<Buffer> SmokeSolver::GetVelocity() const
    {
        return m_State->Buffers.find("velA")->second;
    }
    glm::uvec3 SmokeSolver::GetDimensions() const
    {
        return m_State->Size;
    }
    glm::vec4 SmokeSolver::GetObstacle() const
    {
        return m_State->Parameters.Obstacle;
    }
}
