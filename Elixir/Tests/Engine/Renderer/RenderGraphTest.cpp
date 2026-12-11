#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <Engine/Renderer/RenderGraph.h>
#include <Engine/Graphics/Buffer.h>
#include <Engine/Graphics/Image.h>

using namespace Elixir;
using namespace Elixir::Renderer;
using testing::ElementsAre;
using testing::HasSubstr;
using testing::NiceMock;
using testing::Return;

namespace
{
    /** @brief Supplies image metadata without allocating GPU resources. */
    class GraphImage : public Image
    {
    public:
        /** @brief Creates a small valid image for dependency tests. */
        GraphImage() : Image(nullptr, {
            .Width = 4, .Height = 4, .Format = EImageFormat::R8G8B8A8_UNORM
        })
        {
            ON_CALL(*this, IsValid()).WillByDefault(Return(true));
        }
        MOCK_METHOD(void, Destroy, (), (override));
        MOCK_METHOD(void, Transition, (const CommandBuffer*, EImageLayout), (override));
        MOCK_METHOD(void, Barrier, (const CommandBuffer*), (override));
        MOCK_METHOD(void, CopyFrom,
            (const CommandBuffer*, const Buffer*, std::span<SBufferImageCopy>), (override));
        MOCK_METHOD(bool, IsValid, (), (const, override));
    private:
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
        /** @brief Creates a small valid buffer for dependency tests. */
        GraphBuffer() : Buffer(
            nullptr,
            {.Buffer = SBuffer(16), .Usage = EBufferUsage::StorageBuffer}
        )
        {
            ON_CALL(*this, IsValid()).WillByDefault(Return(true));
        }
        MOCK_METHOD(void, Destroy, (), (override));
        MOCK_METHOD(void, Fill,
            (const Ref<CommandBuffer>&, uint32_t, int32_t, size_t), (override));
        MOCK_METHOD(void, Barrier,
            (const CommandBuffer*, EPipelineStage, EPipelineAccess), (override));
        MOCK_METHOD(void, Copy,
            (const CommandBuffer*, const Buffer*, std::span<SBufferCopy>), (override));
        MOCK_METHOD(bool, IsValid, (), (const, override));
    };

    /** @brief Creates an image whose lifetime is independent of a graphics context. */
    Ref<NiceMock<GraphImage>> ImageResource() { return CreateRef<NiceMock<GraphImage>>(); }

    /**
     * @brief Creates a callback that records its execution order.
     * @param calls Destination for executed pass names.
     * @param name Name appended when the callback executes.
     */
    std::function<bool(const RenderGraphPassContext&)> Record(
        std::vector<std::string>& calls,
        std::string name
    )
    {
        const auto callback = [&calls, name](const RenderGraphPassContext&)
        {
            calls.push_back(name);
            return true;
        };
        return callback;
    }
}

TEST(RenderGraphTest, ExecutesOnlyPassesContributingToTheFinalOutput)
{
    RenderGraph graph;
    const auto scene = graph.ImportTexture("Scene", ImageResource());
    const auto bloom = graph.ImportTexture(
        "Bloom",
        ImageResource(),
        ERGInitialContents::Undefined
    );
    const auto output = graph.ImportTexture(
        "Output",
        ImageResource(),
        ERGInitialContents::Undefined
    );
    const auto unused = graph.ImportTexture("Unused", ImageResource());
    std::vector<std::string> calls;
    graph.AddPass(
        "Unused",
        {.Textures = {{unused, ERGAccess::Write}}},
        Record(calls, "Unused")
    );
    graph.AddPass(
        "Bloom",
        {.Textures = {{scene, ERGAccess::Read}, {bloom, ERGAccess::Write}}},
        Record(calls, "Bloom")
    );
    graph.AddPass(
        "ToneMap",
        {.Textures = {{bloom, ERGAccess::Read}, {output, ERGAccess::Write}}},
        Record(calls, "ToneMap")
    );
    EXPECT_TRUE(graph.MarkExternalOutput(output));
    ASSERT_TRUE(graph.Compile()) << graph.GetError();
    EXPECT_TRUE(calls.empty());
    EXPECT_TRUE(graph.GetPasses()[0].Culled);
    EXPECT_FALSE(graph.GetPasses()[1].Culled);
    ASSERT_EQ(graph.GetPasses()[2].Dependencies.size(), 1u);
    EXPECT_EQ(graph.GetPasses()[2].Dependencies.front().Index, 1u);
    EXPECT_TRUE(graph.Execute());
    EXPECT_THAT(calls, ElementsAre("Bloom", "ToneMap"));
    EXPECT_TRUE(graph.GetPasses()[2].Executed);
}

