#include <tinynedo_scenes.h>
#include <bit>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <type_traits>

namespace
{
    /**
     * @brief Writes a little-endian unsigned integer to the scene stream.
     * @param file Destination stream.
     * @param value Unsigned value to store.
     */
    void WriteWord(std::ofstream& file, uint32_t value)
    {
        file.write(reinterpret_cast<const char*>(&value), sizeof(value));
    }

    /**
     * @brief Stores a named, typed array without structure padding.
     * @tparam T Float32, uint32, uint16, or byte element type.
     * @param file Destination stream.
     * @param key Stable field identifier.
     * @param values Contiguous elements to store.
     */
    template <typename T>
    void WriteArray(std::ofstream& file, const char* key, const std::vector<T>& values)
    {
        constexpr uint32_t type = std::is_same_v<T, float>      ? 1
                                  : std::is_same_v<T, uint32_t> ? 2
                                  : std::is_same_v<T, uint16_t> ? 3
                                                                : 4;
        WriteWord(file, uint32_t(std::strlen(key)));
        file.write(key, std::streamsize(std::strlen(key)));
        WriteWord(file, type);
        WriteWord(file, uint32_t(values.size()));
        file.write(reinterpret_cast<const char*>(values.data()), values.size() * sizeof(T));
    }

    /**
     * @brief Stores a short numeric record using the same typed-array format.
     * @tparam T Numeric element type.
     * @param file Destination stream.
     * @param key Stable field identifier.
     * @param values Record values in documented order.
     */
    template <typename T>
    void WriteValues(std::ofstream& file, const char* key, std::initializer_list<T> values)
    {
        WriteArray(file, key, std::vector<T>(values));
    }

    /**
     * @brief Exports one upstream preset with physics, rendering, and animation data.
     * @param path Destination scene file.
     * @param scene Prepared upstream preset.
     * @return True when every byte was written.
     */
    bool WriteScene(const std::filesystem::path& path, const tn_scene::BuiltScene& scene)
    {
        std::ofstream file(path, std::ios::binary);
        if (!file)
            return false;
        file.write("TNEX", 4);
        WriteWord(file, 1);
        WriteWord(file, 0x01020304);
        WriteArray(file, "id", std::vector<uint8_t>(scene.id.begin(), scene.id.end()));
        WriteArray(
            file,
            "title",
            std::vector<uint8_t>(scene.title.begin(), scene.title.end())
        );
#define ARRAY(member) WriteArray(file, #member, scene.member)
        ARRAY(positions);
        ARRAY(restPos);
        ARRAY(pinned);
        ARRAY(vertMeta);
        ARRAY(faces);
        ARRAY(triIndices);
        ARRAY(faceDmInv);
        ARRAY(faceArea);
        ARRAY(hinges);
        ARRAY(hingeWeight);
        ARRAY(edges);
        ARRAY(tets);
        ARRAY(tetDmInv);
        ARRAY(tetMat);
        ARRAY(csrRowPtr);
        ARRAY(csrNeighbors);
        ARRAY(clusterId);
        ARRAY(clusterInvSize);
        ARRAY(coarseRowPtr);
        ARRAY(coarseNeighbors);
        ARRAY(superId);
        ARRAY(superInvSize);
        ARRAY(superRowPtr);
        ARRAY(superNeighbors);
        ARRAY(rigidBodies);
        ARRAY(voxelSdfF16);
        ARRAY(torusMeshVerts);
        ARRAY(rodSegs);
        ARRAY(rodBends);
        ARRAY(rodSegMeta);
        ARRAY(rodBendMeta);
        ARRAY(ribbonDrawIds);
        ARRAY(ribbonMeta);
        ARRAY(fineTriIndices);
        ARRAY(fineMeta);
#undef ARRAY
        WriteValues<uint32_t>(
            file,
            "counts",
            {scene.N,
             scene.F,
             scene.H,
             scene.E,
             scene.T,
             scene.C,
             scene.S,
             scene.fineN,
             scene.fineF,
             scene.numStrands,
             scene.nodesPerStrand,
             scene.voxelSdfRes}
        );
        WriteValues<uint32_t>(
            file,
            "features",
            {uint32_t(scene.hasCapsules),
             uint32_t(scene.hasGpuRigid),
             uint32_t(scene.enableTear),
             uint32_t(scene.enablePlastic),
             uint32_t(scene.isRlFold),
             uint32_t(scene.hasRods),
             uint32_t(scene.sphere.spin),
             uint32_t(scene.sphere.swing),
             uint32_t(scene.sphere.dropThrough),
             uint32_t(scene.box.active),
             uint32_t(scene.box.dynamic),
             uint32_t(scene.defaultEE),
             scene.rlGripV0,
             scene.rlGripV1}
        );
        WriteValues<uint32_t>(file, "stepCounts", {scene.defaultSubsteps, scene.defaultIters});
        if (scene.id == "hammock2way")
        {
            // Keep the visual cloth close to the body without shrinking the solver envelope.
            WriteValues<float>(file, "rigidSurfaceRadius", {.001f});
        }
        WriteValues<float>(
            file,
            "material",
            {scene.restExclR2,
             scene.mu,
             scene.ka,
             scene.kb,
             scene.friction,
             scene.damping,
             scene.contactK,
             scene.sdfK,
             scene.contactR,
             scene.queryRadius,
             scene.floorY,
             scene.defaultWind[0],
             scene.defaultWind[1],
             scene.defaultWind[2],
             scene.defaultWindDrag,
             scene.rodWindDrag,
             scene.yieldThresh,
             scene.yieldRate,
             scene.tearThresh,
             scene.minDmScale}
        );
        WriteValues<float>(
            file,
            "sphere",
            {scene.sphere.x,
             scene.sphere.y,
             scene.sphere.z,
             scene.sphere.r,
             scene.sphere.vx,
             scene.sphere.vy,
             scene.sphere.vz}
        );
        WriteValues<float>(
            file,
            "box",
            {scene.box.x,
             scene.box.y,
             scene.box.z,
             scene.box.hx,
             scene.box.hy,
             scene.box.hz,
             scene.box.pitch,
             scene.box.yaw,
             scene.box.roll}
        );
        WriteValues<float>(
            file,
            "voxelBounds",
            {scene.voxelBmin[0],
             scene.voxelBmin[1],
             scene.voxelBmin[2],
             scene.voxelBmax[0],
             scene.voxelBmax[1],
             scene.voxelBmax[2]}
        );
        std::vector<float> capsules;
        for (const auto& capsule : scene.capsules)
            capsules.insert(
                capsules.end(),
                {capsule.p0[0],
                 capsule.p0[1],
                 capsule.p0[2],
                 capsule.r,
                 capsule.p1[0],
                 capsule.p1[1],
                 capsule.p1[2],
                 0,
                 capsule.vel[0],
                 capsule.vel[1],
                 capsule.vel[2],
                 0}
            );
        WriteArray(file, "capsules", capsules);
        std::vector<uint32_t> roots;
        std::vector<float> rootData;
        for (const auto& root : scene.hairRoots)
        {
            roots.push_back(root.vid);
            rootData.insert(rootData.end(), {root.r, root.theta, root.phi});
        }
        WriteArray(file, "hairRootIds", roots);
        WriteArray(file, "hairRootData", rootData);
        std::vector<uint32_t> bindings;
        std::vector<float> weights, offsets;
        for (const auto& binding : scene.fineBindings)
        {
            bindings.insert(bindings.end(), std::begin(binding.idx), std::end(binding.idx));
            weights.insert(weights.end(), std::begin(binding.w), std::end(binding.w));
            offsets
                .insert(offsets.end(), std::begin(binding.offset), std::end(binding.offset));
        }
        WriteArray(file, "fineBindingIds", bindings);
        WriteArray(file, "fineBindingWeights", weights);
        WriteArray(file, "fineBindingOffsets", offsets);
        WriteWord(file, 0);
        return bool(file);
    }
}

