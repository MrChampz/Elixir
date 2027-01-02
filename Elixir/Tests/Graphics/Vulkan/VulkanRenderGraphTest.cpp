#include <gtest/gtest.h>
using namespace testing;

#include <Engine/Graphics/CommandBuffer.h>
#include <Engine/Graphics/Pipeline/Pipeline.h>
#include <Engine/Graphics/Pipeline/PipelineBuilder.h>
#include <Engine/Graphics/Shader/ShaderLoader.h>
#include <Engine/Renderer/RenderGraph/RenderGraphBuilder.h>
#include <Graphics/Vulkan/VulkanBuffer.h>
#include <Graphics/Vulkan/VulkanCommandBuffer.h>
#include <Graphics/Vulkan/VulkanImage.h>

#include "HostReadback.h"
#include "ValidationErrors.h"
#include "VulkanTestContext.h"

using namespace Elixir::Renderer;
using namespace Elixir::Vulkan;

namespace
{
    /**
     * @brief Creates a mapped buffer that receives GPU copies.
     * @param context Graphics context that owns the buffer.
     * @param size Buffer size in bytes.
     */
    Ref<StagingBuffer> CreateReadback(const GraphicsContext* context, const size_t size)
    {
        auto info = StagingBuffer::CreateBufferInfo(size, nullptr);
        info.Usage = EBufferUsage::TransferDst;
        return CreateRef<VulkanStagingBuffer>(context, info);
    }

    /**
     * @brief Reads the first value of a mapped buffer.
     * @param buffer Buffer whose GPU copies are complete.
     */
    uint32_t ReadFirstValue(const Ref<StagingBuffer>& buffer)
    {
        const auto value = *static_cast<const uint32_t*>(buffer->Map());
        buffer->Unmap();
        return value;
    }

    /**
     * @brief Creates a pipeline that fills the target with the color of each instance.
     * @param context Graphics context that owns the pipeline.
     * @param shader VertexOffsets shader.
     * @param depthFormat Format of the depth-stencil target, or undefined without one.
     */
    Ref<GraphicsPipeline> CreateFillPipeline(
        const GraphicsContext* context,
        const Ref<Shader>& shader,
        const EDepthStencilImageFormat depthFormat = EDepthStencilImageFormat::Undefined
    )
    {
        PipelineBuilder builder;
        builder.SetShader(shader);
        builder.SetInputTopology(EPrimitiveTopology::TriangleList);
        builder.SetPolygonMode(EPolygonMode::Fill);
        builder.SetCullMode(ECullMode::None, EFrontFace::CounterClockwise);
        builder.SetMultisamplingNone();
        builder.DisableDepthTest();
        builder.AddRenderTarget({ .Format = EImageFormat::R8G8B8A8_UNORM });
        builder.SetDepthStencilFormat(depthFormat);
        builder.SetBufferLayout(BufferLayout({
            { { { EDataType::Float4, "Color" } }, EInputRate::Instance }
        }));
        return builder.Build(context);
    }

    /**
     * @brief Creates a pipeline that draws one triangle over the whole target.
     * @param context Graphics context that owns the pipeline.
     * @param shader Shader that needs no vertex buffers.
     * @param formats Formats of the render targets.
     */
    Ref<GraphicsPipeline> CreateFullscreenPipeline(
        const GraphicsContext* context,
        const Ref<Shader>& shader,
        const std::vector<EImageFormat>& formats
    )
    {
        PipelineBuilder builder;
        builder.SetShader(shader);
        builder.SetInputTopology(EPrimitiveTopology::TriangleList);
        builder.SetPolygonMode(EPolygonMode::Fill);
        builder.SetCullMode(ECullMode::None, EFrontFace::CounterClockwise);
        builder.SetMultisamplingNone();
        builder.DisableBlending();
        builder.DisableDepthTest();
        for (const auto format : formats)
            builder.AddRenderTarget({ .Format = format });
        builder.SetBufferLayout({});
        return builder.Build(context);
    }

    /**
     * @brief Creates a pipeline that draws triangles over the whole target and tests depth.
     * @param context Graphics context that owns the pipeline.
     * @param shader Shader that needs no vertex buffers.
     * @param writes Whether the pipeline writes the depth of the pixels that pass the test.
     * @param formats Formats of the render targets, or none to render only depth.
     */
    Ref<GraphicsPipeline> CreateDepthPipeline(
        const GraphicsContext* context,
        const Ref<Shader>& shader,
        const bool writes,
        const std::vector<EImageFormat>& formats
    )
    {
        PipelineBuilder builder;
        builder.SetShader(shader);
        builder.SetInputTopology(EPrimitiveTopology::TriangleList);
        builder.SetPolygonMode(EPolygonMode::Fill);
        builder.SetCullMode(ECullMode::None, EFrontFace::CounterClockwise);
        builder.SetMultisamplingNone();
        builder.DisableBlending();
        builder.DisableDepthTest();
        builder.SetDepthStencilFormat(EDepthStencilImageFormat::D32_SFLOAT);
        builder.SetBufferLayout({});

        for (const auto format : formats)
            builder.AddRenderTarget({ .Format = format });

        auto info = builder.GetCreateInfo();
        info.DepthStencil.DepthTestEnable = true;
        info.DepthStencil.DepthWriteEnable = writes;
        info.DepthStencil.DepthCompareOp = ECompareOp::GreaterOrEqual;
        return GraphicsPipeline::Create(context, info);
    }

