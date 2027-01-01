#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <Engine/Graphics/Buffer.h>
#include <Engine/Graphics/CommandBuffer.h>
#include <Engine/Graphics/Image.h>
#include <Engine/Renderer/Pools/ResourcePools.h>
#include <Engine/Renderer/RenderGraph/RenderGraphBuilder.h>
#include <Engine/Renderer/RenderGraph/RenderGraphValidator.h>

#include "../Graphics/TestGraphicsContext.h"

using namespace Elixir;
using namespace Elixir::Renderer;
using testing::ElementsAre;
using testing::NiceMock;
using testing::Return;

namespace
{
    constexpr auto Read = EResourceAccess::ShaderReadGraphics;
    constexpr auto Write = EResourceAccess::ShaderWriteCompute;

    /** @brief Sets render graph validation for one test and restores it afterwards. */
    class ScopedValidation final
    {
    public:
        /**
         * @brief Changes the validation state.
         * @param enabled Whether validation runs during the test.
         */
        explicit ScopedValidation(const bool enabled)
          : m_Previous(RenderGraphValidator::IsEnabled())
        {
            Set(enabled);
        }

        ~ScopedValidation() { Set(m_Previous); }

        ScopedValidation(const ScopedValidation&) = delete;
        ScopedValidation& operator=(const ScopedValidation&) = delete;

    private:
        /**
         * @brief Applies a validation state.
         * @param enabled Whether validation runs.
         */
        static void Set(const bool enabled)
        {
            enabled ? RenderGraphValidator::Enable() : RenderGraphValidator::Disable();
        }

        bool m_Previous;
    };

    /** @brief Supplies image metadata without allocating GPU resources. */
    class GraphImage : public Image
    {
    public:
        /**
         * @brief Creates a small valid image for dependency tests.
         * @param usage Usages reported by the image.
         */
        explicit GraphImage(
            const EImageUsage usage = EImageUsage::Sampled |
                EImageUsage::Storage |
                EImageUsage::RenderTarget
        ) : GraphImage({
            .Width = 4,
            .Height = 4,
            .Format = EImageFormat::R8G8B8A8_UNORM,
            .Usage = usage
        }) {}

        /**
         * @brief Creates a valid image with the given description.
         * @param info Description reported by the image.
         */
        explicit GraphImage(const SImageCreateInfo& info) : Image(nullptr, info)
        {
            ON_CALL(*this, IsValid()).WillByDefault(Return(true));
        }

        MOCK_METHOD(void, Transition, (const CommandBuffer*, EImageLayout), (override));
        MOCK_METHOD(void, Barrier, (const CommandBuffer*), (override));
        MOCK_METHOD(
            void,
            CopyFrom,
            (const CommandBuffer*, const Buffer*, std::span<SBufferImageCopy>),
            (override)
        );
        MOCK_METHOD(bool, IsValid, (), (const, override));

    private:
        MOCK_METHOD(void, Destroy, (), (override));
        MOCK_METHOD(void, CreateResource, (const SImageCreateInfo&), (override));
        MOCK_METHOD(void, GenerateMipmaps, (const CommandBuffer*, EImageLayout), (override));
        MOCK_METHOD(
            void,
            CopyMip,
            (const CommandBuffer*, Image*, const Extent3D&, const Extent3D&, uint32_t),
            (override)
        );
    };

    /** @brief Supplies buffer metadata without allocating GPU resources. */
    class GraphBuffer : public Buffer
    {
    public:
        /**
         * @brief Creates a valid buffer for dependency tests.
         * @param size Buffer size in bytes.
         * @param usage Usages reported by the buffer.
         */
        explicit GraphBuffer(
            const size_t size = 16,
            const EBufferUsage usage = EBufferUsage::StorageBuffer
        ) : Buffer(nullptr, {
            .Buffer = SBuffer(size),
            .Usage = usage
        })
        {
            ON_CALL(*this, IsValid()).WillByDefault(Return(true));
        }

        MOCK_METHOD(
            void,
            Fill,
            (const Ref<CommandBuffer>&, uint32_t, size_t, size_t),
            (override)
        );
        MOCK_METHOD(
            void,
            Barrier,
            (const CommandBuffer*, EPipelineStage, EPipelineAccess),
            (override)
        );
        MOCK_METHOD(
            void,
            Copy,
            (const CommandBuffer*, const Buffer*, std::span<SBufferCopy>),
            (override)
        );
        MOCK_METHOD(bool, IsValid, (), (const, override));

    private:
        MOCK_METHOD(void, Destroy, (), (override));
    };

    /** @brief Keeps the commands that the graph records and ignores every other command. */
    class GraphCommandBuffer : public CommandBuffer
    {
    public:
        /** @brief Creates a primary command buffer without a graphics context. */
        GraphCommandBuffer() : CommandBuffer(nullptr, ECommandBufferLevel::Primary) {}

        /**
         * @brief Keeps the barriers of one call.
         * @param barriers Barriers to keep.
         */
        void Barrier(const std::span<const SBarrier> barriers) override
        {
            Batches.emplace_back(barriers.begin(), barriers.end());
            Commands.emplace_back("Barrier");
        }

        /**
         * @brief Keeps the description of one rendering scope.
         * @param info Rendering description to keep.
         */
        void BeginRendering(const SRenderingInfo& info) override
        {
            Renderings.push_back(info);
            Commands.emplace_back("BeginRendering");
        }

        /** @brief Keeps the end of one rendering scope. */
        void EndRendering() override { Commands.emplace_back("EndRendering"); }

        /**
         * @brief Keeps the viewports of the last call.
         * @param viewports Viewports to keep.
         * @param firstViewport Index of the first viewport, which is ignored.
         */
        void SetViewports(
            const std::vector<Viewport>& viewports,
            uint32_t firstViewport
        ) override
        {
            Viewports = viewports;
            Commands.emplace_back("SetViewports");
        }

        /**
         * @brief Keeps the scissors of the last call.
         * @param scissors Scissors to keep.
         * @param firstScissor Index of the first scissor, which is ignored.
         */
        void SetScissors(const std::vector<Rect2D>& scissors, uint32_t firstScissor) override
        {
            Scissors = scissors;
            Commands.emplace_back("SetScissors");
        }

        MOCK_METHOD(void, Begin, (), (override));
        MOCK_METHOD(void, End, (), (override));
        MOCK_METHOD(void, Reset, (), (override));
        MOCK_METHOD(void, Dispatch, (uint32_t, uint32_t, uint32_t), (override));
        MOCK_METHOD(void, Draw, (uint32_t, uint32_t, uint32_t, uint32_t), (override));
        MOCK_METHOD(
            void,
            DrawIndexed,
            (uint32_t, uint32_t, uint32_t, uint32_t, uint32_t),
            (override)
        );
        MOCK_METHOD(
            void,
            SetPushConstant,
            (const Ref<PushConstantBuffer>&, const Shader*, EShaderStage),
            (override)
        );
        MOCK_METHOD(void, BindPipeline, (const GraphicsPipeline*), (override));
        MOCK_METHOD(void, BindPipeline, (const ComputePipeline*), (override));
        MOCK_METHOD(
            void,
            BindVertexBuffers,
            (std::span<const VertexBuffer*>, std::span<uint64_t>, uint32_t, uint32_t),
            (override)
        );
        MOCK_METHOD(
            void,
            BindVertexBuffers,
            (std::span<const DynamicVertexBuffer*>, std::span<uint64_t>, uint32_t, uint32_t),
            (override)
        );
        MOCK_METHOD(
            void,
            BindVertexBuffers,
            (std::span<const Buffer*>, std::span<uint64_t>, uint32_t, uint32_t),
            (override)
        );
        MOCK_METHOD(void, BindIndexBuffer, (const IndexBuffer*), (override));
        MOCK_METHOD(void, BindIndexBuffer, (const DynamicIndexBuffer*), (override));
        MOCK_METHOD(void, BindIndexBuffer, (const Buffer*, EIndexType), (override));
        MOCK_METHOD(
            void,
            ExecuteCommands,
            (std::span<const Ref<CommandBuffer>>),
            (override)
        );
        MOCK_METHOD(void, Flush, (), (override));

        /** Barriers of each Barrier call, in recording order. */
        std::vector<std::vector<SBarrier>> Batches;

        /** Names of the commands that the graph records, in recording order. */
        std::vector<std::string> Commands;

        /** Names of the opened zones, and "End" for each closed one, in recording order. */
        std::vector<std::string> Zones;

        /** Arguments of each BeginRendering call, in recording order. */
        std::vector<SRenderingInfo> Renderings;

        /** Arguments of the last SetViewports and SetScissors calls. */
        std::vector<Viewport> Viewports;
        std::vector<Rect2D> Scissors;

    private:
        /**
         * @brief Keeps the name of an opened zone.
         * @param name Name to keep.
         */
        void BeginZone(const std::string_view name) override { Zones.emplace_back(name); }

        /** @brief Keeps the end of one zone. */
        void EndZone() override { Zones.emplace_back("End"); }
    };

    /** @brief Creates a command buffer that needs no graphics context. */
    Ref<NiceMock<GraphCommandBuffer>> CreateCommandBuffer()
    {
        return CreateRef<NiceMock<GraphCommandBuffer>>();
    }

    /** @brief Creates an image whose lifetime is independent of a graphics context. */
    Ref<NiceMock<GraphImage>> CreateImage()
    {
        return CreateRef<NiceMock<GraphImage>>();
    }

    /**
     * @brief Creates a depth image whose lifetime is independent of a graphics context.
     * @param width Image width in texels.
     * @param usage Usages reported by the image.
     */
    Ref<NiceMock<GraphImage>> CreateDepthImage(
        const uint32_t width = 4,
        const EImageUsage usage = EImageUsage::DepthStencil
    )
    {
        const SImageCreateInfo info{
            .Width = width,
            .Height = 4,
            .Format = EImageFormat::D32_SFLOAT,
            .Usage = usage
        };
        return CreateRef<NiceMock<GraphImage>>(info);
    }

    /** @brief Creates a buffer whose lifetime is independent of a graphics context. */
    Ref<NiceMock<GraphBuffer>> CreateBuffer()
    {
        return CreateRef<NiceMock<GraphBuffer>>();
    }

    /** @brief Creates pool images without a GPU. */
    class GraphImagePool final : public ImagePool
    {
    public:
        /**
         * @brief Creates an empty pool.
         * @param context Context that outlives the pool.
         */
        explicit GraphImagePool(const GraphicsContext& context) : ImagePool(context) {}

        /** Makes the next image creations fail. */
        bool Fails = false;

    private:
        /**
         * @brief Creates an image that needs no GPU storage.
         * @param info Description reported by the image.
         */
        Ref<Image> CreateImage(const SImageCreateInfo& info) const override
        {
            return Fails ? nullptr : CreateRef<NiceMock<GraphImage>>(info);
        }
    };

    /** @brief Creates pool buffers without a GPU. */
    class GraphBufferPool final : public BufferPool
    {
    public:
        /**
         * @brief Creates an empty pool.
         * @param context Context that outlives the pool.
         */
        explicit GraphBufferPool(const GraphicsContext& context) : BufferPool(context) {}

        /** Makes the next buffer creations fail. */
        bool Fails = false;

    private:
        /**
         * @brief Creates a buffer that needs no GPU storage.
         * @param info Description reported by the buffer.
         */
        Ref<Buffer> CreateBuffer(const SPooledBufferInfo& info) const override
        {
            if (Fails) return nullptr;
            return CreateRef<NiceMock<GraphBuffer>>(info.Size, info.Usage);
        }
    };

    /** @brief Supplies images and buffers to graphs without a GPU. */
    class GraphContext final : public TestGraphicsContext
    {
    public:
        GraphContext()
        {
            auto images = CreateScope<GraphImagePool>(*this);
            auto buffers = CreateScope<GraphBufferPool>(*this);
            m_Images = images.get();
            m_Buffers = buffers.get();

            // GPU tests in the same process can leave their pools installed.
            ResourcePools::Shutdown();
            ResourcePools::Initialize(*this, std::move(images), std::move(buffers));
        }

        ~GraphContext() override { ResourcePools::Shutdown(); }

        /** @brief Returns the pool, whose image creations a test can make fail. */
        GraphImagePool& GetPool() const { return *m_Images; }

        /** @brief Returns the pool, whose buffer creations a test can make fail. */
        GraphBufferPool& GetBuffers() const { return *m_Buffers; }

    private:
        GraphImagePool* m_Images = nullptr;
        GraphBufferPool* m_Buffers = nullptr;
    };

    /** @brief Returns a context for the graphs that create no resources. */
    const GraphicsContext& GetContext()
    {
        static const TestGraphicsContext context;
        return context;
    }

    constexpr auto ColorFormat = EImageFormat::R8G8B8A8_UNORM;

