#include "epch.h"
#include "SpirVShaderBackend.h"

#include <Engine/Graphics/Shader/Shader.h>

#include <fstream>
#include <spirv_cross.hpp>

namespace Elixir::SpirV
{
    std::vector<uint32_t> LoadSpirVFile(const std::filesystem::path& filepath)
    {
        const auto size = file_size(filepath);
        if (size % sizeof(uint32_t) != 0)
        {
            EE_CORE_ASSERT(false, "Invalid SPIR-V file, size is not 4-byte aligned.")
            return {};
        }

        std::vector<uint32_t> spirv(size / sizeof(uint32_t));

        std::ifstream file(filepath, std::ios::binary);
        if (!file.read((char*)spirv.data(), size))
        {
            EE_CORE_ASSERT(false, "Failed to read SPIR-V file.")
            return {};
        }

        file.close();

        return spirv;
    }

    std::vector<Byte> ConvertBytecode(const std::vector<uint32_t>& spirv)
    {
        auto src = std::as_bytes(std::span{spirv});
        return {src.begin(), src.end()};
    }

    SShaderModuleCreateInfo SpirVShaderBackend::LoadModule(
        const std::filesystem::path& filepath,
        const EShaderStage stage
    ) const
    {
        const auto spirv = LoadSpirVFile(filepath);
        return Load(spirv, filepath);
    }

    SShaderModuleCreateInfo SpirVShaderBackend::Load(
        const std::vector<uint32_t>& spirv,
        const std::filesystem::path& filepath
    )
    {
        const spirv_cross::Compiler compiler(spirv);

        SShaderModuleCreateInfo module = {};
        module.Path = filepath;
        module.Entrypoint = GetEntrypoint(compiler);
        module.Bytecode = ConvertBytecode(spirv);

        auto resources = compiler.get_shader_resources();
        module.Resources = GetResources(compiler, resources);
        module.StorageBuffers = GetStorageBuffers(compiler, resources);
        module.ConstantBuffers = GetConstantBuffers(compiler, resources);
        module.PushConstants = GetPushConstants(compiler, resources);

        return module;
    }

    std::string SpirVShaderBackend::GetEntrypoint(const spirv_cross::Compiler& spirv)
    {
        auto entrypoints = spirv.get_entry_points_and_stages();
        return entrypoints[0].name;
    }

    std::vector<ShaderResource> SpirVShaderBackend::GetResources(
        const spirv_cross::Compiler& spirv,
        spirv_cross::ShaderResources& resources
    )
    {
        std::vector<ShaderResource> result;

        for (const auto& resource : resources.separate_images)
        {
            auto& name = spirv.get_name(resource.id);
            const auto set = spirv.get_decoration(resource.id, spv::DecorationDescriptorSet);
            const auto binding = spirv.get_decoration(resource.id, spv::DecorationBinding);

            const auto& type = spirv.get_type(resource.type_id);
            const auto& baseType = spirv.get_type(resource.base_type_id);

            const auto count = CalculateResourceCount(type);
            const auto dimension = GetResourceDimension(baseType.image.dim);

            const auto bindless = type.array.size() > 0 && type.array[0] == 0;

            auto image = ShaderResource(
                name,
                set,
                binding,
                EResourceType::Image,
                dimension,
                count,
                bindless
            );
            result.push_back(std::move(image));
        }

        for (const auto& resource : resources.sampled_images)
        {
            auto& name = spirv.get_name(resource.id);
            const auto set = spirv.get_decoration(resource.id, spv::DecorationDescriptorSet);
            const auto binding = spirv.get_decoration(resource.id, spv::DecorationBinding);

            const auto& type = spirv.get_type(resource.type_id);
            const auto& baseType = spirv.get_type(resource.base_type_id);

            const auto count = CalculateResourceCount(type);
            const auto dimension = GetResourceDimension(baseType.image.dim);

            const auto bindless = type.array.size() > 0 && type.array[0] == 0;

            auto image = ShaderResource(
                name,
                set,
                binding,
                EResourceType::SampledImage,
                dimension,
                count,
                bindless
            );
            result.push_back(std::move(image));
        }

        for (const auto& resource : resources.storage_images)
        {
            auto& name = spirv.get_name(resource.id);
            const auto set = spirv.get_decoration(resource.id, spv::DecorationDescriptorSet);
            const auto binding = spirv.get_decoration(resource.id, spv::DecorationBinding);

            const auto& type = spirv.get_type(resource.type_id);
            const auto& baseType = spirv.get_type(resource.base_type_id);

            const auto count = CalculateResourceCount(type);
            const auto dimension = GetResourceDimension(baseType.image.dim);

            const auto bindless = type.array.size() > 0 && type.array[0] == 0;

            auto image = ShaderResource(
                name,
                set,
                binding,
                EResourceType::StorageImage,
                dimension,
                count,
                bindless
            );
            result.push_back(std::move(image));
        }

        for (const auto& resource : resources.separate_samplers)
        {
            auto& name = spirv.get_name(resource.id);
            const auto set = spirv.get_decoration(resource.id, spv::DecorationDescriptorSet);
            const auto binding = spirv.get_decoration(resource.id, spv::DecorationBinding);

            const auto& type = spirv.get_type(resource.type_id);

            const auto count = CalculateResourceCount(type);

            const auto bindless = type.array.size() > 0 && type.array[0] == 0;

            auto image = ShaderResource(
                name,
                set,
                binding,
                EResourceType::Sampler,
                EResourceDimension::None,
                count,
                bindless
            );
            result.push_back(std::move(image));
        }

        return result;
    }