    /**
     * @brief Checks whether the validation layer reports missing barriers.
     *
     * Records a dispatch and a fill of the same buffer without a barrier between them. The
     * layer logs an error on success. The commands never run.
     *
     * @param context Graphics context whose validation is checked.
     */
    bool ReportsMissingBarriers(const VulkanGraphicsContext* context)
    {
        ValidationErrors errors(*context);
        const auto record = [context]
        {
            ShaderLoader loader(context);
            const auto shader = loader.LoadShader(
                ELIXIR_TEST_SHADER_DIR,
                "BufferBindings",
                EShaderStage::Compute
            );
            ASSERT_TRUE(shader);
            const auto pipeline = ComputePipeline::Create(context, { .Shader = shader });
            ASSERT_TRUE(pipeline);

            const SBufferCreateInfo inputInfo{
                .Buffer = SBuffer(4 * sizeof(uint32_t)),
                .Usage = EBufferUsage::UniformBuffer |
                    EBufferUsage::StorageBuffer |
                    EBufferUsage::TransferDst,
                .AllocationInfo = { .PreferredFlags = EMemoryProperty::DeviceLocal }
            };
            const auto input = Buffer::Create(context, inputInfo);
            const Ref<Buffer> output = StorageBuffer::Create(context, sizeof(uint32_t));
            ASSERT_TRUE(input && output);

            shader->BindConstantBuffer("constants", input);
            shader->BindStorageBuffer("inputValues", input);
            shader->BindStorageBuffer("outputValues", output);

            const auto cmd = context->GetPrimaryCommandBuffer();
            cmd->Begin();
            pipeline->Bind(cmd);
            cmd->Dispatch(1);
            input->Fill(cmd, 1);
            cmd->End();
            cmd->Reset();
        };
        EXPECT_TRUE(context->RunRenderTaskAndWait(record));

        const auto messages = errors.Get();
        const auto isHazard = [](const std::string& message)
        {
            return message.find("hazard") != std::string::npos;
        };
        const auto reported = std::ranges::any_of(messages, isHazard);
        return reported;
    }

    /**
     * @brief Adds a pass that copies the first pixel of an image to a buffer.
     * @param builder Builder that receives the pass.
     * @param image Image with TransferSrc usage and General layout.
     * @param buffer Staging buffer that receives the pixel.
     * @param aspect Part of the image to copy.
     */
    void AddCopyPass(
        RenderGraphBuilder& builder,
        const SRGImageHandle image,
        const SRGBufferHandle buffer,
        const VkImageAspectFlagBits aspect = VK_IMAGE_ASPECT_COLOR_BIT
    )
    {
        builder.AddPass(
            "Copy",
            {
                .Images = {{ image, EResourceAccess::TransferSrc }},
                .Buffers = {{ buffer, EResourceAccess::TransferDst }}
            },
            [image, buffer, aspect](const RenderGraphPassContext& pass)
            {
                const auto* cmd =
                    static_cast<const VulkanCommandBuffer*>(pass.GetCommandBuffer().get());
                const auto target = pass.GetBuffer(buffer);

                VkBufferImageCopy region{};
                region.imageSubresource = { (VkImageAspectFlags)aspect, 0, 0, 1 };
                region.imageExtent = { 1, 1, 1 };
                vkCmdCopyImageToBuffer(
                    cmd->GetVulkanCommandBuffer(),
                    TryToGetVulkanImageHandle(pass.GetImage(image).get()),
                    VK_IMAGE_LAYOUT_GENERAL,
                    static_cast<const VulkanStagingBuffer*>(target.get())->GetVulkanBuffer(),
                    1,
                    &region
                );
            }
        );
    }
}