    /** @brief Describes a small color image that a graph creates. */
    SRGImageInfo CreateColorInfo()
    {
        return { .Extent = { 4, 4, 1 }, .Format = ColorFormat };
    }

    /**
     * @brief Records no commands.
     * @param context Context of the executing pass.
     */
    void Skip(const RenderGraphPassContext& context) {}

    /**
     * @brief Creates a callback that records its execution order.
     * @param calls Destination for executed pass names.
     * @param name Name appended when the callback executes.
     */
    RGExecutionFunc Record(std::vector<std::string>& calls, std::string name)
    {
        const auto callback = [&calls, name](const RenderGraphPassContext&)
        {
            calls.push_back(name);
        };
        return callback;
    }

    /**
     * @brief Matches a barrier that orders the accesses to one resource.
     * @tparam T Resource type, either Image or Buffer.
     * @param resource Resource whose accesses are ordered.
     * @param before Accesses that must finish first.
     * @param after Accesses that must wait.
     */
    template <typename T>
    auto IsBarrier(
        const SHandle<T> resource,
        const EResourceAccess before,
        const EResourceAccess after
    )
    {
        const auto matches = [resource, before, after](const SRGBarrier& barrier)
        {
            const auto* handle = std::get_if<SHandle<T>>(&barrier.Resource);
            return handle &&
                handle->Index == resource.Index &&
                handle->Generation == resource.Generation &&
                barrier.Before == before &&
                barrier.After == after;
        };
        return testing::Truly(matches);
    }
}

TEST(RenderGraphTest, ExecutesOnlyPassesContributingToTheFinalOutput)
{
    RenderGraphBuilder builder(GetContext());
    const auto scene = builder.RegisterExternalImage("Scene", CreateImage());
    const auto bloom = builder.RegisterExternalImage(
        "Bloom",
        CreateImage(),
        ERGInitialContents::None
    );
    const auto output = builder.RegisterExternalImage(
        "Output",
        CreateImage(),
        ERGInitialContents::None
    );
    const auto unused = builder.RegisterExternalImage("Unused", CreateImage());

    std::vector<std::string> calls;
    builder.AddPass(
        "Unused",
        { .Images = {{ unused, Write }} },
        Record(calls, "Unused")
    );
    builder.AddPass(
        "Bloom",
        { .Images = {{ scene, Read }, { bloom, Write }} },
        Record(calls, "Bloom")
    );
    builder.AddPass(
        "ToneMap",
        { .Images = {{ bloom, Read }, { output, Write }} },
        Record(calls, "ToneMap")
    );
    builder.MarkOutput(output);

    const auto graph = std::move(builder).Build();
    ASSERT_TRUE(graph);
    EXPECT_TRUE(calls.empty());

    const auto passes = graph->GetPasses();
    ASSERT_EQ(passes.size(), 3u);
    EXPECT_TRUE(passes[0].Culled);
    EXPECT_FALSE(passes[1].Culled);
    EXPECT_FALSE(passes[2].Culled);
    ASSERT_EQ(passes[2].Dependencies.size(), 1u);
    EXPECT_EQ(passes[2].Dependencies[0].Index, 1u);

    graph->Execute(CreateCommandBuffer());
    EXPECT_THAT(calls, ElementsAre("Bloom", "ToneMap"));
}

TEST(RenderGraphTest, OpensOneZoneForEachExecutedPass)
{
    const auto image = CreateImage();

    RenderGraphBuilder builder(GetContext());
    const auto lost = builder.RegisterExternalImage("Lost", image);
    const auto output = builder.RegisterExternalImage("Output", CreateImage());
    const auto unused = builder.RegisterExternalImage("Unused", CreateImage());

    builder.AddPass("Unused", { .Images = {{ unused, Write }} }, Skip);
    builder.AddPass("Draw", { .RenderTargets = {{ lost }} }, Skip);
    builder.AddPass("ToneMap", { .Images = {{ lost, Read }, { output, Write }} }, Skip);
    builder.MarkOutput(output);

    const auto graph = std::move(builder).Build();
    ASSERT_TRUE(graph);

    // The zone must also close when a pass cannot begin rendering.
    ON_CALL(*image, IsValid()).WillByDefault(Return(false));

    const auto cmd = CreateCommandBuffer();
    graph->Execute(cmd);
    EXPECT_THAT(
        cmd->Zones,
        ElementsAre("Render Graph", "Draw", "End", "ToneMap", "End", "End")
    );
}

TEST(RenderGraphTest, KeepsEarlierWritersAndTheirInputs)
{
    RenderGraphBuilder builder(GetContext());
    const auto scratch = builder.RegisterExternalImage("Scratch", CreateImage());
    const auto output = builder.RegisterExternalImage("Output", CreateImage());

    std::vector<std::string> calls;
    builder.AddPass(
        "Scratch",
        { .Images = {{ scratch, Write }} },
        Record(calls, "Scratch")
    );
    builder.AddPass(
        "OldOutput",
        { .Images = {{ scratch, Read }, { output, Write }} },
        Record(calls, "OldOutput")
    );
    builder.AddPass(
        "Update",
        { .Images = {{ output, Write }} },
        Record(calls, "Update")
    );
    builder.MarkOutput(output);

    const auto graph = std::move(builder).Build();
    ASSERT_TRUE(graph);

    const auto passes = graph->GetPasses();
    EXPECT_FALSE(passes[0].Culled);
    EXPECT_FALSE(passes[1].Culled);
    ASSERT_EQ(passes[2].Dependencies.size(), 1u);
    EXPECT_EQ(passes[2].Dependencies[0].Index, 1u);

    graph->Execute(CreateCommandBuffer());
    EXPECT_THAT(calls, ElementsAre("Scratch", "OldOutput", "Update"));
}

TEST(RenderGraphTest, AcceptsAFirstWriteWithoutInitialContents)
{
    RenderGraphBuilder builder(GetContext());
    const auto output = builder.RegisterExternalImage(
        "Output",
        CreateImage(),
        ERGInitialContents::None
    );

    std::vector<std::string> calls;
    builder.AddPass(
        "Clear",
        { .Images = {{ output, Write }} },
        Record(calls, "Clear")
    );
    builder.AddPass(
        "Blend",
        { .Images = {{ output, Write }} },
        Record(calls, "Blend")
    );
    builder.MarkOutput(output);

    const auto graph = std::move(builder).Build();
    ASSERT_TRUE(graph);
    graph->Execute(CreateCommandBuffer());
    EXPECT_THAT(calls, ElementsAre("Clear", "Blend"));
}

TEST(RenderGraphTest, TracksReadAfterWriteWriteAfterReadAndWriteAfterWrite)
{
    RenderGraphBuilder builder(GetContext());
    const auto buffer = builder.RegisterExternalBuffer("Buffer", CreateBuffer());

    std::vector<std::string> calls;
    builder.AddPass(
        "Write",
        { .Buffers = {{ buffer, Write }} },
        Record(calls, "Write")
    );
    builder.AddPass(
        "Read",
        { .Buffers = {{ buffer, Read }} },
        Record(calls, "Read"),
        ERGPassFlags::NeverCull
    );
    builder.AddPass(
        "Replace",
        { .Buffers = {{ buffer, Write }} },
        Record(calls, "Replace")
    );
    builder.MarkOutput(buffer);

    const auto graph = std::move(builder).Build();
    ASSERT_TRUE(graph);

    const auto passes = graph->GetPasses();
    ASSERT_EQ(passes[1].Dependencies.size(), 1u);
    EXPECT_EQ(passes[1].Dependencies[0].Index, 0u);
    ASSERT_EQ(passes[2].Dependencies.size(), 2u);
    EXPECT_EQ(passes[2].Dependencies[0].Index, 0u);
    EXPECT_EQ(passes[2].Dependencies[1].Index, 1u);

    graph->Execute(CreateCommandBuffer());
    EXPECT_THAT(calls, ElementsAre("Write", "Read", "Replace"));
}

TEST(RenderGraphTest, RejectsReadsBeforeAProducerEvenWhenTheProducerIsDeclaredLater)
{
    RenderGraphBuilder builder(GetContext());
    const auto image = builder.RegisterExternalImage(
        "Image",
        CreateImage(),
        ERGInitialContents::None
    );
    builder.AddPass("Read", { .Images = {{ image, Read }} }, Skip);
    builder.AddPass("Write", { .Images = {{ image, Write }} }, Skip);
    builder.MarkOutput(image);

    EXPECT_FALSE(std::move(builder).Build());
}

TEST(RenderGraphTest, RejectsOutputsWithoutContentsOrAProducer)
{
    RenderGraphBuilder builder(GetContext());
    const auto output = builder.RegisterExternalImage(
        "Output",
        CreateImage(),
        ERGInitialContents::None
    );
    builder.MarkOutput(output);

    EXPECT_FALSE(std::move(builder).Build());
}

TEST(RenderGraphTest, DeduplicatesRegistrationsAndPreservesResourceOwnership)
{
    auto image = CreateImage();
    const WeakRef<Image> weak = image;

    {
        RenderGraphBuilder builder(GetContext());
        const auto first = builder.RegisterExternalImage("First", image);
        const auto second = builder.RegisterExternalImage("Same", image);
        EXPECT_EQ(first.Index, second.Index);
        EXPECT_EQ(first.Generation, second.Generation);

        builder.AddPass(
            "Inspect",
            { .Images = {{ first, Read }} },
            [first, weak](const RenderGraphPassContext& context)
            {
                EXPECT_EQ(context.GetImage(first), weak.lock());
            },
            ERGPassFlags::NeverCull
        );
        image.reset();

        const auto graph = std::move(builder).Build();
        ASSERT_TRUE(graph);
        EXPECT_FALSE(weak.expired());
        graph->Execute(CreateCommandBuffer());
    }

    EXPECT_TRUE(weak.expired());
}

TEST(RenderGraphTest, RejectsInvalidAndWrongTypeHandles)
{
    RenderGraphBuilder wrongType(GetContext());
    const auto image = wrongType.RegisterExternalImage("Image", CreateImage());
    wrongType.MarkOutput(SRGBufferHandle{ image.Index, image.Generation });
    EXPECT_FALSE(std::move(wrongType).Build());

    RenderGraphBuilder invalid(GetContext());
    invalid.MarkOutput(SRGImageHandle{});
    EXPECT_FALSE(std::move(invalid).Build());

    RenderGraphBuilder access(GetContext());
    const auto pass = access.AddPass(
        "Read",
        { .Images = {{ SRGImageHandle{}, Read }} },
        Skip
    );
    EXPECT_FALSE(pass.IsValid());
    EXPECT_FALSE(std::move(access).Build());
}

TEST(RenderGraphTest, RejectsForeignHandlesWithoutValidation)
{
    const ScopedValidation validation(false);

    RenderGraphBuilder first(GetContext());
    const auto foreign = first.RegisterExternalImage("First", CreateImage());

    RenderGraphBuilder second(GetContext());
    second.RegisterExternalImage("Second", CreateImage());
    second.MarkOutput(foreign);
    EXPECT_FALSE(std::move(second).Build());
}

TEST(RenderGraphTest, FindsRegisteredImagesWithoutRepeatingTheirContents)
{
    const auto image = CreateImage();

    RenderGraphBuilder builder(GetContext());
    builder.RegisterExternalBuffer("Buffer", CreateBuffer());
    EXPECT_FALSE(builder.FindImage(image).IsValid());
    EXPECT_FALSE(builder.FindImage(nullptr).IsValid());

    const auto handle = builder.RegisterExternalImage(
        "Image",
        image,
        ERGInitialContents::None
    );
    const auto found = builder.FindImage(image);
    ASSERT_TRUE(found.IsValid());
    EXPECT_EQ(found.Index, handle.Index);
    EXPECT_FALSE(builder.FindImage(CreateImage()).IsValid());
}

TEST(RenderGraphTest, RejectsConflictingInitialContentsWithValidation)
{
    const ScopedValidation validation(true);
    if (!RenderGraphValidator::IsEnabled())
        GTEST_SKIP() << "Dist builds have no validation.";

    RenderGraphBuilder builder(GetContext());
    const auto image = CreateImage();
    EXPECT_TRUE(builder.RegisterExternalImage("Image", image).IsValid());

    const auto alias = builder.RegisterExternalImage("Alias", image, ERGInitialContents::None);
    EXPECT_FALSE(alias.IsValid());
    EXPECT_FALSE(std::move(builder).Build());
}

TEST(RenderGraphTest, RejectsDuplicateAccessesWithoutValidation)
{
    const ScopedValidation validation(false);

    RenderGraphBuilder images(GetContext());
    const auto image = images.RegisterExternalImage("Image", CreateImage());
    const auto imagePass = images.AddPass(
        "ReadThenWrite",
        { .Images = {{ image, Read }, { image, Write }} },
        Skip
    );
    EXPECT_FALSE(imagePass.IsValid());
    EXPECT_FALSE(std::move(images).Build());

    RenderGraphBuilder buffers(GetContext());
    const auto buffer = buffers.RegisterExternalBuffer("Buffer", CreateBuffer());
    const auto bufferPass = buffers.AddPass(
        "WriteThenRead",
        { .Buffers = {{ buffer, Write }, { buffer, Read }} },
        Skip
    );
    EXPECT_FALSE(bufferPass.IsValid());
    EXPECT_FALSE(std::move(buffers).Build());
}

