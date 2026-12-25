#include <gtest/gtest.h>
#include <Engine/Graphics/CommandBuffer.h>
#include <Engine/Graphics/Image.h>
#include <Engine/Mesh/GeometryPool.h>
#include <Graphics/Vulkan/VulkanBuffer.h>
#include <Graphics/Vulkan/VulkanGraphicsContext.h>
#include "VulkanTestContext.h"

using namespace Elixir;
using namespace Elixir::Vulkan;

namespace
{
    constexpr size_t VALUE_COUNT = 256;
    using Values = std::array<uint32_t, VALUE_COUNT>;

    /** Collects Vulkan validation errors until it is destroyed. */
    class ValidationErrors final
    {
      public:
        explicit ValidationErrors(const VulkanGraphicsContext& context)
            : m_Instance(context.GetInstance())
        {
            const auto create = (PFN_vkCreateDebugUtilsMessengerEXT)vkGetInstanceProcAddr(
                m_Instance,
                "vkCreateDebugUtilsMessengerEXT"
            );
            if (!create) return;

            VkDebugUtilsMessengerCreateInfoEXT info{
                VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT
            };
            info.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
            info.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT;
            info.pUserData = this;
            info.pfnUserCallback = [](
                VkDebugUtilsMessageSeverityFlagBitsEXT,
                VkDebugUtilsMessageTypeFlagsEXT,
                const VkDebugUtilsMessengerCallbackDataEXT* data,
                void* userData
            ) -> VkBool32
            {
                auto* errors = static_cast<ValidationErrors*>(userData);
                std::scoped_lock lock(errors->m_Mutex);
                errors->m_Messages.emplace_back(data->pMessage);
                return VK_FALSE;
            };
            create(m_Instance, &info, nullptr, &m_Messenger);
        }

        ~ValidationErrors()
        {
            const auto destroy = (PFN_vkDestroyDebugUtilsMessengerEXT)vkGetInstanceProcAddr(
                m_Instance,
                "vkDestroyDebugUtilsMessengerEXT"
            );
            if (destroy && m_Messenger)
                destroy(m_Instance, m_Messenger, nullptr);
        }

        bool IsAvailable() const { return m_Messenger != VK_NULL_HANDLE; }

        std::vector<std::string> Get()
        {
            std::scoped_lock lock(m_Mutex);
            return m_Messages;
        }

      private:
        VkInstance m_Instance;
        VkDebugUtilsMessengerEXT m_Messenger = VK_NULL_HANDLE;
        std::mutex m_Mutex;
        std::vector<std::string> m_Messages;
    };

    Values MakeValues(const uint32_t seed)
    {
        Values values{};
        for (uint32_t i = 0; i < values.size(); ++i)
            values[i] = seed * 7'919 + i;
        return values;
    }

    Ref<Buffer> CreateBuffer(const GraphicsContext* context, const Values& values)
    {
        // Initialize the data in place because copying an SBuffer duplicates its ownership.
        const SBufferCreateInfo info{
            .Buffer = SBuffer(static_cast<const void*>(values.data()), sizeof(values)),
            .Usage = EBufferUsage::TransferSrc | EBufferUsage::TransferDst,
        };
        return Buffer::Create(context, info);
    }

    Ref<Image> CreateImage(const GraphicsContext* context, const uint32_t size)
    {
        const std::vector<uint8_t> pixels((size_t)size * size * 4, 200);
        const SImageCreateInfo info{
            .Width = size, .Height = size,
            .Format = EImageFormat::R8G8B8A8_UNORM,
            .Usage = EImageUsage::Sampled,
            .InitialLayout = EImageLayout::ShaderReadOnly,
            .InitialData = pixels.data(),
        };
        return Image::Create(context, info);
    }