    std::vector<ShaderStorageBuffer> SpirVShaderBackend::GetStorageBuffers(
        const spirv_cross::Compiler& spirv,
        spirv_cross::ShaderResources& resources
    )
    {
        std::vector<ShaderStorageBuffer> result;

        for (const auto& resource : resources.storage_buffers)
        {
            // Anonymous GLSL blocks expose their block name through the reflected resource.
            const auto& variableName = spirv.get_name(resource.id);
            const auto& name = variableName.empty() ? resource.name : variableName;
            const auto set = spirv.get_decoration(resource.id, spv::DecorationDescriptorSet);
            const auto binding = spirv.get_decoration(resource.id, spv::DecorationBinding);

            const auto& baseType = spirv.get_type(resource.base_type_id);

            auto buffer = ShaderStorageBuffer(name, set, binding);

            // Loop through all members of the Storage Buffer, and create a ShaderConstant
            // for each them.
            for (auto i = 0; i < baseType.member_types.size(); i++)
            {
                const auto& memberType = spirv.get_type(baseType.member_types[i]);
                const auto& memberName = spirv.get_member_name(baseType.self, i);

                auto type = EConstantType::Struct;
                Ref<ShaderConstantStruct> cstruct = nullptr;

                switch (memberType.basetype)
                {
                    case spirv_cross::SPIRType::Struct:
                        cstruct = ParseConstantStruct(spirv, memberType, memberName);
                        if (!cstruct) return {};
                        break;
                    case spirv_cross::SPIRType::Boolean:
                        type = EConstantType::Bool;
                        break;
                    case spirv_cross::SPIRType::Int:
                        type = GetIntConstantType(memberType);
                        break;
                    case spirv_cross::SPIRType::UInt:
                        type = GetUIntConstantType(memberType);
                        break;
                    case spirv_cross::SPIRType::Float:
                        type = GetFloatConstantType(memberType);
                        break;
                    default:
                        EE_CORE_ASSERT(false, "Unknown Constant Type!");
                }

                const auto count = CalculateResourceCount(memberType);

                if (cstruct)
                {
                    buffer.PushConstant(
                        ShaderConstant(memberName, cstruct, count, memberType.pointer)
                    );
                }
                else
                {
                    buffer.PushConstant(
                        ShaderConstant(memberName, type, count, memberType.pointer)
                    );
                }
            }

            result.push_back(std::move(buffer));
        }

        return std::move(result);
    }