TEST(VulkanRenderGraphTest, SynchronizesBufferPassesAndLaterManualBarriers)
{
    const auto context = VulkanTestContext::Get().GetGraphicsContext();
    ValidationErrors errors(*context);
    const auto run = [context]
    {
        ShaderLoader loader(context);
        const auto shader = loader.LoadShader(
            ELIXIR_TEST_SHADER_DIR,
            "BufferBindings",
            EShaderStage::Compute
        );
        ASSERT_TRUE(shader);
        const auto pipeline = ComputePipeline::Create(context, { .Shader = shader });
        ASSERT_TRUE(pipeline);

        const std::array<uint32_t, 4> zeros{};
        const SBufferCreateInfo inputInfo{
            .Buffer = SBuffer(zeros.data(), sizeof(zeros)),
            .Usage = EBufferUsage::UniformBuffer |
                EBufferUsage::StorageBuffer |
                EBufferUsage::TransferSrc |
                EBufferUsage::TransferDst,
            .AllocationInfo = { .PreferredFlags = EMemoryProperty::DeviceLocal }
        };
        const auto input = Buffer::Create(context, inputInfo);
        const Ref<Buffer> output = StorageBuffer::Create(context, sizeof(uint32_t));
        const auto inputReadback = CreateReadback(context, sizeof(zeros));
        const auto outputReadback = CreateReadback(context, sizeof(uint32_t));
        ASSERT_TRUE(input && output);

        shader->BindConstantBuffer("constants", input);
        shader->BindStorageBuffer("inputValues", input);
        shader->BindStorageBuffer("outputValues", output);

        RenderGraphBuilder builder(*context);
        const auto inputHandle = builder.RegisterExternalBuffer("Input", input);
        const auto outputHandle = builder.RegisterExternalBuffer("Output", output);

        const auto fill = [inputHandle](const uint32_t value)
        {
            const auto callback = [inputHandle, value](const RenderGraphPassContext& pass)
            {
                pass.GetBuffer(inputHandle)->Fill(pass.GetCommandBuffer(), value);
            };
            return callback;
        };

        builder.AddPass(
            "Fill",
            { .Buffers = {{ inputHandle, EResourceAccess::TransferDst }} },
            fill(21)
        );
        builder.AddPass(
            "Sum",
            {
                .Buffers = {
                    {
                        inputHandle,
                        EResourceAccess::ConstantBuffer | EResourceAccess::ShaderReadCompute
                    },
                    { outputHandle, EResourceAccess::ShaderWriteCompute }
                }
            },
            [&pipeline](const RenderGraphPassContext& pass)
            {
                pipeline->Bind(pass.GetCommandBuffer());
                pass.GetCommandBuffer()->Dispatch(1);
            }
        );
        builder.AddPass(
            "Overwrite",
            { .Buffers = {{ inputHandle, EResourceAccess::TransferDst }} },
            fill(5)
        );
        builder.MarkOutput(inputHandle);
        builder.MarkOutput(outputHandle);

        const auto graph = std::move(builder).Build();
        ASSERT_TRUE(graph);

        const auto cmd = context->GetPrimaryCommandBuffer();
        cmd->Begin();
        graph->Execute(cmd);
        input->Barrier(cmd, EPipelineStage::Transfer, EPipelineAccess::TransferRead);
        output->Barrier(cmd, EPipelineStage::Transfer, EPipelineAccess::TransferRead);
        input->Copy(cmd, inputReadback);
        output->Copy(cmd, outputReadback);
        MakeCopiesVisibleToHost(cmd);
        cmd->Flush();

        EXPECT_EQ(ReadFirstValue(outputReadback), 42u);
        EXPECT_EQ(ReadFirstValue(inputReadback), 5u);
    };
    ASSERT_TRUE(context->RunRenderTaskAndWait(run));
    EXPECT_EQ(errors.Get(), std::vector<std::string>{});

    if (!ReportsMissingBarriers(context))
        GTEST_SKIP() << "Requires Vulkan synchronization validation to check the barriers.";
}

