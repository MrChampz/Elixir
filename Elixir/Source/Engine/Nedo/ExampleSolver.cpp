#include "epch.h"
#include "ExampleSolver.h"
#include "Detail/ExampleRuntime.h"

#include <bit>
#include <cmath>
#include <cstring>

namespace Elixir::Nedo
{
    namespace
    {
        /**
         * @brief Returns the conservative rest-space element half-extent used upstream.
         * @param positions Rest xyz and layer records.
         * @param indices Element corner indices.
         * @param stride Words per element.
         * @param corners Corners contributing to the bounding box.
         */
        float HalfExtent(
            const std::vector<float>& positions,
            const std::vector<uint32_t>& indices,
            uint32_t stride,
            uint32_t corners
        )
        {
            double maximum = 0;
            for (size_t element = 0; element < indices.size() / stride; ++element)
                for (uint32_t axis = 0; axis < 3; ++axis)
                {
                    double low = INFINITY, high = -INFINITY;
                    for (uint32_t corner = 0; corner < corners; ++corner)
                    {
                        const auto vertex = indices[element * stride + corner];
                        const double value = positions[size_t(vertex) * 4 + axis];
                        low = std::min(low, value);
                        high = std::max(high, value);
                    }
                    maximum = std::max(maximum, (high - low) * 0.5);
                }
            return maximum > 0 ? float(4 * maximum) : 1.0f;
        }
    }

    ExampleSolver::ExampleSolver(Scope<State> state) : m_State(std::move(state)) {}

    ExampleSolver::~ExampleSolver()
    {
        const auto wait = [&]
        {
            m_State->Context.WaitDeviceIdle();
        };
        const bool completed = m_State->Context.RunRenderTaskAndWait(wait);
        if (!completed)
            m_State->Context.WaitDeviceIdle();
    }

    Scope<ExampleSolver> ExampleSolver::Create(
        const GraphicsContext& context,
        const ShaderLoader& loader,
        const std::filesystem::path& scene,
        const std::filesystem::path& weights,
        const std::filesystem::path& shaders
    )
    {
        if (!context.IsRenderThread())
        {
            EE_CORE_ERROR("NeDO examples must be created on the rendering thread.");
            return nullptr;
        }
        auto asset = ExampleAsset::Load(scene);
        if (!asset)
            return nullptr;
        auto state = CreateScope<State>(context, std::move(*asset));
        if (!state->Initialize(
                loader,
                weights,
                shaders,
                scene.parent_path() / "fold_policy.f32.bin"
            ))
            return nullptr;
        EE_CORE_INFO(
            "Initialized NeDO example '{}': {} vertices, {} triangles, {} tets, {} strands.",
            state->Asset.GetId(),
            state->Asset.GetVertexCount(),
            state->Asset.GetFaceCount(),
            state->Asset.GetTetCount(),
            state->Asset.GetStrandCount()
        );
        return Scope<ExampleSolver>(new ExampleSolver(std::move(state)));
    }

    bool ExampleSolver::State::Allocate(
        const std::string& name,
        size_t bytes,
        const void* source,
        EBufferUsage usage
    )
    {
        bytes = std::max<size_t>(bytes, 16);
        if (bytes > Context.GetMaxStorageBufferRange())
        {
            EE_CORE_ERROR("NeDO example buffer '{}' exceeds device limits.", name);
            return false;
        }
        auto info = DynamicStorageBuffer::CreateBufferInfo(bytes, source);
        info.Usage |= usage | EBufferUsage::TransferSrc;
        const auto buffer = DynamicStorageBuffer::Create(&Context, info);
        if (!buffer || !buffer->IsValid())
            return false;
        Buffers.emplace(name, buffer);
        return true;
    }