    /** Copies a buffer to host memory; returns no value when the upload is rejected. */
    std::optional<Values> Read(
        const GraphicsContext* context,
        const Ref<Buffer>& buffer,
        const std::span<SBufferCopy> regions = {}
    )
    {
        auto info = StagingBuffer::CreateBufferInfo(sizeof(Values), nullptr);
        info.Usage = EBufferUsage::TransferDst;
        const Ref<StagingBuffer> readback = CreateRef<VulkanStagingBuffer>(context, info);

        const auto uploaded = context->Upload([&](const Ref<CommandBuffer>& cmd)
        {
            buffer->Barrier(cmd, EPipelineStage::Transfer, EPipelineAccess::TransferRead);
            buffer->Copy(cmd, readback, regions);
        });
        if (!uploaded) return std::nullopt;

        Values values{};
        std::memcpy(values.data(), readback->Map(), sizeof(values));
        readback->Unmap();
        return values;
    }
}

TEST(VulkanUploadQueueTest, SeveralThreadsUploadWhileFramesRender)
{
    constexpr uint32_t threadCount = 4;
    constexpr uint32_t uploadCount = 48;

    auto* context = VulkanTestContext::Get().GetGraphicsContext();
    ValidationErrors errors(*static_cast<VulkanGraphicsContext*>(context));
    if (!errors.IsAvailable())
        GTEST_SKIP() << "Requires Vulkan validation messages.";

    GeometryPool pool(*context, { 1'024, 1'024, sizeof(SStaticMeshVertex) });
    ASSERT_TRUE(pool.IsValid());

    std::atomic running = threadCount;
    std::atomic mismatches = 0u;
    std::atomic rejectedGeometry = 0u;
    std::vector<std::thread> threads;

    for (uint32_t thread = 0; thread < threadCount; ++thread)
    {
        threads.emplace_back([&, thread]
        {
            SStaticMeshData mesh;
            mesh.Vertices.resize(3);
            mesh.Indices = { 0, 1, 2 };

            for (uint32_t i = 0; i < uploadCount; ++i)
            {
                const auto expected = MakeValues(thread * uploadCount + i);
                const auto buffer = CreateBuffer(context, expected);
                if (Read(context, buffer) != expected)
                    ++mismatches;

                // All threads record barriers for the same vertex buffer.
                const auto allocation = pool.Upload(mesh);
                if (!allocation.Get())
                    ++rejectedGeometry;
            }

            --running;
        });
    }

    std::atomic frames = 0u;
    while (running > 0)
        context->RenderFrame([&] { ++frames; });

    for (auto& thread : threads)
        thread.join();

    const auto completed = context->RunRenderTaskAndWait([&]
    {
        context->WaitForSubmittedFrames();
    });
    ASSERT_TRUE(completed);

    EXPECT_GT(frames, 0u);
    EXPECT_EQ(mismatches, 0u);
    EXPECT_EQ(rejectedGeometry, 0u);
    for (const auto& error : errors.Get())
        ADD_FAILURE() << error;
}

TEST(VulkanUploadQueueTest, RecordsPublishedUploadsOnTheRenderingThread)
{
    auto* context = VulkanTestContext::Get().GetGraphicsContext();
    ASSERT_FALSE(context->IsRenderThread());

    bool recordedOnRenderThread = false;
    const auto uploaded = context->Upload([&](const Ref<CommandBuffer>&)
    {
        recordedOnRenderThread = context->IsRenderThread();
    });

    EXPECT_TRUE(uploaded);
    EXPECT_TRUE(recordedOnRenderThread);
    EXPECT_FALSE(context->Upload(std::function<void(const Ref<CommandBuffer>&)>{}));
}

TEST(VulkanUploadQueueTest, RenderingThreadUploadsWithoutWaitingForItself)
{
    auto* context = VulkanTestContext::Get().GetGraphicsContext();
    const auto expected = MakeValues(1);
    std::optional<Values> actual;

    const auto completed = context->RunRenderTaskAndWait([&]
    {
        actual = Read(context, CreateBuffer(context, expected));
    });

    ASSERT_TRUE(completed);
    EXPECT_EQ(actual, expected);
}