TEST(RenderGraphTest, RejectsUndeclaredResourcesWithValidation)
{
    const ScopedValidation validation(true);
    if (!RenderGraphValidator::IsEnabled())
        GTEST_SKIP() << "Dist builds have no validation.";

    RenderGraphBuilder builder(GetContext());
    const auto buffer = builder.RegisterExternalBuffer("Buffer", CreateBuffer());
    const auto image = builder.RegisterExternalImage("NotDeclared", CreateImage());

    std::vector<std::string> calls;
    builder.AddPass(
        "InvalidAccess",
        { .Buffers = {{ buffer, Read }} },
        [buffer, image](const RenderGraphPassContext& context)
        {
            EXPECT_TRUE(context.GetBuffer(buffer));
            EXPECT_FALSE(context.GetImage(image));
        },
        ERGPassFlags::NeverCull
    );
    builder.AddPass("Later", {}, Record(calls, "Later"), ERGPassFlags::NeverCull);

    const auto graph = std::move(builder).Build();
    ASSERT_TRUE(graph);
    graph->Execute(CreateCommandBuffer());
    EXPECT_THAT(calls, ElementsAre("Later"));
}

TEST(RenderGraphTest, RejectsEmptyBuffersWithValidation)
{
    const ScopedValidation validation(true);
    if (!RenderGraphValidator::IsEnabled())
        GTEST_SKIP() << "Dist builds have no validation.";

    RenderGraphBuilder builder(GetContext());
    const auto buffer = CreateRef<NiceMock<GraphBuffer>>(0);
    EXPECT_FALSE(builder.RegisterExternalBuffer("Empty", buffer).IsValid());
    EXPECT_FALSE(std::move(builder).Build());
}

TEST(RenderGraphTest, AcceptsMisuseThatCannotCrashWithoutValidation)
{
    const ScopedValidation validation(false);

    RenderGraphBuilder builder(GetContext());
    const auto image = CreateImage();
    const auto handle = builder.RegisterExternalImage("Image", image);
    const auto alias = builder.RegisterExternalImage("Alias", image, ERGInitialContents::None);
    EXPECT_TRUE(alias.IsValid());

    const auto empty = CreateRef<NiceMock<GraphBuffer>>(0);
    EXPECT_TRUE(builder.RegisterExternalBuffer("Empty", empty).IsValid());

    bool called = false;
    builder.AddPass(
        "Undeclared",
        {},
        [&called, &image, handle](const RenderGraphPassContext& context)
        {
            called = true;
            EXPECT_EQ(context.GetImage(handle), image);
        },
        ERGPassFlags::NeverCull
    );

    const auto graph = std::move(builder).Build();
    ASSERT_TRUE(graph);
    graph->Execute(CreateCommandBuffer());
    EXPECT_TRUE(called);
}

TEST(RenderGraphTest, FindsItsValidationFlagByName)
{
    const ScopedValidation validation(false);

    auto* flag = ValidationFlag::Find("RenderGraph.Validation");
    ASSERT_NE(flag, nullptr);

    flag->Enable();
    EXPECT_EQ(RenderGraphValidator::IsEnabled(), flag->IsEnabled());

    flag->Disable();
    EXPECT_FALSE(RenderGraphValidator::IsEnabled());
}

TEST(RenderGraphTest, ResolvesInvalidHandlesToNull)
{
    RenderGraphBuilder builder(GetContext());
    bool called = false;
    builder.AddPass(
        "InvalidHandle",
        {},
        [&called](const RenderGraphPassContext& context)
        {
            called = true;
            EXPECT_FALSE(context.GetImage({}));
            EXPECT_FALSE(context.GetBuffer({}));
        },
        ERGPassFlags::NeverCull
    );

    const auto graph = std::move(builder).Build();
    ASSERT_TRUE(graph);
    graph->Execute(CreateCommandBuffer());
    EXPECT_TRUE(called);
}

TEST(RenderGraphTest, ExecutesMoreThanOnce)
{
    RenderGraphBuilder builder(GetContext());
    std::vector<std::string> calls;
    builder.AddPass("Pass", {}, Record(calls, "Pass"), ERGPassFlags::NeverCull);

    const auto graph = std::move(builder).Build();
    ASSERT_TRUE(graph);
    graph->Execute(CreateCommandBuffer());
    graph->Execute(CreateCommandBuffer());
    EXPECT_THAT(calls, ElementsAre("Pass", "Pass"));
}

TEST(RenderGraphTest, IgnoresDeclarationsAfterBuild)
{
    RenderGraphBuilder builder(GetContext());
    std::vector<std::string> calls;
    builder.AddPass("Once", {}, Record(calls, "Once"), ERGPassFlags::NeverCull);

    const auto graph = std::move(builder).Build();
    ASSERT_TRUE(graph);

    EXPECT_FALSE(builder.RegisterExternalImage("Late", CreateImage()).IsValid());
    EXPECT_FALSE(builder.RegisterExternalBuffer("Late", CreateBuffer()).IsValid());
    EXPECT_FALSE(builder.AddPass("Late", {}, Skip).IsValid());
    EXPECT_FALSE(std::move(builder).Build());

    graph->Execute(CreateCommandBuffer());
    EXPECT_THAT(calls, ElementsAre("Once"));
}

TEST(RenderGraphTest, ExecutesAfterBeingMoved)
{
    RenderGraphBuilder builder(GetContext());
    const auto image = CreateImage();
    const auto handle = builder.RegisterExternalImage("Image", image);
    builder.AddPass(
        "Inspect",
        { .Images = {{ handle, Read }} },
        [handle, image](const RenderGraphPassContext& context)
        {
            EXPECT_EQ(context.GetImage(handle), image);
        },
        ERGPassFlags::NeverCull
    );

    auto built = std::move(builder).Build();
    ASSERT_TRUE(built);

    const RenderGraph graph = std::move(*built);
    EXPECT_EQ(graph.GetPasses().size(), 1u);
    graph.Execute(CreateCommandBuffer());
}

TEST(RenderGraphTest, CullsAllPassesWithoutOutputsAndPreservesExplicitSideEffects)
{
    RenderGraphBuilder builder(GetContext());
    std::vector<std::string> calls;
    builder.AddPass("Unused", {}, Record(calls, "Unused"));
    builder.AddPass(
        "SideEffect",
        {},
        Record(calls, "SideEffect"),
        ERGPassFlags::NeverCull
    );

    const auto graph = std::move(builder).Build();
    ASSERT_TRUE(graph);
    graph->Execute(CreateCommandBuffer());
    EXPECT_THAT(calls, ElementsAre("SideEffect"));
}

TEST(RenderGraphTest, BuildsAndExecutesAnEmptyGraph)
{
    const auto graph = RenderGraphBuilder(GetContext()).Build();
    ASSERT_TRUE(graph);
    EXPECT_TRUE(graph->GetPasses().empty());
    graph->Execute(CreateCommandBuffer());
}

TEST(RenderGraphTest, RejectsNullResourcesAndCallbacks)
{
    RenderGraphBuilder image(GetContext());
    EXPECT_FALSE(image.RegisterExternalImage("Null", nullptr).IsValid());
    EXPECT_FALSE(std::move(image).Build());

    RenderGraphBuilder buffer(GetContext());
    EXPECT_FALSE(buffer.RegisterExternalBuffer("Null", nullptr).IsValid());
    EXPECT_FALSE(std::move(buffer).Build());

    RenderGraphBuilder callback(GetContext());
    EXPECT_FALSE(callback.AddPass("Missing", {}, {}).IsValid());
    EXPECT_FALSE(std::move(callback).Build());
}

TEST(RenderGraphTest, IgnoresValidDeclarationsAfterAFailure)
{
    RenderGraphBuilder builder(GetContext());
    EXPECT_FALSE(builder.RegisterExternalImage("Null", nullptr).IsValid());
    EXPECT_FALSE(builder.RegisterExternalImage("Valid", CreateImage()).IsValid());
    EXPECT_FALSE(builder.AddPass("Valid", {}, Skip).IsValid());
    EXPECT_FALSE(std::move(builder).Build());
}

TEST(RenderGraphTest, RejectsResourcesWithoutStorageAtRegistration)
{
    const auto image = CreateImage();
    ON_CALL(*image, IsValid()).WillByDefault(Return(false));
    RenderGraphBuilder imageBuilder(GetContext());
    EXPECT_FALSE(imageBuilder.RegisterExternalImage("Image", image).IsValid());
    EXPECT_FALSE(std::move(imageBuilder).Build());

    const auto buffer = CreateBuffer();
    ON_CALL(*buffer, IsValid()).WillByDefault(Return(false));
    RenderGraphBuilder bufferBuilder(GetContext());
    EXPECT_FALSE(bufferBuilder.RegisterExternalBuffer("Buffer", buffer).IsValid());
    EXPECT_FALSE(std::move(bufferBuilder).Build());
}

TEST(RenderGraphTest, ResolvesResourcesThatLostTheirStorageToNull)
{
    const auto image = CreateImage();
    const auto buffer = CreateBuffer();

    RenderGraphBuilder builder(GetContext());
    const auto imageHandle = builder.RegisterExternalImage("Image", image);
    const auto bufferHandle = builder.RegisterExternalBuffer("Buffer", buffer);

    bool called = false;
    builder.AddPass(
        "Use",
        {
            .Images = {{ imageHandle, Read }},
            .Buffers = {{ bufferHandle, Read }}
        },
        [&called, imageHandle, bufferHandle](const RenderGraphPassContext& context)
        {
            called = true;
            EXPECT_FALSE(context.GetImage(imageHandle));
            EXPECT_FALSE(context.GetBuffer(bufferHandle));
        },
        ERGPassFlags::NeverCull
    );

    const auto graph = std::move(builder).Build();
    ASSERT_TRUE(graph);

    ON_CALL(*image, IsValid()).WillByDefault(Return(false));
    ON_CALL(*buffer, IsValid()).WillByDefault(Return(false));

    graph->Execute(CreateCommandBuffer());
    EXPECT_TRUE(called);
}

TEST(RenderGraphTest, BuildsAndExecutesTwentyThousandIndependentRoots)
{
    constexpr uint32_t count = 20'000;

    RenderGraphBuilder builder(GetContext());
    uint32_t executed = 0;
    for (uint32_t index = 0; index < count; ++index)
    {
        builder.AddPass(
            "SideEffect",
            {},
            [&executed](const RenderGraphPassContext&)
            {
                ++executed;
            },
            ERGPassFlags::NeverCull
        );
    }

    const auto graph = std::move(builder).Build();
    ASSERT_TRUE(graph);
    EXPECT_EQ(graph->GetPasses().size(), count);
    graph->Execute(CreateCommandBuffer());
    EXPECT_EQ(executed, count);
}

TEST(RenderGraphTest, DeduplicatesWideDependenciesInDeclarationOrder)
{
    constexpr uint32_t readers = 2'048;

    RenderGraphBuilder builder(GetContext());
    const auto image = builder.RegisterExternalImage("Image", CreateImage());
    const auto buffer = builder.RegisterExternalBuffer("Buffer", CreateBuffer());
    const SRGPassParameters write{
        .Images = {{ image, Write }},
        .Buffers = {{ buffer, Write }}
    };
    const SRGPassParameters read{
        .Images = {{ image, Read }},
        .Buffers = {{ buffer, Read }}
    };

    builder.AddPass("Producer", write, Skip);
    for (uint32_t index = 0; index < readers; ++index)
        builder.AddPass("Reader", read, Skip, ERGPassFlags::NeverCull);
    builder.AddPass("Replace", write, Skip);
    builder.MarkOutput(image);
    builder.MarkOutput(buffer);

    const auto graph = std::move(builder).Build();
    ASSERT_TRUE(graph);

    const auto passes = graph->GetPasses();
    for (uint32_t index = 1; index <= readers; ++index)
    {
        ASSERT_EQ(passes[index].Dependencies.size(), 1u);
        EXPECT_EQ(passes[index].Dependencies[0].Index, 0u);
    }

    const auto& dependencies = passes.back().Dependencies;
    ASSERT_EQ(dependencies.size(), readers + 1);
    for (uint32_t index = 0; index <= readers; ++index)
        EXPECT_EQ(dependencies[index].Index, index);

    graph->Execute(CreateCommandBuffer());
}

