#include <gtest/gtest.h>

#include <Graphics/Vulkan/Converters.h>
using namespace Elixir;
using namespace Elixir::Vulkan::Converters;

TEST(ConvertersTest_GetMemoryProperties, SingleFlag)
{
    EXPECT_EQ(GetMemoryProperties(EMemoryProperty::DeviceLocal), VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    EXPECT_EQ(GetMemoryProperties(EMemoryProperty::HostVisible), VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT);
    EXPECT_EQ(GetMemoryProperties(EMemoryProperty::HostCoherent), VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    EXPECT_EQ(GetMemoryProperties(EMemoryProperty::HostCached), VK_MEMORY_PROPERTY_HOST_CACHED_BIT);
    EXPECT_EQ(GetMemoryProperties(EMemoryProperty::LazilyAllocated), VK_MEMORY_PROPERTY_LAZILY_ALLOCATED_BIT);
}

TEST(ConvertersTest_GetMemoryProperties, MultipleFlags)
{
    const EMemoryProperty props = EMemoryProperty::DeviceLocal |
        EMemoryProperty::HostVisible |
        EMemoryProperty::HostCoherent;

    EXPECT_EQ(GetMemoryProperties(props),
        VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT |
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
        VK_MEMORY_PROPERTY_HOST_COHERENT_BIT
    );
}

TEST(ConvertersTest_GetMemoryProperties, NoFlags)
{
    constexpr auto props = static_cast<EMemoryProperty>(0);
    EXPECT_EQ(GetMemoryProperties(props), 0u);
}

TEST(ConvertersTest_GetMemoryProperties, HasSameValueAsVulkan)
{
    const auto properties = EMemoryProperty::HostVisible |
        EMemoryProperty::HostCoherent;

    EXPECT_EQ(GetMemoryProperties(properties), 6);
}

TEST(ConvertersTest_GetBufferUsage, SingleFlag)
{
    EXPECT_EQ(GetBufferUsage(EBufferUsage::TransferSrc), VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
    EXPECT_EQ(GetBufferUsage(EBufferUsage::TransferDst), VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    EXPECT_EQ(GetBufferUsage(EBufferUsage::UniformTexelBuffer), VK_BUFFER_USAGE_UNIFORM_TEXEL_BUFFER_BIT);
    EXPECT_EQ(GetBufferUsage(EBufferUsage::StorageTexelBuffer), VK_BUFFER_USAGE_STORAGE_TEXEL_BUFFER_BIT);
    EXPECT_EQ(GetBufferUsage(EBufferUsage::UniformBuffer), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
    EXPECT_EQ(GetBufferUsage(EBufferUsage::StorageBuffer), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    EXPECT_EQ(GetBufferUsage(EBufferUsage::IndexBuffer), VK_BUFFER_USAGE_INDEX_BUFFER_BIT);
    EXPECT_EQ(GetBufferUsage(EBufferUsage::VertexBuffer), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
    EXPECT_EQ(GetBufferUsage(EBufferUsage::IndirectBuffer), VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT);
}

TEST(ConvertersTest_GetBufferUsage, MultipleFlags)
{
    auto usage = EBufferUsage::TransferSrc | EBufferUsage::VertexBuffer;
    EXPECT_EQ(GetBufferUsage(usage), VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);

    usage = EBufferUsage::UniformBuffer | EBufferUsage::StorageBuffer | EBufferUsage::IndexBuffer;
    EXPECT_EQ(GetBufferUsage(usage), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT);
}

TEST(ConvertersTest_GetBufferUsage, NoFlags)
{
    constexpr auto usage = static_cast<EBufferUsage>(0);
    EXPECT_EQ(GetBufferUsage(usage), 0u);
}

TEST(ConvertersTest_GetBufferUsage, HasSameValueAsVulkan)
{
    const auto usage = EBufferUsage::VertexBuffer |
        EBufferUsage::StorageBuffer |
        EBufferUsage::TransferDst |
        EBufferUsage::ShaderDeviceAddress;

    EXPECT_EQ(GetBufferUsage(usage), 131234);
}

TEST(ConvertersTest_GetResourceAccess, ConvertsEachAccess)
{
    struct SCase
    {
        EResourceAccess Access;
        VkPipelineStageFlags2 Stages;
        VkAccessFlags2 Accesses;
    };

    constexpr auto graphics = VK_PIPELINE_STAGE_2_ALL_GRAPHICS_BIT;
    constexpr auto compute = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
    constexpr auto vertexInput = VK_PIPELINE_STAGE_2_VERTEX_INPUT_BIT;
    constexpr auto transfer = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
    constexpr auto shaderRead = VK_ACCESS_2_SHADER_READ_BIT;
    constexpr auto shaderWrite = shaderRead | VK_ACCESS_2_SHADER_WRITE_BIT;
    constexpr auto depthTests = VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT |
        VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;
    constexpr auto depthRead = VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT;

    const SCase cases[] = {
        { EResourceAccess::None, 0, 0 },
        {
            EResourceAccess::Unknown,
            VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
            VK_ACCESS_2_MEMORY_WRITE_BIT
        },
        {
            EResourceAccess::IndirectBuffer,
            VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT,
            VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT
        },
        {
            EResourceAccess::VertexBuffer,
            vertexInput,
            VK_ACCESS_2_VERTEX_ATTRIBUTE_READ_BIT
        },
        { EResourceAccess::IndexBuffer, vertexInput, VK_ACCESS_2_INDEX_READ_BIT },
        {
            EResourceAccess::ConstantBuffer,
            graphics | compute,
            VK_ACCESS_2_UNIFORM_READ_BIT
        },
        { EResourceAccess::ShaderReadGraphics, graphics, shaderRead },
        { EResourceAccess::ShaderReadCompute, compute, shaderRead },
        { EResourceAccess::ShaderWriteGraphics, graphics, shaderWrite },
        { EResourceAccess::ShaderWriteCompute, compute, shaderWrite },
        {
            EResourceAccess::RenderTarget,
            VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
            VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT
        },
        { EResourceAccess::DepthStencilRead, depthTests, depthRead },
        {
            EResourceAccess::DepthStencilWrite,
            depthTests,
            depthRead | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT
        },
        { EResourceAccess::TransferSrc, transfer, VK_ACCESS_2_TRANSFER_READ_BIT },
        { EResourceAccess::TransferDst, transfer, VK_ACCESS_2_TRANSFER_WRITE_BIT }
    };

    for (const auto& [access, stages, accesses] : cases)
    {
        EXPECT_EQ(GetResourceStageFlags(access), stages) << "Access " << (uint32_t)access;
        EXPECT_EQ(GetResourceAccessFlags(access), accesses) << "Access " << (uint32_t)access;
    }
}

TEST(ConvertersTest_GetResourceAccess, CombinesAccesses)
{
    constexpr auto access = EResourceAccess::ShaderReadCompute | EResourceAccess::TransferSrc;
    EXPECT_EQ(
        GetResourceStageFlags(access),
        VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT
    );
    EXPECT_EQ(
        GetResourceAccessFlags(access),
        VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_TRANSFER_READ_BIT
    );
}

TEST(ConvertersTest_GetLoadOp, ConvertsEachAction)
{
    using namespace Elixir::Vulkan;

    EXPECT_EQ(Converters::GetLoadOp(ELoadAction::Load), VK_ATTACHMENT_LOAD_OP_LOAD);
    EXPECT_EQ(Converters::GetLoadOp(ELoadAction::Clear), VK_ATTACHMENT_LOAD_OP_CLEAR);
    EXPECT_EQ(Converters::GetLoadOp(ELoadAction::NoAction), VK_ATTACHMENT_LOAD_OP_DONT_CARE);
}

TEST(ConvertersTest_GetClearColor, UsesTheNumericTypeOfTheFormat)
{
    using namespace Elixir::Vulkan;

    const auto real = Converters::GetClearColor(
        { 0.25f, 0.5f, 0.0f, 1.0f },
        EImageFormat::R8G8B8A8_SRGB
    );
    EXPECT_EQ(real.float32[0], 0.25f);
    EXPECT_EQ(real.float32[1], 0.5f);
    EXPECT_EQ(real.float32[2], 0.0f);
    EXPECT_EQ(real.float32[3], 1.0f);

    const auto natural = Converters::GetClearColor(
        { 1.0f, 200.0f, 0.0f, 3.0f },
        EImageFormat::R32G32B32A32_UINT
    );
    EXPECT_EQ(natural.uint32[0], 1u);
    EXPECT_EQ(natural.uint32[1], 200u);
    EXPECT_EQ(natural.uint32[2], 0u);
    EXPECT_EQ(natural.uint32[3], 3u);

    const auto integer = Converters::GetClearColor(
        { -1.0f, 5.0f, 0.0f, -7.0f },
        EImageFormat::R16G16B16A16_SINT
    );
    EXPECT_EQ(integer.int32[0], -1);
    EXPECT_EQ(integer.int32[1], 5);
    EXPECT_EQ(integer.int32[2], 0);
    EXPECT_EQ(integer.int32[3], -7);
}
