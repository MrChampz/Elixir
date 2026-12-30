#pragma once

#include <Engine/Graphics/Shader/ShaderBackend.h>
#include <Engine/Graphics/SyncPoint.h>

#include <glm/glm.hpp>

#include <string_view>

namespace Elixir
{
    class Executor;
    class Window;
    class Image;
    class ImagePool;
    class CommandBuffer;
    class Pipeline;
    struct SBufferUpload;
    struct SBufferFill;
    struct SImageUpload;

    enum class EGraphicsAPI
    {
        Vulkan
    };

    class ELIXIR_API GraphicsContext
    {
      public:
        static constexpr uint32_t FRAMES = 2;

        virtual ~GraphicsContext();

        virtual void Init() = 0;
        virtual void Shutdown() = 0;

        virtual void ProcessEvent(Event& event) = 0;

        virtual void RenderFrame(std::function<void()> callback) = 0;
        virtual void DrainRenderQueue() = 0;

        /** @brief Queues a task that must run on the rendering thread. */
        virtual bool EnqueueRenderTask(std::function<void()> task) const = 0;

        /** @brief Runs a rendering-thread task and waits until it completes. */
        virtual bool RunRenderTaskAndWait(std::function<void()> task) const = 0;

        /**
         * @brief Copy data into a buffer without waiting for the GPU.
         *
         * Any thread can call this function. It copies the data into staging memory and
         * returns a sync point that completes when the copy is visible to later GPU work.
         * Later frames and uploads wait for it on the GPU, so callers wait only when the CPU
         * needs the result.
         *
         * A range that the GPU does not use is written on the transfer queue, and the
         * returned point is on that queue. Otherwise the rendering thread records the copy
         * on the graphics queue: keep the destination alive until the point completes. When
         * the rendering thread itself makes such an upload, it submits the copy separately
         * from the frame and waits for the GPU before this function returns.
         *
         * Uploads on the graphics queue run in the order of their calls, with one exception:
         * an upload that the rendering thread makes during a frame runs before the uploads
         * of other threads that are still pending. Those run after the frame, so do not
         * write the same range from both.
         *
         * @param upload Destination, data, and the state of the next use.
         * @return The point to wait for, or an invalid point when the upload is rejected.
         */
        virtual SSyncPoint Upload(const SBufferUpload& upload) const = 0;

        /**
         * @brief Fill a buffer range without waiting for the GPU.
         *
         * Follows the same rules as the buffer upload.
         *
         * @param fill Destination, range, value, and the state of the next use.
         * @return The point to wait for, or an invalid point when the fill is rejected.
         */
        virtual SSyncPoint Upload(const SBufferFill& fill) const = 0;

        /**
         * @brief Copy data into a new image and move it to its final layout.
         *
         * Follows the same rules as the buffer upload. The image must not be used by the GPU
         * yet. Uploads without data, with mipmap generation, or of depth or stencil data run
         * on the graphics queue.
         *
         * @param upload Destination, data, regions, and final layout.
         * @return The point to wait for, or an invalid point when the upload is rejected.
         */
        virtual SSyncPoint Upload(const SImageUpload& upload) const = 0;

        /**
         * @brief Tell whether the GPU work of a sync point completed successfully.
         * @param point Point returned by an upload.
         * @return False while the work runs, after it failed, and for an invalid point.
         */
        virtual bool IsComplete(SSyncPoint point) const = 0;

        /**
         * @brief Block until the GPU work of a sync point completes.
         *
         * The calling thread must not hold a lock that the rendering thread needs. On the
         * rendering thread, waiting for work of the frame being recorded fails.
         *
         * @param point Point returned by an upload.
         * @return True when the work completed successfully.
         */
        virtual bool Wait(SSyncPoint point) const = 0;

        /**
         * @brief Record commands on the rendering thread, submit them, and wait for the GPU.
         *
         * Use this only for work that the typed uploads cannot describe, such as reading a
         * buffer back to the host. The rendering thread records the commands on the graphics
         * queue, and can combine calls from several threads in one submission. A call from
         * the rendering thread submits immediately, in the order that the buffer upload
         * describes.
         *
         * The calling thread must not hold a lock that the rendering thread needs. Keep every
         * resource that the commands use alive until this function returns.
         *
         * @param record Function that records the commands. It must not end or flush the
         * command buffer, or block.
         * @return False if the rendering thread no longer accepts work or the submission
         * fails.
         */
        virtual bool Upload(std::function<void(const Ref<CommandBuffer>&)> record) const = 0;

        /**
         * @brief Runs a resource-release task after submitted frames complete.
         *
         * Backends also wait for every upload published before the call, so a resource can be
         * destroyed while its upload is still pending.
         *
         * Backends can defer the task without blocking. The default implementation waits
         * for submitted frames and then runs the task.
         *
         * @param task Resource-release task.
         * @return True when the task was accepted.
         */
        virtual bool DeferResourceRelease(std::function<void()> task) const
        {
            if (!task) return false;

            WaitForSubmittedFrames();
            task();
            return true;
        }

        /** @brief Reports whether the caller is the rendering thread for this context. */
        virtual bool IsRenderThread() const = 0;

        /** @brief Reports whether the rendering thread is currently recording a frame. */
        virtual bool IsFrameRecording() const = 0;

