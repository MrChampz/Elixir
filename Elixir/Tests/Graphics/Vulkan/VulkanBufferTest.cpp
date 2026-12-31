#include <atomic>
#include <future>
#include <thread>

#include <gtest/gtest.h>
using namespace testing;

#include <Engine/Core/Executor/Executor.h>
#include <Engine/Graphics/CommandBuffer.h>
#include <Engine/Graphics/Shader/ShaderLoader.h>
#include <Engine/Graphics/Pipeline/Pipeline.h>
#include <Graphics/Vulkan/VulkanBuffer.h>
#include <Graphics/Vulkan/VulkanCommandBuffer.h>
#include <Graphics/Vulkan/VulkanImage.h>
#include <Engine/Graphics/Pipeline/PipelineBuilder.h>

#include "HostReadback.h"
#include "ValidationErrors.h"
#include "VulkanTestContext.h"

using namespace Elixir::Vulkan;

class VulkanBufferTest : public Test
{
  protected:
    static void SetUpTestSuite()
    {
        Context = VulkanTestContext::Get().GetGraphicsContext();
    }

    static VulkanGraphicsContext* Context;
};

VulkanGraphicsContext* VulkanBufferTest::Context = nullptr;

TEST_F(VulkanBufferTest, DefaultCopyRetainsItsRegionUntilCommandsAreRecorded)
{
    auto copy = []
    {
        std::array<uint32_t, 32> expected{};
        for (uint32_t i = 0; i < expected.size(); ++i)
            expected[i] = i * 17 + 3;
        const auto source = StagingBuffer::Create(Context, sizeof(expected), expected.data());
        auto info = StagingBuffer::CreateBufferInfo(sizeof(expected), nullptr);
        info.Usage = EBufferUsage::TransferDst;
        const Ref<StagingBuffer> destination = CreateRef<VulkanStagingBuffer>(Context, info);
        ASSERT_TRUE(source && destination);
        const auto cmd = Context->GetPrimaryCommandBuffer();
        cmd->Begin();
        source->Copy(cmd.get(), destination.get());
        cmd->Flush();
        const auto* values = static_cast<const uint32_t*>(destination->Map());
        ASSERT_NE(values, nullptr);
        for (size_t i = 0; i < expected.size(); ++i)
            EXPECT_EQ(values[i], expected[i]);
        destination->Unmap();
    };
    const auto completed = Context->RunRenderTaskAndWait(copy);
    ASSERT_TRUE(completed);
}

TEST_F(VulkanBufferTest, DefaultCopyRegionPreservesAllBytes)
{
    const auto run = [&]
    {
        const std::array<uint32_t, 4> expected{ 13, 29, 0x12345678, 0xabcdef01 };
        const auto source = StagingBuffer::Create(Context, sizeof(expected), expected.data());
        auto info = StagingBuffer::CreateBufferInfo(sizeof(expected), nullptr);
        info.Usage = EBufferUsage::TransferDst;
        const Ref<StagingBuffer> target = CreateRef<VulkanStagingBuffer>(Context, info);
        const auto cmd = Context->GetPrimaryCommandBuffer();
        cmd->Begin();
        source->Copy(cmd, target);
        MakeCopiesVisibleToHost(cmd);
        cmd->Flush();
        const auto data = static_cast<const uint32_t*>(target->Map());
        ASSERT_NE(data, nullptr);
        EXPECT_TRUE(std::equal(expected.begin(), expected.end(), data));
        target->Unmap();
    };
    ASSERT_TRUE(Context->RunRenderTaskAndWait(run));
}