TEST(RenderGraphTest, FirstAccessWaitsForUnknownEarlierWork)
{
    RenderGraphBuilder builder(GetContext());
    const auto image = CreateImage();
    const auto input = builder.RegisterExternalImage("Input", image);
    const auto output = builder.RegisterExternalBuffer(
        "Output",
        CreateBuffer(),
        ERGInitialContents::None
    );
    builder.AddPass(
        "Pass",
        { .Images = {{ input, Read }}, .Buffers = {{ output, Write }} },
        Skip
    );
    builder.MarkOutput(output);

    const auto graph = std::move(builder).Build();
    ASSERT_TRUE(graph);

    const auto& pass = graph->GetPasses()[0];
    EXPECT_THAT(
        pass.Barriers,
        ElementsAre(
            IsBarrier(input, EResourceAccess::Unknown, Read),
            IsBarrier(output, EResourceAccess::Unknown, Write)
        )
    );
}

TEST(RenderGraphTest, ReadsSinceTheLastWriteShareOneBarrier)
{
    RenderGraphBuilder builder(GetContext());
    const auto image = builder.RegisterExternalImage("Image", CreateImage());
    constexpr auto target = EResourceAccess::RenderTarget;
    constexpr auto computeRead = EResourceAccess::ShaderReadCompute;

    builder.AddPass("Draw", { .RenderTargets = {{ image }} }, Skip);
    builder.AddPass("First", { .Images = {{ image, Read }} }, Skip, ERGPassFlags::NeverCull);
    builder.AddPass(
        "Second",
        { .Images = {{ image, computeRead }} },
        Skip,
        ERGPassFlags::NeverCull
    );
    builder.AddPass("Update", { .Images = {{ image, Write }} }, Skip);
    builder.MarkOutput(image);

    const auto graph = std::move(builder).Build();
    ASSERT_TRUE(graph);

    const auto passes = graph->GetPasses();
    EXPECT_THAT(
        passes[1].Barriers,
        ElementsAre(IsBarrier(image, target, Read | computeRead))
    );
    EXPECT_TRUE(passes[2].Barriers.empty());
    EXPECT_THAT(
        passes[3].Barriers,
        ElementsAre(IsBarrier(image, target | Read | computeRead, Write))
    );
}

TEST(RenderGraphTest, ConsecutiveWritesWaitForEachOther)
{
    RenderGraphBuilder builder(GetContext());
    const auto buffer = builder.RegisterExternalBuffer("Buffer", CreateBuffer());
    builder.AddPass("First", { .Buffers = {{ buffer, Write }} }, Skip);
    builder.AddPass("Second", { .Buffers = {{ buffer, Write }} }, Skip);
    builder.MarkOutput(buffer);

    const auto graph = std::move(builder).Build();
    ASSERT_TRUE(graph);
    EXPECT_THAT(
        graph->GetPasses()[1].Barriers,
        ElementsAre(IsBarrier(buffer, Write, Write))
    );
}

TEST(RenderGraphTest, SynchronizesExternalAccessWithLaterPasses)
{
    constexpr auto vertices = EResourceAccess::VertexBuffer;
    constexpr auto usage = EBufferUsage::StorageBuffer | EBufferUsage::VertexBuffer;

    RenderGraphBuilder builder(GetContext());
    const auto buffer = builder.RegisterExternalBuffer(
        "Buffer",
        CreateRef<NiceMock<GraphBuffer>>(16, usage),
        ERGInitialContents::None
    );
    builder.AddPass("Earlier", {}, Skip, ERGPassFlags::NeverCull);
    builder.AddPass("Write", { .Buffers = {{ buffer, Write }} }, Skip);
    builder.UseExternalAccess(buffer, vertices);
    builder.AddPass("Culled", {}, Skip);
    builder.AddPass("First", {}, Skip, ERGPassFlags::NeverCull);
    builder.AddPass("Second", {}, Skip, ERGPassFlags::NeverCull);

    const auto graph = std::move(builder).Build();
    ASSERT_TRUE(graph);

    const auto passes = graph->GetPasses();
    ASSERT_EQ(passes.size(), 5u);
    EXPECT_TRUE(passes[0].Barriers.empty());
    EXPECT_FALSE(passes[1].Culled);
    EXPECT_TRUE(passes[2].Culled);
    EXPECT_THAT(passes[3].Barriers, ElementsAre(IsBarrier(buffer, Write, vertices)));
    EXPECT_TRUE(passes[4].Barriers.empty());

    ASSERT_EQ(passes[4].Dependencies.size(), 1u);
    EXPECT_EQ(passes[4].Dependencies[0].Index, 1u);
}

TEST(RenderGraphTest, CullsWritersWhenNoLaterPassNeedsTheirExternalAccess)
{
    RenderGraphBuilder builder(GetContext());
    const auto buffer = builder.RegisterExternalBuffer("Buffer", CreateBuffer());
    builder.AddPass("Write", { .Buffers = {{ buffer, Write }} }, Skip);
    builder.UseExternalAccess(buffer, EResourceAccess::ShaderReadGraphics);
    builder.AddPass("Unused", {}, Skip);

    const auto graph = std::move(builder).Build();
    ASSERT_TRUE(graph);
    EXPECT_TRUE(graph->GetPasses()[0].Culled);
    EXPECT_TRUE(graph->GetPasses()[1].Culled);
}

TEST(RenderGraphTest, RejectsInvalidExternalAccesses)
{
    const auto accepts = [](const EResourceAccess access)
    {
        RenderGraphBuilder builder(GetContext());
        const auto buffer = builder.RegisterExternalBuffer("Buffer", CreateBuffer());
        builder.UseExternalAccess(buffer, access);
        return std::move(builder).Build().has_value();
    };
    EXPECT_TRUE(accepts(EResourceAccess::ShaderReadGraphics));
    EXPECT_FALSE(accepts(EResourceAccess::None));
    EXPECT_FALSE(accepts(EResourceAccess::Unknown));
    EXPECT_FALSE(accepts(EResourceAccess::ShaderWriteCompute));

    RenderGraphBuilder invalid(GetContext());
    invalid.UseExternalAccess({}, EResourceAccess::ShaderReadGraphics);
    EXPECT_FALSE(std::move(invalid).Build());

    RenderGraphBuilder repeated(GetContext());
    const auto twice = repeated.RegisterExternalBuffer("Buffer", CreateBuffer());
    repeated.UseExternalAccess(twice, EResourceAccess::ShaderReadGraphics);
    repeated.UseExternalAccess(twice, EResourceAccess::ShaderReadGraphics);
    EXPECT_FALSE(std::move(repeated).Build());

    RenderGraphBuilder declared(GetContext());
    const auto buffer = declared.RegisterExternalBuffer("Buffer", CreateBuffer());
    declared.UseExternalAccess(buffer, EResourceAccess::ShaderReadGraphics);
    const auto pass = declared.AddPass("Write", { .Buffers = {{ buffer, Write }} }, Skip);
    EXPECT_FALSE(pass.IsValid());
    EXPECT_FALSE(std::move(declared).Build());

    RenderGraphBuilder unwritten(GetContext());
    const auto empty = unwritten.RegisterExternalBuffer(
        "Buffer",
        CreateBuffer(),
        ERGInitialContents::None
    );
    unwritten.UseExternalAccess(empty, EResourceAccess::ShaderReadGraphics);
    unwritten.AddPass("Read", {}, Skip);
    EXPECT_FALSE(std::move(unwritten).Build());
}

TEST(RenderGraphTest, RejectsExternalAccessThatTheUsageDoesNotAllowWithValidation)
{
    const ScopedValidation validation(true);
    if (!RenderGraphValidator::IsEnabled())
        GTEST_SKIP() << "Dist builds have no validation.";

    RenderGraphBuilder builder(GetContext());
    const auto buffer = builder.RegisterExternalBuffer("Buffer", CreateBuffer());
    builder.UseExternalAccess(buffer, EResourceAccess::VertexBuffer);
    EXPECT_FALSE(std::move(builder).Build());
}

TEST(RenderGraphTest, BarriersSkipCulledPasses)
{
    RenderGraphBuilder builder(GetContext());
    const auto image = builder.RegisterExternalImage("Image", CreateImage());
    constexpr auto target = EResourceAccess::RenderTarget;
    constexpr auto computeRead = EResourceAccess::ShaderReadCompute;

    builder.AddPass("Draw", { .RenderTargets = {{ image }} }, Skip);
    builder.AddPass("Unused", { .Images = {{ image, computeRead }} }, Skip);
    builder.AddPass("Read", { .Images = {{ image, Read }} }, Skip, ERGPassFlags::NeverCull);
    builder.AddPass("Update", { .RenderTargets = {{ image }} }, Skip);
    builder.MarkOutput(image);

    const auto graph = std::move(builder).Build();
    ASSERT_TRUE(graph);

    const auto passes = graph->GetPasses();
    ASSERT_TRUE(passes[1].Culled);
    EXPECT_TRUE(passes[1].Barriers.empty());
    EXPECT_THAT(passes[2].Barriers, ElementsAre(IsBarrier(image, target, Read)));
    EXPECT_THAT(passes[3].Barriers, ElementsAre(IsBarrier(image, target | Read, target)));
}

TEST(RenderGraphTest, WritesAfterReadsStillWaitForUnknownEarlierWork)
{
    RenderGraphBuilder builder(GetContext());
    const auto image = builder.RegisterExternalImage("Image", CreateImage());
    builder.AddPass("Read", { .Images = {{ image, Read }} }, Skip, ERGPassFlags::NeverCull);
    builder.AddPass("Write", { .Images = {{ image, Write }} }, Skip);
    builder.MarkOutput(image);

    const auto graph = std::move(builder).Build();
    ASSERT_TRUE(graph);
    EXPECT_THAT(
        graph->GetPasses()[1].Barriers,
        ElementsAre(IsBarrier(image, EResourceAccess::Unknown | Read, Write))
    );
}

TEST(RenderGraphTest, RejectsMissingAndUnknownAccessesWithoutValidation)
{
    const ScopedValidation validation(false);

    for (const auto access : { EResourceAccess::None, EResourceAccess::Unknown })
    {
        RenderGraphBuilder images(GetContext());
        const auto image = images.RegisterExternalImage("Image", CreateImage());
        const auto imagePass = images.AddPass("Pass", { .Images = {{ image, access }} }, Skip);
        EXPECT_FALSE(imagePass.IsValid());
        EXPECT_FALSE(std::move(images).Build());

        RenderGraphBuilder buffers(GetContext());
        const auto buffer = buffers.RegisterExternalBuffer("Buffer", CreateBuffer());
        const auto bufferPass = buffers.AddPass(
            "Pass",
            { .Buffers = {{ buffer, access }} },
            Skip
        );
        EXPECT_FALSE(bufferPass.IsValid());
        EXPECT_FALSE(std::move(buffers).Build());
    }
}

TEST(RenderGraphTest, RejectsWritesCombinedWithOtherAccessesWithValidation)
{
    const ScopedValidation validation(true);
    if (!RenderGraphValidator::IsEnabled())
        GTEST_SKIP() << "Dist builds have no validation.";

    RenderGraphBuilder builder(GetContext());
    const auto image = builder.RegisterExternalImage("Image", CreateImage());
    const auto pass = builder.AddPass(
        "ReadAndWrite",
        { .Images = {{ image, Read | Write }} },
        Skip
    );
    EXPECT_FALSE(pass.IsValid());
}

TEST(RenderGraphTest, RejectsAccessesThatTheResourceUsageDoesNotAllow)
{
    const ScopedValidation validation(true);
    if (!RenderGraphValidator::IsEnabled())
        GTEST_SKIP() << "Dist builds have no validation.";

    const auto acceptsImage = [](const EImageUsage usage, const EResourceAccess access)
    {
        RenderGraphBuilder builder(GetContext());
        const auto image = CreateRef<NiceMock<GraphImage>>(usage);
        const auto handle = builder.RegisterExternalImage("Image", image);
        return builder.AddPass("Pass", { .Images = {{ handle, access }} }, Skip).IsValid();
    };
    EXPECT_TRUE(acceptsImage(EImageUsage::Sampled, Read));
    EXPECT_TRUE(acceptsImage(EImageUsage::Storage, Read));
    EXPECT_FALSE(acceptsImage(EImageUsage::Sampled, Write));
    EXPECT_FALSE(acceptsImage(EImageUsage::Sampled, Read | EResourceAccess::TransferSrc));
    EXPECT_FALSE(acceptsImage(EImageUsage::Sampled, EResourceAccess::VertexBuffer));

    const auto acceptsRenderTarget = [](const EImageUsage usage)
    {
        RenderGraphBuilder builder(GetContext());
        const auto image = CreateRef<NiceMock<GraphImage>>(usage);
        const auto handle = builder.RegisterExternalImage("Image", image);
        const SRGPassParameters parameters{ .RenderTargets = {{ handle }} };
        return builder.AddPass("Pass", parameters, Skip).IsValid();
    };
    EXPECT_TRUE(acceptsRenderTarget(EImageUsage::RenderTarget));
    EXPECT_FALSE(acceptsRenderTarget(EImageUsage::Sampled));

    const auto acceptsBuffer = [](const EBufferUsage usage, const EResourceAccess access)
    {
        RenderGraphBuilder builder(GetContext());
        const auto buffer = CreateRef<NiceMock<GraphBuffer>>(16, usage);
        const auto handle = builder.RegisterExternalBuffer("Buffer", buffer);
        return builder.AddPass("Pass", { .Buffers = {{ handle, access }} }, Skip).IsValid();
    };
    constexpr auto vertexAndIndex = EResourceAccess::VertexBuffer |
        EResourceAccess::IndexBuffer;
    EXPECT_TRUE(acceptsBuffer(EBufferUsage::StorageBuffer, Write));
    EXPECT_TRUE(acceptsBuffer(
        EBufferUsage::VertexBuffer | EBufferUsage::IndexBuffer,
        vertexAndIndex
    ));
    EXPECT_FALSE(acceptsBuffer(EBufferUsage::VertexBuffer, vertexAndIndex));
    EXPECT_FALSE(acceptsBuffer(EBufferUsage::UniformBuffer, Read));
    EXPECT_FALSE(acceptsBuffer(EBufferUsage::StorageBuffer, EResourceAccess::RenderTarget));
}

