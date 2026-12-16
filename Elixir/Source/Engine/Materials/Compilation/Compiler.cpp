#include "epch.h"
#include "Compiler.h"

#include <Engine/Materials/Material.h>
#include <Engine/Materials/MaterialParameter.h>
#include <Engine/Materials/Compilation/MaterialShaderSourceBuilder.h>

namespace Elixir::Materials::Compilation
{
    namespace fs = std::filesystem;

    static const fs::path s_ShadersDir = "./Shaders";
    static const fs::path s_GeneratedDir = s_ShadersDir / "Generated";

    namespace
    {
        fs::path FindDXC()
        {
            if (const char* sdk = std::getenv("VULKAN_SDK"))
            {
                fs::path mac = fs::path(sdk) / "macOS" / "bin" / "dxc";
                if (fs::exists(mac)) return mac;

                const fs::path bin = fs::path(sdk) / "bin" / "dxc";
                if (fs::exists(bin)) return bin;

                const fs::path windows = fs::path(sdk) / "Bin" / "dxc.exe";
                if (fs::exists(windows)) return windows;
            }

            return "dxc"; // rely on PATH
        }

        /**
         * @brief Run a shell command and wait for it to finish.
         *
         * On Windows, cmd.exe removes the outermost quotes of the command line. An extra pair
         * keeps the quotes around the program and file paths intact.
         *
         * @param command Command line with its paths already quoted.
         * @return True when the command exits with code zero.
         */
        bool RunCommand(const std::string& command)
        {
#ifdef _WIN32
            return std::system(("\"" + command + "\"").c_str()) == 0;
#else
            return std::system(command.c_str()) == 0;
#endif
        }

        std::string ReadFile(const fs::path& path)
        {
            std::ifstream in(path, std::ios::binary);
            if (!in) return {};

            std::stringstream ss;
            ss << in.rdbuf();

            return ss.str();
        }
    }

    SCompileResult Compiler::Build(
        const Material& material,
        const std::unordered_map<std::string, bool>& staticValues
    )
    {
        std::string diagnostics;
        if (!material.ValidateGraph(&diagnostics, staticValues))
            return { .Diagnostics = std::move(diagnostics) };

        std::vector<std::pair<std::string, SMaterialParameterDefinition>> parameters(
            material.GetParameters().begin(),
            material.GetParameters().end()
        );
        std::ranges::sort(parameters, {}, &decltype(parameters)::value_type::first);

        std::vector<SCompiledParameter> layout;
        uint32_t valueSlot = 0;
        uint32_t textureSlot = 0;

        for (const auto& [name, definition] : parameters)
        {
            SCompiledParameter parameter{
                .Name = name,
                .Kind = definition.Kind,
                .ValueType = definition.ValueType
            };

            switch (definition.Kind)
            {
                case EMaterialParameterKind::Value:
                    parameter.ValueSlot = valueSlot++;
                    break;
                case EMaterialParameterKind::Texture:
                    parameter.TextureSlot = textureSlot++;
                    break;
                case EMaterialParameterKind::TextureAtlas:
                    parameter.TextureSlot = textureSlot++;
                    parameter.ValueSlot = valueSlot++;
                    break;
                default:
                    return { .Diagnostics = "Unsupported material parameter kind." };
            }

            if (textureSlot > 32 || valueSlot > 32)
                return { .Diagnostics = "Material parameter capacity exceeded." };

            layout.push_back(std::move(parameter));
        }

        const auto compiled = CreateRef<SCompiledMaterial>();
        compiled->Usage = material.GetUsage();
        compiled->MaterialRevision = material.GetRevision();
        compiled->Parameters = std::move(layout);
        compiled->StaticValues = staticValues;

        return { .Material = compiled };
    }

    SCompileResult Compiler::Compile(
        const ShaderLoader* loader,
        const Material& material,
        const std::unordered_map<std::string, bool>& staticValues
    )
    {
        auto result = Build(material, staticValues);
        if (!result) return result;

        if (material.GetUsage() == EMaterialUsage::Surface)
        {
            result = CompileSurface(loader, material, std::move(result));
            if (!result) return result;
        }

        if (material.GetUsage() == EMaterialUsage::Particle)
        {
            result = CompileParticleSprite(loader, material, std::move(result));
            if (!result) return result;
            result = CompileParticleGeometry(loader, material, std::move(result), EMaterialShaderVariant::ParticleRibbon);
            if (!result) return result;
            result = CompileParticleGeometry(loader, material, std::move(result), EMaterialShaderVariant::ParticleStrand);
            if (!result) return result;
            result = CompileParticleMesh(loader, material, std::move(result));
            if (!result) return result;
        }

        return result;
    }