TEST(VulkanRenderGraphTest, KeepsPlannedReadsAfterABarrierInsideAPass)
{
    const auto context = VulkanTestContext::Get().GetGraphicsContext();
    ValidationErrors errors(*context);
    const auto run = [context]
    {
        ShaderLoader loader(context);
        const auto shader = loader.LoadShader(
            ELIXIR_TEST_SHADER_DIR,
            "BufferBindings",
            EShaderStage::Compute
        );
        ASSERT_TRUE(shader);
        const auto pipeline = ComputePipeline::Create(context, { .Shader = shader });
        ASSERT_TRUE(pipeline);

        const std::array<uint32_t, 4> values{ 21, 21, 21, 21 };
        const SBufferCreateInfo inputInfo{
            .Buffer = SBuffer(values.data(), sizeof(values)),
            .Usage = EBufferUsage::UniformBuffer |
                EBufferUsage::StorageBuffer |
                EBufferUsage::TransferSrc |
                EBufferUsage::TransferDst,
            .AllocationInfo = { .PreferredFlags = EMemoryProperty::DeviceLocal }
        };
        const auto input = Buffer::Create(context, inputInfo);
        const Ref<Buffer> output = StorageBuffer::Create(context, sizeof(uint32_t));
        const auto inputReadback = CreateReadback(context, sizeof(values));
        const auto outputReadback = CreateReadback(context, sizeof(uint32_t));
        ASSERT_TRUE(input && output);

        shader->BindConstantBuffer("constants", input);
        shader->BindStorageBuffer("inputValues", input);
        shader->BindStorageBuffer("outputValues", output);

        RenderGraphBuilder builder(*context);
        const auto inputHandle = builder.RegisterExternalBuffer("Input", input);
        const auto outputHandle = builder.RegisterExternalBuffer("Output", output);
        const Ref<Buffer> copy = inputReadback;
        const auto copyHandle = builder.RegisterExternalBuffer("Copy", copy);

        // One barrier before this pass also covers the compute reads of the next pass.
        builder.AddPass(
            "Copy",
            {
                .Buffers = {
                    { inputHandle, EResourceAccess::TransferSrc },
                    { copyHandle, EResourceAccess::TransferDst }
                }
            },
            [&](const RenderGraphPassContext& pass)
            {
                const auto& cmd = pass.GetCommandBuffer();
                input->Barrier(cmd, EPipelineStage::Transfer, EPipelineAccess::TransferRead);
                input->Copy(cmd, inputReadback);
            }
        );
        builder.AddPass(
            "Sum",
            {
                .Buffers = {
                    {
                        inputHandle,
                        EResourceAccess::ConstantBuffer | EResourceAccess::ShaderReadCompute
                    },
                    { outputHandle, EResourceAccess::ShaderWriteCompute }
                }
            },
            [&pipeline](const RenderGraphPassContext& pass)
            {
                pipeline->Bind(pass.GetCommandBuffer());
                pass.GetCommandBuffer()->Dispatch(1);
            }
        );
        builder.MarkOutput(copyHandle);
        builder.MarkOutput(outputHandle);

        const auto graph = std::move(builder).Build();
        ASSERT_TRUE(graph);

        const auto cmd = context->GetPrimaryCommandBuffer();
        cmd->Begin();
        graph->Execute(cmd);
        input->Barrier(cmd, EPipelineStage::Transfer, EPipelineAccess::TransferWrite);
        input->Fill(cmd, 5);
        output->Barrier(cmd, EPipelineStage::Transfer, EPipelineAccess::TransferRead);
        output->Copy(cmd, outputReadback);
        MakeCopiesVisibleToHost(cmd);
        cmd->Flush();

        EXPECT_EQ(ReadFirstValue(inputReadback), 21u);
        EXPECT_EQ(ReadFirstValue(outputReadback), 42u);
    };
    ASSERT_TRUE(context->RunRenderTaskAndWait(run));
    EXPECT_EQ(errors.Get(), std::vector<std::string>{});

    if (!ReportsMissingBarriers(context))
        GTEST_SKIP() << "Requires Vulkan synchronization validation to check the barriers.";
}

TEST(VulkanRenderGraphTest, SynchronizesARenderTargetWithACopy)
{
    const auto context = VulkanTestContext::Get().GetGraphicsContext();
    ValidationErrors errors(*context);
    const auto run = [context]
    {
        ShaderLoader loader(context);
        const auto shader = loader.LoadShader(ELIXIR_TEST_SHADER_DIR, "VertexOffsets");
        ASSERT_TRUE(shader);

        const auto pipeline = CreateFillPipeline(context, shader);
        ASSERT_TRUE(pipeline);

        const std::array<float, 4> color{ 1, 0, 0, 1 };
        const Ref<VertexBuffer> vertices = VertexBuffer::Create(
            context,
            sizeof(color),
            color.data()
        );
        const auto image = Image::Create(context, {
            .Width = 1,
            .Height = 1,
            .Type = EImageType::_2D,
            .Format = EImageFormat::R8G8B8A8_UNORM,
            .Usage = EImageUsage::RenderTarget | EImageUsage::TransferSrc,
            .InitialLayout = EImageLayout::General
        });
        const Ref<Buffer> readback = CreateReadback(context, sizeof(uint32_t));
        ASSERT_TRUE(vertices && image);

        RenderGraphBuilder builder(*context);
        const auto vertexHandle = builder.RegisterExternalBuffer("Vertices", vertices);
        const auto imageHandle = builder.RegisterExternalImage("Image", image);
        const auto readbackHandle = builder.RegisterExternalBuffer("Readback", readback);

        builder.AddPass(
            "Draw",
            {
                .Buffers = {{ vertexHandle, EResourceAccess::VertexBuffer }},
                .RenderTargets = {{ imageHandle, ELoadAction::NoAction }}
            },
            [&](const RenderGraphPassContext& pass)
            {
                const auto& cmd = pass.GetCommandBuffer();
                pipeline->Bind(cmd);
                vertices->Bind(cmd);
                cmd->Draw(3);
            }
        );
        AddCopyPass(builder, imageHandle, readbackHandle);
        builder.MarkOutput(readbackHandle);

        const auto graph = std::move(builder).Build();
        ASSERT_TRUE(graph);

        const auto cmd = context->GetPrimaryCommandBuffer();
        cmd->Begin();
        graph->Execute(cmd);
        MakeCopiesVisibleToHost(cmd);
        cmd->Flush();

        EXPECT_EQ(image->GetLayout(), EImageLayout::General);
        const auto staging = std::static_pointer_cast<StagingBuffer>(readback);
        EXPECT_EQ(ReadFirstValue(staging), 0xff0000ffu);
    };
    ASSERT_TRUE(context->RunRenderTaskAndWait(run));
    EXPECT_EQ(errors.Get(), std::vector<std::string>{});

    if (!ReportsMissingBarriers(context))
        GTEST_SKIP() << "Requires Vulkan synchronization validation to check the barriers.";
}

