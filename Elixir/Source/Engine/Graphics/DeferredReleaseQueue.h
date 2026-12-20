#pragma once

#include <Engine/Core/Core.h>
#include <Engine/Core/DeletionQueue.h>

namespace Elixir
{
    /**
     * @brief Delays resource releases until the GPU finishes the frames that can use them.
     *
     * The graphics context reports which frame slots are pending and flushes them once
     * the GPU finishes. This class does not wait for the GPU.
     *
     * @thread_safety Use this object on the rendering thread, or after that thread stops.
     */
    class ELIXIR_API DeferredReleaseQueue final
    {
    public:
        /**
         * @brief Creates a queue without pending frames.
         * @param frameCount Number of frame slots.
         */
        explicit DeferredReleaseQueue(uint32_t frameCount);

        /**
         * @brief Runs a task after every currently pending frame completes.
         *
         * The task runs immediately when no frame is pending.
         *
         * @param task Task that releases a resource.
         */
        void Release(std::function<void()> task);

        /**
         * @brief Marks a frame as pending.
         * @param frameIndex Frame slot index.
         */
        void MarkFramePending(uint32_t frameIndex);

        /**
         * @brief Runs the tasks that waited only for a frame and stops tracking it.
         *
         * Call this only after the GPU finishes the frame.
         *
         * @param frameIndex Frame slot index.
         */
        void FlushFrame(uint32_t frameIndex);

        /**
         * @brief Runs every waiting task and stops tracking all frames.
         *
         * Call this only after the GPU finishes all frames.
         */
        void FlushAllFrames();

        /**
         * @brief Checks whether releases must wait for a frame.
         * @param frameIndex Frame slot index.
         * @return True while the frame is pending.
         */
        bool IsFramePending(uint32_t frameIndex) const;

    private:
        struct SFrame
        {
            SDeletionQueue ReleaseQueue;
            bool Pending = false;
        };

        /**
         * @brief Checks a frame slot index and reports an invalid one.
         * @param frameIndex Frame slot index.
         */
        bool ValidateFrameIndex(uint32_t frameIndex) const;

        std::vector<SFrame> m_Frames;
    };
}