TEST(RenderGraphTest, CullsAnOverwrittenVersionWithoutKeepingItsInputsAlive)
{
    RenderGraph graph;
    const auto scratch = graph.ImportTexture("Scratch", ImageResource());
    const auto output = graph.ImportTexture("Output", ImageResource());
    std::vector<std::string> calls;
    graph.AddPass(
        "Scratch",
        {.Textures = {{scratch, ERGAccess::Write}}},
        Record(calls, "Scratch")
    );
    graph.AddPass(
        "OldOutput",
        {.Textures = {{scratch, ERGAccess::Read}, {output, ERGAccess::Write}}},
        Record(calls, "OldOutput")
    );
    graph.AddPass(
        "Replace",
        {.Textures = {{output, ERGAccess::Write}}},
        Record(calls, "Replace")
    );
    graph.MarkExternalOutput(output);
    ASSERT_TRUE(graph.Execute());
    EXPECT_THAT(calls, ElementsAre("Replace"));
    EXPECT_TRUE(graph.GetPasses()[0].Culled);
    EXPECT_TRUE(graph.GetPasses()[1].Culled);
    ASSERT_EQ(graph.GetPasses()[2].Dependencies.size(), 1u);
    EXPECT_EQ(graph.GetPasses()[2].Dependencies.front().Index, 1u);
}

TEST(RenderGraphTest, ReadWriteKeepsTheProducerOfPreviousContents)
{
    RenderGraph graph;
    const auto texture = graph.ImportTexture(
        "Output",
        ImageResource(),
        ERGInitialContents::Undefined
    );
    std::vector<std::string> calls;
    graph.AddPass(
        "Clear",
        {.Textures = {{texture, ERGAccess::Write}}},
        Record(calls, "Clear")
    );
    graph.AddPass(
        "Blend",
        {.Textures = {{texture, ERGAccess::ReadWrite}}},
        Record(calls, "Blend")
    );
    graph.MarkExternalOutput(texture);
    ASSERT_TRUE(graph.Execute());
    EXPECT_THAT(calls, ElementsAre("Clear", "Blend"));
}

TEST(RenderGraphTest, TracksReadAfterWriteWriteAfterReadAndWriteAfterWrite)
{
    RenderGraph graph;
    const auto buffer = graph.ImportBuffer("Buffer", CreateRef<NiceMock<GraphBuffer>>());
    std::vector<std::string> calls;
    graph.AddPass("Write", {.Buffers = {{buffer, ERGAccess::Write}}}, Record(calls, "Write"));
    graph.AddPass(
        "Read",
        {.Buffers = {{buffer, ERGAccess::Read}}},
        Record(calls, "Read"),
        ERGPassFlags::NeverCull
    );
    graph.AddPass(
        "Replace",
        {.Buffers = {{buffer, ERGAccess::Write}}},
        Record(calls, "Replace")
    );
    graph.MarkExternalOutput(buffer);
    ASSERT_TRUE(graph.Compile());
    const auto passes = graph.GetPasses();
    ASSERT_EQ(passes[1].Dependencies.size(), 1u);
    EXPECT_EQ(passes[1].Dependencies[0].Index, 0u);
    ASSERT_EQ(passes[2].Dependencies.size(), 2u);
    EXPECT_EQ(passes[2].Dependencies[0].Index, 0u);
    EXPECT_EQ(passes[2].Dependencies[1].Index, 1u);
    ASSERT_TRUE(graph.Execute());
    EXPECT_THAT(calls, ElementsAre("Write", "Read", "Replace"));
}

TEST(RenderGraphTest, RejectsReadsBeforeAProducerEvenWhenTheProducerIsDeclaredLater)
{
    for (const auto access : {ERGAccess::Read, ERGAccess::ReadWrite})
    {
        RenderGraph graph;
        const auto texture = graph.ImportTexture(
            "Uninitialized",
            ImageResource(),
            ERGInitialContents::Undefined
        );
        std::vector<std::string> calls;
        graph.AddPass("Read", {.Textures = {{texture, access}}}, Record(calls, "Read"));
        graph.AddPass(
            "Write",
            {.Textures = {{texture, ERGAccess::Write}}},
            Record(calls, "Write")
        );
        graph.MarkExternalOutput(texture);
        EXPECT_FALSE(graph.Execute());
        EXPECT_TRUE(calls.empty());
        EXPECT_THAT(graph.GetError(), HasSubstr("before its first write"));
    }
}