TEST_F(VulkanBufferTest, DefaultVertexOffsetsRenderForEveryBufferOverload)
{
    const auto run = [&]
    {
        ShaderLoader loader(Context);
        const auto shader = loader.LoadShader(ELIXIR_TEST_SHADER_DIR, "VertexOffsets");
        ASSERT_TRUE(shader);
        PipelineBuilder builder;
        builder.SetShader(shader);
        builder.SetInputTopology(EPrimitiveTopology::TriangleList);
        builder.SetPolygonMode(EPolygonMode::Fill);
        builder.SetCullMode(ECullMode::None, EFrontFace::CounterClockwise);
        builder.SetMultisamplingNone();
        builder.DisableDepthTest();
        builder.AddRenderTarget({ .Format = EImageFormat::R8G8B8A8_UNORM });
        builder.SetBufferLayout(BufferLayout({
            { { { EDataType::Float4, "Color" } }, EInputRate::Instance }
        }));
        const auto pipeline = builder.Build(Context);
        ASSERT_TRUE(pipeline);

        const std::array<float, 4> color{ 1, 0, 0, 1 };
        const auto vertex = VertexBuffer::Create(Context, sizeof(color), color.data());
        const auto dynamic = DynamicVertexBuffer::Create(Context, sizeof(color), color.data());
        const auto generic = Buffer::Create(
            Context,
            VertexBuffer::CreateBufferInfo(sizeof(color), color.data())
        );
        const SImageCreateInfo imageInfo{
            .Width = 1,
            .Height = 1,
            .Type = EImageType::_2D,
            .Format = EImageFormat::R8G8B8A8_UNORM,
            .Usage = EImageUsage::RenderTarget | EImageUsage::TransferSrc,
            .InitialLayout = EImageLayout::General
        };
        const auto image = Image::Create(Context, imageInfo);
        auto info = StagingBuffer::CreateBufferInfo(4, nullptr);
        info.Usage = EBufferUsage::TransferDst;
        const Ref<StagingBuffer> readback = CreateRef<VulkanStagingBuffer>(Context, info);

        for (int overload = 0; overload < 3; ++overload)
        {
            const auto cmd = Context->GetPrimaryCommandBuffer();
            const SRenderingInfo rendering{
                .RenderTargets = {{ image }},
                .RenderArea = { 1, 1 }
            };
            cmd->Begin();
            image->Transition(cmd, EImageLayout::General);
            cmd->BeginRendering(rendering);
            cmd->SetViewports({ { .Width = 1, .Height = 1, .MaxDepth = 1 } });
            cmd->SetScissors({ { .Extent = { 1, 1 } } });
            pipeline->Bind(cmd);
            if (overload == 0) vertex->Bind(cmd);
            else if (overload == 1) dynamic->Bind(cmd);
            else
            {
                const Buffer* buffers[] = { generic.get() };
                cmd->BindVertexBuffers(buffers);
            }
            cmd->Draw(3);
            cmd->EndRendering();
            image->Transition(cmd, EImageLayout::TransferSrc);
            VkBufferImageCopy region{};
            region.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
            region.imageExtent = { 1, 1, 1 };
            vkCmdCopyImageToBuffer(
                static_cast<VulkanCommandBuffer*>(cmd.get())->GetVulkanCommandBuffer(),
                TryToGetVulkanImageHandle(image.get()),
                VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                static_cast<const VulkanStagingBuffer*>(readback.get())->GetVulkanBuffer(),
                1,
                &region
            );
            MakeCopiesVisibleToHost(cmd);
            cmd->Flush();
            const auto pixels = static_cast<const uint8_t*>(readback->Map());
            ASSERT_NE(pixels, nullptr);
            EXPECT_EQ(pixels[0], 255) << "Buffer overload " << overload;
            EXPECT_EQ(pixels[1], 0);
            EXPECT_EQ(pixels[2], 0);
            EXPECT_EQ(pixels[3], 255);
            readback->Unmap();
        }
    };
    ASSERT_TRUE(Context->RunRenderTaskAndWait(run));
}