TEST(VulkanRenderGraphTest, ClearsAndLoadsARenderTarget)
{
    const auto context = VulkanTestContext::Get().GetGraphicsContext();
    ValidationErrors errors(*context);
    const auto run = [context]
    {
        const auto image = Image::Create(context, {
            .Width = 1,
            .Height = 1,
            .Format = EImageFormat::R8G8B8A8_UNORM,
            .Usage = EImageUsage::RenderTarget | EImageUsage::TransferSrc,
            .InitialLayout = EImageLayout::General
        });
        const auto readback = CreateReadback(context, sizeof(uint32_t));
        ASSERT_TRUE(image);

        RenderGraphBuilder builder(*context);
        const auto imageHandle = builder.RegisterExternalImage(
            "Image",
            image,
            ERGInitialContents::None
        );
        const auto readbackHandle = builder.RegisterExternalBuffer("Readback", readback);

        const glm::vec4 color(0.0f, 1.0f, 0.0f, 1.0f);
        const auto drawNothing = [](const RenderGraphPassContext&) {};
        builder.AddPass(
            "Clear",
            { .RenderTargets = {{ imageHandle, ELoadAction::Clear, color }} },
            drawNothing
        );
        builder.AddPass(
            "Load",
            { .RenderTargets = {{ imageHandle, ELoadAction::Load }} },
            drawNothing
        );
        AddCopyPass(builder, imageHandle, readbackHandle);
        builder.MarkOutput(readbackHandle);

        const auto graph = std::move(builder).Build();
        ASSERT_TRUE(graph);

        const auto cmd = context->GetPrimaryCommandBuffer();
        cmd->Begin();
        graph->Execute(cmd);
        MakeCopiesVisibleToHost(cmd);
        cmd->Flush();

        EXPECT_EQ(ReadFirstValue(readback), 0xff00ff00u);
    };
    ASSERT_TRUE(context->RunRenderTaskAndWait(run));
    EXPECT_EQ(errors.Get(), std::vector<std::string>{});

    if (!ReportsMissingBarriers(context))
        GTEST_SKIP() << "Requires Vulkan synchronization validation to check the barriers.";
}

TEST(VulkanRenderGraphTest, WritesSeveralRenderTargetsAndSamplesThemInALaterPass)
{
    const auto context = VulkanTestContext::Get().GetGraphicsContext();
    ValidationErrors errors(*context);
    const auto run = [context]
    {
        constexpr auto colorFormat = EImageFormat::R8G8B8A8_UNORM;
        constexpr auto floatFormat = EImageFormat::R16G16B16A16_SFLOAT;

        ShaderLoader loader(context);
        const auto writer = loader.LoadShader(ELIXIR_TEST_SHADER_DIR, "MultipleRenderTargets");
        const auto reader = loader.LoadShader(ELIXIR_TEST_SHADER_DIR, "CombineRenderTargets");
        ASSERT_TRUE(writer && reader);

        const auto writePipeline = CreateFullscreenPipeline(
            context,
            writer,
            { colorFormat, floatFormat }
        );
        const auto readPipeline = CreateFullscreenPipeline(context, reader, { colorFormat });
        const auto readback = CreateReadback(context, sizeof(uint32_t));
        ASSERT_TRUE(writePipeline && readPipeline);

        RenderGraphBuilder builder(*context);
        const auto readbackHandle = builder.RegisterExternalBuffer("Readback", readback);
        const Extent3D extent{ 1, 1, 1 };
        const auto first = builder.CreateImage("First", { extent, colorFormat });
        const auto second = builder.CreateImage("Second", { extent, floatFormat });
        const auto output = builder.CreateImage("Output", { extent, colorFormat });

        constexpr auto noAction = ELoadAction::NoAction;
        constexpr auto read = EResourceAccess::ShaderReadGraphics;
        builder.AddPass(
            "Write",
            { .RenderTargets = {{ first, noAction }, { second, noAction }} },
            [&](const RenderGraphPassContext& pass)
            {
                writePipeline->Bind(pass.GetCommandBuffer());
                pass.GetCommandBuffer()->Draw(3);
            }
        );
        builder.AddPass(
            "Combine",
            {
                .Images = {{ first, read }, { second, read }},
                .RenderTargets = {{ output, noAction }}
            },
            [&](const RenderGraphPassContext& pass)
            {
                reader->BindImage("firstTarget", pass.GetImage(first));
                reader->BindImage("secondTarget", pass.GetImage(second));
                readPipeline->Bind(pass.GetCommandBuffer());
                pass.GetCommandBuffer()->Draw(3);
            }
        );
        AddCopyPass(builder, output, readbackHandle);
        builder.MarkOutput(readbackHandle);

        const auto graph = std::move(builder).Build();
        ASSERT_TRUE(graph);

        const auto cmd = context->GetPrimaryCommandBuffer();
        cmd->Begin();
        graph->Execute(cmd);
        MakeCopiesVisibleToHost(cmd);
        cmd->Flush();

        // Red comes from the first target, and green from the second.
        EXPECT_EQ(ReadFirstValue(readback), 0xff00ffffu);
    };
    ASSERT_TRUE(context->RunRenderTaskAndWait(run));
    EXPECT_EQ(errors.Get(), std::vector<std::string>{});

    if (!ReportsMissingBarriers(context))
        GTEST_SKIP() << "Requires Vulkan synchronization validation to check the barriers.";
}

