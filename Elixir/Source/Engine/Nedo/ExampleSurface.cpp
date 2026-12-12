#include "epch.h"
#include "Detail/ExampleRuntime.h"

namespace Elixir::Nedo
{
    bool ExampleSolver::State::InitializeSurface(
        const ShaderLoader& loader,
        const std::filesystem::path& shaders
    )
    {
        Surface.Tearing = Asset.HasFeature(EExampleFeature::Tearing);
        Surface.RigidBodies = Buffers.find("RigidBodyBuf")->second;
        Surface.RigidBodyCount =
            uint32_t(Asset.m_Floats.find("rigidBodies")->second.size() / 20);
        const auto upload = [&]<typename T>(const char* name, const std::vector<T>& values)
        {
            auto padded = values;
            while (padded.size() * sizeof(T) < 16)
                padded.emplace_back();
            return Allocate(name, padded.size() * sizeof(T), padded.data());
        };
        const auto& obstacle = Asset.m_Floats.find("torusMeshVerts")->second;
        std::vector<glm::vec4> environment;
        for (size_t i = 0; i < obstacle.size(); i += 6)
        {
            environment.emplace_back(obstacle[i], obstacle[i + 1], obstacle[i + 2], 1);
            environment.emplace_back(obstacle[i + 3], obstacle[i + 4], obstacle[i + 5], 0);
        }
        if (!upload("ObstacleVertices", environment))
            return false;
        Surface.ObstacleVertices = Buffers.find("ObstacleVertices")->second;
        Surface.ObstacleVertexCount = uint32_t(environment.size() / 2);
        if (Asset.HasFeature(EExampleFeature::Rods))
        {
            const auto& indices = Asset.m_Unsigned.find("ribbonDrawIds")->second;
            Surface.VertexCount = Asset.GetVertexCount() * 2;
            Surface.IndexCount = uint32_t(indices.size());
            if (!upload("SurfaceTriangles", indices))
                return false;
            Surface.TriangleVertices = Buffers.find("SurfaceTriangles")->second;
            Surface.Positions = Buffers.find("RibbonPosBuf")->second;
            Surface.Normals = Buffers.find("RibbonNrmBuf")->second;
            if (!upload("SurfaceColors", Asset.m_Floats.find("ribbonMeta")->second))
                return false;
            Surface.Colors = Buffers.find("SurfaceColors")->second;
            Surface.Indices =
                IndexBuffer::Create(&Context, indices.size() * 4, indices.data());
            Surface.FaceAreas = Buffers.find("FaceAreaBuf")->second;
            return Surface.Indices && Surface.Indices->IsValid();
        }
        FineSurface = !Surface.Tearing && Asset.m_Counts[7] > 0;
        const auto& indices =
            Asset.m_Unsigned.find(FineSurface ? "fineTriIndices" : "triIndices")->second;
        Surface.VertexCount = FineSurface ? Asset.m_Counts[7] : Asset.GetVertexCount();
        Surface.IndexCount = uint32_t(indices.size());
        if (indices.empty())
        {
            EE_CORE_ERROR("A surface example must have triangles or rod ribbons.");
            return false;
        }
        Surface.Indices = IndexBuffer::Create(&Context, indices.size() * 4, indices.data());
        if (!Surface.Indices || !Surface.Indices->IsValid())
            return false;
        if (!upload("SurfaceTriangles", indices) ||
            !upload(
                "SurfaceColors",
                Asset.m_Floats.find(FineSurface ? "fineMeta" : "vertMeta")->second
            ) ||
            !Allocate("SurfaceNormals", size_t(Surface.VertexCount) * 16))
            return false;
        if (FineSurface)
        {
            if (!upload(
                    "SurfaceBindingIds",
                    Asset.m_Unsigned.find("fineBindingIds")->second
                ) ||
                !upload(
                    "SurfaceBindingWeights",
                    Asset.m_Floats.find("fineBindingWeights")->second
                ) ||
                !Allocate("SurfacePositions", size_t(Surface.VertexCount) * 16))
                return false;
        }
        else
            Buffers.emplace("SurfacePositions", Buffers.find("PosCurrBuf")->second);
        Buffers.emplace("SourcePositions", Buffers.find("PosCurrBuf")->second);
        std::vector<std::vector<uint32_t>> incidence(Surface.VertexCount);
        for (uint32_t face = 0; face < indices.size() / 3; ++face)
            for (uint32_t corner = 0; corner < 3; ++corner)
                incidence[indices[size_t(face) * 3 + corner]].push_back(face);
        std::vector<uint32_t> rows, faces;
        for (const auto& list : incidence)
        {
            rows.push_back(uint32_t(faces.size()));
            faces.insert(faces.end(), list.begin(), list.end());
        }
        rows.push_back(uint32_t(faces.size()));
        if (!upload("SurfaceRows", rows) || !upload("SurfaceFaces", faces))
            return false;
        Surface.TriangleVertices = Buffers.find("SurfaceTriangles")->second;
        Surface.Positions = Buffers.find("SurfacePositions")->second;
        Surface.Normals = Buffers.find("SurfaceNormals")->second;
        Surface.Colors = Buffers.find("SurfaceColors")->second;
        Surface.FaceAreas = Buffers.find("FaceAreaBuf")->second;
        for (const auto* name : {"refine_surface", "surface_normals"})
        {
            if (std::string_view(name) == "refine_surface" && !FineSurface)
                continue;
            const auto shader = loader.LoadShader(shaders, name, EShaderStage::Compute);
            if (!shader)
                return false;
            for (const auto& [binding, buffer] : Buffers)
                if (shader->HasBinding(binding))
                    shader->BindStorageBuffer(binding, buffer);
            const auto pipeline = ComputePipeline::Create(&Context, {.Shader = shader});
            if (!pipeline)
                return false;
            SurfaceStages.emplace(name, pipeline);
        }
        return true;
    }