TEST_F(VulkanBufferTest, GenericBuffersBindAsUniformAndStorageWithoutChangingDescriptorTypes)
{
    ASSERT_TRUE(Context->RunRenderTaskAndWait([&]
    {
        ShaderLoader loader(Context);
        auto shader = loader.LoadShader(
            ELIXIR_TEST_SHADER_DIR, "BufferBindings", EShaderStage::Compute
        );
        ASSERT_TRUE(shader);
        auto pipeline = ComputePipeline::Create(Context, { .Shader = shader });
        ASSERT_TRUE(pipeline);

        std::array<uint32_t, 4> values{13, 29, 0, 0};
        auto info = VertexBuffer::CreateBufferInfo(sizeof(values), values.data());
        info.Usage |= EBufferUsage::UniformBuffer | EBufferUsage::StorageBuffer;
        const Ref<Buffer> source = VertexBuffer::Create(Context, info);
        const auto output = StorageBuffer::Create(Context, sizeof(uint32_t));
        ASSERT_TRUE(source && source->IsValid());
        ASSERT_TRUE(output && output->IsValid());

        auto readbackInfo = StagingBuffer::CreateBufferInfo(sizeof(uint32_t), nullptr);
        readbackInfo.Usage = EBufferUsage::TransferDst;
        const Ref<StagingBuffer> readback = CreateRef<VulkanStagingBuffer>(Context, readbackInfo);
        shader->BindConstantBuffer("constants", source);
        shader->BindStorageBuffer("inputValues", source);
        shader->BindStorageBuffer("outputValues", output);

        const auto dispatch = [&]
        {
            const auto cmd = Context->GetPrimaryCommandBuffer();
            cmd->Begin();
            source->Barrier(cmd, EPipelineStage::ComputeShader,
                EPipelineAccess::UniformRead | EPipelineAccess::ShaderRead);
            output->Barrier(cmd, EPipelineStage::ComputeShader, EPipelineAccess::ShaderWrite);
            pipeline->Bind(cmd);
            cmd->Dispatch(1);
            output->Barrier(cmd, EPipelineStage::Transfer, EPipelineAccess::TransferRead);
            output->Copy(cmd, readback);
            cmd->Flush();
            const auto result = *static_cast<const uint32_t*>(readback->Map());
            readback->Unmap();
            return result;
        };
        EXPECT_EQ(dispatch(), 42);

        shader->BindConstantBuffer("constants", output);
        shader->BindConstantBuffer("inputValues", source);
        shader->BindConstantBuffer("constants", nullptr);
        values[0] = 17;
        shader->SetConstantBuffer("constants", values.data(), sizeof(values));
        EXPECT_EQ(dispatch(), 42);

        const auto uniform = UniformBuffer::Create(Context, sizeof(values), values.data());
        ASSERT_TRUE(uniform && uniform->IsValid());
        shader->BindConstantBuffer("constants", uniform);
        values[0] = 23;
        shader->SetConstantBuffer("constants", values.data(), sizeof(values));
        EXPECT_EQ(dispatch(), 52);

        std::array<uint32_t, 8> oversized{};
        shader->SetConstantBuffer("constants", oversized.data(), sizeof(oversized));
        EXPECT_EQ(dispatch(), 52);

        const SBufferCreateInfo undersizedInfo{
            .Buffer = SBuffer(sizeof(uint32_t)),
            .Usage = EBufferUsage::UniformBuffer | EBufferUsage::TransferDst,
            .AllocationInfo = { .PreferredFlags = EMemoryProperty::DeviceLocal },
        };
        const auto undersized = Buffer::Create(Context, undersizedInfo);
        ASSERT_TRUE(undersized && undersized->IsValid());
        ASSERT_LT(undersized->GetSize(), sizeof(values));
        shader->BindConstantBuffer("constants", undersized);
        EXPECT_EQ(dispatch(), 52);

        shader = loader.LoadShader(ELIXIR_TEST_SHADER_DIR, "BufferBindings", EShaderStage::Compute);
        ASSERT_TRUE(shader);
        pipeline = ComputePipeline::Create(Context, { .Shader = shader });
        ASSERT_TRUE(pipeline);
        shader->BindStorageBuffer("inputValues", source);
        shader->BindStorageBuffer("outputValues", output);
        shader->SetConstantBuffer("constants", values.data(), sizeof(values));
        EXPECT_EQ(dispatch(), 52);
        values[0] = 31;
        shader->SetConstantBuffer("constants", values.data(), sizeof(values));
        EXPECT_EQ(dispatch(), 60);
    }));
}

TEST_F(VulkanBufferTest, VertexBufferSupportsExplicitStorageUsageWithoutChangingType)
{
    const auto vertex = VertexBuffer::Create(Context, 256);
    ASSERT_TRUE(vertex && vertex->IsValid());
    EXPECT_FALSE(HasAnyFlags(vertex->GetUsage(), EBufferUsage::StorageBuffer));

    auto info = VertexBuffer::CreateBufferInfo(256, nullptr);
    info.Usage |= EBufferUsage::StorageBuffer;
    const auto storageVertex = VertexBuffer::Create(Context, info);
    ASSERT_TRUE(storageVertex && storageVertex->IsValid());
    EXPECT_TRUE(HasAnyFlags(storageVertex->GetUsage(), EBufferUsage::StorageBuffer));
    EXPECT_TRUE(HasAnyFlags(storageVertex->GetUsage(), EBufferUsage::VertexBuffer));
    EXPECT_GT(storageVertex->GetAddress(), 0);

    info.Usage = EBufferUsage::StorageBuffer;
    EXPECT_FALSE(VertexBuffer::Create(Context, info));
}