TEST(VulkanUploadQueueTest, FlushOutsideTheRenderingThreadDoesNotSubmit)
{
    auto* context = VulkanTestContext::Get().GetGraphicsContext();
    const auto expected = MakeValues(2);
    const auto buffer = CreateBuffer(context, expected);

    const auto cmd = context->GetPrimaryCommandBuffer();
    cmd->Begin();
    buffer->Fill(cmd, 0);
    cmd->Flush();

    EXPECT_EQ(Read(context, buffer), expected);
}

TEST(VulkanUploadQueueTest, InitialBufferDataCompletesOnTheTransferTimeline)
{
    auto* context = VulkanTestContext::Get().GetGraphicsContext();
    const auto expected = MakeValues(3);
    const auto buffer = CreateBuffer(context, expected);

    const auto point = buffer->GetUploadSyncPoint();
    ASSERT_TRUE(point.IsValid());
    EXPECT_EQ(point.Queue, EQueueType::Transfer);
    EXPECT_TRUE(context->Wait(point));
    EXPECT_TRUE(context->IsComplete(point));
    EXPECT_EQ(Read(context, buffer), expected);
}

TEST(VulkanUploadQueueTest, LaterTransferUploadsReplaceEarlierOverlappingWrites)
{
    constexpr uint32_t rounds = 32;
    constexpr size_t paddingSize = 8ull * 1'024 * 1'024;

    auto* context = VulkanTestContext::Get().GetGraphicsContext();

    for (uint32_t round = 0; round < rounds; ++round)
    {
        // A buffer without data starts with a fill of its whole range.
        const SBufferCreateInfo info{
            .Buffer = SBuffer(sizeof(Values) + paddingSize),
            .Usage = EBufferUsage::TransferSrc | EBufferUsage::TransferDst,
        };
        const auto buffer = Buffer::Create(context, info);
        ASSERT_TRUE(buffer);

        const auto replaced = MakeValues(round);
        const auto expected = MakeValues(round + rounds);

        SBufferUpload upload;
        upload.Destination = buffer.get();
        upload.IsDestinationUnusedByGPU = true;
        for (const auto* values : { &replaced, &expected })
        {
            upload.Data = { reinterpret_cast<const Byte*>(values->data()), sizeof(Values) };
            const auto point = context->Upload(upload);
            ASSERT_EQ(point.Queue, EQueueType::Transfer);
            ASSERT_TRUE(point.IsValid());
        }

        std::array regions{ SBufferCopy{ .Size = sizeof(Values) } };
        EXPECT_EQ(Read(context, buffer, regions), expected);
    }
}

TEST(VulkanUploadQueueTest, MixedTransferWritesMatchTheirPublicationOrder)
{
    constexpr uint32_t rounds = 32;
    constexpr uint32_t writeCount = 64;
    constexpr size_t valueSize = sizeof(uint32_t);

    auto* context = VulkanTestContext::Get().GetGraphicsContext();

    for (uint32_t round = 0; round < rounds; ++round)
    {
        auto expected = MakeValues(round);
        const auto buffer = CreateBuffer(context, expected);
        const auto bytes = std::as_writable_bytes(std::span(expected));

        // Repeatable pseudo-random values.
        uint32_t state = round;
        const auto random = [&state]
        {
            state = state * 1'664'525 + 1'013'904'223;
            return state >> 8;
        };

        for (uint32_t write = 0; write < writeCount; ++write)
        {
            const size_t offset = random() % bytes.size();
            const size_t size = 1 + random() % (bytes.size() - offset);
            SSyncPoint point;

            if (write % 3 == 0)
            {
                SBufferFill fill;
                fill.Destination = buffer.get();
                fill.Offset = offset / valueSize * valueSize;
                fill.Size = (size + valueSize - 1) / valueSize * valueSize;
                fill.Size = std::min(fill.Size, bytes.size() - fill.Offset);
                fill.Value = random();
                fill.IsDestinationUnusedByGPU = true;
                point = context->Upload(fill);

                const auto first = expected.begin() + (ptrdiff_t)(fill.Offset / valueSize);
                std::fill_n(first, fill.Size / valueSize, fill.Value);
            }
            else
            {
                // Small copies can start or end inside a value and split a fill.
                const auto values = MakeValues(random());
                const auto data = std::as_bytes(std::span(values));
                const size_t copySize = std::min<size_t>(size, 1 + random() % 64);

                SBufferUpload upload;
                upload.Destination = buffer.get();
                upload.Offset = offset;
                upload.Data = data.first(copySize);
                upload.IsDestinationUnusedByGPU = true;
                point = context->Upload(upload);

                std::memcpy(bytes.data() + offset, data.data(), copySize);
            }

            ASSERT_TRUE(point.IsValid());
            ASSERT_EQ(point.Queue, EQueueType::Transfer);
        }

        EXPECT_EQ(Read(context, buffer), expected);
    }
}

