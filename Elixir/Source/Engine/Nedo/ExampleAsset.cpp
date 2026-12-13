#include "epch.h"
#include "ExampleAsset.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <fstream>
#include <set>

namespace Elixir::Nedo
{
    namespace
    {
        constexpr SExampleInfo Catalog[]{
            {"sphere3", "3-Layer Sphere"},
            {"trampoline", "Cloth + Jelly"},
            {"jelly", "Soft Jelly"},
            {"abd_box", "ABD Box + Cloth"},
            {"curtain", "Curtain"},
            {"pull", "Cloth Table"},
            {"cape", "Cape + Capsules"},
            {"hammock2way", "2-Way Rigid"},
            {"torusknot", "Torus-Knot SDF"},
            {"tear", "Tearable Silk"},
            {"rl_fold", "RL Cloth Fold"},
            {"hair_rods", "Hair / Rods"},
            {"stress", "193x193 Stress"},
            {"smoke2d", "2D Smoke", true, false},
            {"smoke3d", "3D Smoke", true, true}
        };

        /**
         * @brief Reads a scalar while retaining stream failure state.
         * @param file Scene input stream.
         * @param value Destination scalar.
         */
        void ReadWord(std::ifstream& file, uint32_t& value)
        {
            file.read(reinterpret_cast<char*>(&value), sizeof(value));
        }
    }

    std::span<const SExampleInfo> GetExampleCatalog()
    {
        return Catalog;
    }

    std::optional<ExampleAsset> ExampleAsset::Load(const std::filesystem::path& path)
    {
        const auto invalid = [&](const char* reason) -> std::optional<ExampleAsset>
        {
            EE_CORE_ERROR("Invalid NeDO example '{}': {}", path.string(), reason);
            return std::nullopt;
        };
        if (std::endian::native != std::endian::little)
            return invalid("the scene format requires a little-endian host");
        std::ifstream file(path, std::ios::binary | std::ios::ate);
        if (!file)
            return invalid("cannot open the scene file");
        const auto bytes = file.tellg();
        if (bytes < 16 || bytes > 32 * 1024 * 1024)
            return invalid("file size exceeds the supported limits");
        file.seekg(0);
        char magic[4]{};
        uint32_t version = 0, endian = 0;
        file.read(magic, 4);
        ReadWord(file, version);
        ReadWord(file, endian);
        if (std::string_view(magic, 4) != "TNEX" || version != 1 || endian != 0x01020304)
            return invalid("unsupported scene header");
        ExampleAsset asset;
        std::set<std::string> fields;
        bool terminated = false;
        while (file && fields.size() < 128)
        {
            uint32_t length = 0;
            ReadWord(file, length);
            if (!file)
                break;
            if (length == 0)
            {
                terminated = true;
                break;
            }
            if (length > 96)
                return invalid("field name exceeds the supported limit");
            std::string key(length, '\0');
            file.read(key.data(), length);
            if (!fields.insert(key).second)
                return invalid("duplicate field");
            uint32_t type = 0, count = 0;
            ReadWord(file, type);
            ReadWord(file, count);
            const uint32_t width = type == 1 || type == 2 ? 4 : type == 3 ? 2 : 1;
            const uint64_t size = uint64_t(count) * width;
            if (!file || type < 1 || type > 4 || size > uint64_t(bytes - file.tellg()))
                return invalid("invalid or truncated array");
            if (type == 1)
            {
                auto& values = asset.m_Floats[key];
                values.resize(count);
                file.read(reinterpret_cast<char*>(values.data()), std::streamsize(size));
                for (const auto value : values)
                    if (!std::isfinite(value))
                        return invalid("nonfinite float data");
            }
            else if (type == 2)
            {
                auto& values = asset.m_Unsigned[key];
                values.resize(count);
                file.read(reinterpret_cast<char*>(values.data()), std::streamsize(size));
            }
            else if (type == 3)
            {
                auto& values = asset.m_Halves[key];
                values.resize(count);
                file.read(reinterpret_cast<char*>(values.data()), std::streamsize(size));
                for (const auto value : values)
                    if ((value & 0x7c00) == 0x7c00)
                        return invalid("nonfinite half-float data");
            }
            else
            {
                std::string value(count, '\0');
                file.read(value.data(), count);
                if (key == "id")
                    asset.m_Id = std::move(value);
                else if (key == "title")
                    asset.m_Title = std::move(value);
                else
                    return invalid("unknown string field");
            }
        }
        if (!file || !terminated || file.tellg() != bytes || !asset.Validate())
            return invalid("inconsistent topology, material, or record lengths");
        asset.m_Counts = asset.m_Unsigned.find("counts")->second;
        const auto& features = asset.m_Unsigned.find("features")->second;
        for (uint32_t i = 0; i < 12; ++i)
            asset.m_Features |= features[i] << i;
        return asset;
    }