TEST(RenderGraphTest, RejectsUndefinedExternalOutputsWithoutAProducer)
{
    RenderGraph graph;
    const auto output = graph.ImportTexture(
        "Output",
        ImageResource(),
        ERGInitialContents::Undefined
    );
    graph.MarkExternalOutput(output);
    EXPECT_FALSE(graph.Execute());
}

TEST(RenderGraphTest, DeduplicatesImportsAndPreservesResourceOwnership)
{
    auto image = ImageResource();
    WeakRef<Image> weak = image;
    {
        RenderGraph graph;
        const auto first = graph.ImportTexture("First", image);
        const auto second = graph.ImportTexture("Same", image);
        EXPECT_EQ(first.Index, second.Index);
        EXPECT_EQ(first.Generation, second.Generation);
        graph.AddPass(
            "Inspect",
            {.Textures = {{first, ERGAccess::Read}}},
            [first, weak](const RenderGraphPassContext& pass)
            {
                EXPECT_EQ(pass.GetTexture(first), weak.lock());
                return true;
            },
            ERGPassFlags::NeverCull
        );
        image.reset();
        EXPECT_FALSE(weak.expired());
        EXPECT_TRUE(graph.Execute());
    }
    EXPECT_TRUE(weak.expired());
}

TEST(RenderGraphTest, RejectsForeignStaleAndWrongTypeHandles)
{
    RenderGraph first;
    const auto foreign = first.ImportTexture("First", ImageResource());
    RenderGraph second;
    second.ImportTexture("Second", ImageResource());
    EXPECT_FALSE(second.MarkExternalOutput(foreign));
    RenderGraph third;
    const auto image = third.ImportTexture("Image", ImageResource());
    EXPECT_FALSE(third.MarkExternalOutput(RGBufferHandle{image.Index, image.Generation}));
    RenderGraph fourth;
    EXPECT_FALSE(fourth.MarkExternalOutput(RGTextureHandle{}));
}

TEST(RenderGraphTest, RejectsDuplicateAccessesAndConflictingImportState)
{
    RenderGraph graph;
    const auto texture = ImageResource();
    const auto handle = graph.ImportTexture("Image", texture);
    EXPECT_FALSE(graph.ImportTexture(
        "Alias",
        texture,
        ERGInitialContents::Undefined
    ).IsValid());
    RenderGraph duplicate;
    const auto resource = duplicate.ImportTexture("Image", texture);
    const auto pass = duplicate.AddPass(
        "Duplicate",
        {.Textures = {{resource, ERGAccess::Read}, {resource, ERGAccess::Write}}},
        [](const RenderGraphPassContext&) { return true; }
    );
    EXPECT_FALSE(pass.IsValid());
    EXPECT_FALSE(duplicate.Execute());
}

TEST(RenderGraphTest, ResolvesBuffersAndRejectsUndeclaredImages)
{
    RenderGraph graph;
    const auto buffer = graph.ImportBuffer("Buffer", CreateRef<NiceMock<GraphBuffer>>());
    const auto image = graph.ImportTexture("NotDeclared", ImageResource());
    graph.AddPass(
        "InvalidAccess",
        {.Buffers = {{buffer, ERGAccess::Read}}},
        [buffer, image](const RenderGraphPassContext& pass)
        {
            EXPECT_TRUE(pass.GetBuffer(buffer));
            EXPECT_FALSE(pass.GetTexture(image));
            return true;
        },
        ERGPassFlags::NeverCull
    );
    EXPECT_FALSE(graph.Execute());
    EXPECT_FALSE(graph.GetPasses()[0].Executed);
}

TEST(RenderGraphTest, StopsBeforeDependentPassesWhenACallbackFails)
{
    RenderGraph graph;
    std::vector<std::string> calls;
    graph.AddPass(
        "Failure",
        {},
        [](const RenderGraphPassContext&) { return false; },
        ERGPassFlags::NeverCull
    );
    graph.AddPass("Later", {}, Record(calls, "Later"), ERGPassFlags::NeverCull);
    EXPECT_FALSE(graph.Execute());
    EXPECT_TRUE(calls.empty());
}

TEST(RenderGraphTest, RejectsRepeatedExecutionMutationAndReentry)
{
    RenderGraph graph;
    std::vector<std::string> calls;
    graph.AddPass("Once", {}, Record(calls, "Once"), ERGPassFlags::NeverCull);
    ASSERT_TRUE(graph.Execute());
    EXPECT_FALSE(graph.Execute());
    EXPECT_THAT(calls, ElementsAre("Once"));
    RenderGraph frozen;
    ASSERT_TRUE(frozen.Compile());
    EXPECT_FALSE(frozen.ImportTexture("Late", ImageResource()).IsValid());
    EXPECT_FALSE(frozen.Execute());
    RenderGraph recursive;
    recursive.AddPass(
        "Recursive",
        {},
        [&recursive](const RenderGraphPassContext&) { return recursive.Execute(); },
        ERGPassFlags::NeverCull
    );
    EXPECT_FALSE(recursive.Execute());
}