    bool ExampleSolver::State::Initialize(
        const ShaderLoader& loader,
        const std::filesystem::path& weights,
        const std::filesystem::path& shaders,
        const std::filesystem::path& actor
    )
    {
        Network = Detail::ExampleNetwork::Create(Context, loader, Asset, weights, shaders);
        if (!Network)
            return false;
        const auto& counts = Asset.m_Counts;
        const uint32_t n = counts[0], f = counts[1], h = counts[2], e = counts[3];
        const auto rigidRadius = Asset.m_Floats.find("rigidSurfaceRadius");
        RigidSurfaceRadius = rigidRadius != Asset.m_Floats.end()
                                 ? rigidRadius->second.front()
                                 : Asset.m_Floats.find("material")->second[8];
        const auto& steps = Asset.m_Unsigned.find("stepCounts")->second;
        Substeps = steps[0];
        Iterations = steps[1];
        EnableEE = Asset.HasFeature(EExampleFeature::EdgeEdgeContacts) && e > 0;
        while (HashSize < f || HashSize < e)
            HashSize *= 2;
        ScanStride = (std::max({HashSize, n, e}) + 1023) / 1024;
        const auto pairLimit = uint32_t(Context.GetMaxStorageBufferRange() / 8);
        MaxVtPairs = std::min(std::max(65'536u, 16u * n), pairLimit);
        MaxEePairs = std::min(std::max(65'536u, 16u * e), pairLimit);
        bool valid = true;
        const auto upload = [&]<typename T>(const char* name, const std::vector<T>& values)
        {
            auto padded = values;
            while (padded.size() * sizeof(T) < 16)
                padded.emplace_back();
            valid &= Allocate(name, padded.size() * sizeof(T), padded.data());
        };
        for (const auto& [binding, field] :
             std::array<std::pair<const char*, const char*>, 10>{
                 {{"PosCurrBuf", "positions"},
                  {"RestPosBuf", "restPos"},
                  {"FaceDmBuf", "faceDmInv"},
                  {"FaceAreaBuf", "faceArea"},
                  {"HingeWBuf", "hingeWeight"},
                  {"TetDmInvBuf", "tetDmInv"},
                  {"TetMatBuf", "tetMat"},
                  {"RodSegMetaBuf", "rodSegMeta"},
                  {"RodBendMetaBuf", "rodBendMeta"},
                  {"RigidBodyBuf", "rigidBodies"}}
             })
            upload(binding, Asset.m_Floats.find(field)->second);
        for (const auto& [binding, field] : std::array<std::pair<const char*, const char*>, 6>{
                 {{"FacesBuf", "faces"},
                  {"HingesBuf", "hinges"},
                  {"EdgesBuf", "edges"},
                  {"TetsBuf", "tets"},
                  {"RodSegsBuf", "rodSegs"},
                  {"RodBendsBuf", "rodBends"}}
             })
            upload(binding, Asset.m_Unsigned.find(field)->second);
        upload("OriginalFacesBuf", Asset.m_Unsigned.find("faces")->second);
        upload("OriginalFaceDmBuf", Asset.m_Floats.find("faceDmInv")->second);
        upload("OriginalFaceAreaBuf", Asset.m_Floats.find("faceArea")->second);
        upload("OriginalHingeWBuf", Asset.m_Floats.find("hingeWeight")->second);
        upload("OriginalRigidBuf", Asset.m_Floats.find("rigidBodies")->second);
        Buffers.emplace("HingeWeightBuf", Buffers.find("HingeWBuf")->second);
        const auto& initial = Asset.m_Floats.find("positions")->second;
        const auto& pins = Asset.m_Floats.find("pinned")->second;
        if (counts[4] == 0 && !Asset.HasFeature(EExampleFeature::Rods))
        {
            const auto& rest = Asset.m_Floats.find("restPos")->second;
            for (size_t i = 3; i < rest.size(); i += 4)
                ClothLayers =
                    std::max(ClothLayers, uint32_t(std::clamp(rest[i], 0.0f, 7.0f)) + 1);
        }
        std::vector<glm::uvec2> strainEdges;
        // Repeated sphere contacts also need strain control around the curtain pins.
        if (ClothLayers > 1 || Asset.HasFeature(EExampleFeature::SwingingSphere))
        {
            std::vector<uint32_t> colors(n, 0);
            std::array<std::vector<glm::uvec2>, 32> groups;
            const auto& edges = Asset.m_Unsigned.find("edges")->second;
            for (size_t i = 0; i < edges.size(); i += 2)
            {
                const uint32_t a = edges[i], b = edges[i + 1];
                const auto color = std::countr_one(colors[a] | colors[b]);
                if (color >= 32)
                {
                    EE_CORE_ERROR("NeDO cloth exceeds the supported edge coloring degree.");
                    return false;
                }
                colors[a] |= 1u << color;
                colors[b] |= 1u << color;
                groups[color].push_back({a, b});
            }
            for (const auto& group : groups)
                if (!group.empty())
                {
                    StrainRanges.push_back(
                        {uint32_t(strainEdges.size()), uint32_t(group.size())}
                    );
                    strainEdges.insert(strainEdges.end(), group.begin(), group.end());
                }
        }
        upload("StrainEdges", strainEdges);
        std::vector<glm::vec4> velocity(n, glm::vec4(0)), candidate(n);
        for (uint32_t i = 0; i < n; ++i)
        {
            velocity[i].w = pins[i];
            candidate[i] = {initial[i * 4], initial[i * 4 + 1], initial[i * 4 + 2], pins[i]};
        }
        upload("VelCurrBuf", velocity);
        upload("CandidateBuf", candidate);
        upload("InertialBuf", initial);
        valid &= Allocate("PredDispBuf", size_t(n) * 16);
        valid &= Allocate("GradAccBuf", size_t(n) * 32);
        valid &= Allocate("FracU32Buf", size_t(n) * 4);
        valid &= Allocate(
            "RigidAccBuf",
            Asset.m_Floats.find("rigidBodies")->second.size() / 20 * 32
        );
        valid &= Allocate("RibbonPosBuf", size_t(n) * 2 * 16);
        valid &= Allocate("RibbonNrmBuf", size_t(n) * 2 * 16);
        for (const auto& [binding, field] : std::array<std::pair<const char*, const char*>, 6>{
                 {{"GradU32Buf", "grad_in"},
                  {"RawGradBuf", "raw_grad"},
                  {"LastGradBuf", "last_grad"},
                  {"LastUpdateBuf", "last_update"},
                  {"LogScaleBuf", "log_scale"},
                  {"UpdateInBuf", "update_out"}}
             })
            Buffers.emplace(binding, Network->Get(field));
        for (const auto* prefix : {"Vt", "Ee"})
        {
            const bool ee = std::string_view(prefix) == "Ee";
            std::vector<uint32_t> table(size_t(HashSize) * 2 + 16, 0);
            table[size_t(HashSize) * 2 + 2] = std::bit_cast<uint32_t>(HalfExtent(
                Asset.m_Floats.find("restPos")->second,
                Asset.m_Unsigned.find(ee ? "edges" : "faces")->second,
                ee ? 2 : 4,
                ee ? 2 : 3
            ));
            upload((std::string(prefix) + "TableBuf").c_str(), table);
            const uint32_t elements = std::max(ee ? e : f, 1u);
            const uint32_t queries = std::max(ee ? e : n, 1u);
            valid &= Allocate(std::string(prefix) + "CellsBuf", size_t(elements) * 32);
            valid &= Allocate(std::string(prefix) + "ElemsBuf", size_t(elements) * 32);
            valid &= Allocate(std::string(prefix) + "RankBuf", size_t(elements) * 8);
            valid &= Allocate(std::string(prefix) + "QBuf", size_t(queries) * 8);
            valid &= Allocate(
                std::string(prefix) + "PairsBuf",
                size_t(ee ? MaxEePairs : MaxVtPairs) * 8
            );
        }
        valid &= Allocate("BlockSumsBuf", size_t(ScanStride) * 2 * 4);
        const std::vector<uint32_t> zeros(32, 0);
        upload("PairCountsBuf", zeros);
        Buffers.emplace("PairCntBuf", Buffers.find("PairCountsBuf")->second);
        valid &= Allocate("IndirectBuf", 128, zeros.data(), EBufferUsage::IndirectBuffer);
        if (!valid)
            return false;
        UniformSlots.resize(Context.GetFramesInFlight());
        const std::vector<uint8_t> zeroUniform(1552, 0);
        PinTargets.assign(n, glm::vec4(0));
        for (auto& slot : UniformSlots)
        {
            for (const auto& [name, bytes] : std::array<std::pair<const char*, size_t>, 7>{
                     {{"sim", 256},
                      {"dat", 128},
                      {"cap_set", 1552},
                      {"rp", 48},
                      {"vsdf", 48},
                      {"tearParams", 32},
                      {"rdp", 32}}
                 })
            {
                const auto buffer = UniformBuffer::Create(&Context, bytes, zeroUniform.data());
                if (!buffer || !buffer->IsValid())
                    return false;
                slot.emplace(name, buffer);
            }
            auto info =
                DynamicStorageBuffer::CreateBufferInfo(size_t(n) * 16, PinTargets.data());
            const auto targets = DynamicStorageBuffer::Create(&Context, info);
            if (!targets || !targets->IsValid())
                return false;
            PinSlots.push_back(targets);
        }
        Buffers.emplace("PinTargetsBuf", PinSlots.front());
        const auto& voxels = Asset.m_Halves.find("voxelSdfF16")->second;
        const uint16_t dummy[]{0, 0x3c00, 0, 0x3c00};
        const uint32_t dim = std::max(counts[11], 1u);
        VoxelImage = Image::Create(
            &Context,
            {.Width = dim,
             .Height = dim,
             .Depth = dim,
             .Type = EImageType::_3D,
             .Format = EImageFormat::R16G16B16A16_SFLOAT,
             .Usage = EImageUsage::Sampled,
             .InitialLayout = EImageLayout::General,
             .InitialData = voxels.empty() ? dummy : voxels.data()}
        );
        VoxelSampler = Sampler::Create(
            &Context,
            {.AddressModeU = ESamplerAddressMode::ClampToEdge,
             .AddressModeV = ESamplerAddressMode::ClampToEdge,
             .AddressModeW = ESamplerAddressMode::ClampToEdge,
             .MaxLod = 0}
        );
        if (!VoxelImage || !VoxelImage->IsValid() || !VoxelSampler || !VoxelSampler->IsValid())
            return false;
        for (const auto* name :
             {"physics_prepare",
              "physics_vertex_grad",
              "physics_cloth_grad",
              "tet_grad",
              "grad_resolve",
              "broadphase_contact",
              "dat_truncate",
              "dat_ops",
              "finish_step",
              "rigid_couple",
              "voxel_sdf",
              "tear_plastic",
              "rod_grad",
              "reset_example",
              "strain_project"})
        {
            const auto shader =
                loader.LoadShader(shaders / "Examples", name, EShaderStage::Compute);
            if (!shader)
                return false;
            for (const auto& [binding, buffer] : Buffers)
                if (shader->HasBinding(binding))
                    shader->BindStorageBuffer(binding, buffer);
            if (shader->HasBinding("sdf_image"))
                shader->BindImage("sdf_image", VoxelImage);
            if (shader->HasBinding("sdf_sampler"))
                shader->BindSampler("sdf_sampler", VoxelSampler);
            for (const auto& [binding, buffer] : UniformSlots.front())
                if (shader->HasBinding(binding))
                    shader->BindConstantBuffer(binding, buffer);
            const auto pipeline = ComputePipeline::Create(&Context, {.Shader = shader});
            if (!pipeline)
                return false;
            Stages.emplace(name, pipeline);
        }
        const auto& sphere = Asset.m_Floats.find("sphere")->second;
        Frame.Sphere = {sphere[0], sphere[1], sphere[2], sphere[3]};
        const auto& box = Asset.m_Floats.find("box")->second;
        Frame.Box = {box[0], box[1], box[2], Asset.HasFeature(EExampleFeature::Box) ? 1 : 0};
        Frame.BoxHalf = {box[3], box[4], box[5]};
        Frame.Floor = Asset.m_Floats.find("material")->second[10];
        if (Asset.HasFeature(EExampleFeature::FoldingPolicy))
        {
            Policy = FoldingPolicy::Load(actor);
            if (!Policy)
                return false;
            const auto& flags = Asset.m_Unsigned.find("features")->second;
            for (uint32_t i = 0; i < 2; ++i)
            {
                const size_t vertex = flags[12 + i];
                Frame.Grippers[i] =
                    {initial[vertex * 4], initial[vertex * 4 + 1], initial[vertex * 4 + 2]};
            }
        }
        const auto& capsules = Asset.m_Floats.find("capsules")->second;
        for (size_t i = 0; i < capsules.size(); i += 12)
        {
            Frame.CapsuleEndpoints
                .emplace_back(capsules[i], capsules[i + 1], capsules[i + 2], capsules[i + 3]);
            Frame.CapsuleEndpoints.emplace_back(
                capsules[i + 4],
                capsules[i + 5],
                capsules[i + 6],
                capsules[i + 3]
            );
        }
        Animate(0);
        const bool ready = InitializeSurface(loader, shaders / "Examples");
        if (ready)
            UniformsForStep(1.0f / 60, true);
        return ready;
    }

    const ExampleAsset& ExampleSolver::GetAsset() const
    {
        return m_State->Asset;
    }
    const SExampleSurface& ExampleSolver::GetSurface() const
    {
        return m_State->Surface;
    }
    const SExampleFrame& ExampleSolver::GetFrame() const
    {
        return m_State->Frame;
    }
}