TEST(VulkanUploadQueueTest, TypedUploadsWriteBuffersInUseOnTheGraphicsQueue)
{
    auto* context = VulkanTestContext::Get().GetGraphicsContext();
    const auto buffer = CreateBuffer(context, MakeValues(4));
    auto expected = MakeValues(5);

    SBufferUpload upload;
    upload.Destination = buffer.get();
    upload.Data = std::as_bytes(std::span(expected));

    const auto uploaded = context->Upload(upload);
    ASSERT_TRUE(uploaded.IsValid());
    EXPECT_EQ(uploaded.Queue, EQueueType::Graphics);
    EXPECT_TRUE(context->Wait(uploaded));

    SBufferFill fill;
    fill.Destination = buffer.get();
    fill.Offset = 4 * sizeof(uint32_t);
    fill.Size = 4 * sizeof(uint32_t);
    fill.Value = 7;

    const auto filled = context->Upload(fill);
    ASSERT_TRUE(filled.IsValid());
    EXPECT_TRUE(context->Wait(filled));
    EXPECT_TRUE(context->IsComplete(filled));

    std::fill_n(expected.begin() + 4, 4, 7u);
    EXPECT_EQ(Read(context, buffer), expected);
}

TEST(VulkanUploadQueueTest, RenderingThreadUploadsRunAfterEarlierPublishedOnes)
{
    auto* context = VulkanTestContext::Get().GetGraphicsContext();
    const auto buffer = CreateBuffer(context, MakeValues(6));
    const auto published = MakeValues(7);
    const auto expected = MakeValues(8);

    const auto upload = [&](const Values& values)
    {
        SBufferUpload request;
        request.Destination = buffer.get();
        request.Data = std::as_bytes(std::span(values));
        return context->Upload(request);
    };

    SSyncPoint publishedPoint;
    SSyncPoint immediatePoint;
    std::optional<Values> readAfterPublish;
    const auto completed = context->RunRenderTaskAndWait([&]
    {
        // The rendering thread is busy with this task, so the upload stays pending.
        std::thread([&] { publishedPoint = upload(published); }).join();
        readAfterPublish = Read(context, buffer);

        std::thread([&] { publishedPoint = upload(published); }).join();
        immediatePoint = upload(expected);
    });

    ASSERT_TRUE(completed);
    ASSERT_TRUE(immediatePoint.IsValid());
    EXPECT_EQ(readAfterPublish, published);
    EXPECT_TRUE(context->Wait(publishedPoint));
    EXPECT_EQ(Read(context, buffer), expected);
}

TEST(VulkanUploadQueueTest, UploadsInsideAPublishedUploadKeepTheTimelineOrder)
{
    auto* context = VulkanTestContext::Get().GetGraphicsContext();
    ValidationErrors errors(*static_cast<VulkanGraphicsContext*>(context));
    if (!errors.IsAvailable())
        GTEST_SKIP() << "Vulkan debug utils are not available.";

    const auto buffer = CreateBuffer(context, MakeValues(9));
    SSyncPoint laterPoint;

    const auto uploaded = context->Upload([&](const Ref<CommandBuffer>&)
    {
        // This upload belongs to a later batch than the one being recorded.
        std::thread([&]
        {
            SBufferFill fill;
            fill.Destination = buffer.get();
            fill.Value = 3;
            laterPoint = context->Upload(fill);
        }).join();

        EXPECT_TRUE(context->Upload([](const Ref<CommandBuffer>&) {}));
    });

    EXPECT_TRUE(uploaded);
    EXPECT_TRUE(context->Wait(laterPoint));

    Values expected;
    expected.fill(3);
    EXPECT_EQ(Read(context, buffer), expected);
    EXPECT_EQ(errors.Get(), std::vector<std::string>{});
}