TEST_F(VulkanBufferTest, VulkanBaseBuffer_IsNotConstructibleAndAssignable)
{
    EXPECT_FALSE(std::is_constructible_v<VulkanBaseBuffer<Buffer>>);
    EXPECT_FALSE(std::is_copy_constructible_v<VulkanBaseBuffer<Buffer>>);
    EXPECT_FALSE(std::is_copy_assignable_v<VulkanBaseBuffer<Buffer>>);
    EXPECT_FALSE(std::is_move_constructible_v<VulkanBaseBuffer<Buffer>>);
    EXPECT_FALSE(std::is_move_assignable_v<VulkanBaseBuffer<Buffer>>);
}

TEST_F(VulkanBufferTest, VulkanDynamicBuffer_IsNotConstructibleAndAssignable)
{
    EXPECT_FALSE(std::is_constructible_v<VulkanDynamicBuffer<StagingBuffer>>);
    EXPECT_FALSE(std::is_copy_constructible_v<VulkanDynamicBuffer<StagingBuffer>>);
    EXPECT_FALSE(std::is_copy_assignable_v<VulkanDynamicBuffer<StagingBuffer>>);
    EXPECT_FALSE(std::is_move_constructible_v<VulkanDynamicBuffer<StagingBuffer>>);
    EXPECT_FALSE(std::is_move_assignable_v<VulkanDynamicBuffer<StagingBuffer>>);
}

TEST_F(VulkanBufferTest, VulkanBuffer_CopyConstructorIsDeleted)
{
    EXPECT_FALSE(std::is_copy_constructible_v<VulkanBuffer>);
    EXPECT_FALSE(std::is_copy_assignable_v<VulkanBuffer>);
}

TEST_F(VulkanBufferTest, VulkanBuffer_MoveConstructorIsDeleted)
{
    EXPECT_FALSE(std::is_move_constructible_v<VulkanBuffer>);
    EXPECT_FALSE(std::is_move_assignable_v<VulkanBuffer>);
}

TEST_F(VulkanBufferTest, VulkanBuffer_CreationAndDestruction)
{
    SBufferCreateInfo info{};
    info.Buffer = SBuffer(256);
    info.Usage = EBufferUsage::TransferDst;
    info.AllocationInfo = {};

    const auto buffer = Buffer::Create(Context, info);

    EXPECT_EQ(buffer->GetSize(), 256);
    EXPECT_EQ(buffer->GetUsage(), EBufferUsage::TransferDst);
}

TEST_F(VulkanBufferTest, VulkanBuffer_DestroyAfterCopy)
{
    SBufferCreateInfo info{};
    info.Buffer = SBuffer(256);
    info.Usage = EBufferUsage::TransferDst;
    info.AllocationInfo = {};

    const auto staging = StagingBuffer::Create(Context, info.Buffer.Size);
    const auto target = Buffer::Create(Context, info);

    const auto uploaded = Context->Upload([&](const Ref<CommandBuffer>& cmd)
    {
        staging->Copy(cmd, target);
    });
    ASSERT_TRUE(uploaded);
}

