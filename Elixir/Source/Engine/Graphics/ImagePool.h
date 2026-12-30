#pragma once

#include <Engine/Graphics/Image.h>

namespace Elixir
{
    /** @brief Keeps one image of a pool in use while its user holds a reference to it. */
    struct SPooledImage
    {
        /** Image that the pool created. */
        Ref<Image> Image;

        /** Description requested when the pool created the image. */
        SImageCreateInfo Info;

        /** Pool frame of the last request that received the image. */
        uint64_t LastUsedFrame = 0;
    };

    /**
     * @brief Reuses images whose contents are needed only for a short time.
     *
     * An image is available again once its user releases the SPooledImage. The next user can
     * receive it while the GPU still runs earlier work with it, so that user must record a
     * barrier that waits for the earlier work before the first access.
     *
     * @thread_safety Use this object and its images on the rendering thread. Destroy it there,
     * or after that thread stops.
     */
    class ELIXIR_API ImagePool
    {
      public:
        /** Number of frames that an unused image stays in the pool. */
        static constexpr uint64_t UNUSED_FRAMES = 3;

        /**
         * @brief Creates an empty pool.
         * @param context Graphics context that creates the images.
         */
        explicit ImagePool(const GraphicsContext& context);

        virtual ~ImagePool() = default;

        /**
         * @brief Starts a frame and releases the images that recent frames did not use.
         *
         * The graphics context calls it once per frame, before the frame records commands.
         */
        void BeginFrame();

        /**
         * @brief Finds an available image or creates one.
         *
         * The contents of the image are undefined. A user that changes the layout must
         * restore the requested InitialLayout before it releases the image.
         *
         * @param info Description that the image must match, without initial pixels.
         * @return The image, which is in use until the caller releases the reference, or null
         * when it cannot be created.
         */
        Ref<SPooledImage> Acquire(const SImageCreateInfo& info);

        /** @brief Returns the number of images in the pool, including those in use. */
        size_t GetImageCount() const { return m_Images.size(); }

        ImagePool(const ImagePool&) = delete;
        ImagePool& operator=(const ImagePool&) = delete;

      private:
        /**
         * @brief Allocates an image. Tests override it to run without a GPU.
         * @param info Complete description of the image.
         */
        virtual Ref<Image> CreateImage(const SImageCreateInfo& info) const;

        const GraphicsContext& m_Context;
        std::vector<Ref<SPooledImage>> m_Images;
        uint64_t m_Frame = 0;
    };
}