TEST(RenderGraphTest, RejectsRenderTargetsWithSeveralSubresources)
{
    const ScopedValidation validation(true);
    if (!RenderGraphValidator::IsEnabled())
        GTEST_SKIP() << "Dist builds have no validation.";

    const auto accepts = [](
        const uint32_t mipLevels,
        const uint32_t arrayLayers,
        const uint32_t depth
    )
    {
        const SImageCreateInfo info{
            .Width = 4,
            .Height = 4,
            .Depth = depth,
            .Type = depth > 1 ? EImageType::_3D : EImageType::_2D,
            .Format = EImageFormat::R8G8B8A8_UNORM,
            .MipLevels = mipLevels,
            .ArrayLayers = arrayLayers,
            .Usage = EImageUsage::RenderTarget
        };
        RenderGraphBuilder builder(GetContext());
        const auto image = CreateRef<NiceMock<GraphImage>>(info);
        const auto handle = builder.RegisterExternalImage("Image", image);
        const SRGPassParameters parameters{ .RenderTargets = {{ handle }} };
        return builder.AddPass("Pass", parameters, Skip).IsValid();
    };
    EXPECT_TRUE(accepts(1, 1, 1));
    EXPECT_FALSE(accepts(2, 1, 1));
    EXPECT_FALSE(accepts(1, 2, 1));
    EXPECT_FALSE(accepts(1, 1, 2));
}

TEST(RenderGraphTest, RecordsTheBarriersOfEachPassBeforeItsCallback)
{
    RenderGraphBuilder builder(GetContext());
    const auto image = CreateImage();
    const auto buffer = CreateBuffer();
    const auto imageHandle = builder.RegisterExternalImage("Image", image);
    const auto bufferHandle = builder.RegisterExternalBuffer("Buffer", buffer);
    const auto cmd = CreateCommandBuffer();

    std::vector<size_t> batchesBeforePass;
    const auto record = [&cmd, &batchesBeforePass](const RenderGraphPassContext& context)
    {
        EXPECT_EQ(context.GetCommandBuffer(), cmd);
        batchesBeforePass.push_back(cmd->Batches.size());
    };

    builder.AddPass(
        "Write",
        { .Images = {{ imageHandle, Write }}, .Buffers = {{ bufferHandle, Write }} },
        record
    );
    builder.AddPass("Unused", { .Images = {{ imageHandle, Read }} }, record);
    builder.AddPass("NoAccess", {}, record, ERGPassFlags::NeverCull);
    builder.AddPass(
        "Read",
        { .Images = {{ imageHandle, Read }} },
        record,
        ERGPassFlags::NeverCull
    );
    builder.MarkOutput(bufferHandle);

    const auto graph = std::move(builder).Build();
    ASSERT_TRUE(graph);
    graph->Execute(cmd);

    EXPECT_THAT(batchesBeforePass, ElementsAre(1u, 1u, 2u));
    ASSERT_EQ(cmd->Batches.size(), 2u);

    const auto& first = cmd->Batches[0];
    ASSERT_EQ(first.size(), 2u);
    EXPECT_TRUE(first[0].Resource == (std::variant<Image*, Buffer*>(image.get())));
    EXPECT_EQ(first[0].Before, EResourceAccess::Unknown);
    EXPECT_EQ(first[0].After, Write);
    EXPECT_TRUE(first[1].Resource == (std::variant<Image*, Buffer*>(buffer.get())));
    EXPECT_EQ(first[1].Before, EResourceAccess::Unknown);
    EXPECT_EQ(first[1].After, Write);

    const auto& second = cmd->Batches[1];
    ASSERT_EQ(second.size(), 1u);
    EXPECT_TRUE(second[0].Resource == (std::variant<Image*, Buffer*>(image.get())));
    EXPECT_EQ(second[0].Before, Write);
    EXPECT_EQ(second[0].After, Read);
}

TEST(RenderGraphTest, SkipsBarriersOfResourcesThatLostTheirStorage)
{
    RenderGraphBuilder builder(GetContext());
    const auto image = CreateImage();
    const auto handle = builder.RegisterExternalImage("Image", image);
    builder.AddPass("Pass", { .Images = {{ handle, Write }} }, Skip);
    builder.MarkOutput(handle);

    const auto graph = std::move(builder).Build();
    ASSERT_TRUE(graph);
    ON_CALL(*image, IsValid()).WillByDefault(Return(false));

    const auto cmd = CreateCommandBuffer();
    graph->Execute(cmd);
    EXPECT_TRUE(cmd->Batches.empty());
}

TEST(RenderGraphTest, ExecutesNothingWithoutACommandBuffer)
{
    RenderGraphBuilder builder(GetContext());
    std::vector<std::string> calls;
    builder.AddPass("Pass", {}, Record(calls, "Pass"), ERGPassFlags::NeverCull);

    const auto graph = std::move(builder).Build();
    ASSERT_TRUE(graph);
    graph->Execute(nullptr);
    EXPECT_TRUE(calls.empty());
}

TEST(RenderGraphTest, RendersToTheWholeRenderTargetAroundTheCallback)
{
    RenderGraphBuilder builder(GetContext());
    const auto image = CreateImage();
    const auto handle = builder.RegisterExternalImage("Image", image);
    const auto cmd = CreateCommandBuffer();

    const glm::vec4 clearColor(0.1f, 0.2f, 0.3f, 0.4f);
    builder.AddPass(
        "Draw",
        { .RenderTargets = {{ handle, ELoadAction::Clear, clearColor }} },
        [&](const RenderGraphPassContext& context)
        {
            EXPECT_EQ(context.GetImage(handle), image);
            cmd->Commands.emplace_back("Callback");
        }
    );
    builder.MarkOutput(handle);

    const auto graph = std::move(builder).Build();
    ASSERT_TRUE(graph);
    graph->Execute(cmd);

    EXPECT_THAT(
        cmd->Commands,
        ElementsAre(
            "Barrier",
            "BeginRendering",
            "SetViewports",
            "SetScissors",
            "Callback",
            "EndRendering"
        )
    );

    ASSERT_EQ(cmd->Renderings.size(), 1u);
    const auto& rendering = cmd->Renderings[0];
    ASSERT_EQ(rendering.RenderTargets.size(), 1u);
    EXPECT_EQ(rendering.RenderTargets[0].Image, image);
    EXPECT_FALSE(rendering.DepthStencil);
    EXPECT_EQ(rendering.RenderTargets[0].LoadAction, ELoadAction::Clear);
    EXPECT_EQ(rendering.RenderTargets[0].ClearColor, clearColor);
    EXPECT_EQ(rendering.RenderArea.Width, 4u);
    EXPECT_EQ(rendering.RenderArea.Height, 4u);

    ASSERT_EQ(cmd->Viewports.size(), 1u);
    EXPECT_EQ(cmd->Viewports[0].Width, 4.0f);
    EXPECT_EQ(cmd->Viewports[0].Height, 4.0f);
    EXPECT_EQ(cmd->Viewports[0].MaxDepth, 1.0f);
    ASSERT_EQ(cmd->Scissors.size(), 1u);
    EXPECT_EQ(cmd->Scissors[0].Extent.Width, 4u);
    EXPECT_EQ(cmd->Scissors[0].Extent.Height, 4u);
}

TEST(RenderGraphTest, OnlyLoadingKeepsTheEarlierWritersOfARenderTarget)
{
    for (const auto action : { ELoadAction::Load, ELoadAction::Clear, ELoadAction::NoAction })
    {
        SCOPED_TRACE((int)action);

        RenderGraphBuilder builder(GetContext());
        const auto image = builder.RegisterExternalImage("Image", CreateImage());
        builder.AddPass("Old", { .RenderTargets = {{ image }} }, Skip);
        builder.AddPass("New", { .RenderTargets = {{ image, action }} }, Skip);
        builder.MarkOutput(image);

        const auto graph = std::move(builder).Build();
        ASSERT_TRUE(graph);

        const auto passes = graph->GetPasses();
        const auto loads = action == ELoadAction::Load;
        const auto before = loads ? EResourceAccess::RenderTarget : EResourceAccess::Unknown;
        EXPECT_EQ(passes[0].Culled, !loads);
        EXPECT_FALSE(passes[1].Culled);
        EXPECT_THAT(
            passes[1].Barriers,
            ElementsAre(IsBarrier(image, before, EResourceAccess::RenderTarget))
        );
    }
}

TEST(RenderGraphTest, DiscardingARenderTargetStillWaitsForItsReaders)
{
    RenderGraphBuilder builder(GetContext());
    const auto image = builder.RegisterExternalImage("Image", CreateImage());
    const auto output = builder.RegisterExternalImage("Output", CreateImage());
    constexpr auto target = EResourceAccess::RenderTarget;

    builder.AddPass("Draw", { .RenderTargets = {{ image }} }, Skip);
    builder.AddPass("Read", { .Images = {{ image, Read }, { output, Write }} }, Skip);
    builder.AddPass("Replace", { .RenderTargets = {{ image, ELoadAction::NoAction }} }, Skip);
    builder.MarkOutput(image);
    builder.MarkOutput(output);

    const auto graph = std::move(builder).Build();
    ASSERT_TRUE(graph);

    const auto passes = graph->GetPasses();
    EXPECT_FALSE(passes[0].Culled);
    EXPECT_FALSE(passes[1].Culled);
    EXPECT_EQ(passes[2].Dependencies.size(), 2u);
    EXPECT_THAT(passes[2].Barriers, ElementsAre(IsBarrier(image, target | Read, target)));
}

TEST(RenderGraphTest, OnlyLoadingARenderTargetNeedsInitialContents)
{
    for (const auto action : { ELoadAction::Load, ELoadAction::Clear, ELoadAction::NoAction })
    {
        SCOPED_TRACE((int)action);

        RenderGraphBuilder builder(GetContext());
        const auto image = builder.RegisterExternalImage(
            "Image",
            CreateImage(),
            ERGInitialContents::None
        );
        builder.AddPass("Draw", { .RenderTargets = {{ image, action }} }, Skip);
        builder.MarkOutput(image);

        const auto graph = std::move(builder).Build();
        EXPECT_EQ(graph.has_value(), action != ELoadAction::Load);
    }
}

TEST(RenderGraphTest, RejectsMisdeclaredRenderTargetsWithoutValidation)
{
    const ScopedValidation validation(false);
    const auto isAccepted = [](const EResourceAccess access, const bool isRenderTarget)
    {
        RenderGraphBuilder builder(GetContext());
        const auto image = builder.RegisterExternalImage("Image", CreateImage());
        SRGPassParameters parameters{ .Images = {{ image, access }} };
        if (isRenderTarget)
            parameters.RenderTargets = {{ image }};
        return builder.AddPass("Pass", parameters, Skip).IsValid();
    };
    EXPECT_TRUE(isAccepted(Read, false));
    EXPECT_FALSE(isAccepted(Read, true));
    EXPECT_FALSE(isAccepted(EResourceAccess::RenderTarget, false));

    RenderGraphBuilder other(GetContext());
    const auto foreign = other.RegisterExternalImage("Foreign", CreateImage());
    for (const auto handle : { SRGImageHandle{}, foreign })
    {
        RenderGraphBuilder builder(GetContext());
        const auto pass = builder.AddPass("Pass", { .RenderTargets = {{ handle }} }, Skip);
        EXPECT_FALSE(pass.IsValid());
        EXPECT_FALSE(std::move(builder).Build());
    }
}