    std::vector<ShaderConstantBuffer> SpirVShaderBackend::GetConstantBuffers(
        const spirv_cross::Compiler& spirv,
        spirv_cross::ShaderResources& resources
    )
    {
        std::vector<ShaderConstantBuffer> result;

        for (const auto& resource : resources.uniform_buffers)
        {
            auto& name = spirv.get_name(resource.id);
            const auto set = spirv.get_decoration(resource.id, spv::DecorationDescriptorSet);
            const auto binding = spirv.get_decoration(resource.id, spv::DecorationBinding);

            const auto& baseType = spirv.get_type(resource.base_type_id);

            const auto size = spirv.get_declared_struct_size(baseType);
            if (size > UINT32_MAX)
            {
                EE_CORE_ERROR("Shader constant buffer exceeds the supported byte range.")
                continue;
            }
            auto buffer = ShaderConstantBuffer(name, set, binding, (uint32_t)size);

            // Loop through all members of the Uniform Buffer, and create a ShaderConstant
            // for each them.
            for (auto i = 0; i < baseType.member_types.size(); i++)
            {
                const auto& memberType = spirv.get_type(baseType.member_types[i]);
                const auto& memberName = spirv.get_member_name(baseType.self, i);

                auto type = EConstantType::Struct;
                Ref<ShaderConstantStruct> cstruct = nullptr;

                switch (memberType.basetype)
                {
                    case spirv_cross::SPIRType::Struct:
                        cstruct = ParseConstantStruct(spirv, memberType, memberName);
                        if (!cstruct) return {};
                        break;
                    case spirv_cross::SPIRType::Boolean:
                        type = EConstantType::Bool;
                        break;
                    case spirv_cross::SPIRType::Int:
                        type = GetIntConstantType(memberType);
                        break;
                    case spirv_cross::SPIRType::UInt:
                        type = GetUIntConstantType(memberType);
                        break;
                    case spirv_cross::SPIRType::Float:
                        type = GetFloatConstantType(memberType);
                        break;
                    default:
                        EE_CORE_ASSERT(false, "Unknown Constant Type!");
                }

                const auto count = CalculateResourceCount(memberType);

                if (cstruct)
                {
                    buffer.PushConstant(
                        ShaderConstant(memberName, std::move(cstruct), count, memberType.pointer)
                    );
                }
                else
                {
                    buffer.PushConstant(
                        ShaderConstant(memberName, type, count, memberType.pointer)
                    );
                }
            }

            result.push_back(std::move(buffer));
        }

        return std::move(result);
    }

    std::vector<ShaderPushConstant> SpirVShaderBackend::GetPushConstants(
        const spirv_cross::Compiler& spirv,
        spirv_cross::ShaderResources& resources
    )
    {
        std::vector<ShaderPushConstant> result;

        for (const auto& resource : resources.push_constant_buffers)
        {
            auto& name = spirv.get_name(resource.id);
            const auto set = spirv.get_decoration(resource.id, spv::DecorationDescriptorSet);
            const auto binding = spirv.get_decoration(resource.id, spv::DecorationBinding);
            const auto offset = spirv.get_decoration(resource.id, spv::DecorationOffset);

            const auto& baseType = spirv.get_type(resource.base_type_id);

            auto buffer = ShaderPushConstant(name, set, binding, offset);

            // Loop through all members of the Push Constant Buffer, and create a ShaderConstant
            // for each them.
            for (auto i = 0; i < baseType.member_types.size(); i++)
            {
                const auto& memberType = spirv.get_type(baseType.member_types[i]);
                const auto& memberName = spirv.get_member_name(baseType.self, i);

                auto type = EConstantType::Struct;
                Ref<ShaderConstantStruct> cstruct = nullptr;

                switch (memberType.basetype)
                {
                    case spirv_cross::SPIRType::Struct:
                        cstruct = ParseConstantStruct(spirv, memberType, memberName);
                        if (!cstruct) return {};
                        break;
                    case spirv_cross::SPIRType::Boolean:
                        type = EConstantType::Bool;
                        break;
                    case spirv_cross::SPIRType::Int:
                        type = GetIntConstantType(memberType);
                        break;
                    case spirv_cross::SPIRType::UInt:
                        type = GetUIntConstantType(memberType);
                        break;
                    case spirv_cross::SPIRType::Float:
                        type = GetFloatConstantType(memberType);
                        break;
                    default:
                        EE_CORE_ASSERT(false, "Unknown Constant Type!");
                }

                const auto count = CalculateResourceCount(memberType);

                if (cstruct)
                {
                    buffer.PushConstant(
                        ShaderConstant(memberName, std::move(cstruct), count, memberType.pointer)
                    );
                }
                else
                {
                    buffer.PushConstant(
                        ShaderConstant(memberName, type, count, memberType.pointer)
                    );
                }
            }

            result.push_back(std::move(buffer));
        }

        return std::move(result);
    }

