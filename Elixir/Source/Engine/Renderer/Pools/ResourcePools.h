#pragma once

#include <Engine/Renderer/Pools/BufferPool.h>
#include <Engine/Renderer/Pools/ImagePool.h>

namespace Elixir::Renderer
{
    /**
     * @brief Owns the pools of images and buffers that rendering needs for a short time.
     *
     * The pools live as long as the application renders, so that later work reuses their
     * resources.
     */
    class ELIXIR_API ResourcePools final
    {
      public:
        ResourcePools() = delete;

        /**
         * @brief Creates empty pools.
         * @param context Initialized graphics context that creates the resources.
         * @pre Shut down the pools before initializing them again.
         */
        static void Initialize(const GraphicsContext& context);

        /**
         * @brief Installs existing pools, such as those that tests use without a GPU.
         * @param context Graphics context that the pools belong to.
         * @param images Pool of images.
         * @param buffers Pool of buffers.
         * @pre Shut down the pools before initializing them again.
         */
        static void Initialize(
            const GraphicsContext& context,
            Scope<ImagePool> images,
            Scope<BufferPool> buffers
        );

        /**
         * @brief Destroys the pools. Does nothing when they are not initialized.
         * @pre The render queue is empty, no user holds a resource of the pools, and the
         * graphics context still exists.
         */
        static void Shutdown();

        /**
         * @brief Starts a frame and releases the resources that recent frames did not use.
         *
         * The application calls it on the rendering thread once per frame, before the
         * frame requests resources. Does nothing when the pools are not initialized.
         */
        static void BeginFrame();

        /**
         * @brief Checks whether the pools were initialized with a graphics context.
         * @param context Graphics context to compare with the one of the pools.
         */
        static bool IsInitialized(const GraphicsContext& context);

        /**
         * @brief Returns the pool of images. Use it on the rendering thread.
         * @param context Graphics context that must match the one of the pools.
         * @return The pool, or null after logging an error when no pool was initialized with
         * this context.
         */
        static ImagePool* GetImagePool(const GraphicsContext& context);

        /**
         * @brief Returns the pool of buffers. Use it on the rendering thread.
         * @param context Graphics context that must match the one of the pools.
         * @return The pool, or null after logging an error when no pool was initialized with
         * this context.
         */
        static BufferPool* GetBufferPool(const GraphicsContext& context);
    };
}