    SCompileResult Compiler::CompileSurface(
        const ShaderLoader* loader,
        const Material& material,
        SCompileResult result
    )
    {
        const auto vertexHlsl = ReadFile(s_ShadersDir / "Material" / "Surface.vs.hlsl");
        const auto pixelHlsl = ReadFile(s_ShadersDir / "Material" / "Material.ps.hlsl");

        if (vertexHlsl.empty() || pixelHlsl.empty())
        {
            EE_CORE_ERROR("Surface material shader template was not found.")
            result.Diagnostics = "Surface material shader template was not found.";
            result.Material.reset();
            return result;
        }

        // Unique name per compiled graph so instances don't clobber each other.
        static std::atomic<uint32_t> counter{ 0 };
        const std::string name = "GraphMat_" + std::to_string(counter.fetch_add(1));

        // Each compile loads from its own subdir containing only its two SPIR-V
        // modules, so stray files (like the generated.hlsl) never look like a
        // shader module to the loader. The .hlsl source lives outside that dir.
        const fs::path loadDir = s_GeneratedDir / name;

        std::error_code error;
        fs::create_directories(loadDir, error);

        const fs::path vertexSourcePath = s_GeneratedDir / (name + ".src.vs.hlsl");
        {
            std::ofstream out(vertexSourcePath, std::ios::binary);

            const auto source = MaterialShaderSourceBuilder::Build(
                vertexHlsl,
                material,
                *result.Material,
                EShaderStage::Vertex
            );

            if (!source)
            {
                result.Diagnostics = source.Diagnostics;
                result.Material.reset();
                return result;
            }

            out << source.Source;
        }

        const fs::path pixelSourcePath = s_GeneratedDir / (name + ".src.ps.hlsl");
        {
            std::ofstream out(pixelSourcePath, std::ios::binary);

            const auto source = MaterialShaderSourceBuilder::Build(
                pixelHlsl,
                material,
                *result.Material,
                EShaderStage::Pixel
            );

            if (!source)
            {
                result.Diagnostics = source.Diagnostics;
                result.Material.reset();
                return result;
            }

            out << source.Source;
        }

        const fs::path dxc = FindDXC();

        const auto compileStage = [&dxc](
            const fs::path& sourcePath,
            const fs::path& spvPath,
            const std::string_view profile
        )
        {
            const std::string cmd =
                "\"" + dxc.string() + "\" -spirv -T " + std::string(profile) + " -E main \""
                + sourcePath.string() + "\" -Fo \"" + spvPath.string() + "\"";

            return RunCommand(cmd) && fs::exists(spvPath);
        };

        if (!compileStage(
            vertexSourcePath,
            loadDir / (name + ".vs.spirv"),
            "vs_6_0"
        ) || !compileStage(
            pixelSourcePath,
            loadDir / (name + ".ps.spirv"),
            "ps_6_0"
        ))
        {
            EE_CORE_ERROR(
                "Surface material: DXC compilation failed for {}.",
                name
            )
            result.Diagnostics = "DXC failed while compiling the surface material.";
            result.Material.reset();
            return result;
        }

        result.Material->SurfaceShader = loader->LoadShader(loadDir, name);
        if (!result.Material->SurfaceShader)
        {
            result.Diagnostics = "Shader loader could not load the compiled surface material.";
            result.Material.reset();
        }

        return result;
    }