TEST(VulkanRenderGraphTest, TestsAndSamplesReadOnlyDepthInOnePass)
{
    const auto context = VulkanTestContext::Get().GetGraphicsContext();
    ValidationErrors errors(*context);
    const auto run = [context]
    {
        constexpr auto colorFormat = EImageFormat::R8G8B8A8_UNORM;

        // Without a pixel shader, the first pass only writes depth.
        ShaderLoader loader(context);
        const auto depthShader = loader.LoadShader(
            ELIXIR_TEST_SHADER_DIR,
            "ReadOnlyDepth",
            EShaderStage::Vertex
        );
        const auto shader = loader.LoadShader(ELIXIR_TEST_SHADER_DIR, "ReadOnlyDepth");
        ASSERT_TRUE(depthShader && shader);

        const auto depthPipeline = CreateDepthPipeline(context, depthShader, true, {});
        const auto pipeline = CreateDepthPipeline(context, shader, false, { colorFormat });
        const auto readback = CreateReadback(context, sizeof(uint32_t));
        ASSERT_TRUE(depthPipeline && pipeline);

        RenderGraphBuilder builder(*context);
        const auto readbackHandle = builder.RegisterExternalBuffer("Readback", readback);
        const Extent3D extent{ 1, 1, 1 };
        const auto depth = builder.CreateImage("Depth", { extent, EImageFormat::D32_SFLOAT });
        const auto output = builder.CreateImage("Output", { extent, colorFormat });

        // The first triangle has a depth of 0.75.
        const auto drawDepth = [&](const RenderGraphPassContext& pass)
        {
            depthPipeline->Bind(pass.GetCommandBuffer());
            pass.GetCommandBuffer()->Draw(3);
        };
        builder.AddPass(
            "Write Depth",
            { .DepthStencil = SRGDepthStencil{ depth, ELoadAction::Clear } },
            drawDepth
        );
        builder.AddPass(
            "Test and Sample",
            {
                .Images = {{ depth, EResourceAccess::ShaderReadGraphics }},
                .RenderTargets = {{ output, ELoadAction::Clear }},
                .DepthStencil = SRGDepthStencil{
                    .Image = depth,
                    .Access = EDepthStencilAccess::Read
                }
            },
            [&](const RenderGraphPassContext& pass)
            {
                shader->BindImage("depthTexture", pass.GetImage(depth));
                pipeline->Bind(pass.GetCommandBuffer());

                // The second triangle has a depth of 0.5, so the test must reject it.
                pass.GetCommandBuffer()->Draw(3, 2);
            }
        );
        builder.AddPass(
            "Write Depth Again",
            { .DepthStencil = SRGDepthStencil{ depth } },
            drawDepth,
            ERGPassFlags::NeverCull
        );
        AddCopyPass(builder, output, readbackHandle);
        builder.MarkOutput(readbackHandle);

        const auto graph = std::move(builder).Build();
        ASSERT_TRUE(graph);

        const auto cmd = context->GetPrimaryCommandBuffer();
        cmd->Begin();
        graph->Execute(cmd);
        MakeCopiesVisibleToHost(cmd);
        cmd->Flush();

        // Red is the sampled depth. Green is one only where the second triangle was drawn.
        EXPECT_EQ(ReadFirstValue(readback), 0xff0000bfu);
    };
    ASSERT_TRUE(context->RunRenderTaskAndWait(run));
    EXPECT_EQ(errors.Get(), std::vector<std::string>{});

    if (!ReportsMissingBarriers(context))
        GTEST_SKIP() << "Requires Vulkan synchronization validation to check the barriers.";
}