TEST_F(VulkanBufferTest, BufferReleasedWhileRecordingOutlivesTheSubmittedFrame)
{
    const auto context = static_cast<VulkanGraphicsContext*>(Context);
    const auto createMessenger = (PFN_vkCreateDebugUtilsMessengerEXT)vkGetInstanceProcAddr(
        context->GetInstance(),
        "vkCreateDebugUtilsMessengerEXT"
    );
    const auto destroyMessenger = (PFN_vkDestroyDebugUtilsMessengerEXT)vkGetInstanceProcAddr(
        context->GetInstance(),
        "vkDestroyDebugUtilsMessengerEXT"
    );
    if (!createMessenger || !destroyMessenger)
        GTEST_SKIP() << "Requires Vulkan validation messages.";

    std::vector<std::string> errors;
    VkDebugUtilsMessengerCreateInfoEXT messengerInfo{
        VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT
    };
    messengerInfo.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
    messengerInfo.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT;
    messengerInfo.pUserData = &errors;
    messengerInfo.pfnUserCallback = [](
        VkDebugUtilsMessageSeverityFlagBitsEXT,
        VkDebugUtilsMessageTypeFlagsEXT,
        const VkDebugUtilsMessengerCallbackDataEXT* data,
        void* userData
    ) -> VkBool32
    {
        static_cast<std::vector<std::string>*>(userData)->emplace_back(data->pMessage);
        return VK_FALSE;
    };

    VkDebugUtilsMessengerEXT messenger = VK_NULL_HANDLE;
    ASSERT_EQ(
        createMessenger(context->GetInstance(), &messengerInfo, nullptr, &messenger),
        VK_SUCCESS
    );

    uint32_t recorded = 0;
    for (uint32_t frame = 0; frame < GraphicsContext::FRAMES + 1; ++frame)
    {
        Context->RenderFrame([&recorded]()
        {
            SBufferCreateInfo info{};
            info.Buffer = SBuffer(256);
            info.Usage = EBufferUsage::TransferDst;

            const auto buffer = Buffer::Create(Context, info);
            buffer->Fill(Context->GetFrameCommandBuffer(), 7);
            ++recorded;
        });
    }

    const auto completed = Context->RunRenderTaskAndWait([]()
    {
        Context->WaitForSubmittedFrames();
    });
    destroyMessenger(context->GetInstance(), messenger, nullptr);

    ASSERT_TRUE(completed);
    EXPECT_GT(recorded, 0u);
    for (const auto& error : errors)
        ADD_FAILURE() << error;
}

TEST_F(VulkanBufferTest, FrameCommandBufferIsOnlyAvailableWhileAFrameRecords)
{
    // The swapchain can skip a frame, so record more than one.
    uint32_t recorded = 0;
    for (uint32_t frame = 0; frame < GraphicsContext::FRAMES + 1; ++frame)
    {
        Context->RenderFrame([&]()
        {
            EXPECT_TRUE(Context->GetFrameCommandBuffer());
            ++recorded;
        });
    }

    const auto completed = Context->RunRenderTaskAndWait([]()
    {
        Context->WaitForSubmittedFrames();
        EXPECT_FALSE(Context->GetFrameCommandBuffer());
    });
    ASSERT_TRUE(completed);
    EXPECT_GT(recorded, 0u);
}

TEST_F(VulkanBufferTest, SecondaryCommandBuffersOfOtherThreadsRunInTheRequestedOrder)
{
    SBufferCreateInfo info{};
    info.Buffer = SBuffer(sizeof(uint32_t));
    info.Usage = EBufferUsage::TransferSrc | EBufferUsage::TransferDst;
    const auto buffer = Buffer::Create(Context, info);

    auto readbackInfo = StagingBuffer::CreateBufferInfo(sizeof(uint32_t), nullptr);
    readbackInfo.Usage = EBufferUsage::TransferDst;
    const Ref<StagingBuffer> readback = CreateRef<VulkanStagingBuffer>(Context, readbackInfo);

    const auto recordFill = [&](const uint32_t value)
    {
        auto cmd = Context->GetSecondaryCommandBuffer();
        EXPECT_TRUE(cmd->IsSecondary());
        cmd->Begin();
        buffer->Barrier(cmd.get(), EPipelineStage::Transfer, EPipelineAccess::TransferWrite);
        buffer->Fill(cmd, value);
        cmd->End();
        return cmd;
    };

    // The swapchain can skip a frame, so record more than one. Each frame fills its own
    // value, so a copy that runs too early cannot read the expected one.
    constexpr uint32_t firstValue = 100;
    uint32_t recorded = 0;
    for (uint32_t frame = 0; frame < GraphicsContext::FRAMES + 1; ++frame)
    {
        Context->RenderFrame([&]()
        {
            std::array<Ref<CommandBuffer>, 2> fills;
            std::thread first([&] { fills[0] = recordFill(9); });
            first.join();
            std::thread second([&] { fills[1] = recordFill(firstValue + recorded); });
            second.join();

            const auto cmd = Context->GetFrameCommandBuffer();
            ASSERT_TRUE(cmd);
            EXPECT_TRUE(cmd->IsPrimary());
            cmd->ExecuteCommands(fills);

            // The copy reads the value of this frame only when both fills already ran.
            buffer->Barrier(
                cmd.get(),
                EPipelineStage::Transfer,
                EPipelineAccess::TransferRead
            );
            readback->Barrier(
                cmd.get(),
                EPipelineStage::Transfer,
                EPipelineAccess::TransferWrite
            );
            buffer->Copy(cmd, readback);
            MakeCopiesVisibleToHost(cmd);
            ++recorded;
        });
    }

    const auto completed = Context->RunRenderTaskAndWait([]()
    {
        Context->WaitForSubmittedFrames();
    });
    ASSERT_TRUE(completed);
    ASSERT_GT(recorded, 0u);

    const auto* value = static_cast<const uint32_t*>(readback->Map());
    ASSERT_NE(value, nullptr);
    EXPECT_EQ(*value, firstValue + recorded - 1);
    readback->Unmap();
}