TEST(RenderGraphTest, SkipsPassesWhoseRenderTargetLostItsStorage)
{
    RenderGraphBuilder builder(GetContext());
    const auto image = CreateImage();
    const auto handle = builder.RegisterExternalImage("Image", image);

    std::vector<std::string> calls;
    builder.AddPass("Draw", { .RenderTargets = {{ handle }} }, Record(calls, "Draw"));
    builder.AddPass("After", {}, Record(calls, "After"), ERGPassFlags::NeverCull);
    builder.MarkOutput(handle);

    const auto graph = std::move(builder).Build();
    ASSERT_TRUE(graph);
    ON_CALL(*image, IsValid()).WillByDefault(Return(false));

    const auto cmd = CreateCommandBuffer();
    graph->Execute(cmd);
    EXPECT_THAT(calls, ElementsAre("After"));
    EXPECT_TRUE(cmd->Commands.empty());
}

TEST(RenderGraphTest, RendersToSeveralTargetsAtOnce)
{
    RenderGraphBuilder builder(GetContext());
    const std::array images{ CreateImage(), CreateImage() };
    const auto first = builder.RegisterExternalImage("First", images[0]);
    const auto second = builder.RegisterExternalImage("Second", images[1]);

    const glm::vec4 clearColor(0.1f, 0.2f, 0.3f, 0.4f);
    builder.AddPass(
        "Draw",
        { .RenderTargets = {{ first }, { second, ELoadAction::Clear, clearColor }} },
        [&](const RenderGraphPassContext& context)
        {
            EXPECT_EQ(context.GetImage(first), images[0]);
            EXPECT_EQ(context.GetImage(second), images[1]);
        }
    );
    builder.MarkOutput(second);

    const auto graph = std::move(builder).Build();
    ASSERT_TRUE(graph);

    constexpr auto target = EResourceAccess::RenderTarget;
    EXPECT_THAT(
        graph->GetPasses()[0].Barriers,
        ElementsAre(
            IsBarrier(first, EResourceAccess::Unknown, target),
            IsBarrier(second, EResourceAccess::Unknown, target)
        )
    );

    const auto cmd = CreateCommandBuffer();
    graph->Execute(cmd);

    ASSERT_EQ(cmd->Renderings.size(), 1u);
    const auto& targets = cmd->Renderings[0].RenderTargets;
    ASSERT_EQ(targets.size(), 2u);
    EXPECT_EQ(targets[0].Image, images[0]);
    EXPECT_EQ(targets[0].LoadAction, ELoadAction::Load);
    EXPECT_EQ(targets[1].Image, images[1]);
    EXPECT_EQ(targets[1].LoadAction, ELoadAction::Clear);
    EXPECT_EQ(targets[1].ClearColor, clearColor);
}

TEST(RenderGraphTest, EachRenderTargetKeepsOnlyTheWritersThatItLoads)
{
    RenderGraphBuilder builder(GetContext());
    const auto loaded = builder.RegisterExternalImage("Loaded", CreateImage());
    const auto cleared = builder.RegisterExternalImage("Cleared", CreateImage());

    builder.AddPass("Draw Loaded", { .RenderTargets = {{ loaded }} }, Skip);
    builder.AddPass("Draw Cleared", { .RenderTargets = {{ cleared }} }, Skip);
    builder.AddPass(
        "Draw Both",
        { .RenderTargets = {{ loaded }, { cleared, ELoadAction::Clear }} },
        Skip
    );
    builder.MarkOutput(cleared);

    const auto graph = std::move(builder).Build();
    ASSERT_TRUE(graph);
    EXPECT_FALSE(graph->GetPasses()[0].Culled);
    EXPECT_TRUE(graph->GetPasses()[1].Culled);
    EXPECT_FALSE(graph->GetPasses()[2].Culled);
}

TEST(RenderGraphTest, RejectsMisdeclaredSetsOfRenderTargetsWithoutValidation)
{
    const ScopedValidation validation(false);

    const auto accepts = [](const size_t count, const auto& change)
    {
        RenderGraphBuilder builder(GetContext());
        SRGPassParameters parameters;
        for (size_t index = 0; index < count; ++index)
        {
            const auto image = builder.RegisterExternalImage("Image", CreateImage());
            parameters.RenderTargets.push_back({ image });
        }

        change(parameters);
        return builder.AddPass("Pass", parameters, Skip).IsValid();
    };
    const auto keep = [](SRGPassParameters&) {};
    EXPECT_TRUE(accepts(2, keep));
    EXPECT_TRUE(accepts(MAX_RENDER_TARGETS, keep));
    EXPECT_FALSE(accepts(MAX_RENDER_TARGETS + 1, keep));

    const auto repeat = [](SRGPassParameters& parameters)
    {
        parameters.RenderTargets[1].Image = parameters.RenderTargets[0].Image;
    };
    EXPECT_FALSE(accepts(2, repeat));

    const auto invalidate = [](SRGPassParameters& parameters)
    {
        parameters.RenderTargets[1].Image = {};
    };
    EXPECT_FALSE(accepts(2, invalidate));

    const auto read = [](SRGPassParameters& parameters)
    {
        parameters.Images = {{ parameters.RenderTargets[1].Image, Read }};
    };
    EXPECT_FALSE(accepts(2, read));

    const auto useAsDepth = [](SRGPassParameters& parameters)
    {
        parameters.DepthStencil = SRGDepthStencil{ parameters.RenderTargets[1].Image };
    };
    EXPECT_FALSE(accepts(2, useAsDepth));
}

TEST(RenderGraphTest, ComparesTheSizesOfRenderTargetsWithValidation)
{
    const ScopedValidation validation(true);
    if (!RenderGraphValidator::IsEnabled())
        GTEST_SKIP() << "Dist builds have no validation.";

    const auto accepts = [](const uint32_t width)
    {
        GraphContext context;
        RenderGraphBuilder builder(context);
        const auto first = builder.CreateImage("First", {
            .Extent = { 4, 4, 1 },
            .Format = EImageFormat::R8G8B8A8_UNORM
        });
        const auto second = builder.CreateImage("Second", {
            .Extent = { width, 4, 1 },
            .Format = EImageFormat::R16G16B16A16_SFLOAT
        });
        const SRGPassParameters parameters{
            .RenderTargets = {{ first, ELoadAction::Clear }, { second, ELoadAction::Clear }}
        };
        return builder.AddPass("Pass", parameters, Skip).IsValid();
    };
    EXPECT_TRUE(accepts(4));
    EXPECT_FALSE(accepts(8));
}

TEST(RenderGraphTest, SkipsPassesWhenAnyRenderTargetLostItsStorage)
{
    RenderGraphBuilder builder(GetContext());
    const auto lostImage = CreateImage();
    const auto first = builder.RegisterExternalImage("First", CreateImage());
    const auto lost = builder.RegisterExternalImage("Lost", lostImage);

    std::vector<std::string> calls;
    builder.AddPass("Draw", { .RenderTargets = {{ first }, { lost }} }, Record(calls, "Draw"));
    builder.MarkOutput(first);

    const auto graph = std::move(builder).Build();
    ASSERT_TRUE(graph);
    ON_CALL(*lostImage, IsValid()).WillByDefault(Return(false));

    const auto cmd = CreateCommandBuffer();
    graph->Execute(cmd);
    EXPECT_TRUE(calls.empty());
    EXPECT_TRUE(cmd->Renderings.empty());
}

TEST(RenderGraphTest, RendersWithADepthStencilTarget)
{
    RenderGraphBuilder builder(GetContext());
    const auto image = CreateImage();
    const auto depthImage = CreateDepthImage();
    const auto color = builder.RegisterExternalImage("Color", image);
    const auto depth = builder.RegisterExternalImage("Depth", depthImage);

    builder.AddPass(
        "Draw",
        {
            .RenderTargets = {{ color }},
            .DepthStencil = SRGDepthStencil{ depth, ELoadAction::Clear, 0.25f }
        },
        [&](const RenderGraphPassContext& context)
        {
            EXPECT_EQ(context.GetImage(depth), depthImage);
        }
    );
    builder.MarkOutput(color);

    const auto graph = std::move(builder).Build();
    ASSERT_TRUE(graph);
    EXPECT_THAT(
        graph->GetPasses()[0].Barriers,
        ElementsAre(
            IsBarrier(color, EResourceAccess::Unknown, EResourceAccess::RenderTarget),
            IsBarrier(depth, EResourceAccess::Unknown, EResourceAccess::DepthStencilWrite)
        )
    );

    const auto cmd = CreateCommandBuffer();
    graph->Execute(cmd);

    ASSERT_EQ(cmd->Renderings.size(), 1u);
    const auto& rendering = cmd->Renderings[0];
    ASSERT_EQ(rendering.RenderTargets.size(), 1u);
    EXPECT_EQ(rendering.RenderTargets[0].Image, image);
    EXPECT_EQ(rendering.RenderTargets[0].LoadAction, ELoadAction::Load);
    EXPECT_EQ(rendering.DepthStencil, depthImage);
    EXPECT_EQ(rendering.DepthLoadAction, ELoadAction::Clear);
    EXPECT_EQ(rendering.ClearDepth, 0.25f);
}

TEST(RenderGraphTest, OnlyLoadingKeepsTheEarlierWritersOfADepthStencilTarget)
{
    constexpr auto depthWrite = EResourceAccess::DepthStencilWrite;
    constexpr auto clear = ELoadAction::Clear;

    for (const auto action : { ELoadAction::Load, ELoadAction::Clear, ELoadAction::NoAction })
    {
        SCOPED_TRACE((int)action);

        RenderGraphBuilder builder(GetContext());
        const auto first = builder.RegisterExternalImage("First", CreateImage());
        const auto second = builder.RegisterExternalImage("Second", CreateImage());
        const auto depth = builder.RegisterExternalImage(
            "Depth",
            CreateDepthImage(),
            ERGInitialContents::None
        );
        builder.AddPass(
            "Old",
            {
                .RenderTargets = {{ first }},
                .DepthStencil = SRGDepthStencil{ depth, clear }
            },
            Skip
        );
        builder.AddPass(
            "New",
            {
                .RenderTargets = {{ second }},
                .DepthStencil = SRGDepthStencil{ depth, action }
            },
            Skip
        );
        builder.MarkOutput(second);

        const auto graph = std::move(builder).Build();
        ASSERT_TRUE(graph);

        const auto passes = graph->GetPasses();
        const auto loads = action == ELoadAction::Load;
        EXPECT_EQ(passes[0].Culled, !loads);
        EXPECT_THAT(
            passes[1].Barriers,
            ElementsAre(
                IsBarrier(second, EResourceAccess::Unknown, EResourceAccess::RenderTarget),
                IsBarrier(depth, loads ? depthWrite : EResourceAccess::Unknown, depthWrite)
            )
        );
    }
}

TEST(RenderGraphTest, LoadingADepthStencilTargetNeedsInitialContents)
{
    RenderGraphBuilder builder(GetContext());
    const auto color = builder.RegisterExternalImage("Color", CreateImage());
    const auto depth = builder.RegisterExternalImage(
        "Depth",
        CreateDepthImage(),
        ERGInitialContents::None
    );
    builder.AddPass(
        "Draw",
        {
            .RenderTargets = {{ color }},
            .DepthStencil = SRGDepthStencil{ depth }
        },
        Skip
    );
    builder.MarkOutput(color);
    EXPECT_FALSE(std::move(builder).Build());
}

TEST(RenderGraphTest, RejectsMisdeclaredDepthStencilTargetsWithoutValidation)
{
    const ScopedValidation validation(false);

    struct SMistake
    {
        const char* Name;
        std::function<void(SRGPassParameters&)> Apply;
    };
    const auto declareAsImage = [](const EResourceAccess access)
    {
        const auto apply = [access](SRGPassParameters& parameters)
        {
            parameters.Images = {{ parameters.DepthStencil->Image, access }};
            parameters.DepthStencil.reset();
        };
        return apply;
    };
    const std::vector<SMistake> mistakes{
        {
            "Read-only without loading",
            [](auto& parameters)
            {
                parameters.DepthStencil->Access = EDepthStencilAccess::Read;
                parameters.DepthStencil->LoadAction = ELoadAction::Clear;
            }
        },
        {
            "Read-only and written by a shader",
            [](auto& parameters)
            {
                parameters.DepthStencil->Access = EDepthStencilAccess::Read;
                parameters.Images = {{
                    parameters.DepthStencil->Image,
                    EResourceAccess::ShaderWriteGraphics
                }};
            }
        },
        {
            "Read-only and copied",
            [](auto& parameters)
            {
                parameters.DepthStencil->Access = EDepthStencilAccess::Read;
                parameters.Images = {{
                    parameters.DepthStencil->Image,
                    EResourceAccess::TransferSrc
                }};
            }
        },
        {
            "Same image for both targets",
            [](auto& parameters)
            {
                parameters.DepthStencil->Image = parameters.RenderTargets.front().Image;
            }
        },
        {
            "Invalid handle",
            [](auto& parameters) { parameters.DepthStencil->Image = {}; }
        },
        {
            "Target and image access",
            [](auto& parameters)
            {
                parameters.Images = {{
                    parameters.DepthStencil->Image,
                    EResourceAccess::ShaderReadGraphics
                }};
            }
        },
        { "Read as an image", declareAsImage(EResourceAccess::DepthStencilRead) },
        { "Written as an image", declareAsImage(EResourceAccess::DepthStencilWrite) }
    };

    for (const auto& [name, apply] : mistakes)
    {
        SCOPED_TRACE(name);

        RenderGraphBuilder builder(GetContext());
        const auto color = builder.RegisterExternalImage("Color", CreateImage());
        const auto depth = builder.RegisterExternalImage("Depth", CreateDepthImage());
        SRGPassParameters parameters{
            .RenderTargets = {{ color }},
            .DepthStencil = SRGDepthStencil{ depth }
        };
        EXPECT_TRUE(builder.AddPass("Correct", parameters, Skip).IsValid());

        apply(parameters);
        EXPECT_FALSE(builder.AddPass("Wrong", parameters, Skip).IsValid());
    }
}