TEST(VulkanRenderGraphTest, ClearsDepthAndStencilTogether)
{
    const auto context = VulkanTestContext::Get().GetGraphicsContext();
    ValidationErrors errors(*context);
    const auto run = [context]
    {
        ShaderLoader loader(context);
        const auto shader = loader.LoadShader(ELIXIR_TEST_SHADER_DIR, "VertexOffsets");
        ASSERT_TRUE(shader);
        const auto pipeline = CreateFillPipeline(
            context,
            shader,
            EDepthStencilImageFormat::D32_SFLOAT_S8_UINT
        );
        ASSERT_TRUE(pipeline);

        const std::array<float, 4> red{ 1, 0, 0, 1 };
        const Ref<VertexBuffer> vertices = VertexBuffer::Create(
            context,
            sizeof(red),
            red.data()
        );
        const auto color = Image::Create(context, {
            .Width = 1,
            .Height = 1,
            .Type = EImageType::_2D,
            .Format = EImageFormat::R8G8B8A8_UNORM,
            .Usage = EImageUsage::RenderTarget,
            .InitialLayout = EImageLayout::General
        });
        const auto depth = Image::Create(context, {
            .Width = 1,
            .Height = 1,
            .Type = EImageType::_2D,
            .Format = EImageFormat::D32_SFLOAT_S8_UINT,
            .Usage = EImageUsage::DepthStencil |
                EImageUsage::TransferSrc | EImageUsage::TransferDst,
            .InitialLayout = EImageLayout::General
        });
        const auto depthReadback = CreateReadback(context, sizeof(uint32_t));
        const auto stencilReadback = CreateReadback(context, sizeof(uint32_t));
        ASSERT_TRUE(vertices && color && depth);

        // Start with other values, so the test notices when the clear skips an aspect.
        const auto cmd = context->GetPrimaryCommandBuffer();
        cmd->Begin();
        constexpr VkClearDepthStencilValue initial{ 0.75f, 7 };
        constexpr VkImageSubresourceRange range{
            VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT, 0, 1, 0, 1
        };
        depth->Barrier(cmd.get());
        vkCmdClearDepthStencilImage(
            static_cast<const VulkanCommandBuffer*>(cmd.get())->GetVulkanCommandBuffer(),
            TryToGetVulkanImageHandle(depth.get()),
            VK_IMAGE_LAYOUT_GENERAL,
            &initial,
            1,
            &range
        );

        RenderGraphBuilder builder(*context);
        const auto vertexHandle = builder.RegisterExternalBuffer("Vertices", vertices);
        const auto colorHandle = builder.RegisterExternalImage("Color", color);
        const auto depthHandle = builder.RegisterExternalImage("Depth", depth);
        const auto depthCopy = builder.RegisterExternalBuffer("Depth Copy", depthReadback);
        const auto stencilCopy = builder.RegisterExternalBuffer(
            "Stencil Copy",
            stencilReadback
        );

        builder.AddPass(
            "Draw",
            {
                .Buffers = {{ vertexHandle, EResourceAccess::VertexBuffer }},
                .RenderTargets = {{ colorHandle, ELoadAction::NoAction }},
                .DepthStencil = SRGDepthStencil{
                    depthHandle,
                    ELoadAction::Clear,
                    0.25f
                }
            },
            [&](const RenderGraphPassContext& pass)
            {
                const auto& commands = pass.GetCommandBuffer();
                pipeline->Bind(commands);
                vertices->Bind(commands);
                commands->Draw(3);
            }
        );
        AddCopyPass(builder, depthHandle, depthCopy, VK_IMAGE_ASPECT_DEPTH_BIT);
        AddCopyPass(builder, depthHandle, stencilCopy, VK_IMAGE_ASPECT_STENCIL_BIT);
        builder.MarkOutput(depthCopy);
        builder.MarkOutput(stencilCopy);

        const auto graph = std::move(builder).Build();
        ASSERT_TRUE(graph);

        graph->Execute(cmd);
        MakeCopiesVisibleToHost(cmd);
        cmd->Flush();

        EXPECT_EQ(std::bit_cast<float>(ReadFirstValue(depthReadback)), 0.25f);

        // Stencil copies write one byte per pixel.
        EXPECT_EQ(ReadFirstValue(stencilReadback) & 0xff, 0u);
    };
    ASSERT_TRUE(context->RunRenderTaskAndWait(run));
    EXPECT_EQ(errors.Get(), std::vector<std::string>{});
}

TEST(VulkanRenderGraphTest, SynchronizesGraphsThatShareACreatedImage)
{
    const auto context = VulkanTestContext::Get().GetGraphicsContext();
    ValidationErrors errors(*context);
    const auto run = [context]
    {
        std::array<Ref<Image>, 2> images;
        const std::array readbacks{
            CreateReadback(context, sizeof(uint32_t)),
            CreateReadback(context, sizeof(uint32_t))
        };
        const std::array colors{ glm::vec4(1, 0, 0, 1), glm::vec4(0, 1, 0, 1) };

        const auto cmd = context->GetPrimaryCommandBuffer();
        cmd->Begin();

        for (size_t index = 0; index < readbacks.size(); ++index)
        {
            RenderGraphBuilder builder(*context);
            const auto readback = builder.RegisterExternalBuffer("Readback", readbacks[index]);
            const auto color = builder.CreateImage("Color", {
                .Extent = { 1, 1, 1 },
                .Format = EImageFormat::R8G8B8A8_UNORM
            });
            const auto depth = builder.CreateImage("Depth", {
                .Extent = { 1, 1, 1 },
                .Format = EImageFormat::D32_SFLOAT
            });

            builder.AddPass(
                "Clear",
                {
                    .RenderTargets = {{
                        color,
                        ELoadAction::Clear,
                        colors[index]
                    }},
                    .DepthStencil = SRGDepthStencil{ depth, ELoadAction::Clear }
                },
                [&images, index, color, depth](const RenderGraphPassContext& pass)
                {
                    images[index] = pass.GetImage(color);
                    EXPECT_EQ(pass.GetImage(color)->GetLayout(), EImageLayout::General);
                    EXPECT_EQ(pass.GetImage(depth)->GetLayout(), EImageLayout::General);
                }
            );
            AddCopyPass(builder, color, readback);
            builder.MarkOutput(readback);

            const auto graph = std::move(builder).Build();
            ASSERT_TRUE(graph);
            graph->Execute(cmd);
        }

        // The second graph uses the images of the first one in the same command buffer.
        ASSERT_TRUE(images[0]);
        EXPECT_EQ(images[0], images[1]);

        MakeCopiesVisibleToHost(cmd);
        cmd->Flush();

        EXPECT_EQ(ReadFirstValue(readbacks[0]), 0xff0000ffu);
        EXPECT_EQ(ReadFirstValue(readbacks[1]), 0xff00ff00u);
    };
    ASSERT_TRUE(context->RunRenderTaskAndWait(run));
    EXPECT_EQ(errors.Get(), std::vector<std::string>{});

    if (!ReportsMissingBarriers(context))
        GTEST_SKIP() << "Requires Vulkan synchronization validation to check the barriers.";
}