TEST_F(VulkanBufferTest, ExecutedSecondaryCommandBuffersAreReused)
{
    // Keep every command buffer alive, so an address never belongs to two of them.
    std::set<Ref<CommandBuffer>> used;
    uint32_t recorded = 0;
    for (uint32_t frame = 0; frame < GraphicsContext::FRAMES * 3; ++frame)
    {
        Context->RenderFrame([&]()
        {
            const auto cmd = Context->GetSecondaryCommandBuffer();
            EXPECT_TRUE(cmd->IsSecondary());
            cmd->Begin();
            cmd->End();
            Context->GetFrameCommandBuffer()->ExecuteCommands({ &cmd, 1 });

            used.insert(cmd);
            ++recorded;
        });
    }

    const auto completed = Context->RunRenderTaskAndWait([]()
    {
        Context->WaitForSubmittedFrames();
    });
    ASSERT_TRUE(completed);
    ASSERT_GT(recorded, GraphicsContext::FRAMES);
    EXPECT_LE(used.size(), GraphicsContext::FRAMES);
}

TEST_F(VulkanBufferTest, ExecuteCommandsRejectsInvalidCommandBuffers)
{
    ValidationErrors errors(*Context);
    if (!errors.IsAvailable())
        GTEST_SKIP() << "Requires Vulkan validation messages.";

    SBufferCreateInfo info{};
    info.Buffer = SBuffer(sizeof(uint32_t));
    info.Usage = EBufferUsage::TransferSrc | EBufferUsage::TransferDst;
    const auto buffer = Buffer::Create(Context, info);

    auto readbackInfo = StagingBuffer::CreateBufferInfo(sizeof(uint32_t), nullptr);
    readbackInfo.Usage = EBufferUsage::TransferDst;
    const Ref<StagingBuffer> readback = CreateRef<VulkanStagingBuffer>(Context, readbackInfo);

    // The swapchain can skip a frame, so record more than one. Each frame uses two values.
    constexpr uint32_t firstValue = 100;
    uint32_t recorded = 0;
    for (uint32_t frame = 0; frame < GraphicsContext::FRAMES + 1; ++frame)
    {
        Context->RenderFrame([&]()
        {
            const auto cmd = Context->GetFrameCommandBuffer();
            ASSERT_TRUE(cmd);

            const auto fill = [&](const Ref<CommandBuffer>& target, const uint32_t value)
            {
                buffer->Barrier(
                    target.get(),
                    EPipelineStage::Transfer,
                    EPipelineAccess::TransferWrite
                );
                buffer->Fill(target, value);
            };

            fill(cmd, firstValue + recorded * 2 + 1);

            const Ref<CommandBuffer> missing;
            cmd->ExecuteCommands({ &missing, 1 });
            cmd->ExecuteCommands({ &cmd, 1 });

            // It has no commands yet, and ending it without beginning it changes nothing.
            const auto secondary = Context->GetSecondaryCommandBuffer();
            cmd->ExecuteCommands({ &secondary, 1 });
            secondary->End();
            cmd->ExecuteCommands({ &secondary, 1 });

            secondary->Begin();
            fill(secondary, firstValue + recorded * 2);
            cmd->ExecuteCommands({ &secondary, 1 });
            secondary->End();

            secondary->ExecuteCommands({ &secondary, 1 });
            const std::array repeated{ secondary, secondary };
            cmd->ExecuteCommands(repeated);

            // The rejected calls must not prevent this one, which replaces the first fill.
            cmd->ExecuteCommands({ &secondary, 1 });
            cmd->ExecuteCommands({ &secondary, 1 });

            buffer->Barrier(
                cmd.get(),
                EPipelineStage::Transfer,
                EPipelineAccess::TransferRead
            );
            readback->Barrier(
                cmd.get(),
                EPipelineStage::Transfer,
                EPipelineAccess::TransferWrite
            );
            buffer->Copy(cmd, readback);
            MakeCopiesVisibleToHost(cmd);
            ++recorded;
        });
    }

    const auto completed = Context->RunRenderTaskAndWait([]()
    {
        Context->WaitForSubmittedFrames();
    });
    ASSERT_TRUE(completed);
    ASSERT_GT(recorded, 0u);

    const auto* value = static_cast<const uint32_t*>(readback->Map());
    ASSERT_NE(value, nullptr);
    EXPECT_EQ(*value, firstValue + (recorded - 1) * 2);
    readback->Unmap();

    for (const auto& error : errors.Get())
        ADD_FAILURE() << error;
}