TEST(RenderGraphTest, RejectsUnsuitableDepthStencilTargetsWithValidation)
{
    const ScopedValidation validation(true);
    if (!RenderGraphValidator::IsEnabled())
        GTEST_SKIP() << "Dist builds have no validation.";

    const auto accepts = [](const Ref<Image>& image)
    {
        RenderGraphBuilder builder(GetContext());
        const auto color = builder.RegisterExternalImage("Color", CreateImage());
        const auto depth = builder.RegisterExternalImage("Depth", image);
        const SRGPassParameters parameters{
            .RenderTargets = {{ color }},
            .DepthStencil = SRGDepthStencil{ depth }
        };
        return builder.AddPass("Pass", parameters, Skip).IsValid();
    };
    EXPECT_TRUE(accepts(CreateDepthImage()));
    EXPECT_FALSE(accepts(CreateDepthImage(8)));
    EXPECT_FALSE(accepts(CreateDepthImage(4, EImageUsage::Sampled)));

    const SImageCreateInfo layered{
        .Width = 4,
        .Height = 4,
        .Format = EImageFormat::D32_SFLOAT,
        .ArrayLayers = 2,
        .Usage = EImageUsage::DepthStencil
    };
    EXPECT_FALSE(accepts(CreateRef<NiceMock<GraphImage>>(layered)));
}

TEST(RenderGraphTest, SkipsPassesWhoseDepthStencilTargetLostItsStorage)
{
    RenderGraphBuilder builder(GetContext());
    const auto depthImage = CreateDepthImage();
    const auto color = builder.RegisterExternalImage("Color", CreateImage());
    const auto depth = builder.RegisterExternalImage("Depth", depthImage);

    std::vector<std::string> calls;
    builder.AddPass(
        "Draw",
        {
            .RenderTargets = {{ color }},
            .DepthStencil = SRGDepthStencil{ depth }
        },
        Record(calls, "Draw")
    );
    builder.MarkOutput(color);

    const auto graph = std::move(builder).Build();
    ASSERT_TRUE(graph);
    ON_CALL(*depthImage, IsValid()).WillByDefault(Return(false));

    const auto cmd = CreateCommandBuffer();
    graph->Execute(cmd);
    EXPECT_TRUE(calls.empty());
    EXPECT_TRUE(cmd->Renderings.empty());
}

TEST(RenderGraphTest, RendersWithOnlyADepthStencilTarget)
{
    RenderGraphBuilder builder(GetContext());
    const auto depthImage = CreateDepthImage();
    const auto depth = builder.RegisterExternalImage("Depth", depthImage);

    std::vector<std::string> calls;
    builder.AddPass(
        "Shadow",
        { .DepthStencil = SRGDepthStencil{ depth, ELoadAction::Clear } },
        Record(calls, "Shadow")
    );
    builder.MarkOutput(depth);

    const auto graph = std::move(builder).Build();
    ASSERT_TRUE(graph);

    const auto cmd = CreateCommandBuffer();
    graph->Execute(cmd);
    EXPECT_THAT(calls, ElementsAre("Shadow"));

    ASSERT_EQ(cmd->Renderings.size(), 1u);
    const auto& rendering = cmd->Renderings[0];
    EXPECT_TRUE(rendering.RenderTargets.empty());
    EXPECT_EQ(rendering.DepthStencil, depthImage);
    EXPECT_EQ(rendering.DepthStencilAccess, EDepthStencilAccess::Write);
    EXPECT_EQ(rendering.RenderArea.Width, 4u);
    EXPECT_EQ(rendering.RenderArea.Height, 4u);

    ON_CALL(*depthImage, IsValid()).WillByDefault(Return(false));
    graph->Execute(cmd);
    EXPECT_EQ(calls.size(), 1u);
    EXPECT_EQ(cmd->Renderings.size(), 1u);
}

TEST(RenderGraphTest, SharesOneBarrierBetweenReadsOfReadOnlyDepth)
{
    constexpr auto depthRead = EResourceAccess::DepthStencilRead;
    constexpr auto depthWrite = EResourceAccess::DepthStencilWrite;
    constexpr auto sampled = EResourceAccess::ShaderReadGraphics;

    RenderGraphBuilder builder(GetContext());
    const auto color = builder.RegisterExternalImage("Color", CreateImage());
    const auto depth = builder.RegisterExternalImage(
        "Depth",
        CreateDepthImage(4, EImageUsage::DepthStencil | EImageUsage::Sampled),
        ERGInitialContents::None
    );
    const SRGDepthStencil readOnly{ .Image = depth, .Access = EDepthStencilAccess::Read };

    builder.AddPass(
        "Write",
        { .DepthStencil = SRGDepthStencil{ depth, ELoadAction::Clear } },
        Skip
    );
    builder.AddPass(
        "Test",
        { .DepthStencil = readOnly },
        Skip,
        ERGPassFlags::NeverCull
    );
    builder.AddPass(
        "Test and Sample",
        {
            .Images = {{ depth, sampled }},
            .RenderTargets = {{ color }},
            .DepthStencil = readOnly
        },
        Skip
    );
    builder.AddPass(
        "Write Again",
        { .DepthStencil = SRGDepthStencil{ depth } },
        Skip,
        ERGPassFlags::NeverCull
    );
    builder.MarkOutput(color);

    const auto graph = std::move(builder).Build();
    ASSERT_TRUE(graph);

    // Readers wait for the writer but not for each other. The next writer waits for them all.
    const auto passes = graph->GetPasses();
    EXPECT_FALSE(passes[0].Culled);
    ASSERT_EQ(passes[1].Dependencies.size(), 1u);
    EXPECT_EQ(passes[1].Dependencies[0].Index, 0u);
    ASSERT_EQ(passes[2].Dependencies.size(), 1u);
    EXPECT_EQ(passes[2].Dependencies[0].Index, 0u);
    EXPECT_EQ(passes[3].Dependencies.size(), 3u);

    EXPECT_THAT(
        passes[1].Barriers,
        ElementsAre(IsBarrier(depth, depthWrite, depthRead | sampled))
    );
    EXPECT_THAT(
        passes[2].Barriers,
        ElementsAre(IsBarrier(color, EResourceAccess::Unknown, EResourceAccess::RenderTarget))
    );
    EXPECT_THAT(
        passes[3].Barriers,
        ElementsAre(IsBarrier(depth, depthWrite | depthRead | sampled, depthWrite))
    );

    const auto cmd = CreateCommandBuffer();
    graph->Execute(cmd);
    ASSERT_EQ(cmd->Renderings.size(), 4u);
    EXPECT_EQ(cmd->Renderings[0].DepthStencilAccess, EDepthStencilAccess::Write);
    EXPECT_EQ(cmd->Renderings[1].DepthStencilAccess, EDepthStencilAccess::Read);
    EXPECT_EQ(cmd->Renderings[2].DepthStencilAccess, EDepthStencilAccess::Read);
    EXPECT_EQ(cmd->Renderings[3].DepthStencilAccess, EDepthStencilAccess::Write);
}

TEST(RenderGraphTest, ReadOnlyDepthNeedsContents)
{
    RenderGraphBuilder builder(GetContext());
    const auto depth = builder.RegisterExternalImage(
        "Depth",
        CreateDepthImage(),
        ERGInitialContents::None
    );
    builder.AddPass(
        "Test",
        {
            .DepthStencil = SRGDepthStencil{
                .Image = depth,
                .Access = EDepthStencilAccess::Read
            }
        },
        Skip,
        ERGPassFlags::NeverCull
    );
    EXPECT_FALSE(std::move(builder).Build());
}

TEST(RenderGraphTest, CreatesOnlyTheImagesOfRetainedPasses)
{
    GraphContext context;
    RenderGraphBuilder builder(context);
    const auto output = builder.RegisterExternalImage("Output", CreateImage());
    const auto used = builder.CreateImage("Used", CreateColorInfo());
    const auto culled = builder.CreateImage("Culled", CreateColorInfo());
    builder.CreateImage("Undeclared", CreateColorInfo());

    Ref<Image> written;
    Ref<Image> read;
    builder.AddPass(
        "Draw",
        { .RenderTargets = {{ used, ELoadAction::Clear }} },
        [&, used](const RenderGraphPassContext& pass) { written = pass.GetImage(used); }
    );
    builder.AddPass(
        "Culled",
        { .Images = {{ culled, Write }} },
        Skip
    );
    builder.AddPass(
        "Read",
        { .Images = {{ used, Read }, { output, Write }} },
        [&, used](const RenderGraphPassContext& pass) { read = pass.GetImage(used); }
    );
    builder.MarkOutput(output);
    EXPECT_EQ(context.GetPool().GetImageCount(), 0u);

    const auto graph = std::move(builder).Build();
    ASSERT_TRUE(graph);
    EXPECT_EQ(context.GetPool().GetImageCount(), 1u);

    graph->Execute(CreateCommandBuffer());
    ASSERT_TRUE(written);
    EXPECT_EQ(written, read);
    EXPECT_EQ(written->GetUsage(), EImageUsage::RenderTarget | EImageUsage::Sampled);
    EXPECT_EQ(written->GetExtent().Width, 4u);
    EXPECT_EQ(written->GetFormat(), ColorFormat);
}

TEST(RenderGraphTest, ReusesCreatedImagesAfterTheirGraphIsDestroyed)
{
    GraphContext context;

    // Other owners, such as the descriptors of a shader, do not keep the image in use.
    std::vector<Ref<Image>> images;
    const auto build = [&]
    {
        RenderGraphBuilder builder(context);
        for (const auto name : { "First", "Second" })
        {
            const auto image = builder.CreateImage(name, CreateColorInfo());
            const auto keep = [&images, image](const RenderGraphPassContext& pass)
            {
                images.push_back(pass.GetImage(image));
            };
            const SRGPassParameters parameters{ .Images = {{ image, Write }} };
            builder.AddPass(name, parameters, keep, ERGPassFlags::NeverCull);
        }

        auto graph = std::move(builder).Build();
        EXPECT_TRUE(graph);
        graph->Execute(CreateCommandBuffer());
        return graph;
    };

    auto first = build();
    ASSERT_EQ(images.size(), 2u);
    EXPECT_NE(images[0], images[1]);

    const auto concurrent = build();
    ASSERT_EQ(images.size(), 4u);
    EXPECT_NE(images[2], images[0]);
    EXPECT_NE(images[2], images[1]);
    EXPECT_EQ(context.GetPool().GetImageCount(), 4u);

    first.reset();
    build();
    ASSERT_EQ(images.size(), 6u);
    EXPECT_EQ(images[4], images[0]);
    EXPECT_EQ(images[5], images[1]);
    EXPECT_EQ(context.GetPool().GetImageCount(), 4u);
}

TEST(RenderGraphTest, DescribesExternalAndCreatedImages)
{
    GraphContext context;
    RenderGraphBuilder builder(context);
    const auto external = builder.RegisterExternalImage("External", CreateImage());
    const SRGImageInfo info{
        .Extent = { 8, 2, 1 },
        .Format = EImageFormat::R16G16B16A16_SFLOAT
    };
    const auto created = builder.CreateImage("Created", info);

    EXPECT_EQ(builder.GetImageInfo(external), CreateColorInfo());
    EXPECT_EQ(builder.GetImageInfo(created), info);
    EXPECT_FALSE(builder.GetImageInfo({}));
}