TEST(VulkanUploadQueueTest, InvalidSyncPointsNeverComplete)
{
    auto* context = VulkanTestContext::Get().GetGraphicsContext();

    EXPECT_FALSE(context->IsComplete({}));
    EXPECT_FALSE(context->Wait({}));

    SBufferUpload upload;
    EXPECT_FALSE(context->Upload(upload).IsValid());
}

TEST(VulkanUploadQueueTest, RenderingThreadCannotWaitForLaterWorkDuringAFrame)
{
    auto* context = VulkanTestContext::Get().GetGraphicsContext();
    std::promise<bool> waited;
    auto result = waited.get_future();

    context->RenderFrame([&]
    {
        waited.set_value(context->Wait({ EQueueType::Graphics, UINT64_MAX }));
    });

    ASSERT_EQ(result.wait_for(std::chrono::seconds(10)), std::future_status::ready);
    EXPECT_FALSE(result.get());
}

TEST(VulkanUploadQueueTest, ResourcesCanBeDestroyedRightAfterTheirUpload)
{
    auto* context = VulkanTestContext::Get().GetGraphicsContext();
    ValidationErrors errors(*static_cast<VulkanGraphicsContext*>(context));
    if (!errors.IsAvailable())
        GTEST_SKIP() << "Vulkan debug utils are not available.";

    std::array<uint8_t, 8 * 8 * 4> pixels;
    pixels.fill(200);

    auto worker = std::async(std::launch::async, [&]
    {
        for (uint32_t i = 0; i < 16; ++i)
        {
            CreateBuffer(context, MakeValues(i)).reset();

            SImageCreateInfo info{
                .Width = 8, .Height = 8,
                .Format = EImageFormat::R8G8B8A8_UNORM,
                .Usage = EImageUsage::Sampled,
                .InitialLayout = EImageLayout::ShaderReadOnly,
                .InitialData = pixels.data(),
            };
            Image::Create(context, info).reset();
        }
    });
    worker.get();

    // Frames acquire uploaded images and run the deferred releases.
    std::atomic frames = 0;
    for (uint32_t i = 0; i < 4; ++i)
        context->RenderFrame([&] { ++frames; });

    context->RunRenderTaskAndWait([&] { context->WaitForSubmittedFrames(); });
    context->WaitDeviceIdle();

    EXPECT_EQ(errors.Get(), std::vector<std::string>{});
}

TEST(VulkanUploadQueueTest, FrameCommandsUseAnImageDestroyedDuringTheFrame)
{
    auto* context = VulkanTestContext::Get().GetGraphicsContext();
    ValidationErrors errors(*static_cast<VulkanGraphicsContext*>(context));
    if (!errors.IsAvailable())
        GTEST_SKIP() << "Vulkan debug utils are not available.";

    std::atomic recorded = 0u;
    context->RenderFrame([&]
    {
        auto image = CreateImage(context, 8);
        const auto cmd = context->GetSecondaryCommandBuffer();
        cmd->Begin();
        image->Transition(cmd, EImageLayout::General);
        cmd->End();
        context->EnqueueSecondaryCommandBuffer(cmd);

        // The frame is submitted later and still has to acquire the image.
        image.reset();
        ++recorded;
    });

    context->RunRenderTaskAndWait([&] { context->WaitForSubmittedFrames(); });
    context->WaitDeviceIdle();

    EXPECT_EQ(recorded, 1u);
    EXPECT_EQ(errors.Get(), std::vector<std::string>{});
}

