#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <Engine/Graphics/Buffer.h>
#include <Engine/Graphics/Image.h>
#include <Engine/Renderer/RenderGraph/RenderGraphBuilder.h>
#include <Engine/Renderer/RenderGraph/RenderGraphValidator.h>

using namespace Elixir;
using namespace Elixir::Renderer;
using testing::ElementsAre;
using testing::NiceMock;
using testing::Return;

namespace
{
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
        /** @brief Creates a small valid image for dependency tests. */
        GraphImage() : Image(nullptr, {
            .Width = 4,
            .Height = 4,
            .Format = EImageFormat::R8G8B8A8_UNORM
        })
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
         */
        explicit GraphBuffer(const size_t size = 16) : Buffer(nullptr, {
            .Buffer = SBuffer(size),
            .Usage = EBufferUsage::StorageBuffer
        })
        {
            ON_CALL(*this, IsValid()).WillByDefault(Return(true));
        }

        MOCK_METHOD(
            void,
            Fill,
            (const Ref<CommandBuffer>&, uint32_t, int32_t, size_t),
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

    /** @brief Creates an image whose lifetime is independent of a graphics context. */
    Ref<NiceMock<GraphImage>> CreateImage()
    {
        return CreateRef<NiceMock<GraphImage>>();
    }

    /** @brief Creates a buffer whose lifetime is independent of a graphics context. */
    Ref<NiceMock<GraphBuffer>> CreateBuffer()
    {
        return CreateRef<NiceMock<GraphBuffer>>();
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
}

TEST(RenderGraphTest, ExecutesOnlyPassesContributingToTheFinalOutput)
{
    RenderGraphBuilder builder;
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
        { .Images = {{ unused, ERGAccess::Write }} },
        Record(calls, "Unused")
    );
    builder.AddPass(
        "Bloom",
        { .Images = {{ scene, ERGAccess::Read }, { bloom, ERGAccess::Write }} },
        Record(calls, "Bloom")
    );
    builder.AddPass(
        "ToneMap",
        { .Images = {{ bloom, ERGAccess::Read }, { output, ERGAccess::Write }} },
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

    graph->Execute();
    EXPECT_THAT(calls, ElementsAre("Bloom", "ToneMap"));
}

TEST(RenderGraphTest, CullsAnOverwrittenVersionWithoutKeepingItsInputsAlive)
{
    RenderGraphBuilder builder;
    const auto scratch = builder.RegisterExternalImage("Scratch", CreateImage());
    const auto output = builder.RegisterExternalImage("Output", CreateImage());

    std::vector<std::string> calls;
    builder.AddPass(
        "Scratch",
        { .Images = {{ scratch, ERGAccess::Write }} },
        Record(calls, "Scratch")
    );
    builder.AddPass(
        "OldOutput",
        { .Images = {{ scratch, ERGAccess::Read }, { output, ERGAccess::Write }} },
        Record(calls, "OldOutput")
    );
    builder.AddPass(
        "Replace",
        { .Images = {{ output, ERGAccess::Write }} },
        Record(calls, "Replace")
    );
    builder.MarkOutput(output);

    const auto graph = std::move(builder).Build();
    ASSERT_TRUE(graph);

    const auto passes = graph->GetPasses();
    EXPECT_TRUE(passes[0].Culled);
    EXPECT_TRUE(passes[1].Culled);
    ASSERT_EQ(passes[2].Dependencies.size(), 1u);
    EXPECT_EQ(passes[2].Dependencies[0].Index, 1u);

    graph->Execute();
    EXPECT_THAT(calls, ElementsAre("Replace"));
}

TEST(RenderGraphTest, ReadWriteKeepsTheProducerOfPreviousContents)
{
    RenderGraphBuilder builder;
    const auto output = builder.RegisterExternalImage(
        "Output",
        CreateImage(),
        ERGInitialContents::None
    );

    std::vector<std::string> calls;
    builder.AddPass(
        "Clear",
        { .Images = {{ output, ERGAccess::Write }} },
        Record(calls, "Clear")
    );
    builder.AddPass(
        "Blend",
        { .Images = {{ output, ERGAccess::ReadWrite }} },
        Record(calls, "Blend")
    );
    builder.MarkOutput(output);

    const auto graph = std::move(builder).Build();
    ASSERT_TRUE(graph);
    graph->Execute();
    EXPECT_THAT(calls, ElementsAre("Clear", "Blend"));
}

TEST(RenderGraphTest, TracksReadAfterWriteWriteAfterReadAndWriteAfterWrite)
{
    RenderGraphBuilder builder;
    const auto buffer = builder.RegisterExternalBuffer("Buffer", CreateBuffer());

    std::vector<std::string> calls;
    builder.AddPass(
        "Write",
        { .Buffers = {{ buffer, ERGAccess::Write }} },
        Record(calls, "Write")
    );
    builder.AddPass(
        "Read",
        { .Buffers = {{ buffer, ERGAccess::Read }} },
        Record(calls, "Read"),
        ERGPassFlags::NeverCull
    );
    builder.AddPass(
        "Replace",
        { .Buffers = {{ buffer, ERGAccess::Write }} },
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

    graph->Execute();
    EXPECT_THAT(calls, ElementsAre("Write", "Read", "Replace"));
}

TEST(RenderGraphTest, RejectsReadsBeforeAProducerEvenWhenTheProducerIsDeclaredLater)
{
    for (const auto access : { ERGAccess::Read, ERGAccess::ReadWrite })
    {
        RenderGraphBuilder builder;
        const auto image = builder.RegisterExternalImage(
            "Image",
            CreateImage(),
            ERGInitialContents::None
        );
        builder.AddPass("Read", { .Images = {{ image, access }} }, Skip);
        builder.AddPass("Write", { .Images = {{ image, ERGAccess::Write }} }, Skip);
        builder.MarkOutput(image);

        EXPECT_FALSE(std::move(builder).Build());
    }
}

TEST(RenderGraphTest, RejectsOutputsWithoutContentsOrAProducer)
{
    RenderGraphBuilder builder;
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
        RenderGraphBuilder builder;
        const auto first = builder.RegisterExternalImage("First", image);
        const auto second = builder.RegisterExternalImage("Same", image);
        EXPECT_EQ(first.Index, second.Index);
        EXPECT_EQ(first.Generation, second.Generation);

        builder.AddPass(
            "Inspect",
            { .Images = {{ first, ERGAccess::Read }} },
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
        graph->Execute();
    }

    EXPECT_TRUE(weak.expired());
}

TEST(RenderGraphTest, RejectsInvalidAndWrongTypeHandles)
{
    RenderGraphBuilder wrongType;
    const auto image = wrongType.RegisterExternalImage("Image", CreateImage());
    wrongType.MarkOutput(RGBufferHandle{ image.Index, image.Generation });
    EXPECT_FALSE(std::move(wrongType).Build());

    RenderGraphBuilder invalid;
    invalid.MarkOutput(RGImageHandle{});
    EXPECT_FALSE(std::move(invalid).Build());

    RenderGraphBuilder access;
    const auto pass = access.AddPass("Read", { .Images = {{ RGImageHandle{} }} }, Skip);
    EXPECT_FALSE(pass.IsValid());
    EXPECT_FALSE(std::move(access).Build());
}

TEST(RenderGraphTest, RejectsForeignHandlesWithoutValidation)
{
    const ScopedValidation validation(false);

    RenderGraphBuilder first;
    const auto foreign = first.RegisterExternalImage("First", CreateImage());

    RenderGraphBuilder second;
    second.RegisterExternalImage("Second", CreateImage());
    second.MarkOutput(foreign);
    EXPECT_FALSE(std::move(second).Build());
}

TEST(RenderGraphTest, RejectsConflictingInitialContentsWithValidation)
{
    const ScopedValidation validation(true);
    if (!RenderGraphValidator::IsEnabled())
        GTEST_SKIP() << "Dist builds have no validation.";

    RenderGraphBuilder builder;
    const auto image = CreateImage();
    EXPECT_TRUE(builder.RegisterExternalImage("Image", image).IsValid());

    const auto alias = builder.RegisterExternalImage("Alias", image, ERGInitialContents::None);
    EXPECT_FALSE(alias.IsValid());
    EXPECT_FALSE(std::move(builder).Build());
}

TEST(RenderGraphTest, RejectsDuplicateAccessesWithValidation)
{
    const ScopedValidation validation(true);
    if (!RenderGraphValidator::IsEnabled())
        GTEST_SKIP() << "Dist builds have no validation.";

    RenderGraphBuilder builder;
    const auto image = builder.RegisterExternalImage("Image", CreateImage());
    const auto pass = builder.AddPass(
        "Duplicate",
        { .Images = {{ image, ERGAccess::Read }, { image, ERGAccess::Write }} },
        Skip
    );
    EXPECT_FALSE(pass.IsValid());
    EXPECT_FALSE(std::move(builder).Build());
}

TEST(RenderGraphTest, RejectsUndeclaredResourcesWithValidation)
{
    const ScopedValidation validation(true);
    if (!RenderGraphValidator::IsEnabled())
        GTEST_SKIP() << "Dist builds have no validation.";

    RenderGraphBuilder builder;
    const auto buffer = builder.RegisterExternalBuffer("Buffer", CreateBuffer());
    const auto image = builder.RegisterExternalImage("NotDeclared", CreateImage());

    std::vector<std::string> calls;
    builder.AddPass(
        "InvalidAccess",
        { .Buffers = {{ buffer, ERGAccess::Read }} },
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
    graph->Execute();
    EXPECT_THAT(calls, ElementsAre("Later"));
}

TEST(RenderGraphTest, RejectsEmptyBuffersWithValidation)
{
    const ScopedValidation validation(true);
    if (!RenderGraphValidator::IsEnabled())
        GTEST_SKIP() << "Dist builds have no validation.";

    RenderGraphBuilder builder;
    const auto buffer = CreateRef<NiceMock<GraphBuffer>>(0);
    EXPECT_FALSE(builder.RegisterExternalBuffer("Empty", buffer).IsValid());
    EXPECT_FALSE(std::move(builder).Build());
}

TEST(RenderGraphTest, AcceptsMisuseThatCannotCrashWithoutValidation)
{
    const ScopedValidation validation(false);

    RenderGraphBuilder builder;
    const auto image = CreateImage();
    const auto handle = builder.RegisterExternalImage("Image", image);
    const auto alias = builder.RegisterExternalImage("Alias", image, ERGInitialContents::None);
    EXPECT_TRUE(alias.IsValid());

    const auto empty = CreateRef<NiceMock<GraphBuffer>>(0);
    EXPECT_TRUE(builder.RegisterExternalBuffer("Empty", empty).IsValid());

    const auto duplicate = builder.AddPass(
        "Duplicate",
        { .Images = {{ handle, ERGAccess::Read }, { handle, ERGAccess::Write }} },
        Skip
    );
    EXPECT_TRUE(duplicate.IsValid());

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
    graph->Execute();
    EXPECT_TRUE(called);
}

TEST(RenderGraphTest, DuplicateAccessesNeverMakeAPassDependOnItself)
{
    const ScopedValidation validation(false);

    RenderGraphBuilder builder;
    const auto first = builder.RegisterExternalImage("First", CreateImage());
    const auto second = builder.RegisterExternalImage("Second", CreateImage());

    builder.AddPass(
        "ReadThenWrite",
        { .Images = {{ first, ERGAccess::Read }, { first, ERGAccess::Write }} },
        Skip
    );
    builder.AddPass(
        "WriteThenRead",
        { .Images = {{ second, ERGAccess::Write }, { second, ERGAccess::Read }} },
        Skip
    );
    builder.AddPass(
        "EarlierWriter",
        { .Images = {{ first, ERGAccess::Read }, { first, ERGAccess::Write }} },
        Skip
    );

    const auto graph = std::move(builder).Build();
    ASSERT_TRUE(graph);

    const auto passes = graph->GetPasses();
    EXPECT_TRUE(passes[0].Dependencies.empty());
    EXPECT_TRUE(passes[1].Dependencies.empty());
    ASSERT_EQ(passes[2].Dependencies.size(), 1u);
    EXPECT_EQ(passes[2].Dependencies[0].Index, 0u);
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
    RenderGraphBuilder builder;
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
    graph->Execute();
    EXPECT_TRUE(called);
}

TEST(RenderGraphTest, ExecutesMoreThanOnce)
{
    RenderGraphBuilder builder;
    std::vector<std::string> calls;
    builder.AddPass("Pass", {}, Record(calls, "Pass"), ERGPassFlags::NeverCull);

    const auto graph = std::move(builder).Build();
    ASSERT_TRUE(graph);
    graph->Execute();
    graph->Execute();
    EXPECT_THAT(calls, ElementsAre("Pass", "Pass"));
}

TEST(RenderGraphTest, IgnoresDeclarationsAfterBuild)
{
    RenderGraphBuilder builder;
    std::vector<std::string> calls;
    builder.AddPass("Once", {}, Record(calls, "Once"), ERGPassFlags::NeverCull);

    const auto graph = std::move(builder).Build();
    ASSERT_TRUE(graph);

    EXPECT_FALSE(builder.RegisterExternalImage("Late", CreateImage()).IsValid());
    EXPECT_FALSE(builder.RegisterExternalBuffer("Late", CreateBuffer()).IsValid());
    EXPECT_FALSE(builder.AddPass("Late", {}, Skip).IsValid());
    EXPECT_FALSE(std::move(builder).Build());

    graph->Execute();
    EXPECT_THAT(calls, ElementsAre("Once"));
}

TEST(RenderGraphTest, ExecutesAfterBeingMoved)
{
    RenderGraphBuilder builder;
    const auto image = CreateImage();
    const auto handle = builder.RegisterExternalImage("Image", image);
    builder.AddPass(
        "Inspect",
        { .Images = {{ handle, ERGAccess::Read }} },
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
    graph.Execute();
}

TEST(RenderGraphTest, CullsAllPassesWithoutOutputsAndPreservesExplicitSideEffects)
{
    RenderGraphBuilder builder;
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
    graph->Execute();
    EXPECT_THAT(calls, ElementsAre("SideEffect"));
}

TEST(RenderGraphTest, BuildsAndExecutesAnEmptyGraph)
{
    const auto graph = RenderGraphBuilder().Build();
    ASSERT_TRUE(graph);
    EXPECT_TRUE(graph->GetPasses().empty());
    graph->Execute();
}

TEST(RenderGraphTest, RejectsNullResourcesAndCallbacks)
{
    RenderGraphBuilder image;
    EXPECT_FALSE(image.RegisterExternalImage("Null", nullptr).IsValid());
    EXPECT_FALSE(std::move(image).Build());

    RenderGraphBuilder buffer;
    EXPECT_FALSE(buffer.RegisterExternalBuffer("Null", nullptr).IsValid());
    EXPECT_FALSE(std::move(buffer).Build());

    RenderGraphBuilder callback;
    EXPECT_FALSE(callback.AddPass("Missing", {}, {}).IsValid());
    EXPECT_FALSE(std::move(callback).Build());
}

TEST(RenderGraphTest, IgnoresValidDeclarationsAfterAFailure)
{
    RenderGraphBuilder builder;
    EXPECT_FALSE(builder.RegisterExternalImage("Null", nullptr).IsValid());
    EXPECT_FALSE(builder.RegisterExternalImage("Valid", CreateImage()).IsValid());
    EXPECT_FALSE(builder.AddPass("Valid", {}, Skip).IsValid());
    EXPECT_FALSE(std::move(builder).Build());
}

TEST(RenderGraphTest, RejectsResourcesWithoutStorageAtRegistration)
{
    const auto image = CreateImage();
    ON_CALL(*image, IsValid()).WillByDefault(Return(false));
    RenderGraphBuilder imageBuilder;
    EXPECT_FALSE(imageBuilder.RegisterExternalImage("Image", image).IsValid());
    EXPECT_FALSE(std::move(imageBuilder).Build());

    const auto buffer = CreateBuffer();
    ON_CALL(*buffer, IsValid()).WillByDefault(Return(false));
    RenderGraphBuilder bufferBuilder;
    EXPECT_FALSE(bufferBuilder.RegisterExternalBuffer("Buffer", buffer).IsValid());
    EXPECT_FALSE(std::move(bufferBuilder).Build());
}

TEST(RenderGraphTest, ResolvesResourcesThatLostTheirStorageToNull)
{
    const auto image = CreateImage();
    const auto buffer = CreateBuffer();

    RenderGraphBuilder builder;
    const auto imageHandle = builder.RegisterExternalImage("Image", image);
    const auto bufferHandle = builder.RegisterExternalBuffer("Buffer", buffer);

    bool called = false;
    builder.AddPass(
        "Use",
        {
            .Images = {{ imageHandle, ERGAccess::Read }},
            .Buffers = {{ bufferHandle, ERGAccess::Read }}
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

    graph->Execute();
    EXPECT_TRUE(called);
}

TEST(RenderGraphTest, BuildsAndExecutesTwentyThousandIndependentRoots)
{
    constexpr uint32_t count = 20'000;

    RenderGraphBuilder builder;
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
    graph->Execute();
    EXPECT_EQ(executed, count);
}

TEST(RenderGraphTest, DeduplicatesWideDependenciesInDeclarationOrder)
{
    constexpr uint32_t readers = 2'048;

    RenderGraphBuilder builder;
    const auto image = builder.RegisterExternalImage("Image", CreateImage());
    const auto buffer = builder.RegisterExternalBuffer("Buffer", CreateBuffer());
    const SRGPassParameters write{
        .Images = {{ image, ERGAccess::Write }},
        .Buffers = {{ buffer, ERGAccess::Write }}
    };
    const SRGPassParameters read{
        .Images = {{ image, ERGAccess::Read }},
        .Buffers = {{ buffer, ERGAccess::Read }}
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

    graph->Execute();
}