TEST(RenderGraphTest, RejectsInvalidImageCreations)
{
    GraphContext context;
    const auto creates = [&context](const SRGImageInfo& info)
    {
        RenderGraphBuilder builder(context);
        const auto image = builder.CreateImage("Image", info);
        return image.IsValid() && std::move(builder).Build().has_value();
    };
    EXPECT_TRUE(creates(CreateColorInfo()));
    EXPECT_FALSE(creates({ { 0, 4, 1 }, ColorFormat }));
    EXPECT_FALSE(creates({ { 4, 0, 1 }, ColorFormat }));
    EXPECT_FALSE(creates({ { 4, 4, 0 }, ColorFormat }));
    EXPECT_FALSE(creates({ { 4, 4, 2 }, ColorFormat }));
    EXPECT_FALSE(creates({ { 4, 4, 1 }, EImageFormat::Undefined }));

    RenderGraphBuilder output(context);
    output.MarkOutput(output.CreateImage("Image", CreateColorInfo()));
    EXPECT_FALSE(std::move(output).Build());

    RenderGraphBuilder unwritten(context);
    const auto image = unwritten.CreateImage("Image", CreateColorInfo());
    unwritten.AddPass("Read", { .Images = {{ image, Read }} }, Skip, ERGPassFlags::NeverCull);
    EXPECT_FALSE(std::move(unwritten).Build());

    context.GetPool().Fails = true;
    RenderGraphBuilder failing(context);
    const auto failed = failing.CreateImage("Image", CreateColorInfo());
    failing.AddPass("Write", { .Images = {{ failed, Write }} }, Skip, ERGPassFlags::NeverCull);
    EXPECT_FALSE(std::move(failing).Build());
}

TEST(RenderGraphTest, RejectsAccessesThatCreatedImagesDoNotSupport)
{
    const ScopedValidation validation(true);
    if (!RenderGraphValidator::IsEnabled())
        GTEST_SKIP() << "Dist builds have no validation.";

    GraphContext context;
    const auto accepts = [&context](const EResourceAccess access)
    {
        RenderGraphBuilder builder(context);
        const auto image = builder.CreateImage("Image", CreateColorInfo());
        return builder.AddPass("Pass", { .Images = {{ image, access }} }, Skip).IsValid();
    };
    EXPECT_TRUE(accepts(Read));
    EXPECT_TRUE(accepts(Write));
    EXPECT_TRUE(accepts(Read | EResourceAccess::TransferSrc));
    EXPECT_TRUE(accepts(EResourceAccess::TransferDst));

    EXPECT_FALSE(accepts(EResourceAccess::VertexBuffer));
    EXPECT_FALSE(accepts(Read | EResourceAccess::VertexBuffer));

    // The graph deduces these usages only for the targets of a pass.
    EXPECT_FALSE(accepts(EResourceAccess::RenderTarget));
    EXPECT_FALSE(accepts(EResourceAccess::DepthStencilRead));
}

TEST(RenderGraphTest, ComparesTheSizesOfCreatedTargetsWithValidation)
{
    const ScopedValidation validation(true);
    if (!RenderGraphValidator::IsEnabled())
        GTEST_SKIP() << "Dist builds have no validation.";

    GraphContext context;
    const auto accepts = [&context](const uint32_t depthWidth)
    {
        RenderGraphBuilder builder(context);
        const auto color = builder.CreateImage("Color", CreateColorInfo());
        const auto depth = builder.CreateImage("Depth", {
            .Extent = { depthWidth, 4, 1 },
            .Format = EImageFormat::D32_SFLOAT
        });
        const SRGPassParameters parameters{
            .RenderTargets = {{ color, ELoadAction::Clear }},
            .DepthStencil = SRGDepthStencil{ depth, ELoadAction::Clear }
        };
        return builder.AddPass("Pass", parameters, Skip).IsValid();
    };
    EXPECT_TRUE(accepts(4));
    EXPECT_FALSE(accepts(8));
}

TEST(RenderGraphTest, CreatesOnlyTheBuffersOfRetainedPasses)
{
    GraphContext context;
    RenderGraphBuilder builder(context);
    const auto output = builder.RegisterExternalBuffer("Output", CreateBuffer());
    const auto used = builder.CreateBuffer("Used", { 64 });
    const auto culled = builder.CreateBuffer("Culled", { 64 });
    builder.CreateBuffer("Undeclared", { 64 });

    Ref<Buffer> written;
    Ref<Buffer> read;
    builder.AddPass(
        "Write",
        { .Buffers = {{ used, Write }} },
        [&, used](const RenderGraphPassContext& pass) { written = pass.GetBuffer(used); }
    );
    builder.AddPass("Culled", { .Buffers = {{ culled, Write }} }, Skip);
    builder.AddPass(
        "Read",
        { .Buffers = {{ used, EResourceAccess::IndirectBuffer }, { output, Write }} },
        [&, used](const RenderGraphPassContext& pass) { read = pass.GetBuffer(used); }
    );
    builder.MarkOutput(output);
    EXPECT_EQ(context.GetBuffers().GetBufferCount(), 0u);

    const auto graph = std::move(builder).Build();
    ASSERT_TRUE(graph);
    EXPECT_EQ(context.GetBuffers().GetBufferCount(), 1u);

    // An earlier graph may have used the buffer, so the first access waits for it.
    const auto passes = graph->GetPasses();
    EXPECT_THAT(
        passes[0].Barriers,
        ElementsAre(IsBarrier(used, EResourceAccess::Unknown, Write))
    );
    EXPECT_THAT(
        passes[2].Barriers,
        ElementsAre(
            IsBarrier(used, Write, EResourceAccess::IndirectBuffer),
            IsBarrier(output, EResourceAccess::Unknown, Write)
        )
    );

    graph->Execute(CreateCommandBuffer());
    ASSERT_TRUE(written);
    EXPECT_EQ(written, read);
    EXPECT_EQ(written->GetSize(), 64u);
    EXPECT_EQ(
        written->GetUsage(),
        EBufferUsage::StorageBuffer | EBufferUsage::IndirectBuffer
    );
}

TEST(RenderGraphTest, DeducesTheUsageOfCreatedBuffers)
{
    const std::vector<std::pair<EResourceAccess, EBufferUsage>> cases{
        { EResourceAccess::IndirectBuffer, EBufferUsage::IndirectBuffer },
        { EResourceAccess::VertexBuffer, EBufferUsage::VertexBuffer },
        { EResourceAccess::IndexBuffer, EBufferUsage::IndexBuffer },
        { EResourceAccess::ConstantBuffer, EBufferUsage::UniformBuffer },
        { EResourceAccess::ShaderReadGraphics, EBufferUsage::StorageBuffer },
        { EResourceAccess::ShaderReadCompute, EBufferUsage::StorageBuffer },
        { EResourceAccess::TransferSrc, EBufferUsage::TransferSrc }
    };

    for (const auto& [access, usage] : cases)
    {
        SCOPED_TRACE((uint32_t)access);

        GraphContext context;
        RenderGraphBuilder builder(context);
        const auto buffer = builder.CreateBuffer("Buffer", { 16 });
        const auto check = [buffer, expected = usage | EBufferUsage::TransferDst](
            const RenderGraphPassContext& pass
        )
        {
            EXPECT_EQ(pass.GetBuffer(buffer)->GetUsage(), expected);
        };

        const SRGPassParameters copy{ .Buffers = {{ buffer, EResourceAccess::TransferDst }} };
        builder.AddPass("Copy", copy, Skip);
        builder.AddPass(
            "Read",
            { .Buffers = {{ buffer, access }} },
            check,
            ERGPassFlags::NeverCull
        );

        const auto graph = std::move(builder).Build();
        ASSERT_TRUE(graph);
        graph->Execute(CreateCommandBuffer());
    }
}

TEST(RenderGraphTest, ReusesCreatedBuffersAfterTheirGraphIsDestroyed)
{
    GraphContext context;
    std::vector<Ref<Buffer>> buffers;
    const auto build = [&]
    {
        RenderGraphBuilder builder(context);
        const auto buffer = builder.CreateBuffer("Buffer", { 16 });
        const auto keep = [&buffers, buffer](const RenderGraphPassContext& pass)
        {
            buffers.push_back(pass.GetBuffer(buffer));
        };
        const SRGPassParameters parameters{ .Buffers = {{ buffer, Write }} };
        builder.AddPass("Write", parameters, keep, ERGPassFlags::NeverCull);

        auto graph = std::move(builder).Build();
        EXPECT_TRUE(graph);
        graph->Execute(CreateCommandBuffer());
        return graph;
    };

    auto first = build();
    const auto concurrent = build();
    first.reset();
    build();

    ASSERT_EQ(buffers.size(), 3u);
    EXPECT_NE(buffers[1], buffers[0]);
    EXPECT_EQ(buffers[2], buffers[0]);
    EXPECT_EQ(context.GetBuffers().GetBufferCount(), 2u);
}

TEST(RenderGraphTest, DescribesExternalAndCreatedBuffers)
{
    GraphContext context;
    RenderGraphBuilder builder(context);
    const auto external = builder.RegisterExternalBuffer("External", CreateBuffer());
    const auto created = builder.CreateBuffer("Created", { 32 });
    const auto image = builder.CreateImage("Image", CreateColorInfo());

    EXPECT_EQ(builder.GetBufferInfo(external), SRGBufferInfo{ 16 });
    EXPECT_EQ(builder.GetBufferInfo(created), SRGBufferInfo{ 32 });
    EXPECT_FALSE(builder.GetBufferInfo({}));

    // The handle of one resource type never finds the other type.
    EXPECT_FALSE(builder.GetBufferInfo({ image.Index, image.Generation }));
    EXPECT_FALSE(builder.GetImageInfo({ created.Index, created.Generation }));
}

TEST(RenderGraphTest, RejectsInvalidBufferCreations)
{
    GraphContext context;
    const auto creates = [&context](const size_t size)
    {
        RenderGraphBuilder builder(context);
        const auto buffer = builder.CreateBuffer("Buffer", { size });
        return buffer.IsValid() && std::move(builder).Build().has_value();
    };
    EXPECT_TRUE(creates(4));
    EXPECT_FALSE(creates(0));
    EXPECT_FALSE(creates(6));

    const TestGraphicsContext uninitialized;
    RenderGraphBuilder withoutPool(uninitialized);
    EXPECT_FALSE(withoutPool.CreateBuffer("Buffer", { 16 }).IsValid());

    RenderGraphBuilder output(context);
    output.MarkOutput(output.CreateBuffer("Buffer", { 16 }));
    EXPECT_FALSE(std::move(output).Build());

    RenderGraphBuilder external(context);
    external.UseExternalAccess(
        external.CreateBuffer("Buffer", { 16 }),
        EResourceAccess::VertexBuffer
    );
    EXPECT_FALSE(std::move(external).Build());

    RenderGraphBuilder unwritten(context);
    const auto buffer = unwritten.CreateBuffer("Buffer", { 16 });
    unwritten.AddPass(
        "Read",
        { .Buffers = {{ buffer, Read }} },
        Skip,
        ERGPassFlags::NeverCull
    );
    EXPECT_FALSE(std::move(unwritten).Build());

    context.GetBuffers().Fails = true;
    RenderGraphBuilder failing(context);
    const auto failed = failing.CreateBuffer("Buffer", { 16 });
    failing.AddPass(
        "Write",
        { .Buffers = {{ failed, Write }} },
        Skip,
        ERGPassFlags::NeverCull
    );
    EXPECT_FALSE(std::move(failing).Build());
}

TEST(RenderGraphTest, RejectsCreatedResourcesAfterThePoolsShutDown)
{
    {
        GraphContext context;
        RenderGraphBuilder builder(context);
        const auto image = builder.CreateImage("Image", CreateColorInfo());
        ASSERT_TRUE(image.IsValid());
        const SRGPassParameters parameters{ .Images = {{ image, Write }} };
        builder.AddPass("Write", parameters, Skip, ERGPassFlags::NeverCull);

        ResourcePools::Shutdown();
        EXPECT_FALSE(std::move(builder).Build());
    }

    GraphContext context;
    RenderGraphBuilder builder(context);
    const auto buffer = builder.CreateBuffer("Buffer", { 16 });
    ASSERT_TRUE(buffer.IsValid());
    const SRGPassParameters parameters{ .Buffers = {{ buffer, Write }} };
    builder.AddPass("Write", parameters, Skip, ERGPassFlags::NeverCull);

    ResourcePools::Shutdown();
    EXPECT_FALSE(std::move(builder).Build());
}

TEST(RenderGraphTest, RejectsAccessesThatCreatedBuffersDoNotSupport)
{
    const ScopedValidation validation(true);
    if (!RenderGraphValidator::IsEnabled())
        GTEST_SKIP() << "Dist builds have no validation.";

    GraphContext context;
    const auto accepts = [&context](const EResourceAccess access)
    {
        RenderGraphBuilder builder(context);
        const auto buffer = builder.CreateBuffer("Buffer", { 16 });
        return builder.AddPass("Pass", { .Buffers = {{ buffer, access }} }, Skip).IsValid();
    };
    EXPECT_TRUE(accepts(Write));
    EXPECT_TRUE(accepts(Read | EResourceAccess::VertexBuffer));
    EXPECT_FALSE(accepts(EResourceAccess::RenderTarget));
    EXPECT_FALSE(accepts(Read | EResourceAccess::DepthStencilRead));
}
