#include "epch.h"
#include "ExampleNetwork.h"

#include <cmath>
#include <fstream>

namespace Elixir::Nedo::Detail
{
    Scope<ExampleNetwork> ExampleNetwork::Create(
        const GraphicsContext& context,
        const ShaderLoader& loader,
        const ExampleAsset& asset,
        const std::filesystem::path& weights,
        const std::filesystem::path& shaders
    )
    {
        SNetworkGraph graph;
        graph.Vertices = asset.m_Counts[0];
        graph.Clusters = asset.m_Counts[5];
        graph.Supers = asset.m_Counts[6];
        graph.Unsigned = asset.m_Unsigned;
        graph.Floats = asset.m_Floats;
        return Create(context, loader, graph, weights, shaders);
    }

    Scope<ExampleNetwork> ExampleNetwork::Create(
        const GraphicsContext& context,
        const ShaderLoader& loader,
        const SNetworkGraph& graph,
        const std::filesystem::path& weights,
        const std::filesystem::path& shaders
    )
    {
        if (!context.IsRenderThread())
        {
            EE_CORE_ERROR("NeDO example network creation requires the rendering thread.");
            return nullptr;
        }
        constexpr size_t WeightCount = 13'384;
        std::ifstream file(weights, std::ios::binary | std::ios::ate);
        if (!file || file.tellg() != std::streamoff(WeightCount * sizeof(float)))
        {
            EE_CORE_ERROR("Invalid FP32 example network checkpoint: {}", weights.string());
            return nullptr;
        }
        std::vector<float> values(WeightCount);
        file.seekg(0);
        file.read(reinterpret_cast<char*>(values.data()), values.size() * sizeof(float));
        if (!file)
            return nullptr;
        for (const auto value : values)
            if (!std::isfinite(value))
            {
                EE_CORE_ERROR("Nonfinite NeDO example network weights.");
                return nullptr;
            }
        auto network = CreateScope<ExampleNetwork>();
        const auto n = graph.Vertices, c = graph.Clusters, s = graph.Supers;
        network->m_Counts = {n, (n + 63) / 64, c, s};
        bool valid = true;
        const auto add = [&](const std::string& name, size_t bytes, const void* data)
        {
            bytes = std::max<size_t>(16, bytes);
            if (bytes > context.GetMaxStorageBufferRange())
            {
                valid = false;
                return;
            }
            auto info = DynamicStorageBuffer::CreateBufferInfo(bytes, data);
            info.Usage |= EBufferUsage::TransferSrc;
            const auto buffer = DynamicStorageBuffer::Create(&context, info);
            valid &= buffer && buffer->IsValid();
            network->m_Buffers.emplace(name, buffer);
        };
        const auto upload =
            [&]<typename T>(const std::string& name, const std::vector<T>& data)
        {
            auto padded = data;
            while (padded.size() * sizeof(T) < 16)
                padded.emplace_back();
            add(name, padded.size() * sizeof(T), padded.data());
        };
        upload("weights", values);
        for (const auto& [binding, field] : std::array<std::pair<const char*, const char*>, 8>{
                 {{"csr_row_ptr", "csrRowPtr"},
                  {"csr_neighbors", "csrNeighbors"},
                  {"cluster_id", "clusterId"},
                  {"coarse_row_ptr", "coarseRowPtr"},
                  {"coarse_neighbors", "coarseNeighbors"},
                  {"super_id", "superId"},
                  {"super_row_ptr", "superRowPtr"},
                  {"super_neighbors", "superNeighbors"}}
             })
            upload(binding, graph.Unsigned.find(field)->second);
        upload("cluster_inv_size", graph.Floats.find("clusterInvSize")->second);
        upload("super_inv_size", graph.Floats.find("superInvSize")->second);
        const std::vector<glm::vec4> zero(n, glm::vec4(0));
        for (const auto* name :
             {"grad_in", "raw_grad", "last_grad", "last_update", "update_out", "dir_buf"})
            upload(name, zero);
        for (const auto* name : {"h0_buf", "v_buf"})
            add(name, size_t(n) * 32 * 4, nullptr);
        // The trailing float4 stores the global encoder scale.
        add("reduce_stats", (size_t(network->m_Counts.y) + 1) * 16, nullptr);
        add("pool_acc", 32 * 4, nullptr);
        for (const auto* name : {"coarse_acc", "coarse_h", "coarse_out"})
            add(name, size_t(c) * 32 * 4, nullptr);
        for (const auto* name : {"super_acc", "super_h", "super_out"})
            add(name, size_t(s) * 32 * 4, nullptr);
        const std::vector<glm::vec4> scales(2, {-9.21034037f, -9.21034037f, -9.21034037f, 0});
        upload("log_scale", scales);
        if (!valid)
        {
            EE_CORE_ERROR("NeDO example network allocation exceeds device limits or failed.");
            return nullptr;
        }
        for (const auto* name :
             {"nedo_reduce",
              "nedo_normalize",
              "nedo_encode",
              "nedo_restrict",
              "nedo_coarse1",
              "super_clear",
              "super_restrict",
              "super_hop1",
              "super_hop2",
              "super_prolong",
              "nedo_coarse2",
              "nedo_prolong",
              "nedo_update",
              "nedo_finish"})
        {
            const auto shader = loader.LoadShader(shaders, name, EShaderStage::Compute);
            if (!shader)
                return nullptr;
            for (const auto& [binding, buffer] : network->m_Buffers)
                if (shader->HasBinding(binding))
                    shader->BindStorageBuffer(binding, buffer);
            const auto pipeline = ComputePipeline::Create(&context, {.Shader = shader});
            if (!pipeline)
                return nullptr;
            network->m_Stages.emplace(name, pipeline);
        }
        return network;
    }

    Ref<DynamicStorageBuffer> ExampleNetwork::Get(const std::string& name) const
    {
        const auto found = m_Buffers.find(name);
        return found == m_Buffers.end() ? nullptr : found->second;
    }

    void ExampleNetwork::Record(const Ref<CommandBuffer>& command) const
    {
        for (const auto& [name, buffer] : m_Buffers)
            buffer->Barrier(
                command,
                EPipelineStage::ComputeShader,
                EPipelineAccess::ShaderRead | EPipelineAccess::ShaderWrite
            );
        auto counts = m_Counts;
        const auto run = [&](const char* name, uint32_t count, uint32_t groupSize = 64)
        {
            command->MemoryBarrier(
                EPipelineStage::ComputeShader,
                EPipelineAccess::ShaderRead | EPipelineAccess::ShaderWrite,
                EPipelineStage::ComputeShader,
                EPipelineAccess::ShaderRead | EPipelineAccess::ShaderWrite
            );
            const auto& pipeline = m_Stages.find(name)->second;
            pipeline->Bind(command);
            pipeline->GetShader()->SetPushConstant(command, "u_nedo", &counts, sizeof(counts));
            command->Dispatch((count + groupSize - 1) / groupSize);
        };
        run("nedo_reduce", m_Counts.x);
        run("nedo_normalize", 64);
        run("nedo_encode", m_Counts.x);
        run("nedo_restrict", m_Counts.x);
        run("nedo_coarse1", m_Counts.z);
        run("super_clear", m_Counts.w * 32);
        run("super_restrict", m_Counts.z);
        run("super_hop1", m_Counts.w);
        run("super_hop2", m_Counts.w);
        run("super_prolong", m_Counts.z);
        run("nedo_coarse2", m_Counts.z);
        run("nedo_prolong", m_Counts.x);
        run("nedo_update", m_Counts.x, 256);
        run("nedo_finish", m_Counts.x);
    }
}
