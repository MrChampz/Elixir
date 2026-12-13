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
        if (FineSurface)
            for (uint32_t i = 0; i < Context.GetFramesInFlight(); ++i)
            {
                auto dat =
                    UniformBuffer::Create(&Context, sizeof(SurfaceDat), SurfaceDat.data());
                auto caps =
                    UniformBuffer::Create(&Context, sizeof(SurfaceCaps), SurfaceCaps.data());
                if (!dat || !dat->IsValid() || !caps || !caps->IsValid())
                    return false;
                SurfaceUniformSlots.push_back({dat, caps});
            }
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
            if (shader->HasBinding("dat"))
                shader->BindConstantBuffer("dat", SurfaceUniformSlots.front()[0]);
            if (shader->HasBinding("cap_set"))
                shader->BindConstantBuffer("cap_set", SurfaceUniformSlots.front()[1]);
            const auto pipeline = ComputePipeline::Create(&Context, {.Shader = shader});
            if (!pipeline)
                return false;
            SurfaceStages.emplace(name, pipeline);
        }
        BaseSurfaceVertexCount = Surface.VertexCount;
        return InitializeCollisionSurface(loader, shaders);
    }

    bool ExampleSolver::State::InitializeCollisionSurface(
        const ShaderLoader& loader,
        const std::filesystem::path& shaders
    )
    {
        if (!FineSurface ||
            (Surface.RigidBodyCount == 0 && !Asset.HasFeature(EExampleFeature::Box)))
            return true;
        const auto source = Buffers.find("SurfacePositions")->second;
        const auto& original = Asset.m_Unsigned.find("fineTriIndices")->second;
        auto colors = Asset.m_Floats.find("fineMeta")->second;
        std::vector<glm::uvec2> bindings(Surface.VertexCount);
        for (uint32_t i = 0; i < bindings.size(); ++i)
            bindings[i] = {i, i};
        std::unordered_map<uint64_t, uint32_t> edges;
        const auto midpoint = [&](uint32_t a, uint32_t b)
        {
            const uint64_t key = (uint64_t(std::min(a, b)) << 32) | std::max(a, b);
            const auto found = edges.find(key);
            if (found != edges.end())
                return found->second;
            const uint32_t id = uint32_t(bindings.size());
            bindings.push_back({a, b});
            edges.emplace(key, id);
            for (uint32_t k = 0; k < 4; ++k)
                colors.push_back((colors[a * 4 + k] + colors[b * 4 + k]) * .5f);
            return id;
        };
        std::vector<uint32_t> triangles;
        triangles.reserve(original.size() * 4);
        for (size_t i = 0; i < original.size(); i += 3)
        {
            const auto a = original[i], b = original[i + 1], c = original[i + 2];
            const auto ab = midpoint(a, b), bc = midpoint(b, c), ca = midpoint(c, a);
            triangles.insert(triangles.end(), {a, ab, ca, ab, b, bc, ca, bc, c, ab, bc, ca});
        }
        const uint32_t n = uint32_t(bindings.size());
        std::vector<std::vector<uint32_t>> incident(n);
        for (uint32_t i = 0; i < triangles.size(); ++i)
            incident[triangles[i]].push_back(i / 3);
        std::vector<uint32_t> rows, faces;
        for (const auto& list : incident)
        {
            rows.push_back(uint32_t(faces.size()));
            faces.insert(faces.end(), list.begin(), list.end());
        }
        rows.push_back(uint32_t(faces.size()));
        if (!Allocate("CollisionPositions", size_t(n) * 16) ||
            !Allocate("CollisionNormals", size_t(n) * 16) ||
            !Allocate(
                "CollisionBindings",
                bindings.size() * sizeof(glm::uvec2),
                bindings.data()
            ) ||
            !Allocate("CollisionTriangles", triangles.size() * 4, triangles.data()) ||
            !Allocate("CollisionRows", rows.size() * 4, rows.data()) ||
            !Allocate("CollisionFaces", faces.size() * 4, faces.data()) ||
            !Allocate("CollisionColors", colors.size() * 4, colors.data()))
            return false;
        const auto shader =
            loader.LoadShader(shaders, "refine_collision_surface", EShaderStage::Compute);
        if (!shader)
            return false;
        shader->BindStorageBuffer("SourcePositions", source);
        shader->BindStorageBuffer(
            "SurfaceBindingIds",
            Buffers.find("CollisionBindings")->second
        );
        shader->BindStorageBuffer(
            "SurfacePositions",
            Buffers.find("CollisionPositions")->second
        );
        shader->BindStorageBuffer("RigidBodyBuf", Surface.RigidBodies);
        shader->BindConstantBuffer("dat", SurfaceUniformSlots.front()[0]);
        shader->BindConstantBuffer("cap_set", SurfaceUniformSlots.front()[1]);
        const auto pipeline = ComputePipeline::Create(&Context, {.Shader = shader});
        if (!pipeline)
            return false;
        SurfaceStages.emplace("refine_collision_surface", pipeline);
        for (const auto& [binding, replacement] :
             std::array<std::pair<const char*, const char*>, 6>{
                 {{"SurfacePositions", "CollisionPositions"},
                  {"SurfaceNormals", "CollisionNormals"},
                  {"SurfaceTriangles", "CollisionTriangles"},
                  {"SurfaceRows", "CollisionRows"},
                  {"SurfaceFaces", "CollisionFaces"},
                  {"SurfaceColors", "CollisionColors"}}
             })
            Buffers.find(binding)->second = Buffers.find(replacement)->second;
        const auto normal = SurfaceStages.find("surface_normals")->second->GetShader();
        for (const auto& [binding, buffer] : Buffers)
            if (normal->HasBinding(binding))
                normal->BindStorageBuffer(binding, buffer);
        Surface.Positions = Buffers.find("CollisionPositions")->second;
        Surface.Normals = Buffers.find("CollisionNormals")->second;
        Surface.Colors = Buffers.find("CollisionColors")->second;
        Surface.TriangleVertices = Buffers.find("CollisionTriangles")->second;
        Surface.Indices =
            IndexBuffer::Create(&Context, triangles.size() * 4, triangles.data());
        Surface.VertexCount = n;
        Surface.IndexCount = uint32_t(triangles.size());
        // Keep the first pass's output alive and available for its compute transition.
        Buffers.emplace("BaseSurfacePositions", source);
        return Surface.Indices && Surface.Indices->IsValid();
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
                const auto base = s.SurfaceStages.contains("refine_collision_surface")
                                      ? s.Buffers.find("BaseSurfacePositions")->second
                                      : s.Surface.Positions;
                base->Barrier(
                    command,
                    EPipelineStage::ComputeShader,
                    EPipelineAccess::ShaderWrite
                );
                const auto& pipeline = s.SurfaceStages.find("refine_surface")->second;
                s.Surface.RigidBodies->Barrier(
                    command,
                    EPipelineStage::ComputeShader,
                    EPipelineAccess::ShaderRead
                );
                s.UniformsForStep(1.0f / 60, false, false);
                const auto& uniforms = s.SurfaceUniformSlots[s.Context.GetFrameIndex()];
                uniforms[0]->UpdateData(s.SurfaceDat.data(), sizeof(s.SurfaceDat));
                uniforms[1]->UpdateData(s.SurfaceCaps.data(), sizeof(s.SurfaceCaps));
                pipeline->GetShader()->BindConstantBuffer("dat", uniforms[0]);
                pipeline->GetShader()->BindConstantBuffer("cap_set", uniforms[1]);
                pipeline->Bind(command);
                auto refinement = parameters;
                refinement.x = s.BaseSurfaceVertexCount;
                refinement.y = s.Surface.RigidBodyCount;
                refinement.z = s.ClothLayers;
                pipeline->GetShader()
                    ->SetPushConstant(command, "pc", &refinement, sizeof(refinement));
                command->Dispatch((s.BaseSurfaceVertexCount + 63) / 64);
                if (s.SurfaceStages.contains("refine_collision_surface"))
                {
                    base->Barrier(
                        command,
                        EPipelineStage::ComputeShader,
                        EPipelineAccess::ShaderRead
                    );
                    s.Surface.Positions->Barrier(
                        command,
                        EPipelineStage::ComputeShader,
                        EPipelineAccess::ShaderWrite
                    );
                    const auto& collision =
                        s.SurfaceStages.find("refine_collision_surface")->second;
                    collision->GetShader()->BindConstantBuffer("dat", uniforms[0]);
                    collision->GetShader()->BindConstantBuffer("cap_set", uniforms[1]);
                    collision->Bind(command);
                    refinement.x = s.Surface.VertexCount;
                    collision->GetShader()
                        ->SetPushConstant(command, "pc", &refinement, sizeof(refinement));
                    command->Dispatch((s.Surface.VertexCount + 63) / 64);
                }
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