TEST(VulkanUploadQueueTest, DestroyedImagesOutliveTheSubmissionsThatAcquireThem)
{
    constexpr uint32_t rounds = 8;
    constexpr size_t scratchSize = 64ull * 1'024 * 1'024;

    auto* context = VulkanTestContext::Get().GetGraphicsContext();
    ValidationErrors errors(*static_cast<VulkanGraphicsContext*>(context));
    if (!errors.IsAvailable())
        GTEST_SKIP() << "Vulkan debug utils are not available.";

    const SBufferCreateInfo info{
        .Buffer = SBuffer(scratchSize),
        .Usage = EBufferUsage::TransferSrc | EBufferUsage::TransferDst,
    };
    const auto scratch = Buffer::Create(context, info);
    ASSERT_TRUE(scratch);

    for (uint32_t round = 0; round < rounds; ++round)
    {
        // The pending frame delays the release past the next graphics submission.
        context->RenderFrame([] {});
        context->RunRenderTaskAndWait([] {});
        CreateImage(context, 8).reset();

        // This long submission acquires the image after it was destroyed.
        SBufferFill fill;
        fill.Destination = scratch.get();
        fill.Value = round;
        const auto point = context->Upload(fill);
        ASSERT_TRUE(point.IsValid());

        // This releases the image when the frame completes, while the fill still runs.
        context->RunRenderTaskAndWait([&] { context->WaitForSubmittedFrames(); });
        EXPECT_TRUE(context->Wait(point));
    }

    context->RunRenderTaskAndWait([&] { context->WaitForSubmittedFrames(); });
    context->WaitDeviceIdle();

    EXPECT_EQ(errors.Get(), std::vector<std::string>{});
}

TEST(VulkanUploadQueueTest, ShutdownCompletesAcceptedUploadsAndRejectsLaterOnes)
{
    // Shutdown is permanent, so run it in a separate process.
    GTEST_FLAG_SET(death_test_style, "threadsafe");

    const auto shutDown = []
    {
        auto* context = VulkanTestContext::Get().GetGraphicsContext();
        const auto buffer = CreateBuffer(context, MakeValues(1));
        std::promise<void> started;
        std::promise<void> published;
        std::atomic accepted = false;
        std::vector<std::thread> threads;

        context->EnqueueRenderTask([&]
        {
            threads.emplace_back([&]
            {
                SBufferFill fill;
                fill.Destination = buffer.get();
                fill.Size = buffer->GetSize();

                const auto point = context->Upload(fill);
                const bool isPending = point.IsValid() && !context->IsComplete(point);
                published.set_value();
                accepted = isPending && context->Wait(point);
            });

            // The first upload waits in the queue while this task occupies the thread.
            published.get_future().wait();

            threads.emplace_back([&]
            {
                while (context->EnqueueRenderTask([] {}))
                    std::this_thread::yield();

                // A task that is still queued can accept this upload, but it must not block.
                context->Upload([](const Ref<CommandBuffer>&) {});
            });
            started.set_value();
        });

        started.get_future().wait();
        context->DrainRenderQueue();
        for (auto& thread : threads)
            thread.join();

        const bool rejected = !context->Upload([](const Ref<CommandBuffer>&) {});
        std::_Exit(accepted && rejected ? 0 : 1);
    };

    EXPECT_EXIT(shutDown(), testing::ExitedWithCode(0), "");
}

TEST(VulkanUploadQueueTest, ImageCreationFailsWhenItsInitialUploadIsRejected)
{
    // Stopping the render queue is permanent, so run it in a separate process.
    GTEST_FLAG_SET(death_test_style, "threadsafe");

    const auto createAfterStop = []
    {
        auto* context = VulkanTestContext::Get().GetGraphicsContext();
        const SImageCreateInfo info{
            .Width = 4,
            .Height = 4,
            .Format = EImageFormat::R8G8B8A8_UNORM,
            .Usage = EImageUsage::Sampled,
            .InitialLayout = EImageLayout::General,
        };

        // An image without data changes its layout on the rendering thread.
        const bool created = Image::Create(context, info) != nullptr;
        context->DrainRenderQueue();
        const bool rejected = Image::Create(context, info) == nullptr;

        std::_Exit(created && rejected ? 0 : 1);
    };

    EXPECT_EXIT(createAfterStop(), testing::ExitedWithCode(0), "");
}