TEST_F(VulkanBufferTest, ReleasesRequestedDuringShutdownWaitForTheRenderingThread)
{
    // Shutdown is permanent, so run it in a separate process.
    GTEST_FLAG_SET(death_test_style, "threadsafe");

    const auto shutDown = []()
    {
        std::promise<void> started;
        std::atomic renderingStopped = false;
        std::atomic releasedEarly = false;
        std::atomic releases = 0u;

        Context->EnqueueRenderTask([&]()
        {
            started.set_value();

            // The queue closes while this task still occupies the rendering thread.
            std::thread([&]()
            {
                while (Context->EnqueueRenderTask([]() {}))
                    std::this_thread::yield();

                Context->DeferResourceRelease([&]()
                {
                    releasedEarly = !renderingStopped;
                    ++releases;
                });
            }).join();

            std::this_thread::sleep_for(std::chrono::milliseconds(20));
            renderingStopped = true;
        });

        started.get_future().wait();
        Context->DrainRenderQueue();
        const auto held = releases == 1u && !releasedEarly;

        Context->DeferResourceRelease([&]() { ++releases; });
        std::_Exit(held && releases == 2u ? 0 : 1);
    };

    EXPECT_EXIT(shutDown(), ExitedWithCode(0), "");
}

TEST_F(VulkanBufferTest, ReleasesRequestedDuringShutdownNeverOverlap)
{
    // Shutdown is permanent, so run it in a separate process.
    GTEST_FLAG_SET(death_test_style, "threadsafe");

    const auto shutDown = []()
    {
        std::promise<void> started;
        std::atomic firstCompleted = false;
        std::atomic overlapped = false;
        std::atomic releases = 0u;

        const auto first = [&]()
        {
            // Request another release from a second thread while this one is still running.
            std::thread([&]()
            {
                Context->DeferResourceRelease([&]()
                {
                    overlapped = !firstCompleted;
                    ++releases;
                });
            }).join();

            ++releases;
            firstCompleted = true;
        };

        Context->EnqueueRenderTask([&]()
        {
            started.set_value();

            std::thread([&]()
            {
                while (Context->EnqueueRenderTask([]() {}))
                    std::this_thread::yield();

                Context->DeferResourceRelease(first);
            }).join();
        });

        started.get_future().wait();
        Context->DrainRenderQueue();
        const auto drained = releases == 2u && !overlapped;

        // The same rule applies when a thread runs its own release after the drain.
        firstCompleted = false;
        Context->DeferResourceRelease(first);
        std::_Exit(drained && releases == 4u && !overlapped ? 0 : 1);
    };

    EXPECT_EXIT(shutDown(), ExitedWithCode(0), "");
}

TEST_F(VulkanBufferTest, VulkanStagingBuffer_CopyConstructorIsDeleted)
{
    EXPECT_FALSE(std::is_copy_constructible_v<VulkanStagingBuffer>);
    EXPECT_FALSE(std::is_copy_assignable_v<VulkanStagingBuffer>);
}