    SCompileResult Compiler::CompileParticleSprite(
        const ShaderLoader* loader,
        const Material& material,
        SCompileResult result
    )
    {
        const auto vertexHlsl = ReadFile(s_ShadersDir / "Material" / "ParticleSprite.vs.hlsl");
        const auto pixelHlsl = ReadFile(s_ShadersDir / "Material" / "ParticleSprite.ps.hlsl");

        if (vertexHlsl.empty() || pixelHlsl.empty())
        {
            result.Diagnostics = "Material sprite shader template was not found.";
            result.Material.reset();
            return result;
        }

        // Unique name per compiled graph so instances don't clobber each other.
        static std::atomic<uint32_t> counter{ 0 };
        const std::string name = "GraphMat_" + std::to_string(counter.fetch_add(1)) + "_ParticleSprite";

        const fs::path loadDir = s_GeneratedDir / name;
        std::error_code error;
        fs::create_directories(loadDir, error);

        const fs::path vertexSourcePath = s_GeneratedDir / (name + ".src.vs.hlsl");
        {
            std::ofstream out(vertexSourcePath, std::ios::binary);
            out << vertexHlsl;
        }

        const fs::path pixelSourcePath = s_GeneratedDir / (name + ".src.ps.hlsl");
        {
            std::ofstream out(pixelSourcePath, std::ios::binary);

            const auto source = MaterialShaderSourceBuilder::Build(
                pixelHlsl,
                material,
                *result.Material,
                EShaderStage::Pixel
            );

            if (!source)
            {
                result.Diagnostics = source.Diagnostics;
                result.Material.reset();
                return result;
            }

            out << source.Source;
        }

        const fs::path dxc = FindDXC();

        const auto compileStage = [&dxc](
            const fs::path& sourcePath,
            const fs::path& spvPath,
            const std::string_view profile
        )
        {
            const std::string cmd =
                "\"" + dxc.string() + "\" -spirv -T " + std::string(profile) + " -E main \""
                + sourcePath.string() + "\" -Fo \"" + spvPath.string() + "\"";

            return RunCommand(cmd) && fs::exists(spvPath);
        };

        if (!compileStage(
            vertexSourcePath,
            loadDir / (name + ".vs.spirv"),
            "vs_6_0"
        ) || !compileStage(
            pixelSourcePath,
            loadDir / (name + ".ps.spirv"),
            "ps_6_0"
        ))
        {
            EE_CORE_ERROR(
                "Particle sprite material: DXC compilation failed for {}.",
                name
            )
            result.Diagnostics = "DXC failed while compiling the particle sprite material.";
            result.Material.reset();
            return result;
        }

        result.Material->ParticleSpriteShader = loader->LoadShader(loadDir, name);
        if (!result.Material->ParticleSpriteShader)
        {
            result.Diagnostics = "Shader loader could not load the particle sprite material.";
            result.Material.reset();
        }

        return result;
    }

    SCompileResult Compiler::CompileParticleGeometry(
        const ShaderLoader* loader,
        const Material& material,
        SCompileResult result,
        const EMaterialShaderVariant variant
    )
    {
        const std::string shaderName = variant == EMaterialShaderVariant::ParticleStrand
            ? "ParticleStrand"
            : "ParticleRibbon";

        const auto vertexHlsl = ReadFile(s_ShadersDir / "Material" / (shaderName + ".vs.hlsl"));
        const auto pixelHlsl = ReadFile(s_ShadersDir / "Material" / (shaderName + ".ps.hlsl"));

        if (vertexHlsl.empty() || pixelHlsl.empty())
        {
            result.Diagnostics = "Material geometry shader template was not found.";
            result.Material.reset();
            return result;
        }

        // Unique name per compiled graph so instances don't clobber each other.
        static std::atomic<uint32_t> counter{ 0 };
        const std::string name = "GraphMat_" + std::to_string(counter.fetch_add(1)) + ("_" + shaderName);

        const fs::path loadDir = s_GeneratedDir / name;
        std::error_code error;
        fs::create_directories(loadDir, error);

        const fs::path vertexSourcePath = s_GeneratedDir / (name + ".src.vs.hlsl");
        {
            std::ofstream out(vertexSourcePath, std::ios::binary);
            out << vertexHlsl;
        }

        const fs::path pixelSourcePath = s_GeneratedDir / (name + ".src.ps.hlsl");
        {
            std::ofstream out(pixelSourcePath, std::ios::binary);

            const auto source = MaterialShaderSourceBuilder::Build(
                pixelHlsl,
                material,
                *result.Material,
                EShaderStage::Pixel
            );

            if (!source)
            {
                result.Diagnostics = source.Diagnostics;
                result.Material.reset();
                return result;
            }

            out << source.Source;
        }

        // Compile the generated pixel shader to SPIR-V with DXC.
        const fs::path dxc = FindDXC();
        const fs::path spvPath = loadDir / (name + ".ps.spirv");

        const auto compileStage = [&dxc](
            const fs::path& sourcePath,
            const fs::path& spvPath,
            const std::string_view profile
        )
        {
            const std::string cmd =
                "\"" + dxc.string() + "\" -spirv -T " + std::string(profile) + " -E main \""
                + sourcePath.string() + "\" -Fo \"" + spvPath.string() + "\"";

            return RunCommand(cmd) && fs::exists(spvPath);
        };

        if (!compileStage(
            vertexSourcePath,
            loadDir / (name + ".vs.spirv"),
            "vs_6_0"
        ) || !compileStage(
            pixelSourcePath,
            loadDir / (name + ".ps.spirv"),
            "ps_6_0"
        ))
        {
            EE_CORE_ERROR(
                "Particle geometry material: DXC compilation failed for {}.",
                name
            )
            result.Diagnostics = "DXC failed while compiling the particle geometry material.";
            result.Material.reset();
            return result;
        }

        auto& shader = variant == EMaterialShaderVariant::ParticleStrand
            ? result.Material->ParticleStrandShader
            : result.Material->ParticleRibbonShader;

        shader = loader->LoadShader(loadDir, name);
        if (!shader)
        {
            result.Diagnostics = "Shader loader could not load the particle geometry material.";
            result.Material.reset();
        }

        return result;
    }

