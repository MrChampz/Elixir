#pragma once

#include <Engine/Core/Core.h>

#include <vulkan/vulkan.h>

namespace Elixir { class StagingBuffer; }

namespace Elixir::Vulkan
{
    /** Kind of work on the transfer lane. */
    enum class ETransferKind : uint8_t
    {
        CopyBuffer,
        FillBuffer,
        CopyImage,
    };

    /** Transfer work described with Vulkan handles only. */
    struct STransferRequest
    {
        /** Kind of work, which decides the members that the recorder reads. */
        ETransferKind Kind = ETransferKind::CopyBuffer;

        /** Destination of a buffer copy or fill; null for an image copy. */
        VkBuffer Buffer = VK_NULL_HANDLE;

        /** First byte to write in the buffer; a multiple of 4 for a fill. */
        VkDeviceSize Offset = 0;

        /** Bytes to write in the buffer, never VK_WHOLE_SIZE; a multiple of 4 for a fill. */
        VkDeviceSize Size = 0;

        /** Value that a fill repeats. */
        uint32_t FillValue = 0;

        /** Destination of an image copy; null for buffer work. */
        VkImage Image = VK_NULL_HANDLE;

        /** Part of the image that changes layout. */
        VkImageSubresourceRange ImageRange{};

        /** Layout of the image after the copy. */
        VkImageLayout FinalLayout = VK_IMAGE_LAYOUT_UNDEFINED;

        /** Parts of the staging buffer to copy and where each one goes in the image. */
        std::vector<VkBufferImageCopy> ImageRegions;

        /** Buffer that holds the data of a copy from its first byte; null for a fill. */
        Ref<StagingBuffer> Staging;
    };

    /** Bytes of a buffer request that no later request of its batch replaces. */
    struct SBufferWrite
    {
        /** Position of the request in the batch. */
        size_t Request = 0;

        /** First byte to write in the destination buffer. */
        VkDeviceSize Offset = 0;

        /** Bytes to write. */
        VkDeviceSize Size = 0;
    };

    /**
     * @brief Records batches of transfer work into command buffers.
     *
     * It uses Vulkan handles only and keeps no state between batches, so it does not decide
     * when the work is submitted or how long the staging buffers live.
     */
    class ELIXIR_API VulkanTransferRecorder final
    {
      public:
        /**
         * @brief Create a recorder for a pair of queue families.
         * @param transferFamily Family of the queue that runs the recorded commands.
         * @param graphicsFamily Family of the queue that uses the uploaded images.
         */
        VulkanTransferRecorder(uint32_t transferFamily, uint32_t graphicsFamily);

        /**
         * @brief Record a batch so that its result matches the order of its requests.
         *
         * The batch also waits for earlier transfer writes on the same queue. The staging
         * buffers must stay alive until the GPU completes the batch.
         *
         * @param command Recording command buffer of the transfer family.
         * @param requests Work of the batch in order.
         */
        void Record(VkCommandBuffer command, std::span<const STransferRequest> requests) const;

        /**
         * @brief Find the bytes that each buffer request of a batch must write.
         *
         * Nothing can read a buffer between two requests of a batch, so only the last write
         * of each byte matters. The returned ranges never overlap.
         *
         * @param requests Work of the batch in order.
         * @return The ranges in the order of their requests, then of their offsets.
         */
        static std::vector<SBufferWrite> ResolveBufferWrites(
            std::span<const STransferRequest> requests
        );

      private:
        /**
         * @brief Record the buffer fills and copies of a batch.
         * @param command Recording command buffer of the transfer family.
         * @param requests Work of the batch in order.
         */
        static void RecordBufferWrites(
            VkCommandBuffer command,
            std::span<const STransferRequest> requests
        );

        /**
         * @brief Make later transfer writes wait for the earlier ones on the same queue.
         * @param command Recording command buffer of the transfer family.
         */
        static void RecordWriteBarrier(VkCommandBuffer command);

        /**
         * @brief Record a copy from staging memory to a buffer.
         * @param command Recording command buffer of the transfer family.
         * @param request Buffer copy to record.
         * @param writes Ranges that the copy must write.
         */
        static void RecordBufferCopy(
            VkCommandBuffer command,
            const STransferRequest& request,
            std::span<const SBufferWrite> writes
        );

        /**
         * @brief Record one fill that covers all the ranges.
         * @param command Recording command buffer of the transfer family.
         * @param request Buffer fill to record.
         * @param writes Ranges that the fill must write.
         */
        static void RecordBufferFill(
            VkCommandBuffer command,
            const STransferRequest& request,
            std::span<const SBufferWrite> writes
        );

        /**
         * @brief Record an image copy and hand the image over to the graphics queue.
         * @param command Recording command buffer of the transfer family.
         * @param request Image copy to record.
         */
        void RecordImageCopy(VkCommandBuffer command, const STransferRequest& request) const;

        uint32_t m_TransferFamily;
        uint32_t m_GraphicsFamily;
    };
}