TEST(VulkanRenderGraphTest, SynchronizesGraphsThatShareCreatedBuffers)
{
    const auto context = VulkanTestContext::Get().GetGraphicsContext();
    ValidationErrors errors(*context);
    const auto run = [context]
    {
        ShaderLoader loader(context);
        const auto shader = loader.LoadShader(
            ELIXIR_TEST_SHADER_DIR,
            "BufferBindings",
            EShaderStage::Compute
        );
        ASSERT_TRUE(shader);
        const auto pipeline = ComputePipeline::Create(context, { .Shader = shader });
        ASSERT_TRUE(pipeline);

        std::array<Ref<Buffer>, 2> buffers;
        const std::array readbacks{
            CreateReadback(context, sizeof(uint32_t)),
            CreateReadback(context, sizeof(uint32_t))
        };
        constexpr std::array values{ 21u, 5u };

        const auto cmd = context->GetPrimaryCommandBuffer();
        cmd->Begin();

        for (size_t index = 0; index < readbacks.size(); ++index)
        {
            RenderGraphBuilder builder(*context);
            const auto readback = builder.RegisterExternalBuffer("Readback", readbacks[index]);
            const auto input = builder.CreateBuffer("Input", { 4 * sizeof(uint32_t) });
            const auto output = builder.CreateBuffer("Output", { sizeof(uint32_t) });

            builder.AddPass(
                "Fill",
                { .Buffers = {{ input, EResourceAccess::TransferDst }} },
                [&buffers, &values, index, input](const RenderGraphPassContext& pass)
                {
                    buffers[index] = pass.GetBuffer(input);
                    buffers[index]->Fill(pass.GetCommandBuffer(), values[index]);
                }
            );
            builder.AddPass(
                "Sum",
                {
                    .Buffers = {
                        {
                            input,
                            EResourceAccess::ConstantBuffer |
                                EResourceAccess::ShaderReadCompute
                        },
                        { output, EResourceAccess::ShaderWriteCompute }
                    }
                },
                [&shader, &pipeline, input, output](const RenderGraphPassContext& pass)
                {
                    shader->BindConstantBuffer("constants", pass.GetBuffer(input));
                    shader->BindStorageBuffer("inputValues", pass.GetBuffer(input));
                    shader->BindStorageBuffer("outputValues", pass.GetBuffer(output));
                    pipeline->Bind(pass.GetCommandBuffer());
                    pass.GetCommandBuffer()->Dispatch(1);
                }
            );
            builder.AddPass(
                "Copy",
                {
                    .Buffers = {
                        { output, EResourceAccess::TransferSrc },
                        { readback, EResourceAccess::TransferDst }
                    }
                },
                [output, readback](const RenderGraphPassContext& pass)
                {
                    const auto source = pass.GetBuffer(output);
                    source->Copy(pass.GetCommandBuffer(), pass.GetBuffer(readback));
                }
            );
            builder.MarkOutput(readback);

            const auto graph = std::move(builder).Build();
            ASSERT_TRUE(graph);
            graph->Execute(cmd);
        }

        // The second graph uses the buffers of the first one in the same command buffer.
        ASSERT_TRUE(buffers[0]);
        EXPECT_EQ(buffers[0], buffers[1]);

        MakeCopiesVisibleToHost(cmd);
        cmd->Flush();

        EXPECT_EQ(ReadFirstValue(readbacks[0]), 42u);
        EXPECT_EQ(ReadFirstValue(readbacks[1]), 10u);
    };
    ASSERT_TRUE(context->RunRenderTaskAndWait(run));
    EXPECT_EQ(errors.Get(), std::vector<std::string>{});

    if (!ReportsMissingBarriers(context))
        GTEST_SKIP() << "Requires Vulkan synchronization validation to check the barriers.";
}