    bool ExampleAsset::Validate() const
    {
        if (m_Id.empty() || m_Title.empty())
            return false;
        bool known = false;
        for (const auto& entry : Catalog)
            known |= m_Id == entry.Id;
        if (!known)
            return false;
        const auto unsignedSize = [&](const char* name, uint64_t count)
        {
            const auto found = m_Unsigned.find(name);
            return found != m_Unsigned.end() && found->second.size() == count;
        };
        const auto floatSize = [&](const char* name, uint64_t count)
        {
            const auto found = m_Floats.find(name);
            return found != m_Floats.end() && found->second.size() == count;
        };
        if (!unsignedSize("counts", 12) || !unsignedSize("features", 14) ||
            !unsignedSize("stepCounts", 2) || !floatSize("material", 20) ||
            !floatSize("sphere", 7) || !floatSize("box", 9) || !floatSize("voxelBounds", 6))
            return false;
        const auto& c = m_Unsigned.find("counts")->second;
        const uint64_t n = c[0], f = c[1], h = c[2], e = c[3], t = c[4];
        if (n == 0 || n > 65'536 || f > 1'000'000 || h > 1'000'000 || e > 1'000'000 ||
            t > 1'000'000 || c[5] == 0 || c[6] == 0 || c[5] > n || c[6] > c[5] || c[11] > 128)
            return false;
        if (!floatSize("positions", n * 4) || !floatSize("restPos", n * 4) ||
            !floatSize("pinned", n) || !floatSize("vertMeta", n * 4) ||
            !unsignedSize("faces", f * 4) || !unsignedSize("triIndices", f * 3) ||
            !floatSize("faceDmInv", f * 4) || !floatSize("faceArea", f) ||
            !unsignedSize("hinges", h * 4) || !floatSize("hingeWeight", h) ||
            !unsignedSize("edges", e * 2) || !unsignedSize("tets", t * 4) ||
            !floatSize("tetDmInv", t * 12) || !floatSize("tetMat", t * 4) ||
            !unsignedSize("clusterId", n) || !floatSize("clusterInvSize", c[5]) ||
            !unsignedSize("superId", c[5]) || !floatSize("superInvSize", c[6]) ||
            !unsignedSize("fineTriIndices", uint64_t(c[8]) * 3) ||
            !unsignedSize("fineBindingIds", uint64_t(c[7]) * 4) ||
            !floatSize("fineBindingWeights", uint64_t(c[7]) * 4) ||
            !floatSize("fineBindingOffsets", uint64_t(c[7]) * 4) ||
            !floatSize("fineMeta", uint64_t(c[7]) * 4))
            return false;
        const auto validIndices = [&](const char* name, uint32_t limit)
        {
            const auto found = m_Unsigned.find(name);
            if (found == m_Unsigned.end())
                return false;
            for (const auto value : found->second)
                if (value >= limit)
                    return false;
            return true;
        };
        if (!validIndices("triIndices", uint32_t(n)) || !validIndices("hinges", uint32_t(n)) ||
            !validIndices("edges", uint32_t(n)) || !validIndices("tets", uint32_t(n)) ||
            !validIndices("clusterId", c[5]) || !validIndices("superId", c[6]) ||
            !validIndices("fineBindingIds", uint32_t(n)) ||
            !validIndices("fineTriIndices", c[7]))
            return false;
        for (const auto& [prefix, count] : std::array<std::pair<const char*, uint32_t>, 3>{
                 {{"csr", uint32_t(n)}, {"coarse", c[5]}, {"super", c[6]}}
             })
        {
            const auto rows = std::string(prefix) + "RowPtr";
            const auto neighbors = std::string(prefix) + "Neighbors";
            const auto offsets = m_Unsigned.find(rows);
            const auto adjacent = m_Unsigned.find(neighbors);
            if (offsets == m_Unsigned.end() || adjacent == m_Unsigned.end() ||
                offsets->second.size() != uint64_t(count) + 1 ||
                offsets->second.front() != 0 ||
                offsets->second.back() != adjacent->second.size() ||
                !std::is_sorted(offsets->second.begin(), offsets->second.end()) ||
                !validIndices(neighbors.c_str(), count))
                return false;
        }
        const auto& positions = m_Floats.find("positions")->second;
        const auto& pins = m_Floats.find("pinned")->second;
        for (size_t i = 0; i < n; ++i)
            if (positions[i * 4 + 3] <= 0 || (pins[i] != 0 && pins[i] != 1))
                return false;
        const auto& faces = m_Unsigned.find("faces")->second;
        for (size_t i = 0; i < f; ++i)
            if (faces[i * 4] >= n || faces[i * 4 + 1] >= n || faces[i * 4 + 2] >= n ||
                faces[i * 4 + 3] > 1)
                return false;
        const auto& tetMaterial = m_Floats.find("tetMat")->second;
        for (size_t i = 0; i < t; ++i)
            if (tetMaterial[i * 4] <= 0 || tetMaterial[i * 4 + 1] < 0 ||
                tetMaterial[i * 4 + 2] < 0)
                return false;
        const auto voxel = m_Halves.find("voxelSdfF16");
        if (voxel == m_Halves.end() ||
            voxel->second.size() != uint64_t(c[11]) * c[11] * c[11] * 4)
            return false;
        const auto capsules = m_Floats.find("capsules");
        const auto rigid = m_Floats.find("rigidBodies");
        const auto torus = m_Floats.find("torusMeshVerts");
        if (capsules == m_Floats.end() || capsules->second.size() % 12 ||
            capsules->second.size() > 32 * 12 || rigid == m_Floats.end() ||
            rigid->second.size() % 20 || torus == m_Floats.end() || torus->second.size() % 6)
            return false;
        const uint64_t strands = c[9], nodes = c[10];
        if ((strands > 0 && (nodes < 3 || strands * nodes != n)) ||
            !unsignedSize("rodSegs", strands * (nodes > 0 ? nodes - 1 : 0) * 2) ||
            !unsignedSize("rodBends", strands * (nodes > 1 ? nodes - 2 : 0) * 4) ||
            !floatSize("rodSegMeta", strands * (nodes > 0 ? nodes - 1 : 0) * 4) ||
            !floatSize("rodBendMeta", strands * (nodes > 1 ? nodes - 2 : 0) * 4) ||
            !unsignedSize("hairRootIds", strands) || !floatSize("hairRootData", strands * 3) ||
            !floatSize("ribbonMeta", strands * nodes * 8) ||
            !unsignedSize("ribbonDrawIds", strands * (nodes > 0 ? nodes - 1 : 0) * 6) ||
            !validIndices("rodSegs", uint32_t(n)) || !validIndices("rodBends", uint32_t(n)) ||
            !validIndices("hairRootIds", uint32_t(n)) ||
            !validIndices("ribbonDrawIds", uint32_t(n * 2)))
            return false;
        for (const auto* key : {"faceArea", "hingeWeight"})
            for (const auto value : m_Floats.find(key)->second)
                if (value < 0)
                    return false;
        const auto& material = m_Floats.find("material")->second;
        if (material[0] < 0 || material[1] <= 0 || material[2] <= 0 || material[3] < 0 ||
            material[4] < 0 || material[5] < 0 || material[6] <= 0 || material[7] <= 0 ||
            material[8] <= 0 || material[9] <= 0)
            return false;
        const auto rigidRadius = m_Floats.find("rigidSurfaceRadius");
        if (rigidRadius != m_Floats.end() &&
            (rigidRadius->second.size() != 1 || rigidRadius->second.front() <= 0))
            return false;
        for (const auto* key : {"clusterInvSize", "superInvSize"})
            for (const auto value : m_Floats.find(key)->second)
                if (value <= 0)
                    return false;
        const auto& features = m_Unsigned.find("features")->second;
        for (uint32_t i = 0; i < 12; ++i)
            if (features[i] > 1)
                return false;
        if (features[4] &&
            (features[12] >= n || features[13] >= n || features[12] == features[13]))
            return false;
        const auto& steps = m_Unsigned.find("stepCounts")->second;
        if (steps[0] == 0 || steps[0] > 16 || steps[1] == 0 || steps[1] > 64)
            return false;
        return true;
    }
}