/**
 * @brief Exports denser versions of the thirteen pinned tinyNeDO native presets.
 * @param argc Argument count; exactly one output directory is required.
 * @param argv Executable path followed by the output directory.
 */
int main(int argc, char** argv)
{
    if (argc != 2 || std::endian::native != std::endian::little)
        return 1;
    const std::filesystem::path output(argv[1]);
    std::error_code error;
    std::filesystem::create_directories(output, error);
    if (error)
        return 1;
    for (const auto* id :
         {"sphere3",
          "trampoline",
          "jelly",
          "abd_box",
          "curtain",
          "pull",
          "cape",
          "hammock2way",
          "torusknot",
          "tear",
          "rl_fold",
          "hair_rods",
          "stress"})
    {
        auto scene = tn_scene::buildPresetScene(id);
        // Use the browser demo's default learned-iteration budget for denser topology.
        scene.defaultIters = 6;
        if (scene.id == "sphere3")
            scene.defaultIters = 3;
        if (scene.id == "hammock2way")
        {
            scene.defaultSubsteps = 2;
            scene.defaultIters = 4;
        }
        if (scene.isRlFold)
        {
            // The browser actor folds along Z; native's scripted demo pins an X edge.
            std::fill(scene.pinned.begin(), scene.pinned.end(), 0.0f);
            scene.rlGripV0 = 0;
            const auto side = uint32_t(std::lround(std::sqrt(double(scene.N))));
            scene.rlGripV1 = (side - 1) * side;
            scene.pinned[scene.rlGripV0] = scene.pinned[scene.rlGripV1] = 1;
        }
        if (!WriteScene(output / (std::string(id) + ".nedoscene"), scene))
            return 1;
        std::cout << id << ": " << scene.N << " vertices, " << scene.F << " faces\n";
    }
    return 0;
}