    uint32_t SpirVShaderBackend::CalculateResourceCount(spirv_cross::SPIRType type)
    {
        auto count = 1;

        // Check if is an array and his size
        if (type.array.size() > 0)
        {
            count = 0;

            // TODO: Add matrices support, currently supports only vectors
            for (auto i = 0; i < type.array.size(); i++)
            {
                count += type.array[i];
            }
        }

        return count;
    }

    EResourceDimension SpirVShaderBackend::GetResourceDimension(const spv::Dim dimension)
    {
        switch (dimension)
        {
            case spv::Dim1D:    return EResourceDimension::_1D;
            case spv::Dim2D:    return EResourceDimension::_2D;
            case spv::Dim3D:    return EResourceDimension::_3D;
            case spv::DimCube:  return EResourceDimension::_3D;
            default:            return EResourceDimension::None;
        }
    }

    EConstantType SpirVShaderBackend::GetIntConstantType(const spirv_cross::SPIRType& type)
    {
        constexpr std::array types{
            EConstantType::Int,
            EConstantType::Int2,
            EConstantType::Int3,
            EConstantType::Int4
        };

        return types[type.vecsize - 1];
    }

    EConstantType SpirVShaderBackend::GetUIntConstantType(const spirv_cross::SPIRType& type)
    {
        constexpr std::array types{
            EConstantType::UInt,
            EConstantType::UInt2,
            EConstantType::UInt3,
            EConstantType::UInt4
        };

        return types[type.vecsize - 1];
    }

    EConstantType SpirVShaderBackend::GetFloatConstantType(const spirv_cross::SPIRType& type)
    {
        if (type.columns == 3 && type.vecsize == 3)
            return EConstantType::Mat3;

        if (type.columns == 4 && type.vecsize == 4)
            return EConstantType::Mat4;

        if (type.columns == 1)
        {
            constexpr std::array types{
                EConstantType::Float,
                EConstantType::Float2,
                EConstantType::Float3,
                EConstantType::Float4
            };

            return types[type.vecsize - 1];
        }

        EE_CORE_ERROR(
            "Unsupported SPIR-V float shape: {} rows, {} columns.",
            type.vecsize,
            type.columns
        )

        return EConstantType::Float;
    }

    Scope<ShaderConstantStruct> SpirVShaderBackend::ParseConstantStruct(
        const spirv_cross::Compiler& spirv,
        spirv_cross::SPIRType type,
        const std::string& name
    )
    {
        auto cstruct = CreateScope<ShaderConstantStruct>(name);

        for (auto i = 0; i < type.member_types.size(); i++)
        {
            auto& baseType = spirv.get_type(type.member_types[i]);
            auto& fieldName = spirv.get_member_name(type.self, i);

            auto fieldType = EConstantType::Struct;
            Ref<ShaderConstantStruct> fieldStruct = nullptr;

            switch (baseType.basetype)
            {
                case spirv_cross::SPIRType::Struct:
                    fieldStruct = ParseConstantStruct(spirv, baseType, fieldName);
                    if (!fieldStruct) return {};
                    break;
                case spirv_cross::SPIRType::Boolean:
                    fieldType = EConstantType::Bool;
                    break;
                case spirv_cross::SPIRType::Int:
                    fieldType = GetIntConstantType(baseType);
                    break;
                case spirv_cross::SPIRType::UInt:
                    fieldType = GetUIntConstantType(baseType);
                    break;
                case spirv_cross::SPIRType::Float:
                    fieldType = GetFloatConstantType(baseType);
                    break;
                default:
                    EE_CORE_ASSERT(false, "Unknown Constant Type!");
            }

            const auto count = CalculateResourceCount(baseType);

            if (fieldStruct)
            {
                cstruct->AddField(
                    ShaderConstant(fieldName, fieldStruct, count, baseType.pointer)
                );
            }
            else
            {
                cstruct->AddField(
                    ShaderConstant(fieldName, fieldType, count, baseType.pointer)
                );
            }
        }

        return cstruct;
    }
}