    void ExampleSolver::RecordSurface(
        const Ref<CommandBuffer>& command,
        const glm::vec3& camera
    )
    {
        auto& s = *m_State;
        if (!command || !s.Context.IsRenderThread())
        {
            EE_CORE_ERROR("Example surface generation requires the rendering thread.");
            return;
        }
        if (s.Asset.HasFeature(EExampleFeature::Rods))
        {
            struct SRodParameters
            {
                glm::uvec4 Counts;
                glm::vec4 Camera;
            };
            SRodParameters parameters{
                {1, s.Asset.m_Counts[9], s.Asset.m_Counts[10], 0},
                glm::vec4(camera, 0.0035f)
            };
            s.Buffers.find("PosCurrBuf")
                ->second
                ->Barrier(command, EPipelineStage::ComputeShader, EPipelineAccess::ShaderRead);
            s.Surface.Positions->Barrier(
                command,
                EPipelineStage::ComputeShader,
                EPipelineAccess::ShaderWrite
            );
            s.Surface.Normals->Barrier(
                command,
                EPipelineStage::ComputeShader,
                EPipelineAccess::ShaderWrite
            );
            s.Run(
                command,
                "rod_grad",
                (s.Surface.VertexCount + 63) / 64,
                &parameters,
                sizeof(parameters)
            );
        }
        else
        {
            glm::uvec4 parameters{s.Surface.VertexCount, s.Surface.Tearing ? 1u : 0u, 0, 0};
            if (s.FineSurface)
            {
                s.Buffers.find("PosCurrBuf")
                    ->second->Barrier(
                        command,
                        EPipelineStage::ComputeShader,
                        EPipelineAccess::ShaderRead
                    );
                s.Surface.Positions->Barrier(
                    command,
                    EPipelineStage::ComputeShader,
                    EPipelineAccess::ShaderWrite
                );
                const auto& pipeline = s.SurfaceStages.find("refine_surface")->second;
                pipeline->Bind(command);
                pipeline->GetShader()
                    ->SetPushConstant(command, "pc", &parameters, sizeof(parameters));
                command->Dispatch((s.Surface.VertexCount + 63) / 64);
            }
            s.Surface.Positions
                ->Barrier(command, EPipelineStage::ComputeShader, EPipelineAccess::ShaderRead);
            s.Surface.Normals->Barrier(
                command,
                EPipelineStage::ComputeShader,
                EPipelineAccess::ShaderWrite
            );
            const auto& pipeline = s.SurfaceStages.find("surface_normals")->second;
            pipeline->Bind(command);
            pipeline->GetShader()
                ->SetPushConstant(command, "pc", &parameters, sizeof(parameters));
            command->Dispatch((s.Surface.VertexCount + 63) / 64);
        }
        s.Surface.TriangleVertices
            ->Barrier(command, EPipelineStage::VertexShader, EPipelineAccess::ShaderRead);
        s.Surface.Positions
            ->Barrier(command, EPipelineStage::VertexShader, EPipelineAccess::ShaderRead);
        s.Surface.Normals
            ->Barrier(command, EPipelineStage::VertexShader, EPipelineAccess::ShaderRead);
        s.Surface.Colors
            ->Barrier(command, EPipelineStage::VertexShader, EPipelineAccess::ShaderRead);
        s.Surface.RigidBodies
            ->Barrier(command, EPipelineStage::VertexShader, EPipelineAccess::ShaderRead);
        s.Surface.ObstacleVertices
            ->Barrier(command, EPipelineStage::VertexShader, EPipelineAccess::ShaderRead);
        s.Surface.FaceAreas
            ->Barrier(command, EPipelineStage::PixelShader, EPipelineAccess::ShaderRead);
    }
}