TEST(RenderGraphTest, CullsAllPassesWithoutOutputsAndPreservesExplicitSideEffects)
{
    RenderGraph graph;
    std::vector<std::string> calls;
    graph.AddPass("Unused", {}, Record(calls, "Unused"));
    graph.AddPass("SideEffect", {}, Record(calls, "SideEffect"), ERGPassFlags::NeverCull);
    ASSERT_TRUE(graph.Execute());
    EXPECT_THAT(calls, ElementsAre("SideEffect"));
    RenderGraph empty;
    EXPECT_TRUE(empty.Execute());
}

TEST(RenderGraphTest, RejectsNullImportsAndCallbacks)
{
    RenderGraph image;
    EXPECT_FALSE(image.ImportTexture("Null", nullptr).IsValid());
    EXPECT_FALSE(image.Execute());
    RenderGraph buffer;
    EXPECT_FALSE(buffer.ImportBuffer("Null", nullptr).IsValid());
    RenderGraph callback;
    EXPECT_FALSE(callback.AddPass("Missing", {}, {}).IsValid());
}

TEST(RenderGraphTest, RejectsResourcesDestroyedAfterCompilation)
{
    RenderGraph graph;
    const auto image = ImageResource();
    const auto output = graph.ImportTexture("Output", image);
    std::vector<std::string> calls;
    graph.AddPass("Write", {.Textures = {{output, ERGAccess::Write}}}, Record(calls, "Write"));
    graph.MarkExternalOutput(output);
    ASSERT_TRUE(graph.Compile());
    ON_CALL(*image, IsValid()).WillByDefault(Return(false));
    EXPECT_FALSE(graph.Execute());
    EXPECT_TRUE(calls.empty());
}

TEST(RenderGraphTest, CachedCompilationRevalidatesImagesAndBuffers)
{
    for (const bool useBuffer : {false, true})
    {
        RenderGraph graph;
        const auto image = ImageResource();
        const auto buffer = CreateRef<NiceMock<GraphBuffer>>();
        const auto texture = graph.ImportTexture("Image", image);
        const auto storage = graph.ImportBuffer("Buffer", buffer);
        graph.AddPass(
            "Read",
            {
                .Textures = {{texture, ERGAccess::Read}},
                .Buffers = {{storage, ERGAccess::Read}}
            },
            [](const RenderGraphPassContext&) { return true; },
            ERGPassFlags::NeverCull
        );
        ASSERT_TRUE(graph.Compile());
        ASSERT_TRUE(graph.Compile());
        ASSERT_EQ(graph.GetPasses().size(), 1u);
        if (useBuffer) ON_CALL(*buffer, IsValid()).WillByDefault(Return(false));
        else ON_CALL(*image, IsValid()).WillByDefault(Return(false));
        EXPECT_FALSE(graph.Compile());
        EXPECT_FALSE(graph.IsCompiled());
        EXPECT_FALSE(graph.GetError().empty());
        EXPECT_FALSE(graph.Execute());
        EXPECT_FALSE(graph.GetPasses()[0].Executed);
    }
}

TEST(RenderGraphTest, StopsCapturedResourceUsersWhenAnEarlierCallbackInvalidatesTheirImports)
{
    for (const bool useBuffer : {false, true})
    {
        RenderGraph graph;
        const auto image = ImageResource();
        const auto buffer = CreateRef<NiceMock<GraphBuffer>>();
        const auto texture = graph.ImportTexture("Image", image);
        const auto storage = graph.ImportBuffer("Buffer", buffer);
        bool valid = true;
        bool called = false;
        if (useBuffer)
            ON_CALL(*buffer, IsValid()).WillByDefault([&valid]() { return valid; });
        else ON_CALL(*image, IsValid()).WillByDefault([&valid]() { return valid; });
        graph.AddPass(
            "Invalidate",
            {},
            [&valid](const RenderGraphPassContext&)
            {
                valid = false;
                return true;
            },
            ERGPassFlags::NeverCull
        );
        SRGPassParameters parameters;
        if (useBuffer) parameters.Buffers = {{storage, ERGAccess::Read}};
        else parameters.Textures = {{texture, ERGAccess::Read}};
        graph.AddPass(
            "CapturedReference",
            parameters,
            [image, buffer, useBuffer, &called](const RenderGraphPassContext&)
            {
                called = true;
                EXPECT_TRUE(useBuffer ? buffer->IsValid() : image->IsValid());
                return true;
            },
            ERGPassFlags::NeverCull
        );
        EXPECT_FALSE(graph.Execute());
        EXPECT_FALSE(called);
        EXPECT_TRUE(graph.GetPasses()[0].Executed);
        EXPECT_FALSE(graph.GetPasses()[1].Executed);
    }
}