TEST_F(VulkanBufferTest, VulkanStagingBuffer_MoveConstructorIsDeleted)
{
    EXPECT_FALSE(std::is_move_constructible_v<VulkanStagingBuffer>);
    EXPECT_FALSE(std::is_move_assignable_v<VulkanStagingBuffer>);
}

TEST_F(VulkanBufferTest, VulkanStagingBuffer_CreationAndMapping)
{
    constexpr size_t size = 128;
    const std::vector<uint8_t> data(size, 0xFF);

    const auto buffer = StagingBuffer::Create(Context, size, data.data());

    EXPECT_EQ(buffer->GetSize(), size);
    EXPECT_EQ(buffer->GetUsage(), EBufferUsage::TransferSrc);

    void* mapped = buffer->Map();
    ASSERT_NE(mapped, nullptr);

    EXPECT_EQ(std::memcmp(mapped, data.data(), size), 0)
        << "Buffer contents do not match expected data.";

    buffer->Unmap();
}

TEST_F(VulkanBufferTest, VulkanVertexBuffer_CopyConstructorIsDeleted)
{
    EXPECT_FALSE(std::is_copy_constructible_v<VulkanVertexBuffer>);
    EXPECT_FALSE(std::is_copy_assignable_v<VulkanVertexBuffer>);
}

TEST_F(VulkanBufferTest, VulkanVertexBuffer_MoveConstructorIsDeleted)
{
    EXPECT_FALSE(std::is_move_constructible_v<VulkanVertexBuffer>);
    EXPECT_FALSE(std::is_move_assignable_v<VulkanVertexBuffer>);
}

TEST_F(VulkanBufferTest, VulkanVertexBuffer_CreationAndAddress)
{
    constexpr size_t size = 512;
    const std::vector data(size, (Byte)0xAA);

    const auto buffer = VertexBuffer::Create(Context, size, data.data());

    EXPECT_EQ(buffer->GetSize(), size);
    EXPECT_GT(buffer->GetAddress(), 0);
}

TEST_F(VulkanBufferTest, VulkanIndexBuffer_CopyConstructorIsDeleted)
{
    EXPECT_FALSE(std::is_copy_constructible_v<VulkanIndexBuffer>);
    EXPECT_FALSE(std::is_copy_assignable_v<VulkanIndexBuffer>);
}

TEST_F(VulkanBufferTest, VulkanIndexBuffer_MoveConstructorIsDeleted)
{
    EXPECT_FALSE(std::is_move_constructible_v<VulkanIndexBuffer>);
    EXPECT_FALSE(std::is_move_assignable_v<VulkanIndexBuffer>);
}

TEST_F(VulkanBufferTest, VulkanIndexBuffer_CreationAndIndexType)
{
    constexpr size_t size = 256;
    const std::vector<uint32_t> data(size, 0xBB);

    const auto buffer = IndexBuffer::Create(
        Context,
        size,
        data.data(),
        EIndexType::UInt32
    );

    EXPECT_EQ(buffer->GetSize(), size);
    EXPECT_EQ(buffer->GetIndexType(), EIndexType::UInt32);
}

TEST_F(VulkanBufferTest, VulkanUniformBuffer_CopyConstructorIsDeleted)
{
    EXPECT_FALSE(std::is_copy_constructible_v<VulkanUniformBuffer>);
    EXPECT_FALSE(std::is_copy_assignable_v<VulkanUniformBuffer>);
}

TEST_F(VulkanBufferTest, VulkanUniformBuffer_MoveConstructorIsDeleted)
{
    EXPECT_FALSE(std::is_move_constructible_v<VulkanUniformBuffer>);
    EXPECT_FALSE(std::is_move_assignable_v<VulkanUniformBuffer>);
}

TEST_F(VulkanBufferTest, VulkanUniformBuffer_CreationAndMapping)
{
    constexpr size_t size = 128;
    const std::vector<uint8_t> data(size, 0xFF);

    const auto buffer = UniformBuffer::Create(Context, size, data.data());

    EXPECT_EQ(buffer->GetSize(), size);
    EXPECT_EQ(buffer->GetUsage(), EBufferUsage::UniformBuffer | EBufferUsage::TransferDst);

    void* mapped = buffer->Map();
    ASSERT_NE(mapped, nullptr);

    EXPECT_EQ(std::memcmp(mapped, data.data(), size), 0)
        << "Buffer contents do not match expected data.";

    buffer->Unmap();
}