    SCompileResult Compiler::CompileParticleMesh(
        const ShaderLoader* loader,
        const Material& material,
        SCompileResult result
    )
    {
        const auto vertexHlsl = ReadFile(s_ShadersDir / "Material" / "ParticleMesh.vs.hlsl");
        const auto pixelHlsl = ReadFile(s_ShadersDir / "Material" / "ParticleMesh.ps.hlsl");

        if (vertexHlsl.empty() || pixelHlsl.empty())
        {
            result.Diagnostics = "Material mesh shader template was not found.";
            result.Material.reset();
            return result;
        }

        // Unique name per compiled graph so instances don't clobber each other.
        static std::atomic<uint32_t> counter{ 0 };
        const std::string name = "GraphMat_" + std::to_string(counter.fetch_add(1)) + "_ParticleMesh";

        const fs::path loadDir = s_GeneratedDir / name;
        std::error_code error;
        fs::create_directories(loadDir, error);

        const fs::path vertexSourcePath = s_GeneratedDir / (name + ".src.vs.hlsl");
        {
            std::ofstream out(vertexSourcePath, std::ios::binary);
            out << vertexHlsl;
        }

        const fs::path pixelSourcePath = s_GeneratedDir / (name + ".src.ps.hlsl");
        {
            std::ofstream out(pixelSourcePath, std::ios::binary);

            const auto source = MaterialShaderSourceBuilder::Build(
                pixelHlsl,
                material,
                *result.Material,
                EShaderStage::Pixel
            );

            if (!source)
            {
                result.Diagnostics = source.Diagnostics;
                result.Material.reset();
                return result;
            }

            out << source.Source;
        }

        // Compile the generated pixel shader to SPIR-V with DXC.
        const fs::path dxc = FindDXC();
        const fs::path spvPath = loadDir / (name + ".ps.spirv");

        const auto compileStage = [&dxc](
            const fs::path& sourcePath,
            const fs::path& spvPath,
            const std::string_view profile
        )
        {
            const std::string cmd =
                "\"" + dxc.string() + "\" -spirv -T " + std::string(profile) + " -E main \""
                + sourcePath.string() + "\" -Fo \"" + spvPath.string() + "\"";

            return RunCommand(cmd) && fs::exists(spvPath);
        };

        if (!compileStage(
            vertexSourcePath,
            loadDir / (name + ".vs.spirv"),
            "vs_6_0"
        ) || !compileStage(
            pixelSourcePath,
            loadDir / (name + ".ps.spirv"),
            "ps_6_0"
        ))
        {
            EE_CORE_ERROR(
                "Particle mesh material: DXC compilation failed for {}.",
                name
            )
            result.Diagnostics = "DXC failed while compiling the particle mesh material.";
            result.Material.reset();
            return result;
        }

        result.Material->ParticleMeshShader = loader->LoadShader(loadDir, name);
        if (!result.Material->ParticleMeshShader)
        {
            result.Diagnostics = "Shader loader could not load the particle mesh material.";
            result.Material.reset();
        }

        return result;
    }
}