        /**
         * @brief Waits for submitted rendering frames without waiting for unrelated GPU work.
         *
         * Resource operations that read or change an image already used by a frame must call
         * this before recording conflicting commands.
         */
        virtual void WaitForSubmittedFrames() const = 0;

        virtual void SetClearColor(const glm::vec4& color) = 0;

        /** @brief Clears the context-owned LDR render target with the configured clear color. */
        void Clear();

        /**
         * @brief Clears a color target with the configured clear color.
         * @param image Target image to clear; it must be in the General layout.
         */
        void Clear(const Ref<Image>& image);

        virtual void Resize(Extent2D extent) = 0;

        /**
         * Returns a secondary command buffer that can be used to record GPU commands.
         *
         * Each call to this method returns a different CommandBuffer — either newly
         * created or recycled from a pool.
         *
         * The returned command buffer must be enqueued for submission using
         * @ref EnqueueSecondaryCommandBuffer
         *
         * All enqueued secondary command buffers are submitted together by a primary
         * command buffer.
         *
         * @param name Name that the profiler shows on the GPU zone of the command buffer. It
         * must stay valid until the command buffer is executed; use a string literal. Leave
         * it empty to use CommandBuffer::DEFAULT_SECONDARY_NAME.
         * @return A secondary command buffer.
         */
        virtual Ref<CommandBuffer> GetSecondaryCommandBuffer(
            std::string_view name = {}
        ) const = 0;

        virtual void EnqueueSecondaryCommandBuffer(const Ref<CommandBuffer>& cmd) const = 0;

        /**
         * @brief Executes the enqueued secondary command buffers in the frame command buffer.
         *
         * Call it before recording commands that depend on them. The context executes any
         * remaining ones at the end of the frame. Logs an error when no frame is recording.
         *
         * @pre Call on the rendering thread, outside BeginRendering and EndRendering.
         */
        virtual void ExecuteSecondaryCommandBuffers() const = 0;

        /**
         * @brief Returns the primary command buffer of the frame.
         *
         * Secondary command buffers that are still enqueued run after its commands. Use
         * ExecuteSecondaryCommandBuffers to run them first. The context begins, ends and
         * submits the command buffer.
         *
         * @return The primary command buffer, or null after logging an error when no frame
         * is recording.
         * @pre Call on the rendering thread.
         */
        virtual Ref<CommandBuffer> GetFrameCommandBuffer() const = 0;

        /**
         * Block until the GPU has finished all submitted work.
         */
        virtual void WaitDeviceIdle() const {}

        EGraphicsAPI GetAPI() const { return m_API; }

        const Window* GetWindow() const { return m_Window; }
        float GetDPIScale() const;

        const Scope<ShaderBackend>& GetShaderBackend() const { return m_ShaderBackend; }

        /**
         * The number of frames being processed at a concurrent time. Double buffering.
         * @return the number of frames.
         */
        uint32_t GetFramesInFlight() const { return m_FramesInFlight; }

        /**
         * Returns the number of frames rendered since the app started.
         * @return the number of frames since app start.
         */
        uint32_t GetFrameNumber() const { return m_FrameNumber; }

        /**
         * Returns the index of the current frame.
         * @return the index of the current frame.
         */
        uint32_t GetFrameIndex() const { return m_FrameNumber % m_FramesInFlight; }

        virtual void SetVSyncEnabled(const bool enabled) { m_VSyncEnabled = enabled; }
        bool IsVSyncEnabled() const { return m_VSyncEnabled; }

        /** Returns the frame's render target as an image resource. */
        Ref<Image> GetRenderTarget() const { return m_RenderTarget; }
        
        /** Returns the frame's depth-stencil target as an image resource. */
        Ref<Image> GetDepthStencilRenderTarget() const { return m_DepthStencilRenderTarget; }

        /**
         * @brief Returns the pool of images that are needed only for a short time.
         * @return The pool, or null before Init() and after Shutdown().
         * @pre Use the pool on the rendering thread.
         */
        ImagePool* GetImagePool() const { return m_ImagePool.get(); }

        virtual Extent3D GetSwapchainExtent() const = 0;

        /** @brief Get the largest byte range that can be bound as one storage buffer. */
        virtual uint64_t GetMaxStorageBufferRange() const = 0;

        /** @brief Get the maximum compute workgroup counts per dispatch along X, Y, and Z. */
        virtual glm::uvec3 GetMaxComputeWorkGroupCount() const = 0;

        static Scope<GraphicsContext> Create(EGraphicsAPI api, Executor* executor, const Window* window);

      protected:
        /**
         * @brief Stores the API and the window of the context.
         * @param api Graphics API that the context implements.
         * @param window Window that receives the frames.
         */
        explicit GraphicsContext(EGraphicsAPI api, const Window* window);

      private:
        virtual void ClearImage(const Ref<Image>& image) = 0;
        virtual void CreateRenderTargets() = 0;

      protected:
        uint32_t m_FramesInFlight = FRAMES;
        uint32_t m_FrameNumber = 0;

        EGraphicsAPI m_API;
        const Window* m_Window;
        Ref<Image> m_RenderTarget;
        Ref<Image> m_DepthStencilRenderTarget;
        Scope<ShaderBackend> m_ShaderBackend = nullptr;
        Scope<ImagePool> m_ImagePool;

        bool m_VSyncEnabled = false;
    };
}
