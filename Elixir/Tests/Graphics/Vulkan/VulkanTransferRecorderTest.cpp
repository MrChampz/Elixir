#include <gtest/gtest.h>
#include <Graphics/Vulkan/VulkanTransferRecorder.h>

using namespace Elixir::Vulkan;

namespace
{
    // The recorder only compares handles here, so the buffers do not need to exist.
    const auto BUFFER = (VkBuffer)1;
    const auto OTHER_BUFFER = (VkBuffer)2;

    STransferRequest MakeRequest(
        const VkDeviceSize offset,
        const VkDeviceSize size,
        const VkBuffer buffer = BUFFER
    )
    {
        STransferRequest request;
        request.Buffer = buffer;
        request.Offset = offset;
        request.Size = size;
        return request;
    }

    /** Resolved ranges as { request, offset, size }. */
    using Writes = std::vector<std::array<size_t, 3>>;

    Writes Resolve(const std::vector<STransferRequest>& requests)
    {
        Writes writes;
        for (const auto& write : VulkanTransferRecorder::ResolveBufferWrites(requests))
            writes.push_back({ write.Request, (size_t)write.Offset, (size_t)write.Size });
        return writes;
    }
}

TEST(VulkanTransferRecorderTest, KeepsSeparateAndTouchingWrites)
{
    const Writes expected{ { 0, 0, 8 }, { 1, 8, 8 }, { 2, 32, 8 } };
    EXPECT_EQ(Resolve({ MakeRequest(0, 8), MakeRequest(8, 8), MakeRequest(32, 8) }), expected);
}

TEST(VulkanTransferRecorderTest, DropsWritesThatLaterRequestsReplace)
{
    // The second and third requests replace the first one together.
    const Writes expected{ { 1, 0, 8 }, { 2, 8, 8 } };
    EXPECT_EQ(Resolve({ MakeRequest(0, 16), MakeRequest(0, 8), MakeRequest(8, 8) }), expected);

    const Writes last{ { 2, 4, 4 } };
    EXPECT_EQ(Resolve({ MakeRequest(4, 4), MakeRequest(4, 4), MakeRequest(4, 4) }), last);
}

TEST(VulkanTransferRecorderTest, TrimsWritesThatLaterRequestsOverlap)
{
    const Writes start{ { 0, 8, 8 }, { 1, 0, 8 } };
    EXPECT_EQ(Resolve({ MakeRequest(4, 12), MakeRequest(0, 8) }), start);

    const Writes end{ { 0, 0, 5 }, { 1, 5, 11 } };
    EXPECT_EQ(Resolve({ MakeRequest(0, 8), MakeRequest(5, 11) }), end);
}

TEST(VulkanTransferRecorderTest, SplitsWritesAroundLaterRequests)
{
    const Writes expected{
        { 0, 0, 4 }, { 0, 8, 8 }, { 0, 20, 12 }, { 1, 4, 4 }, { 2, 16, 4 }
    };
    const auto actual = Resolve({ MakeRequest(0, 32), MakeRequest(4, 4), MakeRequest(16, 4) });
    EXPECT_EQ(actual, expected);
}

TEST(VulkanTransferRecorderTest, ResolvesEachBufferSeparately)
{
    const Writes expected{ { 0, 0, 8 }, { 1, 0, 8 } };
    EXPECT_EQ(Resolve({ MakeRequest(0, 8), MakeRequest(0, 8, OTHER_BUFFER) }), expected);
}

TEST(VulkanTransferRecorderTest, IgnoresImagesAndEmptyWrites)
{
    STransferRequest image;
    image.Kind = ETransferKind::CopyImage;

    const Writes expected{ { 2, 0, 8 } };
    EXPECT_EQ(Resolve({ image, MakeRequest(4, 0), MakeRequest(0, 8) }), expected);
    EXPECT_TRUE(Resolve({}).empty());
}

TEST(VulkanTransferRecorderTest, GivesEachByteToItsLastWriter)
{
    constexpr uint32_t rounds = 200;
    constexpr size_t bufferSize = 256;
    constexpr size_t unwritten = SIZE_MAX;

    // Repeatable pseudo-random values.
    uint32_t state = 1;
    const auto random = [&state]
    {
        state = state * 1'664'525 + 1'013'904'223;
        return state >> 8;
    };

    for (uint32_t round = 0; round < rounds; ++round)
    {
        std::vector<STransferRequest> requests;
        std::vector<size_t> expected(bufferSize, unwritten);

        const size_t requestCount = 1 + random() % 64;
        for (size_t index = 0; index < requestCount; ++index)
        {
            const size_t offset = random() % bufferSize;
            const size_t largest = std::min<size_t>(bufferSize - offset, 1 + random() % 128);
            const size_t size = 1 + random() % largest;

            requests.push_back(MakeRequest(offset, size));
            std::fill_n(expected.begin() + (ptrdiff_t)offset, size, index);
        }

        std::vector<size_t> actual(bufferSize, unwritten);
        for (const auto& [request, offset, size] : Resolve(requests))
        {
            for (size_t byte = offset; byte < offset + size; ++byte)
            {
                ASSERT_EQ(actual[byte], unwritten) << "Ranges overlap in round " << round;
                actual[byte] = request;
            }
        }

        ASSERT_EQ(actual, expected) << "Wrong writer in round " << round;
    }
}