TEST(RenderGraphTest, ChecksFinalOutputsWithAndWithoutWriters)
{
    for (const bool useBuffer : {false, true})
    {
        for (const bool hasWriter : {false, true})
        {
            for (const bool remainsValid : {false, true})
            {
                RenderGraph graph;
                const auto image = ImageResource();
                const auto buffer = CreateRef<NiceMock<GraphBuffer>>();
                const auto texture = graph.ImportTexture("Image", image);
                const auto storage = graph.ImportBuffer("Buffer", buffer);
                bool valid = true;
                SRGPassParameters parameters;
                if (useBuffer)
                {
                    ON_CALL(*buffer, IsValid()).WillByDefault([&valid]() { return valid; });
                    ASSERT_TRUE(graph.MarkExternalOutput(storage));
                    if (hasWriter) parameters.Buffers = {{storage, ERGAccess::Write}};
                }
                else
                {
                    ON_CALL(*image, IsValid()).WillByDefault([&valid]() { return valid; });
                    ASSERT_TRUE(graph.MarkExternalOutput(texture));
                    if (hasWriter) parameters.Textures = {{texture, ERGAccess::Write}};
                }
                graph.AddPass(
                    "LastCallback",
                    parameters,
                    [&valid, remainsValid](const RenderGraphPassContext&)
                    {
                        valid = remainsValid;
                        return true;
                    },
                    ERGPassFlags::NeverCull
                );
                EXPECT_EQ(graph.Execute(), remainsValid);
                EXPECT_TRUE(graph.GetPasses()[0].Executed);
                EXPECT_EQ(graph.GetError().empty(), remainsValid);
            }
        }
    }
}

TEST(RenderGraphTest, CompilesAndExecutesTwentyThousandIndependentRoots)
{
    RenderGraph graph;
    uint32_t executed = 0;
    constexpr uint32_t count = 20'000;
    for (uint32_t index = 0; index < count; ++index)
    {
        graph.AddPass(
            "SideEffect",
            {},
            [&executed](const RenderGraphPassContext&)
            {
                ++executed;
                return true;
            },
            ERGPassFlags::NeverCull
        );
    }
    ASSERT_TRUE(graph.Compile());
    ASSERT_EQ(graph.GetPasses().size(), count);
    ASSERT_TRUE(graph.Execute());
    EXPECT_EQ(executed, count);
}

TEST(RenderGraphTest, DeduplicatesWideDependenciesWithoutChangingFirstInsertionOrder)
{
    RenderGraph graph;
    const auto texture = graph.ImportTexture("Image", ImageResource());
    const auto buffer = graph.ImportBuffer("Buffer", CreateRef<NiceMock<GraphBuffer>>());
    const auto callback = [](const RenderGraphPassContext&) { return true; };
    const SRGPassParameters write{
        .Textures = {{texture, ERGAccess::Write}},
        .Buffers = {{buffer, ERGAccess::Write}}
    };
    const SRGPassParameters read{
        .Textures = {{texture, ERGAccess::Read}},
        .Buffers = {{buffer, ERGAccess::Read}}
    };
    graph.AddPass("Producer", write, callback);
    constexpr uint32_t readers = 2'048;
    for (uint32_t index = 0; index < readers; ++index)
        graph.AddPass("Reader", read, callback, ERGPassFlags::NeverCull);
    graph.AddPass("Replace", write, callback);
    graph.MarkExternalOutput(texture);
    graph.MarkExternalOutput(buffer);
    ASSERT_TRUE(graph.Compile());
    for (uint32_t index = 1; index <= readers; ++index)
    {
        const auto& dependencies = graph.GetPasses()[index].Dependencies;
        ASSERT_EQ(dependencies.size(), 1u);
        EXPECT_EQ(dependencies[0].Index, 0u);
    }
    const auto& dependencies = graph.GetPasses().back().Dependencies;
    ASSERT_EQ(dependencies.size(), readers + 1);
    for (uint32_t index = 0; index <= readers; ++index)
        EXPECT_EQ(dependencies[index].Index, index);
    EXPECT_TRUE(graph.Execute());
}
